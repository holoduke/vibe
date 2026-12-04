// REPLICATION - see replication.h for the model.
#include "server/replication.h"

#include <algorithm>
#include <cmath>

namespace vibe::server {

namespace {
constexpr size_t kKeys = size_t(Cls::Count) * size_t(kIdMax);
constexpr int kMaxRemovesPerPacket = 60;

uint32_t nz(uint32_t h) { return h ? h : 1u; }
struct QDyn { int32_t p[3]; uint16_t yaw; int16_t speed; uint8_t d[2]; };
QDyn quant(const Ent& e) {
    QDyn q{};
    for (int k = 0; k < 3; ++k) q.p[k] = q_cm(e.pos[k]);
    q.yaw = q_yaw(e.yaw); q.speed = int16_t(q_speed(e.speed)); q.d[0] = e.dyn[0]; q.d[1] = e.dyn[1];
    return q;
}
uint32_t dyn_hash(const QDyn& q) {
    uint8_t b[kDynBytes];
    for (int k = 0; k < 3; ++k) { b[k * 3] = uint8_t(q.p[k]); b[k * 3 + 1] = uint8_t(q.p[k] >> 8); b[k * 3 + 2] = uint8_t(q.p[k] >> 16); }
    b[9] = uint8_t(q.yaw); b[10] = uint8_t(q.yaw >> 8); b[11] = uint8_t(q.speed); b[12] = uint8_t(uint16_t(q.speed) >> 8); b[13] = q.d[0]; b[14] = q.d[1];
    return nz(fnv(b, sizeof(b)));
}
uint32_t slow_hash(const Ent& e) { const uint8_t n = e.slow_n; return nz(fnv(e.slow, std::min<size_t>(n, kSlowMax), fnv(&n, 1))); }
float wrap_pi(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
}  // namespace

const Rule& rule(Cls c, uint8_t sub) {
    //                           near   mid    far    every (ms)        weight
    static const Rule person{   50.0f, 120.0f, 260.0f, 100, 300, 1000, 1.0f };
    static const Rule car{     120.0f, 350.0f, 900.0f, 100, 250, 1000, 1.5f };
    // (a light and a boom are told as long as they are drawn - 900 m, 700 m: what they say changes seldom)
    static const Rule light{  1000.0f, 1000.0f, 1000.0f, 100, 100, 100, 4.0f };
    static const Rule gate{    800.0f, 800.0f, 800.0f, 100, 100, 100, 4.0f };
    static const Rule shark{   100.0f, 250.0f, 350.0f, 100, 250, 500, 1.0f };
    static const Rule flare{   500.0f, 500.0f, 500.0f, 100, 100, 100, 2.0f };
    // (a door is told as far as its leaf is drawn and heard - vk_engine/doors.cpp kDoorDraw)
    static const Rule door{     90.0f,  90.0f,  90.0f, 100, 100, 100, 2.0f };
    // (a hangar's leaf is seen from far: door::kSeenBig; sub 1)
    static const Rule big_door{ 450.0f, 450.0f, 450.0f, 100, 100, 100, 2.0f };
    switch (c) {
    case Cls::View:  return sub ? car : person;
    case Cls::Light: return light;
    case Cls::Gate:  return gate;
    case Cls::Shark: return shark;
    case Cls::Door:  return sub ? big_door : door;
    default:         return flare;
    }
}

int band_of(const Rule& r, float dist, int prev) {
    const float rr[3] = { r.near_r, r.mid_r, r.far_r };
    int b = 3;
    for (int i = 0; i < 3; ++i) if (dist <= rr[i]) { b = i; break; }
    // (outward only once it is kHyst beyond the band it was in)
    if (prev >= 0 && prev < 3 && b > prev && dist <= rr[prev] * kHyst) b = prev;
    return b;
}

// ---------------------------------------------------------------------------------------------
ClientRep::ClientRep() : rec_(kKeys) {}

bool ClientRep::build(const std::vector<Ent>& ents, glm::vec3 eye, uint32_t t_ms, double now_ms, std::vector<uint8_t>& out, size_t budget) {
    out.clear();
    ++epoch_;
    struct Cand { float pri; uint32_t i; uint8_t what; uint32_t dh, sh; };
    std::vector<Cand> cand;
    std::vector<uint16_t> now_active;
    now_active.reserve(active_.size() + 16);
    stats_.relevant = stats_.known = 0;
    stats_.band[0] = stats_.band[1] = stats_.band[2] = 0;
    for (size_t i = 0; i < ents.size(); ++i) {
        const Ent& e = ents[i];
        if (uint8_t(e.cls) >= uint8_t(Cls::Count) || e.id >= kIdMax) continue;
        const uint16_t key = key_of(e.cls, e.id);
        Rec& r = rec_[key];
        if (r.epoch == epoch_) continue;                      // (the same key twice in the list: the first one counts)
        const Rule& R = rule(e.cls, e.sub);
        const int b = band_of(R, glm::distance(eye, e.at), r.band);
        if (b == 3) continue;                                 // (not told; forgotten below if it was)
        if (r.band == 3) {
            const uint8_t gen = uint8_t(r.gen + 1);
            r = Rec(); r.gen = gen;
            removes_.erase(std::remove(removes_.begin(), removes_.end(), key), removes_.end());
        }
        // (into a band that is told less often: its state NOW, so that the client knows the band - it shows the
        //  car further in the past from then on and lets it carry on until the next telling, a second later)
        const bool slower = r.band < 3 && b > int(r.band);
        r.band = uint8_t(b); r.epoch = epoch_;
        now_active.push_back(key);
        ++stats_.relevant; ++stats_.band[b];
        if (r.known) ++stats_.known;
        const uint32_t dh = e.has_dyn ? dyn_hash(quant(e)) : 0u, sh = slow_hash(e);
        const bool need_dyn = e.has_dyn && dh != r.dyn_ack, need_slow = sh != r.slow_ack;
        if (!need_dyn && !need_slow) continue;
        const double iv = double(interval_ms(R, b));
        bool due_dyn = false, due_slow = false;
        if (need_dyn) { const double age = now_ms - r.dyn_ms; due_dyn = dh != r.dyn_sent ? age >= iv - 30.0 : age >= std::max(iv, double(kResendMs)); }
        if (need_dyn && slower) due_dyn = true;
        if (need_slow) due_slow = sh != r.slow_sent || now_ms - r.slow_ms >= double(kResendMs);
        if (!due_dyn && !due_slow) continue;
        uint8_t what = uint8_t((due_dyn ? 1 : 0) | (due_slow ? 2 : 0));
        if (due_slow && need_dyn && !r.known) what |= 1;      // (new to the client: where it is, with what it is)
        const float over = float(std::min((now_ms - std::max(r.dyn_ms, r.slow_ms)) / iv, 50.0));
        cand.push_back({ R.weight * over + ((what & 2) ? 8.0f : 0.0f) + (r.known ? 0.0f : 4.0f), uint32_t(i), what, dh, sh });
    }
    // what is no longer told (it left the world, or the client went away from it): the client forgets it
    for (uint16_t key : active_) {
        Rec& r = rec_[key];
        if (r.epoch == epoch_) continue;
        if ((r.known || r.dyn_sent || r.slow_sent) && std::find(removes_.begin(), removes_.end(), key) == removes_.end()) removes_.push_back(key);
        const uint8_t gen = uint8_t(r.gen + 1);
        r = Rec(); r.gen = gen;
    }
    active_.swap(now_active);
    stats_.sent = stats_.waiting = 0;
    stats_.removed = uint32_t(std::min<size_t>(removes_.size(), kMaxRemovesPerPacket));
    if (cand.empty() && removes_.empty()) return false;
    std::sort(cand.begin(), cand.end(), [](const Cand& a, const Cand& b) { return a.pri > b.pri; });

    const uint16_t seq = ++seq_;
    Sent& S = ring_[seq & 63];
    S.seq = seq; S.live = true; S.items.clear(); S.removed.clear();
    Writer w(out);
    w.u16(seq); w.u32(t_ms);
    w.u8(stats_.removed);
    for (uint32_t k = 0; k < stats_.removed; ++k) { w.u16(removes_[k]); S.removed.push_back(removes_[k]); }
    for (const Cand& c : cand) {
        const Ent& e = ents[c.i];
        const size_t need = 3 + ((c.what & 1) ? kDynBytes : 0) + ((c.what & 2) ? 2 + size_t(std::min<int>(e.slow_n, kSlowMax)) : 0);
        if (out.size() + need > budget) { ++stats_.waiting; continue; }
        const uint16_t key = key_of(e.cls, e.id);
        Rec& r = rec_[key];
        const bool cut = (c.what & 1) && r.stamp != 0 && e.cut_ms > r.stamp;
        w.u16(key);
        w.u8(uint32_t(c.what) | (uint32_t(r.band) << 2) | (cut ? 16u : 0u) | (e.rolls ? 32u : 0u) | (e.sub ? 64u : 0u));
        if (c.what & 1) {
            const QDyn q = quant(e);
            w.s24(q.p[0]); w.s24(q.p[1]); w.s24(q.p[2]); w.u16(q.yaw); w.s16(q.speed); w.u8(q.d[0]); w.u8(q.d[1]);
            r.dyn_sent = c.dh; r.dyn_ms = now_ms; r.stamp = t_ms ? t_ms : 1u;
        }
        if (c.what & 2) {
            const uint8_t n = uint8_t(std::min<int>(e.slow_n, kSlowMax));
            w.u8(n); w.u8(e.slow_tick); w.bytes(e.slow, n);
            r.slow_sent = c.sh; r.slow_ms = now_ms;
        }
        S.items.push_back({ key, c.what, r.gen, c.dh, c.sh });
        ++stats_.sent;
    }
    stats_.bytes += out.size(); ++stats_.packets; stats_.ents += stats_.sent;
    return true;
}

void ClientRep::acked(uint16_t seq) {
    Sent& S = ring_[seq & 63];
    if (!S.live || S.seq != seq) return;
    S.live = false;
    for (const Item& it : S.items) {
        Rec& r = rec_[it.key];
        if (r.band == 3 || r.gen != it.gen) continue;         // (forgotten since, or told anew: that packet says nothing of it now)
        if (it.what & 1) r.dyn_ack = it.dyn;
        if (it.what & 2) r.slow_ack = it.slow;
        r.known = true;
    }
    for (uint16_t key : S.removed) removes_.erase(std::remove(removes_.begin(), removes_.end(), key), removes_.end());
}

bool ClientRep::ack(const uint8_t* data, size_t n) {
    if (!data || n != kAckBytes) return false;
    Reader rd(data, n);
    const uint16_t seq = uint16_t(rd.u16());
    const uint32_t mask = rd.u32();
    for (int i = 31; i >= 0; --i) if (mask & (1u << i)) acked(uint16_t(seq - 1 - i));      // (oldest first: the newest word counts)
    acked(seq);
    return true;
}

// ---------------------------------------------------------------------------------------------
Replica::Replica() : e_(kKeys) {}

void Replica::clear() {
    for (uint16_t k : live_) e_[k] = E();
    live_.clear();
    any_ = false; mask_ = 0; last_seq_ = 0; packets_ = 0; newest_ = 0.0; last_now_ = -1.0;
}

bool Replica::receive(const uint8_t* data, size_t n, std::vector<uint8_t>& ack_out) {
    ack_out.clear();
    if (!data || n < 7) return false;
    Reader rd(data, n);
    const uint16_t seq = uint16_t(rd.u16());
    const uint32_t t_ms = rd.u32();
    const uint32_t n_rm = rd.u8();
    struct Up { uint16_t key; uint8_t flags; Snap s; Slow slow; };
    std::vector<uint16_t> rm;
    std::vector<Up> ups;
    for (uint32_t k = 0; k < n_rm; ++k) { const uint16_t key = uint16_t(rd.u16()); if (key >= kKeys) return false; rm.push_back(key); }
    while (rd.ok() && rd.left() > 0) {
        Up u{};
        u.key = uint16_t(rd.u16()); u.flags = uint8_t(rd.u8());
        if (u.key >= kKeys || !(u.flags & 3)) return false;
        if (u.flags & 1) {
            u.s.t = double(t_ms);
            for (int k = 0; k < 3; ++k) u.s.pos[k] = cm_m(rd.s24());
            u.s.yaw = yaw_r(uint16_t(rd.u16())); u.s.speed = float(rd.s16()) * 0.01f;
            u.s.dyn[0] = uint8_t(rd.u8()); u.s.dyn[1] = uint8_t(rd.u8());
            u.s.band = uint8_t((u.flags >> 2) & 3); u.s.cut = (u.flags & 16) != 0; u.s.rolls = (u.flags & 32) != 0;
        }
        if (u.flags & 2) {
            u.slow.n = uint8_t(rd.u8()); u.slow.tick = uint8_t(rd.u8());
            if (u.slow.n > kSlowMax) return false;
            rd.bytes(u.slow.b, u.slow.n);
            u.slow.t = double(t_ms); u.slow.have = true;
        }
        if (!rd.ok()) return false;
        ups.push_back(u);
    }
    if (!rd.ok()) return false;
    // (a packet older than the newest taken in says nothing new - it is acknowledged all the same)
    const int diff = any_ ? int(int16_t(uint16_t(seq - last_seq_))) : 1;
    if (diff > 0) {
        for (uint16_t key : rm) {
            if (!e_[key].live) continue;
            e_[key] = E();
            live_.erase(std::remove(live_.begin(), live_.end(), key), live_.end());
        }
        for (const Up& u : ups) {
            E& e = e_[u.key];
            if (!e.live) { e = E(); e.live = true; live_.push_back(u.key); }
            e.band = uint8_t((u.flags >> 2) & 3); e.sub = (u.flags & 64) ? 1 : 0;
            if (u.flags & 1) {
                if (e.n > 0 && e.s[e.n - 1].t >= u.s.t) e.s[e.n - 1] = u.s;       // (the clock began again: a new host)
                else {
                    if (e.n == kSnaps) { for (int k = 1; k < kSnaps; ++k) e.s[k - 1] = e.s[k]; e.n = kSnaps - 1; }
                    e.s[e.n++] = u.s;
                }
            }
            if (u.flags & 2) { if (e.cur.have) e.prev = e.cur; e.cur = u.slow; }
        }
        if (any_) mask_ = (diff >= 32 ? 0u : mask_ << diff) | (diff <= 32 ? 1u << (diff - 1) : 0u);
        last_seq_ = seq; any_ = true;
        newest_ = double(t_ms);
        ++packets_;
    } else if (diff < 0 && diff >= -32) {
        mask_ |= 1u << (-diff - 1);
    }
    Writer w(ack_out);
    w.u16(last_seq_); w.u32(mask_);
    return true;
}

void Replica::advance(double now_ms) {
    const double dt = last_now_ < 0.0 ? 0.0 : std::clamp(now_ms - last_now_, 0.0, 250.0);
    last_now_ = now_ms;
    for (uint16_t key : live_) {
        E& e = e_[key];
        const double want = double(interval_ms(rule(cls_of(key), e.sub), e.band)) + double(kDelayMs - 100);
        if (e.delay <= 0.0) e.delay = want;
        else e.delay += std::clamp(want - e.delay, -0.1 * dt, 0.1 * dt);
        // (the moment it is shown at is older than the oldest state kept - it came from a band with a long
        //  delay into one told often, straight: shown from the oldest kept on, once, instead of held and put on
        //  with every state that arrives)
        if (e.n == kSnaps && now_ms - e.delay < e.s[0].t) e.delay = std::max(want, now_ms - e.s[0].t);
    }
}

void Replica::sample(double now_ms, Cls cls, std::vector<Shown>& out) const {
    out.clear();
    for (uint16_t key : live_) {
        if (cls_of(key) != cls) continue;
        const E& e = e_[key];
        if (!e.cur.have) continue;                            // (what it is has not arrived yet)
        const double t = now_ms - (e.delay > 0.0 ? e.delay : double(kDelayMs));
        Shown o;
        o.id = id_of(key); o.cls = cls; o.band = e.band;
        const Slow& sl = (t >= e.cur.t || !e.prev.have) ? e.cur : e.prev;
        o.slow_n = sl.n; o.slow_tick = sl.tick;
        std::memcpy(o.slow, sl.b, kSlowMax);
        o.slow_age = float(std::max(0.0, t - sl.t) * 0.001);
        if (e.n > 0) {
            o.has_dyn = true;
            auto put = [&](const Snap& a) { o.pos = a.pos; o.yaw = a.yaw; o.speed = a.speed; o.dyn[0] = a.dyn[0]; o.dyn[1] = a.dyn[1]; };
            const Snap& L = e.s[e.n - 1];
            if (t <= e.s[0].t) put(e.s[0]);
            else if (t >= L.t) {
                // nothing newer (a packet lost): what rolls carries on along its heading for a moment, then it stands
                put(L);
                if (L.rolls) {
                    // (2026-12-03: longer while its delay has not yet grown to what its band needs - a car that
                    //  went from four tellings a second to one is shown 0.4 s in the past for a while and 1.15 s
                    //  only seconds later; until then every telling came "late", it stood and then was put on)
                    const double want = double(interval_ms(rule(cls, e.sub), e.band)) + double(kDelayMs - 100);
                    // (and half its band's interval more: a far car's lost telling comes again 0.4 - 0.5 s late on a bad
                    //  link - with 300 ms it stood a moment and was put 3 m on; seen with 100 ms lag and 5 % loss)
                    const double carry = 300.0 + 0.5 * double(interval_ms(rule(cls, e.sub), e.band));
                    const float dt = float(std::min(t - L.t, carry + std::max(0.0, want - (e.delay > 0.0 ? e.delay : want))) * 0.001);
                    o.pos += glm::vec3(std::sin(L.yaw), 0.0f, -std::cos(L.yaw)) * (L.speed * dt);
                }
            } else {
                int i = e.n - 1;
                while (i > 0 && e.s[i - 1].t > t) --i;
                const Snap& a = e.s[i - 1];
                const Snap& b = e.s[i];
                // (it stood, and this is where it began to move: the way from a to b took one interval, not the time it stood)
                // (2026-12-03: the interval of the band it was told in BEFORE, when that was the longer one - a car
                //  that came from the far band into the middle one has a second between its two states, not a
                //  quarter: taken for "it stood" it was held and then put 20 m on in one frame)
                const double expect = double(std::max(interval_ms(rule(cls, e.sub), a.band), interval_ms(rule(cls, e.sub), b.band))) * 1.5 + 50.0;
                const double ta = std::max(a.t, b.t - expect);
                const float gap = float((b.t - ta) * 0.001);
                const float jump = std::max(8.0f, std::abs(b.speed) * gap * 1.5f + 2.0f);
                if (b.cut || glm::distance(a.pos, b.pos) > jump || t <= ta) put(a);
                else {
                    const float u = float((t - ta) / std::max(b.t - ta, 1.0));
                    put(u < 0.5f ? a : b);
                    o.pos = glm::mix(a.pos, b.pos, u);
                    if (b.rolls && gap < 0.4f && (std::abs(a.speed) > 0.5f || std::abs(b.speed) > 0.5f)) {
                        // the curve that leaves a along a's heading at a's speed and arrives at b along b's
                        const float u2 = u * u, u3 = u2 * u;
                        const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f, h10 = u3 - 2.0f * u2 + u, h01 = -2.0f * u3 + 3.0f * u2, h11 = u3 - u2;
                        const glm::vec2 va = glm::vec2(std::sin(a.yaw), -std::cos(a.yaw)) * (a.speed * gap), vb = glm::vec2(std::sin(b.yaw), -std::cos(b.yaw)) * (b.speed * gap);
                        const glm::vec2 p = h00 * glm::vec2(a.pos.x, a.pos.z) + h10 * va + h01 * glm::vec2(b.pos.x, b.pos.z) + h11 * vb;
                        o.pos.x = p.x; o.pos.z = p.y;
                    }
                    o.yaw = wrap_pi(a.yaw + wrap_pi(b.yaw - a.yaw) * u);
                    o.speed = a.speed + (b.speed - a.speed) * u;
                }
            }
        }
        out.push_back(o);
    }
}

}  // namespace vibe::server
