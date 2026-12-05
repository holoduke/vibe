// THE GAME'S SIDE OF THE SERVER MODULE (2026-12-03; src/server/server.h says what the module is).
//
// One server::World in this process. On the HOST, and on a machine that plays alone, the server::Server
// here decides it: the one space of all vehicles is its space (vehicle_space_world.cpp), the lights and the
// booms are stepped by it (signals.cpp, gates.cpp call step_lights / step_gates in their place in the frame),
// the sharks swim in its world (sharks.cpp). Ten times a second the host makes every client its own packet
// (server::ClientRep: what is near THAT client, under a budget) from Server::entities.
// A CLIENT steps nothing of it: the packets go into a server::Replica, and each frame the world as it is
// shown now is put into npc::World::show and into the same server::World (server::show) - the game draws
// from the same places either way.
// Also here: the session's list of craters (every machine digs only near its own eye), what a late joiner is
// told, and the fleets' own bytes sent less often to a client that is far from them.
// VIBE_LOG_NET=1: the line "[netaudit] ... repl ..." once a second (net_audit.cpp).
#include "engine/vk_engine/server_world.h"

#include "engine/log.h"
#include "engine/net/net.h"
#include "server/wire.h"

#include <algorithm>
#include <cstdio>
#include <map>

namespace vibe {

namespace {
struct Hole { glm::vec3 pos{0.0f}; float size = 0.0f; bool dug = false; };
struct Glue {
    server::World   world;
    server::Server  server{world};
    server::Replica replica;
    std::map<uint32_t, server::ClientRep> reps;
    std::vector<std::pair<uint32_t, glm::vec3>> clients;
    std::vector<server::Ent> ents;
    float  send_acc = 0.0f;
    bool   was_client = false;
    uint64_t tx_bytes = 0, tx_packets = 0, rx_bytes = 0, rx_packets = 0, damaged = 0, fleet_bytes = 0;
    uint64_t a_tx = 0, a_txp = 0, a_rx = 0, a_rxp = 0, a_fleet = 0;      // (as the audit last saw them)
    std::vector<Hole> holes;
    std::map<uint64_t, double> fleet_last;
    std::map<uint64_t, uint64_t> fleet_same;
};
Glue& G() { static Glue g; return g; }
Hole* hole_at(Glue& g, glm::vec3 pos) {
    for (Hole& h : g.holes) if (glm::distance(glm::vec2(h.pos.x, h.pos.z), glm::vec2(pos.x, pos.z)) < 2.0f) return &h;
    return nullptr;
}
constexpr size_t kHolesKept = 256;
}  // namespace

server::World&  srv_world() { return G().world; }
server::Server& srv() { return G().server; }

void srv_host_send(net::Session& net, const std::vector<std::pair<uint32_t, glm::vec3>>& clients, npc::World* npc, float dt) {
    Glue& g = G();
    g.was_client = false;
    g.clients = clients;
    g.server.attach(npc);
    uint32_t from = 0;
    std::vector<uint8_t> m;
    while (net.take_snapshot_ack(from, m)) {
        auto it = g.reps.find(from);
        if (it != g.reps.end() && !it->second.ack(m.data(), m.size())) ++g.damaged;
    }
    for (auto it = g.reps.begin(); it != g.reps.end();) {
        bool here = false;
        for (const auto& c : clients) here = here || c.first == it->first;
        it = here ? std::next(it) : g.reps.erase(it);
    }
    g.send_acc += dt;
    if (g.send_acc < 0.1f) return;
    g.send_acc = std::min(g.send_acc - 0.1f, 0.1f);
    if (clients.empty()) return;
    const double now = net.session_ms();
    g.ents.clear();
    g.server.entities(g.ents, uint32_t(now));
    const uint32_t stamp = g.server.stamp_ms(uint32_t(now));
    for (const auto& c : clients) {
        server::ClientRep& rep = g.reps[c.first];
        m.clear();
        if (!rep.build(g.ents, c.second, stamp, now, m) || m.empty()) continue;
        net.send_snapshot(c.first, m.data(), m.size());
        g.tx_bytes += m.size(); ++g.tx_packets;
    }
}

void srv_client_take(net::Session& net, float dt, std::vector<npc::View>& views) {
    Glue& g = G();
    if (!g.was_client) { g.was_client = true; g.replica.clear(); g.reps.clear(); g.world.sharks.s.clear(); }
    std::vector<uint8_t> m, ack;
    while (net.take_snapshot(m)) {
        ack.clear();
        g.rx_bytes += m.size(); ++g.rx_packets;
        if (!g.replica.receive(m.data(), m.size(), ack)) { ++g.damaged; continue; }
        if (!ack.empty()) net.send_snapshot_ack(ack.data(), ack.size());
    }
    const double now = net.session_ms();
    g.replica.advance(now);
    std::vector<server::Shown> sh;
    g.replica.sample(now, server::Cls::View, sh);
    server::views_from_shown(sh, views);
    server::show(g.world, g.replica, now, dt);
}

void srv_host_gone() { G().was_client = false; G().replica.clear(); }

void srv_send_fleet(net::Session& net, int fleet, const std::vector<uint8_t>& bytes, const std::vector<glm::vec3>& where, float near_r) {
    Glue& g = G();
    if (bytes.empty()) return;
    const double now = net.session_ms();
    uint64_t hash = 1469598103934665603ull;
    for (uint8_t b : bytes) { hash ^= b; hash *= 1099511628211ull; }
    for (const auto& c : g.clients) {
        // (how often: every call to a client who can see one of them - within near_r; once a second within
        //  3.5 x that, where they are a dot; every four seconds beyond, only so that it knows what they do
        //  when it comes nearer)
        float d = where.empty() ? 0.0f : 1e9f;
        for (const glm::vec3& p : where) d = std::min(d, glm::distance(glm::vec2(p.x, p.z), glm::vec2(c.second.x, c.second.z)));
        const double every = d < near_r ? 0.0 : d < near_r * 3.5f ? 1000.0 : 4000.0;
        double& last = g.fleet_last[(uint64_t(fleet) << 32) | c.first];
        if (now - last < every && now >= last) continue;
        // (nothing changed - they all stand: told three times, for a lost one, then only every two seconds.
        //  Ten parked ambulances beside a client were 3.3 kB/s of the same bytes.)
        uint64_t& same = g.fleet_same[(uint64_t(fleet) << 32) | c.first];      // (hash << 2 | times sent, up to 3)
        const uint64_t tag = hash << 2;
        if ((same & ~uint64_t(3)) == tag) {
            if ((same & 3u) >= 3u && now - last < 2000.0 && now >= last) continue;
            if ((same & 3u) < 3u) ++same;
        } else same = tag | 1u;
        last = now;
        if (fleet == 0) net.send_medic(bytes.data(), bytes.size(), c.first);
        else if (fleet == 1) net.send_quarry(bytes.data(), bytes.size(), c.first);
        else if (fleet == 3) net.send_works(bytes.data(), bytes.size(), c.first);
        else net.send_taxi(bytes.data(), bytes.size(), c.first);
        g.fleet_bytes += bytes.size() + 1;
    }
}

// ---- the craters ----
bool srv_crater_made(glm::vec3 pos, float size) {
    Glue& g = G();
    if (Hole* h = hole_at(g, pos)) { const bool grew = size > h->size * 1.3f; h->dug = true; if (grew) h->size = size; return grew; }
    g.holes.push_back({ pos, size, true });
    if (g.holes.size() > kHolesKept) g.holes.erase(g.holes.begin());
    return true;
}
void srv_crater_told(glm::vec3 pos, float size) {
    Glue& g = G();
    if (!std::isfinite(pos.x + pos.y + pos.z) || !(size >= 0.6f && size < 100.0f)) return;
    if (Hole* h = hole_at(g, pos)) { if (size > h->size * 1.3f) { h->size = size; h->dug = false; } return; }
    g.holes.push_back({ pos, size, false });
    if (g.holes.size() > kHolesKept) g.holes.erase(g.holes.begin());
}
// (the road works made it good: no machine digs it any more, a late joiner is not told of it)
void srv_crater_filled(glm::vec3 pos) {
    Glue& g = G();
    for (size_t i = g.holes.size(); i-- > 0;) if (glm::distance(glm::vec2(g.holes[i].pos.x, g.holes[i].pos.z), glm::vec2(pos.x, pos.z)) < 6.0f) g.holes.erase(g.holes.begin() + long(i));
}
bool srv_crater_due(glm::vec3 eye, glm::vec3& pos, float& size) {
    for (Hole& h : G().holes) {
        if (h.dug || glm::distance(h.pos, eye) > 340.0f) continue;
        h.dug = true; pos = h.pos; size = h.size;
        return true;
    }
    return false;
}

// ---- what a late joiner has missed: 'J', 2, the craters (count; each: place in cm, size in cm); then the engine's
//      (engine/net/join_state.h: fallen roadside things, destroyed AA vehicles, the aircraft's damage - multiplayer.cpp) ----
void srv_join_bytes(std::vector<uint8_t>& out) {
    const Glue& g = G();
    out.clear();
    server::Writer w(out);
    w.u8('J'); w.u8(2);
    w.u16(uint32_t(g.holes.size()));
    for (const Hole& h : g.holes) {
        w.s24(server::q_cm(h.pos.x)); w.s24(server::q_cm(h.pos.y)); w.s24(server::q_cm(h.pos.z));
        w.u16(uint32_t(std::clamp(std::lround(h.size * 100.0f), 0L, 65535L)));
    }
}
size_t srv_join_take(const uint8_t* data, size_t n) {
    server::Reader r(data, n);
    if (r.u8() != 'J' || r.u8() != 2) return 0;
    const uint32_t count = r.u16();
    if (!r.ok() || count > kHolesKept || r.left() < size_t(count) * 11) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        glm::vec3 p;
        p.x = server::cm_m(r.s24()); p.y = server::cm_m(r.s24()); p.z = server::cm_m(r.s24());
        const float size = float(r.u16()) * 0.01f;
        srv_crater_told(p, size);
    }
    log::infof("[net] joined late: %u craters of this session told (dug when the eye comes near)", count);
    return n - r.left();
}

std::string srv_audit() {
    Glue& g = G();
    char b[360];
    std::string o;
    if (g.was_client) {
        std::snprintf(b, sizeof(b), "client: %zu entities known, %llu B/s in %llu packets, %llu damaged; %zu holes told",
                      g.replica.known(), (unsigned long long)(g.rx_bytes - g.a_rx), (unsigned long long)(g.rx_packets - g.a_rxp), (unsigned long long)g.damaged, g.holes.size());
        o = b;
    } else if (!g.reps.empty()) {
        std::snprintf(b, sizeof(b), "host: %zu entities in the world, snapshots %llu B/s in %llu packets, fleets %llu B/s;",
                      g.ents.size(), (unsigned long long)(g.tx_bytes - g.a_tx), (unsigned long long)(g.tx_packets - g.a_txp), (unsigned long long)(g.fleet_bytes - g.a_fleet));
        o = b;
        for (const auto& r : g.reps) {
            const server::ClientRep::Stats& s = r.second.stats();
            std::snprintf(b, sizeof(b), " client %u: told %u (near %u, mid %u, far %u), has %u, last packet %u sent %u left out", r.first, s.relevant, s.band[0], s.band[1], s.band[2], s.known, s.sent, s.waiting);
            o += b;
        }
    }
    g.a_tx = g.tx_bytes; g.a_txp = g.tx_packets; g.a_rx = g.rx_bytes; g.a_rxp = g.rx_packets; g.a_fleet = g.fleet_bytes;
    return o;
}

}  // namespace vibe
