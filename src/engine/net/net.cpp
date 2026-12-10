// LAN multiplayer session - see net.h for the model.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <enet/enet.h>
#include <iphlpapi.h>

#include "engine/net/net.h"
#include "engine/log.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <random>

namespace vibe::net {

namespace {

#pragma pack(push, 1)
struct Beacon     { char magic[4]; uint8_t ver; uint8_t role; uint8_t nplayers; uint16_t port; uint32_t id; };
struct MsgState   { uint8_t type; uint32_t id; uint32_t t; PackedState s; };
struct MsgSnapHdr { uint8_t type; uint32_t server_t; uint8_t n; };
struct SnapEntry  { uint32_t id; uint32_t t; PackedState s; };
struct MsgEvent   { uint8_t type; Event e; };
struct MsgHello   { uint8_t type; uint32_t id; char name[16]; };
struct MsgWorld   { uint8_t type; WorldState w; };
struct MsgCar     { uint8_t type; uint32_t id; uint32_t t; uint8_t t_frac; PackedCar c; };      // (t_frac: 1/256 ms)
struct MsgPlane   { uint8_t type; uint32_t id; PackedPlane p; };                                // (id: its flyer)
#pragma pack(pop)

enum : uint8_t { kMsgState = 1, kMsgSnap = 2, kMsgEvent = 3, kMsgHello = 4, kMsgWorld = 5, kMsgCar = 6, kMsgNpc = 7, kMsgCarDamage = 8, kMsgPlane = 9, kMsgMedic = 10, kMsgQuarry = 11, kMsgTaxi = 12, kMsgSnapshot = 13, kMsgSnapshotAck = 14, kMsgJoin = 15, kMsgWorks = 16 };      // (7 was the whole NPC world as one block: gone with protocol 26)
constexpr uint8_t kVersion = kProtocolVersion;

// VIBE_NET_PORT=<n>: another discovery port (game ports follow it), so test instances on a
// machine or a network do not meet games that are being played.
uint16_t discovery_port() {
    static const uint16_t p = [] { const char* e = std::getenv("VIBE_NET_PORT"); const int v = e ? std::atoi(e) : 0; return uint16_t(v > 1024 && v < 65000 ? v : kDiscoveryPort); }();
    return p;
}
uint16_t game_port() { return uint16_t(discovery_port() == kDiscoveryPort ? kGamePort : discovery_port() + 1); }

}  // namespace

struct Session::Impl {
    ENetHost* host = nullptr;
    uint16_t  port = 0;
    SOCKET    disc = INVALID_SOCKET;
    ENetPeer* server = nullptr;            // client / connecting: the host
    bool      enet_ok = false;
    double    t0 = -1.0;                   // local origin of the millisecond clock
    double    offset_ms = 0.0;             // client: host clock - local clock (ClockOffset::value)
    bool      have_offset = false;
    ClockOffset clock;
    double    clock_last_ms = 0.0;
    double    next_send = 0.0, next_snap = 0.0, next_beacon = 0.0, next_addr = 0.0;
    double    connect_deadline = 0.0, retry_after = 0.0;
    std::vector<uint32_t> bcast;           // broadcast addresses (network order)
    struct Seen { uint32_t id, ip; uint16_t port; uint8_t role, n; double t; };
    std::vector<Seen> seen;
    // (ev_t0 / ev_n: events this peer sent in the current second - a flood is dropped)
    struct PeerInfo { ENetPeer* peer; uint32_t id; char name[16]; double ev_t0 = 0.0; int ev_n = 0; double rocket_t = -1e9, strike_t = -1e9; };
    // (rocket_t / strike_t: when this peer last restarted the rocket or called an airstrike - each
    //  restarts a long simulation or adds a flight on every machine, so at most one per 0.4 s)
    std::vector<PeerInfo> peers;           // host: the connected clients
    // (host: who drives each car now - the last machine that sent the car's state with the driven flag,
    //  and when. While somebody drives a car, nobody else's state or damage for it is taken: a client
    //  could put any car anywhere and throw its driver out, or wreck it)
    // (2026-12-05 late, protocol 37: kept by the car's KEY - net_state.h car_key_* - not by its number in a list
    //  each machine builds itself; car_seen: the car's entry, or the stalest one reused)
    struct CarOwner { uint16_t key = 0; uint32_t id = 0; double t = -1e9; bool driven = false; };
    CarOwner car_owner[64];
    const CarOwner* car_owner_of(uint16_t key) const {
        for (const CarOwner& o : car_owner) if (o.key == key && key != 0) return &o;
        return nullptr;
    }
    bool car_taken_by_other(uint16_t key, uint32_t who, double now) const {
        const CarOwner* p = car_owner_of(key);
        if (!p) return false;
        const CarOwner& o = *p;
        return o.driven && o.id && o.id != who && now - o.t < 1.0;
    }
    void car_seen(uint16_t key, uint32_t who, bool driven, double now) {
        if (key == 0) return;
        CarOwner* pick = const_cast<CarOwner*>(car_owner_of(key));
        if (!pick) {
            pick = &car_owner[0];
            for (CarOwner& c : car_owner) if (c.t < pick->t) pick = &c;
            if (driven) *pick = CarOwner{}; else return;      // (a car nobody drives needs no entry)
            pick->key = key;
        }
        CarOwner& o = *pick;
        if (driven) { o.id = who; o.t = now; o.driven = true; }
        else if (o.id == who) { o.t = now; o.driven = false; }
    }
    PlayerState local{};
    double    server_now_ms = 0.0;
    Session::Stats* stats = nullptr;

    // A BAD LINK, FOR TESTS: VIBE_NET_LAG=<ms> - everything this machine sends leaves that much later;
    // VIBE_NET_LOSS=<percent> - that share of what it sends unreliably never leaves.
    struct Held { ENetPeer* peer; std::vector<uint8_t> data; bool reliable; double due; };
    std::deque<Held> held;
    double lag_s = 0.0, now_s = 0.0;
    int    loss_pct = 0;
    uint32_t loss_rng = 0x1234567u;
    bool peer_alive(ENetPeer* p) const {
        if (p == server) return true;
        for (const auto& pi : peers) if (pi.peer == p) return true;
        return false;
    }
    void send_now(ENetPeer* p, const void* data, size_t len, bool reliable) {
        ENetPacket* pk = enet_packet_create(data, len, reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if (pk && enet_peer_send(p, reliable ? 1 : 0, pk) < 0) { enet_packet_destroy(pk); return; }
    }
    void send(ENetPeer* p, const void* data, size_t len, bool reliable) {
        if (!p) return;
        if (stats) { stats->tx_bytes += len; ++stats->tx_packets; if (len) stats->tx_kind[static_cast<const uint8_t*>(data)[0] & 15u] += len; }
        if (!reliable && loss_pct > 0) {
            loss_rng ^= loss_rng << 13; loss_rng ^= loss_rng >> 17; loss_rng ^= loss_rng << 5;
            if (int(loss_rng % 100u) < loss_pct) return;
        }
        if (lag_s > 0.0) { held.push_back({ p, std::vector<uint8_t>(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len), reliable, now_s + lag_s }); return; }
        send_now(p, data, len, reliable);
    }
    void flush_held() {
        while (!held.empty() && held.front().due <= now_s) {
            if (peer_alive(held.front().peer)) send_now(held.front().peer, held.front().data.data(), held.front().data.size(), held.front().reliable);
            held.pop_front();
        }
    }
    ENetPeer* peer_of(uint32_t id) const {
        for (const auto& pi : peers) if (pi.id == id && id) return pi.peer;
        return nullptr;
    }
    // (a block of the host's own bytes behind a type byte: to one client, or to all)
    void send_block(uint8_t type, const uint8_t* data, size_t size, uint32_t to, bool reliable) {
        std::vector<uint8_t> buf(1 + size);
        buf[0] = type;
        std::memcpy(buf.data() + 1, data, size);
        if (to) send(peer_of(to), buf.data(), buf.size(), reliable);
        else send_all(buf.data(), buf.size(), reliable);
    }
    void send_all(const void* data, size_t len, bool reliable, ENetPeer* except = nullptr) {
        for (auto& pi : peers) if (pi.peer != except) send(pi.peer, data, len, reliable);
    }
    void refresh_broadcast() {
        bcast.clear();
        bcast.push_back(0xFFFFFFFFu);
        ULONG sz = 16 * 1024;
        std::vector<uint8_t> buf(sz);
        const ULONG fl = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
        ULONG r = GetAdaptersAddresses(AF_INET, fl, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &sz);
        if (r == ERROR_BUFFER_OVERFLOW) {
            buf.resize(sz);
            r = GetAdaptersAddresses(AF_INET, fl, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &sz);
        }
        if (r != NO_ERROR) return;
        for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
                if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
                const uint32_t ip = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr;
                const uint32_t pl = u->OnLinkPrefixLength;
                if (pl == 0 || pl >= 31) continue;
                const uint32_t mask = htonl(~((1u << (32 - pl)) - 1u));
                const uint32_t b = ip | ~mask;
                if (std::find(bcast.begin(), bcast.end(), b) == bcast.end()) bcast.push_back(b);
            }
        }
    }
};

Session::Session() : d_(new Impl) { d_->stats = &stats_; }
Session::~Session() { stop(); delete d_; }

const char* Session::role_name() const {
    switch (role_) {
    case Role::Solo:       return "searching";
    case Role::Connecting: return "joining";
    case Role::Client:     return "joined";
    case Role::Host:       return "hosting";
    default:               return "off";
    }
}

std::string Session::name_of(uint32_t id) const {
    if (id == id_) return name_;
    for (const auto& p : players_) if (p.id == id) return p.name.empty() ? "player" : p.name;
    return "player";
}

uint32_t Session::ping_ms() const {
    return (role_ == Role::Client && d_->server) ? d_->server->roundTripTime : 0u;
}

bool Session::start(const std::string& player_name) {
    stop();
    name_ = player_name.substr(0, 15);
    if (enet_initialize() != 0) { log::warn("[net] enet_initialize failed"); return false; }
    d_->enet_ok = true;
    std::random_device rd;
    do { id_ = (uint32_t(rd()) << 1) ^ uint32_t(rd()) ^ uint32_t(GetTickCount64()); } while (id_ == 0);
    // (VIBE_NET_ID=<n>: this id - tests: of two instances the lower one hosts)
    if (const char* e = std::getenv("VIBE_NET_ID"); e && std::atoi(e) > 0) id_ = uint32_t(std::atoi(e));

    for (uint16_t k = 0; k < 8 && !d_->host; ++k) {
        ENetAddress a; a.host = ENET_HOST_ANY; a.port = uint16_t(game_port() + k);
        d_->host = enet_host_create(&a, kMaxPlayers, 2, 0, 0);
        if (d_->host) d_->port = a.port;
        if (d_->host) {
            // (enet allows 32 MB packets and 32 MB queued per peer by default: one peer could make us
            //  allocate that much. The largest message is what a late joiner is told.)
            d_->host->maximumPacketSize  = kMaxJoinBytes + 64;
            d_->host->maximumWaitingData = 256 * 1024;
        }
    }
    if (!d_->host) { log::warn("[net] no free game port"); stop(); return false; }

    d_->disc = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (d_->disc != INVALID_SOCKET) {
        BOOL yes = TRUE;
        setsockopt(d_->disc, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));
        setsockopt(d_->disc, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof(yes));
        sockaddr_in sa{}; sa.sin_family = AF_INET; sa.sin_addr.s_addr = INADDR_ANY; sa.sin_port = htons(discovery_port());
        if (bind(d_->disc, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0) {
            log::warnf("[net] discovery bind failed (%d)", WSAGetLastError());
            closesocket(d_->disc); d_->disc = INVALID_SOCKET;
        } else {
            u_long nb = 1; ioctlsocket(d_->disc, FIONBIO, &nb);
        }
    }
    role_ = Role::Solo;
    d_->t0 = -1.0;
    if (const char* e = std::getenv("VIBE_NET_LAG")) d_->lag_s = std::clamp(std::atof(e), 0.0, 2000.0) * 0.001;
    if (const char* e = std::getenv("VIBE_NET_LOSS")) d_->loss_pct = std::clamp(std::atoi(e), 0, 90);
    if (d_->lag_s > 0.0 || d_->loss_pct > 0) log::infof("[net] a bad link for tests: what this machine sends leaves %.0f ms late, %d %% of the unreliable is lost", d_->lag_s * 1000.0, d_->loss_pct);
    log::infof("[net] started: id %08X, game port %u, discovery %s", id_, unsigned(d_->port),
               d_->disc != INVALID_SOCKET ? "on" : "OFF");
    return true;
}

void Session::stop() {
    if (d_->host) {
        if (d_->server) enet_peer_disconnect_now(d_->server, 0);
        for (auto& pi : d_->peers) enet_peer_disconnect_now(pi.peer, 0);
        enet_host_flush(d_->host);
        enet_host_destroy(d_->host);
        d_->host = nullptr;
    }
    if (d_->disc != INVALID_SOCKET) { closesocket(d_->disc); d_->disc = INVALID_SOCKET; }
    if (d_->enet_ok) { enet_deinitialize(); d_->enet_ok = false; }
    d_->server = nullptr; d_->peers.clear(); d_->seen.clear(); d_->held.clear();
    players_.clear(); gate_.clear(); cars_.clear(); car_queue_.clear();
    car_dmg_in_.clear(); planes_in_.clear(); snaps_in_.clear(); acks_in_.clear(); joins_in_.clear(); world_new_ = false;      // (nothing of this session is handed on after it)
    role_ = Role::Off;
}

RemotePlayer& Session::player(uint32_t id) {
    for (auto& p : players_) if (p.id == id) return p;
    players_.emplace_back();
    players_.back().id = id;
    return players_.back();
}

void Session::remove_player(uint32_t id) {
    players_.erase(std::remove_if(players_.begin(), players_.end(), [&](const RemotePlayer& p) { return p.id == id; }),
                   players_.end());
}

void Session::add_snap(uint32_t id, uint32_t t, const PlayerState& s, double now) {
    if (id == 0 || id == id_) return;
    RemotePlayer& p = player(id);
    p.last_rx = now;
    if (!p.buf.add(t, s, uint32_t(std::max(0.0, d_->server_now_ms)))) ++stats_.dropped_states;
}

void Session::add_car(uint32_t sender, double t, const CarState& s, double now) {
    if (sender == 0 || sender == id_ || s.car >= kMaxCars) return;
    RemoteCar* rc = nullptr;
    for (auto& c : cars_) if (s.key ? c.key == s.key : (c.key == 0 && c.car == s.car)) rc = &c;      // (by its key: protocol 37)
    if (!rc) {
        // (one entry a key - and keys come off the wire: a bound, else a client sending ever new keys grew this list,
        //  looped over every frame, without end. Full: the entry heard from longest ago makes way. 2026-12-05 review)
        constexpr size_t kMaxRemoteCars = 4 * size_t(kMaxCars);
        if (cars_.size() >= kMaxRemoteCars) {
            rc = &*std::min_element(cars_.begin(), cars_.end(), [](const RemoteCar& a, const RemoteCar& b) { return a.last_rx < b.last_rx; });
            *rc = RemoteCar{};
        } else { cars_.emplace_back(); rc = &cars_.back(); }
        rc->key = s.key;
    }
    rc->car = s.car;
    // Another machine has taken the car over: its states are stamped by the same clock, but
    // nothing of the old sender's is to be blended into them.
    if (rc->sender != sender) { rc->buf.forget_sender(); rc->sender = sender; }
    // VIBE_LOG_NET_CAR=1: is each state where the last one, its time stamp and the two velocities
    // say it should be? (the evidence when a car moves unevenly on another screen)
    if (static const bool lg = std::getenv("VIBE_LOG_NET_CAR") != nullptr; lg && !rc->buf.snaps.empty()) {
        const CarBuffer::Snap& a = rc->buf.snaps.back();
        const double gap = (t - a.t) * 0.001;
        double d2 = 0.0, va = 0.0, vb = 0.0;
        for (int k = 0; k < 3; ++k) { d2 += double(s.p[k] - a.s.p[k]) * double(s.p[k] - a.s.p[k]); va += double(a.s.v[k]) * a.s.v[k]; vb += double(s.v[k]) * s.v[k]; }
        const double off = std::sqrt(d2) - 0.5 * (std::sqrt(va) + std::sqrt(vb)) * gap;
        if (std::abs(off) > 0.01) log::infof("[net] car %d: state %.2f ms after the last is %.3f m off its velocity (%.2f ms at this speed)", int(s.car), gap * 1000.0, off, off / std::max(std::sqrt(vb), 0.1) * 1000.0);
    }
    if (static const char* lv = std::getenv("VIBE_LOG_NET_CAR"); lv && lv[0] == '2')
        log::infof("[net] RX %.3f %.4f %.4f %.4f %.3f %.3f %.3f", t, double(s.p[0]), double(s.p[1]), double(s.p[2]), double(s.v[0]), double(s.v[1]), double(s.v[2]));
    if (rc->buf.add(t, s, std::max(0.0, d_->server_now_ms))) rc->last_rx = now;
    else ++stats_.dropped_states;
}

void Session::interpolate(double session_now_ms, double now) {
    const uint32_t session_now = uint32_t(std::max(0.0, session_now_ms));
    for (auto& c : cars_) {
        c.fresh = !c.buf.snaps.empty();
        c.age = now - c.last_rx;
        const double passed = c.last_now_ms > 0.0 ? session_now_ms - c.last_now_ms : 0.0;
        c.last_now_ms = session_now_ms;
        // (2026-12-05: at the present, carried on from the newest state - net_state.h CarBuffer::present; it was
        //  advance_delay's 100 - 500 ms in the past, 3 - 15 m behind at 30 m/s)
        static const bool delayed = std::getenv("VIBE_NET_CAR_DELAYED") != nullptr;      // VIBE_NET_CAR_DELAYED=1: remote cars shown in the past, between two states, as before 2026-12-05 (to compare)
        if (delayed) c.shown_ms = std::max(0.0, session_now_ms - c.buf.advance_delay(passed));
        const CarBuffer::Sample s = delayed ? c.buf.sample(c.shown_ms) : c.buf.present(session_now_ms, passed, &c.shown_ms);
        c.extrapolated = s.extrapolated;
        if (!s.valid) continue;
        c.state = s.s;
        c.teleported = s.teleported;
    }
    for (auto& p : players_) {
        p.fresh = !p.buf.snaps.empty() && (now - p.last_rx) < 2.0;
        const double passed = p.last_now_ms > 0.0 ? session_now_ms - p.last_now_ms : 0.0;
        p.last_now_ms = session_now_ms;
        // (2026-12-05 late: at the present, as a car - net_state.h SnapBuffer::present; it was delay_ms()'s 100 - 500 ms in
        //  the past, 0.7 m and more behind at a sprint)
        static const bool delayed = std::getenv("VIBE_NET_PLAYER_DELAYED") != nullptr;      // VIBE_NET_PLAYER_DELAYED=1: remote players on foot shown in the past, between two states, as before 2026-12-05 (to compare)
        const uint32_t delay = p.buf.delay_ms();
        if (delayed) p.shown_ms = double(session_now > delay ? session_now - delay : 0u);
        const SnapBuffer::Sample s = delayed ? p.buf.sample(uint32_t(p.shown_ms)) : p.buf.present(session_now_ms, passed, &p.shown_ms);
        if (!s.valid) continue;
        p.state = s.s;
        p.teleported = s.teleported;
    }
}

void Session::to_solo(const char* why) {
    if (role_ != Role::Solo) log::infof("[net] back to searching (%s)", why);
    d_->server = nullptr;
    d_->have_offset = false;
    players_.clear();
    gate_.clear();
    car_dmg_in_.clear(); planes_in_.clear(); snaps_in_.clear(); acks_in_.clear(); joins_in_.clear(); world_new_ = false;      // (the old host's damage, people and world are not applied after a rejoin)
    role_ = Role::Solo;
}

void Session::send_event(Event e) {
    if (!d_->host) return;
    e.t = uint32_t(std::max(0.0, d_->server_now_ms));
    e.seq = ++event_seq_;
    // (VIBE_LOG_CAR_TRUTH: a shot leaves - on the PC's steady clock; take_events logs when another copy plays it)
    if (static const bool tr = std::getenv("VIBE_LOG_CAR_TRUTH") != nullptr; tr && e.kind == Event::Fire)
        log::infof("[shottruth] TX %.3f %u %u", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(), unsigned(id_), unsigned(e.seq));
    MsgEvent m{ kMsgEvent, e };
    if (role_ == Role::Host) d_->send_all(&m, sizeof(m), true);
    else if (role_ == Role::Client) d_->send(d_->server, &m, sizeof(m), true);
}

void Session::queue_car(const CarState& c, double now) {
    if (!d_->host || d_->t0 < 0.0) return;
    if (role_ == Role::Client && !d_->have_offset) return;
    const double local_ms = (now - d_->t0) * 1000.0;
    car_queue_.push_back({ c, std::max(0.0, role_ == Role::Client ? local_ms + d_->offset_ms : local_ms) });
}

void Session::send_world(const WorldState& w) {
    if (!d_->host) return;
    MsgWorld m{ kMsgWorld, w };
    if (role_ == Role::Host) { m.w.request = 0; d_->send_all(&m, sizeof(m), true); }
    else if (role_ == Role::Client) { m.w.request = 1; d_->send(d_->server, &m, sizeof(m), true); }
}

void Session::send_snapshot(uint32_t to, const uint8_t* data, size_t size) {
    if (!d_->host || role_ != Role::Host || !to || !data || size == 0 || size > kMaxSnapshotBytes) return;
    d_->send_block(kMsgSnapshot, data, size, to, false);
}

bool Session::take_snapshot(std::vector<uint8_t>& out) {
    if (snaps_in_.empty()) return false;
    out = std::move(snaps_in_.front());
    snaps_in_.pop_front();
    return true;
}

void Session::send_snapshot_ack(const uint8_t* data, size_t size) {
    if (!d_->host || role_ != Role::Client || !data || size == 0 || size > 64) return;
    uint8_t buf[65];
    buf[0] = kMsgSnapshotAck;
    std::memcpy(buf + 1, data, size);
    d_->send(d_->server, buf, 1 + size, false);
}

bool Session::take_snapshot_ack(uint32_t& from, std::vector<uint8_t>& out) {
    if (acks_in_.empty()) return false;
    from = acks_in_.front().from; out = std::move(acks_in_.front().data);
    acks_in_.pop_front();
    return true;
}

void Session::send_join_state(uint32_t to, const uint8_t* data, size_t size) {
    if (!d_->host || role_ != Role::Host || !to || !data || size == 0 || size > kMaxJoinBytes) return;
    d_->send_block(kMsgJoin, data, size, to, true);
}

bool Session::take_join_state(std::vector<uint8_t>& out) {
    if (joins_in_.empty()) return false;
    out = std::move(joins_in_.front());
    joins_in_.pop_front();
    return true;
}

double Session::session_ms() const { return std::max(0.0, d_->server_now_ms); }
bool Session::clock_known() const { return role_ != Role::Client || d_->have_offset; }

void Session::send_medic(const uint8_t* data, size_t size, uint32_t to) {
    if (!d_->host || role_ != Role::Host || !data || size == 0 || size > kMaxMedicBytes) return;
    d_->send_block(kMsgMedic, data, size, to, false);
}

bool Session::take_medic(std::vector<uint8_t>& out) {
    if (!medic_new_) return false;
    medic_new_ = false;
    out = medic_;
    return true;
}

void Session::send_works(const uint8_t* data, size_t size, uint32_t to) {
    if (!d_->host || role_ != Role::Host || !data || size == 0 || size > kMaxMedicBytes) return;
    d_->send_block(kMsgWorks, data, size, to, false);
}

bool Session::take_works(std::vector<uint8_t>& out) {
    if (!works_new_) return false;
    works_new_ = false;
    out = works_;
    return true;
}

void Session::send_quarry(const uint8_t* data, size_t size, uint32_t to) {
    if (!d_->host || role_ != Role::Host || !data || size == 0 || size > kMaxMedicBytes) return;
    d_->send_block(kMsgQuarry, data, size, to, false);
}

bool Session::take_quarry(std::vector<uint8_t>& out) {
    if (!quarry_new_) return false;
    quarry_new_ = false;
    out = quarry_;
    return true;
}

void Session::send_taxi(const uint8_t* data, size_t size, uint32_t to) {
    if (!d_->host || role_ != Role::Host || !data || size == 0 || size > kMaxMedicBytes) return;
    d_->send_block(kMsgTaxi, data, size, to, false);
}

bool Session::take_taxi(std::vector<uint8_t>& out) {
    if (!taxi_new_) return false;
    taxi_new_ = false;
    out = taxi_;
    return true;
}

void Session::send_car_damage(uint16_t key, const uint8_t* data, size_t size) {
    if (!d_->host || !data || size == 0 || size > kMaxCarDamageBytes) return;
    uint8_t buf[3 + kMaxCarDamageBytes];
    buf[0] = kMsgCarDamage; buf[1] = uint8_t(key & 0xFF); buf[2] = uint8_t(key >> 8);      // (protocol 37: the car by its key)
    std::memcpy(buf + 3, data, size);
    if (role_ == Role::Host) d_->send_all(buf, 3 + size, true);
    else if (role_ == Role::Client) d_->send(d_->server, buf, 3 + size, true);
}

void Session::send_plane(const PlaneState& s) {
    if (!d_->host || !plane_is_sane(s)) return;
    MsgPlane m{ kMsgPlane, id_, pack_plane(s) };
    if (role_ == Role::Host) d_->send_all(&m, sizeof(m), false);
    else if (role_ == Role::Client) d_->send(d_->server, &m, sizeof(m), false);
}

bool Session::take_plane(PlaneState& out, uint32_t& from) {
    if (planes_in_.empty()) return false;
    out = planes_in_.front().s; from = planes_in_.front().from;
    planes_in_.pop_front();
    return true;
}

bool Session::take_car_damage(std::vector<uint8_t>& out, uint16_t& key) {
    if (car_dmg_in_.empty()) return false;
    const std::vector<uint8_t>& m = car_dmg_in_.front();      // ([key lo][key hi][car_damage::encode's])
    key = uint16_t(m[0] | (m[1] << 8));
    out.assign(m.begin() + 2, m.end());
    car_dmg_in_.pop_front();
    return true;
}

bool Session::take_world(WorldState& out) {
    if (!world_new_) return false;
    world_new_ = false;
    out = world_;
    return true;
}

std::vector<Event> Session::take_events() {
    std::vector<Event> out;
    const uint32_t now_ms = uint32_t(std::max(0.0, d_->server_now_ms));
    // (a shot waits for the moment its shooter is SHOWN at - since 2026-12-05 the present, as the bodies: the flash comes
    //  with the raised gun, not 0.1 s after it. Somebody not known yet: the delayed moment, as before)
    gate_.release([&](uint32_t from) {
        for (const auto& p : players_) if (p.id == from && p.shown_ms > 0.0) return uint32_t(p.shown_ms);
        return now_ms > kInterpDelayMs ? now_ms - kInterpDelayMs : 0u;
    }, out);
    if (static const bool tr = std::getenv("VIBE_LOG_CAR_TRUTH") != nullptr; tr)
        for (const Event& e : out) if (e.kind == Event::Fire)
            log::infof("[shottruth] SH %.3f %u %u", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(), unsigned(e.from), unsigned(e.seq));
    return out;
}

void Session::update(double now, const PlayerState& local) {
    if (!d_->host) return;
    if (d_->t0 < 0.0) d_->t0 = now;
    d_->local = local;
    d_->now_s = now;
    d_->flush_held();
    const double local_ms = (now - d_->t0) * 1000.0;
    d_->server_now_ms = role_ == Role::Client ? local_ms + d_->offset_ms : local_ms;

    // ---- transport ----
    ENetEvent ev;
    while (enet_host_service(d_->host, &ev, 0) > 0) {
        switch (ev.type) {
        case ENET_EVENT_TYPE_CONNECT:
            if (ev.peer == d_->server) {
                role_ = Role::Client;
                d_->have_offset = false;
                enet_peer_timeout(ev.peer, 0, 2000, 4000);
                MsgHello h{ kMsgHello, id_, {} };
                std::strncpy(h.name, name_.c_str(), sizeof(h.name) - 1);
                d_->send(ev.peer, &h, sizeof(h), true);
                log::info("[net] joined a host");
            } else if ((role_ == Role::Solo || role_ == Role::Host) && int(d_->peers.size()) < kMaxPlayers - 1) {
                enet_peer_timeout(ev.peer, 0, 2000, 4000);
                // Tell the newcomer who is here.
                MsgHello me{ kMsgHello, id_, {} };
                std::strncpy(me.name, name_.c_str(), sizeof(me.name) - 1);
                d_->send(ev.peer, &me, sizeof(me), true);
                for (auto& pi : d_->peers) {
                    if (!pi.id) continue;
                    MsgHello h{ kMsgHello, pi.id, {} };
                    std::memcpy(h.name, pi.name, sizeof(h.name));
                    d_->send(ev.peer, &h, sizeof(h), true);
                }
                d_->peers.push_back({ ev.peer, 0u, {}, 0.0, 0, -1e9, -1e9 });
                if (role_ != Role::Host) log::info("[net] now hosting");
                role_ = Role::Host;
            } else {
                enet_peer_disconnect_now(ev.peer, 0);          // busy joining someone else: they try again
            }
            break;
        case ENET_EVENT_TYPE_RECEIVE: {
            const uint8_t* data = ev.packet->data;
            const size_t len = ev.packet->dataLength;
            const uint8_t type = len ? data[0] : 0;
            stats_.rx_bytes += len; ++stats_.rx_packets;
            if (type == kMsgState && len == sizeof(MsgState) && role_ == Role::Host) {
                MsgState m; std::memcpy(&m, data, sizeof(m));
                for (auto& pi : d_->peers) if (pi.peer == ev.peer && pi.id == m.id) add_snap(m.id, m.t, unpack_state(m.s), now);
            } else if (type == kMsgSnap && len >= sizeof(MsgSnapHdr) && ev.peer == d_->server) {
                MsgSnapHdr h; std::memcpy(&h, data, sizeof(h));
                if (len == sizeof(h) + size_t(h.n) * sizeof(SnapEntry)) {
                    const double cand = double(h.server_t) + 0.5 * double(ev.peer->roundTripTime) - local_ms;
                    if (!d_->have_offset) d_->clock.reset();
                    d_->clock.add(cand, d_->have_offset ? local_ms - d_->clock_last_ms : 0.0);      // (net_state.h ClockOffset: why not a running average)
                    d_->clock_last_ms = local_ms;
                    d_->offset_ms = d_->clock.value;
                    d_->have_offset = true;
                    // (the session's now with the clock just learnt: the players' states below are timed by it. With the one
                    //  of before - the first snapshot: no clock at all, this machine's own start - a state seemed to come a
                    //  minute early, and a player shown at the present was carried on as far as he could go: 2026-12-05)
                    d_->server_now_ms = local_ms + d_->offset_ms;
                    for (uint8_t i = 0; i < h.n; ++i) {
                        SnapEntry e; std::memcpy(&e, data + sizeof(h) + size_t(i) * sizeof(e), sizeof(e));
                        add_snap(e.id, e.t, unpack_state(e.s), now);
                    }
                }
            } else if (type == kMsgCar && len == sizeof(MsgCar)) {
                MsgCar m; std::memcpy(&m, data, sizeof(m));
                if (role_ == Role::Host) {
                    // from a client, about a car it simulates: taken, and passed on to the others at once
                    for (auto& pi : d_->peers)
                        if (pi.peer == ev.peer && pi.id == m.id && !d_->car_taken_by_other(m.c.key, m.id, now)) {
                            d_->car_seen(m.c.key, m.id, (m.c.flags & kCarDriven) != 0, now);
                            add_car(m.id, double(m.t) + double(m.t_frac) / 256.0, unpack_car(m.c), now); d_->send_all(&m, sizeof(m), false, ev.peer);
                        }
                } else if (ev.peer == d_->server) {
                    add_car(m.id, double(m.t) + double(m.t_frac) / 256.0, unpack_car(m.c), now);
                }
            } else if (type == kMsgEvent && len == sizeof(MsgEvent)) {
                MsgEvent m; std::memcpy(&m, data, sizeof(m));
                // WHO SENT IT: a client speaks only for itself - the host writes the sender's id
                // over `from` (a client could name anybody: kill, heal, make leave) and drops a
                // flood; a client takes events only from the host. Leave comes only from the host
                // (it sends one when a peer disconnects). Nonsense values are dropped everywhere.
                bool ok = event_is_sane(m.e);
                if (role_ == Role::Host) {
                    Impl::PeerInfo* src = nullptr;
                    for (auto& pi : d_->peers) if (pi.peer == ev.peer) src = &pi;
                    if (!src || src->id == 0 || m.e.kind == Event::Leave) ok = false;
                    else {
                        if (now - src->ev_t0 >= 1.0) { src->ev_t0 = now; src->ev_n = 0; }
                        if (++src->ev_n > kMaxEventsPerSecond) ok = false;
                        double* heavy = m.e.kind == Event::Rocket ? &src->rocket_t : m.e.kind == Event::Airstrike ? &src->strike_t : nullptr;
                        if (heavy) { if (now - *heavy < 0.4) ok = false; else *heavy = now; }
                        m.e.from = src->id;
                        if (m.e.kind == Event::NpcFire || m.e.kind == Event::Wanted) ok = false;      // (the host's own word - a client could give anybody stars and a fine)
                        if (m.e.kind == Event::CarFx && d_->car_taken_by_other(uint16_t(m.e.to >> 16), src->id, now)) ok = false;      // (a car's crash spectacle: told by the one who drives it)
                    }
                } else if (ev.peer != d_->server) ok = false;
                if (!ok) { ++stats_.dropped_events; enet_packet_destroy(ev.packet); break; }
                if (m.e.kind == Event::Leave) { remove_player(m.e.from); gate_.forget(m.e.from); }
                // (a duplicate or a stale repeat is neither played nor passed on)
                if (gate_.push(m.e)) { if (role_ == Role::Host) d_->send_all(&m, sizeof(m), true, ev.peer); }
                else ++stats_.duplicate_events;
            } else if (type == kMsgCarDamage && len > 3 && len <= 3 + kMaxCarDamageBytes) {
                // (what is in it is car_damage::decode's to check; the host passes a client's on)
                bool dmg_ok = true;
                if (role_ == Role::Host) {
                    uint32_t who = 0;
                    for (auto& pi : d_->peers) if (pi.peer == ev.peer) who = pi.id;
                    dmg_ok = who != 0 && len > 3 && !d_->car_taken_by_other(uint16_t(data[1] | (data[2] << 8)), who, now);      // (data[1..2] the car's key, then car_damage::encode's)
                    if (dmg_ok) d_->send_all(data, len, true, ev.peer);
                } else dmg_ok = ev.peer == d_->server && len > 3;
                if (dmg_ok && car_dmg_in_.size() < 256) car_dmg_in_.emplace_back(data + 1, data + len);
            } else if (type == kMsgPlane && len == sizeof(MsgPlane)) {
                // (an aircraft's state from its flyer: a client speaks only for itself - the host writes the
                //  sender's id over it and passes it on; a client takes them only from the host)
                MsgPlane m; std::memcpy(&m, data, sizeof(m));
                const PlaneState ps = unpack_plane(m.p);
                bool ok = plane_is_sane(ps);
                if (role_ == Role::Host) {
                    uint32_t who = 0;
                    for (auto& pi : d_->peers) if (pi.peer == ev.peer) who = pi.id;
                    ok = ok && who != 0;
                    m.id = who;
                    if (ok) d_->send_all(&m, sizeof(m), false, ev.peer);
                } else ok = ok && ev.peer == d_->server;
                if (ok && m.id != id_ && planes_in_.size() < 256) planes_in_.push_back({ ps, m.id });
            } else if (type == kMsgSnapshot && len > 1 && len <= 1 + kMaxSnapshotBytes) {
                // (only the host's word counts; what is in it is server::Replica::receive's to check)
                if (ev.peer == d_->server && snaps_in_.size() < 64) snaps_in_.emplace_back(data + 1, data + len);
            } else if (type == kMsgSnapshotAck && len > 1 && len <= 65 && role_ == Role::Host) {
                uint32_t who = 0;
                for (auto& pi : d_->peers) if (pi.peer == ev.peer) who = pi.id;
                if (who && acks_in_.size() < 256) acks_in_.push_back({ who, std::vector<uint8_t>(data + 1, data + len) });
            } else if (type == kMsgJoin && len > 1 && len <= 1 + kMaxJoinBytes) {
                if (ev.peer == d_->server && joins_in_.size() < 8) joins_in_.emplace_back(data + 1, data + len);
            } else if (type == kMsgMedic && len > 1 && len <= 1 + kMaxMedicBytes) {
                if (ev.peer == d_->server) { medic_.assign(data + 1, data + len); medic_new_ = true; }      // (only the host's; npc::Medic::apply checks it)
            } else if (type == kMsgQuarry && len > 1 && len <= 1 + kMaxMedicBytes) {
                if (ev.peer == d_->server) { quarry_.assign(data + 1, data + len); quarry_new_ = true; }     // (only the host's; npc::Quarry::apply checks it)
            } else if (type == kMsgWorks && len > 1 && len <= 1 + kMaxMedicBytes) {
                if (ev.peer == d_->server) { works_.assign(data + 1, data + len); works_new_ = true; }       // (only the host's; npc::Works::apply checks it)
            } else if (type == kMsgTaxi && len > 1 && len <= 1 + kMaxMedicBytes) {
                if (ev.peer == d_->server) { taxi_.assign(data + 1, data + len); taxi_new_ = true; }         // (only the host's; npc::TaxiSim::apply checks it)
            } else if (type == kMsgWorld && len == sizeof(MsgWorld)) {
                MsgWorld m; std::memcpy(&m, data, sizeof(m));
                // host: only requests from clients; client: only from the host
                if (world_is_sane(m.w) && ((role_ == Role::Host && m.w.request == 1) || (ev.peer == d_->server && m.w.request == 0))) { world_ = m.w; world_new_ = true; }
            } else if (type == kMsgHello && len == sizeof(MsgHello)) {
                MsgHello m; std::memcpy(&m, data, sizeof(m));
                m.name[sizeof(m.name) - 1] = 0;
                // (host: once per peer, and not an id somebody has already - taking another's id
                //  let a client move that player and make him "leave"; client: only from the host.
                //  Never more players than there is room for.)
                bool ok = m.id && m.id != id_ && (players_.size() < kMaxPlayers || std::any_of(players_.begin(), players_.end(), [&](const RemotePlayer& p) { return p.id == m.id; }));
                Impl::PeerInfo* src = nullptr;
                if (role_ == Role::Host) {
                    // (2026-12-03: the SAME machine back on a new connection while its old one has not timed out
                    //  yet - a client that lost the host for a moment while both loaded: the hello was refused,
                    //  then the old connection timed out and "the player left", and the live one stayed nameless
                    //  for ever: the client saw the host, the host no client. The old connection is let go.)
                    ENetPeer* stale = nullptr;
                    for (auto& pi : d_->peers) {
                        if (pi.peer == ev.peer) src = &pi;
                        else if (pi.id == m.id) { if (pi.peer && pi.peer->address.host == ev.peer->address.host) stale = pi.peer; else ok = false; }
                    }
                    if (!src || src->id != 0) ok = false;
                    if (ok && stale) {
                        enet_peer_disconnect_now(stale, 0);
                        d_->peers.erase(std::remove_if(d_->peers.begin(), d_->peers.end(), [&](const Impl::PeerInfo& pi) { return pi.peer == stale; }), d_->peers.end());
                        src = nullptr;
                        for (auto& pi : d_->peers) if (pi.peer == ev.peer) src = &pi;
                        log::infof("[net] %08X is back on a new connection: the old one is let go", m.id);
                        if (!src) ok = false;
                    }
                } else if (ev.peer != d_->server) ok = false;
                if (ok) {
                    RemotePlayer& rp = player(m.id);
                    rp.name = m.name;
                    if (rp.last_rx <= 0.0) rp.last_rx = now;        // (so one that never sends a state is let go too)
                    if (src) {
                        src->id = m.id; std::memcpy(src->name, m.name, sizeof(src->name));
                        d_->send_all(&m, sizeof(m), true, ev.peer);
                        log::infof("[net] %s joined", m.name);
                    }
                } else {
                    log::warnf("[net] a hello was refused (id %08X)", m.id);
                }
            }
            enet_packet_destroy(ev.packet);
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT:
            if (ev.peer == d_->server) {
                to_solo(role_ == Role::Connecting ? "could not join" : "host left");
                d_->retry_after = now + 1.0;
            } else {
                for (size_t i = 0; i < d_->peers.size(); ++i) {
                    if (d_->peers[i].peer != ev.peer) continue;
                    const uint32_t pid = d_->peers[i].id;
                    d_->peers.erase(d_->peers.begin() + ptrdiff_t(i));
                    if (pid) {
                        MsgEvent m{ kMsgEvent, {} };
                        m.e.kind = Event::Leave; m.e.from = pid;
                        d_->send_all(&m, sizeof(m), true);
                        gate_.push(m.e);
                        gate_.forget(pid);
                        remove_player(pid);
                    }
                    break;
                }
                if (role_ == Role::Host && d_->peers.empty()) { role_ = Role::Solo; players_.clear(); log::info("[net] everybody left"); }
            }
            break;
        default: break;
        }
    }

    // ---- discovery ----
    if (d_->disc != INVALID_SOCKET) {
        for (;;) {
            Beacon b; sockaddr_in from{}; int fl = sizeof(from);
            const int n = recvfrom(d_->disc, reinterpret_cast<char*>(&b), sizeof(b), 0, reinterpret_cast<sockaddr*>(&from), &fl);
            if (n <= 0) break;
            if (n != sizeof(b) || std::memcmp(b.magic, "VIBE", 4) != 0 || b.ver != kVersion || b.id == id_ || b.id == 0) continue;
            bool found = false;
            for (auto& s : d_->seen) if (s.id == b.id) { s = { b.id, from.sin_addr.s_addr, b.port, b.role, b.nplayers, now }; found = true; }
            if (!found && d_->seen.size() < 32) {     // (a LAN machine making up ids could grow this without end)
                d_->seen.push_back({ b.id, from.sin_addr.s_addr, b.port, b.role, b.nplayers, now });
                log::infof("[net] found another game on the network (id %08X)", b.id);
            }
        }
        d_->seen.erase(std::remove_if(d_->seen.begin(), d_->seen.end(), [&](const Impl::Seen& s) { return now - s.t > 3.0; }),
                       d_->seen.end());
        if (now >= d_->next_addr) { d_->refresh_broadcast(); d_->next_addr = now + 5.0; }
        if (now >= d_->next_beacon) {
            d_->next_beacon = now + 0.5;
            Beacon b{ { 'V', 'I', 'B', 'E' }, kVersion,
                      uint8_t(role_ == Role::Solo ? 0 : (role_ == Role::Host ? 1 : 2)),
                      uint8_t(players_.size() + 1), d_->port, id_ };
            for (uint32_t addr : d_->bcast) {
                sockaddr_in to{}; to.sin_family = AF_INET; to.sin_addr.s_addr = addr; to.sin_port = htons(discovery_port());
                sendto(d_->disc, reinterpret_cast<const char*>(&b), sizeof(b), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
            }
        }
    }

    // ---- election: who hosts ----
    if (role_ == Role::Solo && now >= d_->retry_after) {
        const Impl::Seen* best = nullptr;
        for (const auto& s : d_->seen) {
            if (s.role == 2) continue;                              // a client of someone
            if (s.role == 0 && s.id > id_) continue;                // they will come to us
            if (!best || s.role > best->role || (s.role == best->role && s.id < best->id)) best = &s;
        }
        if (best) {
            ENetAddress a; a.host = best->ip; a.port = best->port;
            d_->server = enet_host_connect(d_->host, &a, 2, 0);
            if (d_->server) {
                role_ = Role::Connecting;
                d_->connect_deadline = now + 3.0;
                log::infof("[net] joining %08X", best->id);
            }
        }
    } else if (role_ == Role::Connecting && now > d_->connect_deadline) {
        if (d_->server) enet_peer_reset(d_->server);
        to_solo("no answer");
        d_->retry_after = now + 1.0;
    }

    // ---- send ----
    if (role_ == Role::Client && d_->have_offset && now >= d_->next_send) {
        d_->next_send = std::max(d_->next_send + kSendInterval, now - kSendInterval);
        MsgState m{ kMsgState, id_, uint32_t(std::max(0.0, local_ms + d_->offset_ms)), pack_state(local) };
        d_->send(d_->server, &m, sizeof(m), false);
    }
    // The cars this machine simulates (queue_car).
    if ((role_ == Role::Client && d_->have_offset) || role_ == Role::Host) {
        for (const QueuedCar& qc : car_queue_) {
            const double ts = qc.t_ms;
            MsgCar m{ kMsgCar, id_, uint32_t(ts), uint8_t((ts - std::floor(ts)) * 256.0), pack_car(qc.s) };
            if (role_ == Role::Host) d_->car_seen(m.c.key, id_, (m.c.flags & kCarDriven) != 0, now);      // (the host's own cars too - by KEY, as protocol 37 names them; it was the car's number)
            if (role_ == Role::Host) d_->send_all(&m, sizeof(m), false);
            else d_->send(d_->server, &m, sizeof(m), false);
        }
    }
    car_queue_.clear();
    if (role_ == Role::Host && now >= d_->next_snap) {
        // (2026-12-03: thirty a second - the rate the clients' own states arrive at; it was sixty, every
        //  second one a repeat - and to each client WITHOUT its own state, which it threw away: with two
        //  players 5.7 kB/s became 1.5)
        d_->next_snap = std::max(d_->next_snap + kSendInterval, now - kSendInterval);
        for (auto& pi : d_->peers) {
            uint8_t buf[sizeof(MsgSnapHdr) + (kMaxPlayers + 1) * sizeof(SnapEntry)];
            MsgSnapHdr h{ kMsgSnap, uint32_t(local_ms), 0 };
            size_t off = sizeof(h);
            auto put = [&](uint32_t pid, uint32_t t, const PlayerState& s) {
                if (h.n > kMaxPlayers) return;
                SnapEntry e{ pid, t, pack_state(s) };
                std::memcpy(buf + off, &e, sizeof(e)); off += sizeof(e); ++h.n;
            };
            put(id_, uint32_t(local_ms), local);
            for (const auto& p : players_) if (p.id != pi.id && !p.buf.snaps.empty()) put(p.id, p.buf.snaps.back().t, p.buf.snaps.back().s);
            std::memcpy(buf, &h, sizeof(h));
            d_->send(pi.peer, buf, off, false);
        }
    }
    enet_host_flush(d_->host);

    // ---- remote players at the render time ----
    players_.erase(std::remove_if(players_.begin(), players_.end(),
                                  [&](const RemotePlayer& p) { return p.last_rx > 0.0 && now - p.last_rx > 6.0; }),
                   players_.end());
    const double server_now = role_ == Role::Client ? local_ms + d_->offset_ms : local_ms;
    d_->server_now_ms = server_now;
    static const bool players_delayed = std::getenv("VIBE_NET_PLAYER_DELAYED") != nullptr;      // (as interpolate)
    render_t_ = uint32_t(std::max(0.0, server_now - (players_delayed ? double(kInterpDelayMs) : 0.0)));      // (the players are shown at the present: SnapBuffer::present)
    interpolate(std::max(0.0, server_now), now);
}

}  // namespace vibe::net
