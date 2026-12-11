// Pedestrian crossings: what the controller measures in the one space of all vehicles, and how it applies the
// decisions of crossing.h.
#include "npc/crossing.h"

#include "npc/traffic_centre.h"
#include "npc/vehicle_space.h"

#include <cstdio>

namespace vibe::npc {

namespace {
constexpr uint32_t kCrossBarKey = 0xFFD000u;      // (server/world.h: the lights' bars 0xFFF000, the booms' 0xFFE000)
bool cx_vehicle(const VBox& b) {
    const VSys s = vs_sys(b.key);
    return s != VSys::None && s != VSys::Walker && s != VSys::People && s != VSys::Hazard && !(b.flags & kVsPerson) && !(b.flags & kVsParked);
}
}  // namespace

int Crossings::add(const CrossingDef& d) {
    C c; c.d = d;
    const float l = glm::length(c.d.walk);
    c.d.walk = l > 1e-4f ? c.d.walk / l : glm::vec2(1.0f, 0.0f);
    c.road = glm::vec2(c.d.walk.y, -c.d.walk.x);      // (its right is the walk: approach 0, along +road, has its lane on the walk's far side)
    for (int a = 0; a < 2; ++a) {
        if (c.d.line[a] < 0.0f) c.d.line[a] = c.d.width * 0.5f + 2.5f;
        const float s = a == 0 ? 1.0f : -1.0f;
        CrossingBar b;
        const bool wide = c.d.across >= 9.0f;
        const float lat = wide ? s * 0.5f * (0.9f + c.d.across * 0.5f - 0.5f) : 0.0f;
        b.half_w = wide ? 0.5f * (c.d.across * 0.5f - 1.4f) : c.d.across * 0.5f - 0.4f;
        const glm::vec2 p = glm::vec2(c.d.c.x, c.d.c.z) - c.road * (s * (c.d.line[a] - 1.6f)) + c.d.walk * lat;
        b.pos = glm::vec3(p.x, c.d.c.y, p.y);
        b.yaw = std::atan2(s * c.road.x, -s * c.road.y);
        bars_.push_back(b);
    }
    c_.push_back(std::move(c));
    return int(c_.size()) - 1;
}

void Crossings::clear() { c_.clear(); bars_.clear(); }

int Crossings::at(glm::vec2 p, float grow, float y) const {
    for (size_t i = 0; i < c_.size(); ++i) {
        const C& c = c_[i];
        const glm::vec2 rel = p - glm::vec2(c.d.c.x, c.d.c.z);
        if (std::abs(rel.x) + std::abs(rel.y) > c.d.across + c.d.width + 4.0f) continue;
        if (y < 1e8f && std::abs(y - c.d.c.y) > 2.5f) continue;
        if (std::abs(glm::dot(rel, c.d.walk)) < c.d.across * 0.5f && std::abs(glm::dot(rel, c.road)) < c.d.width * 0.5f + grow) return int(i);
    }
    return -1;
}

bool Crossings::may_step(uint32_t id, glm::vec3 from, glm::vec3 to) {
    for (C& c : c_) {
        const glm::vec2 cc(c.d.c.x, c.d.c.z);
        const glm::vec2 rt = glm::vec2(to.x, to.z) - cc;
        if (std::abs(rt.x) + std::abs(rt.y) > c.d.across + c.d.width + 4.0f || std::abs(to.y - c.d.c.y) > 2.5f) continue;
        if (std::abs(glm::dot(rt, c.road)) > c.d.width * 0.5f + 0.8f) continue;
        const float lf = glm::dot(glm::vec2(from.x, from.z) - cc, c.d.walk), lt = glm::dot(rt, c.d.walk);
        const float half = c.d.across * 0.5f - 0.1f;
        const bool in_t = std::abs(lt) < half, in_f = std::abs(lf) < half;
        if (!in_t) continue;
        int side = -1;
        if (!in_f) side = lf < 0.0f ? 0 : 1;                                                                     // off the kerb
        else if (c.d.refuge && std::abs(lf) <= kCxIsle && std::abs(lt) > kCxIsle) side = lt < 0.0f ? 0 : 1;      // off the island, into the other half
        if (side < 0) return true;                       // (in the road already: he walks on)
        // (LET ONCE, HE GOES: his step off the kerb takes a few asks - the leave he was given holds for them, and the
        //  controller counts him as on the road meanwhile. On a refuge the leave is for that half only.)
        bool granted = false;
        for (Wait& g : c.grants) if (g.id == id && (!c.d.refuge || g.side == side)) { g.age = 0.0f; granted = true; }
        const bool ok = granted || c.walk_h[c.d.refuge ? side : 0];
        if (ok) {
            if (!granted) { c.grants.push_back({ id, 0.0f, 0.0f, side }); if (!in_f) { ++c.st.walked; ++c.rep_walked; } }
            for (size_t k = c.waits.size(); k-- > 0;) if (c.waits[k].id == id) c.waits.erase(c.waits.begin() + long(k));
            return true;
        }
        bool known = false;
        for (Wait& w : c.waits) if (w.id == id) { w.age = 0.0f; w.side = side; known = true; }
        if (!known) c.waits.push_back({ id, 0.0f, 0.0f, side });
        return false;
    }
    return true;
}

void Crossings::tick(float dt, VehicleSpace& V, TrafficCentre* centre) {
    std::vector<const VBox*> near;
    struct Ped { bool seen = false; int on = 0; uint32_t call = 0; };
    std::vector<Ped> peds;      // (per junction: its zebras together)
    for (size_t i = 0; i < c_.size(); ++i) {
        C& c = c_[i];
        const CrossingDef& d = c.d;
        const glm::vec2 cc(d.c.x, d.c.z);
        // ---- the measures
        struct Ap { bool any = false; float d = 1e9f, v = 0.0f; bool full = false, through = false, stands = false; } ap[2];
        // (per half - a refuge's two carriageways; a crossing without an island counts everything in [0] and [1] alike)
        const bool R = d.refuge;
        auto half_of = [&](float la) { return la < 0.0f ? 0 : 1; };
        int on = 0, on_h[2] = { 0, 0 }; bool player_waits = false, player_w[2] = { false, false }, veh_stands = false, vs_h[2] = { false, false }, vm_h[2] = { false, false }; uint32_t veh_key = 0;
        c.siren = false;
        near.clear();
        V.around(cc, kCxLook + 8.0f, near);
        for (const VBox* b : near) {
            if (std::abs(b->y - d.c.y) > 3.0f) continue;
            const glm::vec2 rel = b->c - cc;
            const float al = glm::dot(rel, c.road), la = glm::dot(rel, d.walk);
            if (b->flags & kVsPerson) {
                // (somebody IN a vehicle - a bus's riders are in the space, in its outline - walks nowhere)
                if (b->owner != 0) { const VBox* car = V.get(b->owner); if (car && vs_gap(*b, *car) < 0.0f) continue; }
                if (std::abs(al) > d.width * 0.5f + 0.6f) continue;
                const bool player = vs_sys(b->key) == VSys::Walker;
                if (R && std::abs(la) < kCxIsle) { if (player) player_w[0] = player_w[1] = true; }      // (on the island: out of both lanes; a player there may go either way)
                else if (std::abs(la) < d.across * 0.5f) { ++on; ++on_h[R ? half_of(la) : 0]; }
                else if (player && std::abs(la) < d.across * 0.5f + 1.3f) player_w[R ? half_of(la) : 0] = true;      // (a player at the kerb: he cannot ask)
                continue;
            }
            if (!cx_vehicle(*b)) continue;
            if (std::abs(la) > d.across * 0.5f + 1.0f) continue;
            const float v = glm::length(b->vel), h = glm::dot(b->fwd(), c.road);
            const float reach = std::abs(h) > 0.5f ? b->hl : std::max(b->hl, b->hw);
            if (std::abs(al) < d.width * 0.5f + reach) {
                const int hh = R ? half_of(la) : 0;
                if (v < 0.5f) { veh_stands = true; vs_h[hh] = true; veh_key = b->key; } else vm_h[hh] = true;
            }
            if (std::abs(h) <= 0.5f && !(std::abs(h) > 0.2f && v < 9.0f)) continue;      // (crosses the road it does not drive: a main road's traffic passing a side road's zebra)
            const int a = h > 0.0f ? 0 : 1;
            const float s = a == 0 ? 1.0f : -1.0f, x = s * al;
            const float dn = -d.line[a] - (x + b->hl);                                    // (its nose before the line)
            if ((b->flags & kVsSiren) && dn > -2.0f && dn < kCxSiren) c.siren = true;
            if (v < 0.7f && x - b->hl > d.width * 0.5f - 0.5f && x - b->hl < d.width * 0.5f + 6.0f) ap[a].full = true;      // (stands just beyond: the lane out is full)
            if (dn < 0.5f && x - b->hl < d.width * 0.5f + 1.6f) ap[a].through = true;     // (past its line, not yet clear of the far bar)
            if (dn < -0.5f) continue;
            if (dn < ap[a].d) { ap[a].any = true; ap[a].d = dn; ap[a].v = v; ap[a].stands = v < 1.0f && dn < 12.0f; }
        }
        c.veh_on = veh_stands; c.veh_on_t = veh_stands ? c.veh_on_t + dt : 0.0f;
        if (c.veh_on_t > kCxStuck && !c.said_stuck) {
            c.said_stuck = true; ++c.st.stuck;
            char b[200]; std::snprintf(b, sizeof(b), "[crossing] %s: %s stands on it for %.0f s - held behind it, the walkers go round it\n", d.name.c_str(), VehicleSpace::name(veh_key).c_str(), double(c.veh_on_t));
            log_ += b;
        }
        if (!veh_stands) c.said_stuck = false;
        c.on = on; c.on_t = on > 0 ? c.on_t + dt : 0.0f;
        if (c.on_t > 3.0f * kCxStuck && !c.said_walker) {
            c.said_walker = true; ++c.st.stuck;
            char b[160]; std::snprintf(b, sizeof(b), "[crossing] %s: somebody has been on it for %.0f s - the cars stay held\n", d.name.c_str(), double(c.on_t));
            log_ += b;
        }
        for (size_t k = c.grants.size(); k-- > 0;) { c.grants[k].age += dt; if (c.grants[k].age > 2.0f) c.grants.erase(c.grants.begin() + long(k)); }
        if (on == 0) c.said_walker = false;
        on += int(c.grants.size());
        for (const Wait& g : c.grants) ++on_h[R ? std::clamp(g.side, 0, 1) : 0];
        float longest = 0.0f, longest_h[2] = { 0.0f, 0.0f };
        bool waits_h[2] = { false, false };
        for (size_t k = c.waits.size(); k-- > 0;) {
            Wait& w = c.waits[k];
            w.age += dt; w.t += dt;
            if (w.age > 0.6f) { c.waits.erase(c.waits.begin() + long(k)); continue; }
            longest = std::max(longest, w.t);
            const int hh = R ? std::clamp(w.side, 0, 1) : 0;
            waits_h[hh] = true; longest_h[hh] = std::max(longest_h[hh], w.t);
        }
        player_waits = player_w[0] || player_w[1];
        c.st.longest_walker = std::max(c.st.longest_walker, longest);
        // ---- the lights, where it has them
        bool allowed = true;
        if (d.junction >= 0 && centre && d.junction < int(centre->junctions().size())) {
            const TcJunction& J = centre->junctions()[size_t(d.junction)];
            allowed = cx_walk_green(J.phase, J.stage, d.walk_phases);
            // (told to the centre once for all of the junction's zebras, below: a crossroads has three)
            if (peds.size() <= size_t(d.junction)) peds.resize(size_t(d.junction) + 1);
            Ped& P = peds[size_t(d.junction)];
            P.seen = true; P.on += on;
            if ((!c.waits.empty() || player_waits) && !cx_walk_green(J.phase, 0, d.walk_phases)) P.call |= 1u << cx_walk_call(d.walk_phases);
        }
        c.signal_green = allowed;
        // ---- the decisions: per half on a refuge (approach 1 drives in half 0, approach 0 in half 1), else one for both ways
        const float cross_s = cx_cross_time(R ? d.across * 0.5f - kCxIsle : d.across);
        bool want[2] = { false, false };
        for (int h = 0; h < (R ? 2 : 1); ++h) {
            const int a0 = R ? 1 - h : 0, a1 = R ? 1 - h : 1;      // (the approaches whose lanes this half crosses)
            const bool waiting = (waits_h[h] || player_w[h]) && allowed;
            CxFair::In in;
            in.waiting = waiting; in.on = on_h[h] > 0; in.siren = c.siren;
            in.cars_wait = ap[a0].stands || ap[a1].stands;
            CxFair& F = c.fair[h];
            F.waited = longest_h[h];
            const bool cars_turn = F.cars_turn(in);
            bool safe = true;
            for (int a = a0; a <= a1; ++a) {
                want[a] = ap[a].any && cx_yield(ap[a].d, ap[a].v, waiting || on_h[h] > 0 || F.mode == 1, c.siren, cars_turn);
                c.safe[a] = !ap[a].any || want[a] || cx_gap_ok(ap[a].d, ap[a].v, cross_s);
                safe = safe && c.safe[a];
            }
            in.safe = safe && !vm_h[h] && (!vs_h[h] || c.veh_on_t > kCxStuck);
            F.step(dt, in);
            c.walk_h[h] = allowed && in.safe && F.open(in);
        }
        if (!R) c.walk_h[1] = c.walk_h[0];
        c.walk_now = c.walk_h[0] || c.walk_h[1];
        for (int a = 0; a < 2; ++a) {
            const bool keep_clear = ap[a].any && ap[a].full && cx_can_stop(ap[a].d, ap[a].v);
            c.hold[a] = want[a] || keep_clear;
            c.car_wait[a] = (c.hold[a] && ap[a].stands) ? c.car_wait[a] + dt : 0.0f;
            c.st.longest_car = std::max(c.st.longest_car, c.car_wait[a]);
        }
        // ---- the bars
        const bool narrow = d.across < 9.0f;
        for (int a = 0; a < 2; ++a) {
            CrossingBar& B = bars_[i * 2 + size_t(a)];
            const uint32_t key = vs_key(VSys::None, kCrossBarKey + uint32_t(i * 2 + size_t(a)));
            const VBox box = vs_box(key, B.pos, B.yaw, 0.35f, B.half_w, 0.0f, kVsParked);
            bool wantb = c.hold[a];
            if (narrow && ap[1 - a].through) wantb = false;      // (one lane for both ways: a car coming off the zebra must not meet the other side's bar)
            if (!wantb) B.down = false;
            else if (!B.down) { B.down = V.free(box, 0.4f); if (B.down) { ++c.st.yielded; ++c.rep_yield; } }
            if (B.down) V.put(box); else V.drop(key);
        }
    }
    if (centre)
        for (size_t j = 0; j < peds.size(); ++j)
            if (peds[j].seen) centre->ped(int(j), peds[j].on, peds[j].call != 0, peds[j].call);
}

std::string Crossings::report(float seconds) {
    std::string out;
    char b[260];
    for (C& c : c_) {
        if (c.rep_walked == 0 && c.rep_yield == 0 && c.waits.empty()) continue;
        std::snprintf(b, sizeof(b), "crossing %s: %d walked over (%.1f/min), cars held %d times; now %d on it, %zu waiting, %s; longest wait so far: a walker %.0f s, a car %.0f s; %d stuck\n",
                      c.d.name.c_str(), c.rep_walked, double(c.rep_walked) * 60.0 / std::max(double(seconds), 1.0), c.rep_yield, c.on, c.waits.size(),
                      c.d.junction >= 0 ? (c.signal_green ? "walk" : "don't walk") : (c.fair[0].mode == 1 ? "the walkers'" : "the cars'"),
                      double(c.st.longest_walker), double(c.st.longest_car), c.st.stuck);
        out += b;
        c.rep_walked = c.rep_yield = 0;
    }
    return out;
}

}  // namespace vibe::npc
