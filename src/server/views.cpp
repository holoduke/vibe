// What each class of entity puts on the wire, and back - see views.h.
#include "server/views.h"

#include <algorithm>
#include <cmath>

namespace vibe::server {

namespace sk = npc::shark;

void pack_view(const npc::View& v, Ent& e) {
    e = Ent();
    e.cls = Cls::View; e.id = v.id; e.sub = v.kind == npc::Kind::Car ? 1 : 0;
    e.at = v.pos;
    e.has_dyn = !(v.kind == npc::Kind::Person && v.hidden);
    e.rolls = v.kind == npc::Kind::Car;
    e.pos = v.pos; e.yaw = v.yaw; e.speed = v.speed;
    e.slow_n = 16;
    e.slow[0] = uint8_t(uint8_t(v.kind) | (uint8_t(v.pose) << 1) | ((v.seat & 3) << 4) | (v.hidden ? 0x80 : 0));
    e.slow[1] = v.look;
    e.slow[2] = uint8_t(v.car); e.slow[3] = uint8_t(v.car >> 8);
    // (a car has no act and its style is flags up to 64 - kCarAmbulance 32, kCarLights 64: the whole byte.
    //  Until protocol 29 they were cut off with a person's five bits: a police car at a scene did not flash
    //  on a client, an ambulance of the NPC world was a plain car)
    e.slow[4] = v.kind == npc::Kind::Car ? v.style : uint8_t(uint8_t(v.act) | (v.style << 3));
    e.slow[5] = v.item; e.slow[6] = v.mood;
    for (int k = 0; k < 3; ++k) { const int32_t c = q_cm(v.aim[k]); e.slow[7 + k * 3] = uint8_t(c); e.slow[8 + k * 3] = uint8_t(c >> 8); e.slow[9 + k * 3] = uint8_t(c >> 16); }
    e.slow_tick = uint8_t(std::clamp(std::lround(v.act_t * 20.0f), 0L, 255L));
}

bool unpack_view(const Shown& s, npc::View& v) {
    if (s.cls != Cls::View || s.slow_n != 16 || s.id >= npc::kMaxViews) return false;
    v = npc::View();
    v.id = s.id;
    v.kind = npc::Kind(s.slow[0] & 1);
    const uint8_t pose = (s.slow[0] >> 1) & 7;
    if (pose > uint8_t(npc::Pose::Run)) return false;
    v.pose = npc::Pose(pose);
    v.seat = uint8_t((s.slow[0] >> 4) & 3);
    v.hidden = (s.slow[0] & 0x80) != 0;
    v.look = s.slow[1];
    v.car = uint16_t(s.slow[2] | (uint16_t(s.slow[3]) << 8));
    const uint8_t act = s.slow[4] & 7;
    v.act = npc::Act(act <= uint8_t(npc::Act::PickUp) ? act : 0);
    v.style = uint8_t(s.slow[4] >> 3);
    if (v.kind == npc::Kind::Car) { v.act = npc::Act::None; v.style = s.slow[4]; }
    v.item = s.slow[5]; v.mood = s.slow[6];
    for (int k = 0; k < 3; ++k) {
        const uint32_t c = uint32_t(s.slow[7 + k * 3]) | (uint32_t(s.slow[8 + k * 3]) << 8) | (uint32_t(s.slow[9 + k * 3]) << 16);
        v.aim[k] = cm_m(int32_t(c << 8) >> 8);
    }
    // (an act goes on between two tellings: its time is what was told and the time since)
    v.act_t = v.act != npc::Act::None ? float(s.slow_tick) * 0.05f + s.slow_age : 0.0f;
    if (s.has_dyn) { v.pos = s.pos; v.yaw = s.yaw; v.speed = s.speed; }
    return std::isfinite(v.pos.x + v.pos.y + v.pos.z);
}

void views_to_ents(const std::vector<npc::View>& views, uint32_t stamp_ms, std::vector<ViewCut>& cut, std::vector<Ent>& out) {
    if (cut.size() < views.size()) cut.resize(views.size());
    for (size_t i = 0; i < views.size(); ++i) {
        const npc::View& v = views[i];
        ViewCut& c = cut[i];
        if (view_absent(v) || v.id >= npc::kMaxViews) { c.have = false; continue; }
        const uint8_t act = uint8_t(v.act), sit = v.pose == npc::Pose::Sit ? 1 : 0, hid = v.hidden ? 1 : 0, kind = uint8_t(v.kind);
        if (!c.have || c.act != act || c.sit != sit || c.hidden != hid || c.kind != kind) c.at = stamp_ms;
        c.act = act; c.sit = sit; c.hidden = hid; c.kind = kind; c.have = true;
        Ent e;
        pack_view(v, e);
        e.cut_ms = c.at;
        // (somebody who sits in a car counts as being where the car is)
        if (!e.has_dyn && v.car != npc::kNoCar && size_t(v.car) < views.size()) e.at = views[v.car].pos;
        out.push_back(e);
    }
}

void views_from_shown(const std::vector<Shown>& shown, std::vector<npc::View>& out) {
    out.assign(size_t(npc::kMaxViews), npc::View());
    for (size_t i = 0; i < out.size(); ++i) { out[i].id = uint16_t(i); out[i].hidden = true; out[i].pos = glm::vec3(0.0f, -20000.0f, 0.0f); }
    std::vector<uint8_t> have(out.size(), 0);
    for (const Shown& s : shown) {
        npc::View v;
        // (something that has a place of its own is not shown before that place has arrived)
        if (!unpack_view(s, v)) continue;
        if (!s.has_dyn && !(v.kind == npc::Kind::Person && v.hidden)) continue;
        out[v.id] = v; have[v.id] = 1;
    }
    // somebody in a car: where the car is; the car not told (it is further off than he counts for): not there
    for (npc::View& v : out) {
        if (!have[v.id] || v.kind != npc::Kind::Person || !v.hidden) continue;
        if (v.car < out.size() && have[v.car]) { v.pos = out[v.car].pos; v.yaw = out[v.car].yaw; }
        else { v.car = npc::kNoCar; v.pos = glm::vec3(0.0f, -20000.0f, 0.0f); }
    }
}

void world_to_ents(const World& w, std::vector<Ent>& out) {
    const auto& J = w.centre.junctions();
    for (size_t j = 0; j < J.size(); ++j) {
        Ent e;
        e.cls = Cls::Light; e.id = name_id(J[j].name); e.has_dyn = false;
        e.at = glm::vec3(J[j].centre.x, 0.0f, J[j].centre.y);
        for (const LightHead& h : w.lights) if (h.junction == int(j)) { e.at.y = h.foot.y; break; }
        e.slow_n = 2; e.slow[0] = uint8_t(J[j].phase); e.slow[1] = uint8_t(J[j].stage);
        out.push_back(e);
    }
    for (size_t k = 0; k < w.gates.size(); ++k) {
        const GateBar& b = w.gates[k];
        Ent e;
        e.cls = Cls::Gate; e.id = name_id(b.name); e.has_dyn = false; e.at = b.bar;
        e.slow_n = 1; e.slow[0] = uint8_t(b.g.st);
        // (the check's time so far, in tenths: the scanner's light runs by it. No change of the slow part.)
        e.slow_tick = b.g.st == npc::GateBarrier::Check ? uint8_t(std::clamp(std::lround(b.g.t * 10.0f), 0L, 255L)) : 0;
        out.push_back(e);
    }
    // the doors: the wish and the opening in one byte, the count of tries at a locked one in a second
    for (size_t k = 0; k < w.doors.size(); ++k) {
        const DoorEnt& d = w.doors[k];
        if (d.key >= kIdMax) continue;      // (keyed by name: world.h unique_name_ids)
        Ent e;
        e.cls = Cls::Door; e.id = d.key; e.has_dyn = false; e.at = d.mid; e.sub = door::big(d.def) ? 1 : 0;
        e.slow_n = 2; e.slow[0] = door::pack(d.st); e.slow[1] = d.st.rattle;
        out.push_back(e);
    }
    for (size_t k = 0; k < w.flares.size(); ++k) {
        Ent e;
        e.cls = Cls::Flare;
 e.id = uint16_t(k); e.at = e.pos = w.flares[k];
        e.slow_n = 1; e.slow[0] = 1;
        out.push_back(e);
    }
    for (const sk::Shark& s : w.sharks.s) {
        Ent e;
        e.cls = Cls::Shark; e.id = uint16_t(s.id & 0xFFFu); e.at = e.pos = s.pos; e.rolls = true;
        e.yaw = s.yaw; e.speed = s.speed;
        e.dyn[0] = uint8_t(int8_t(std::clamp(std::lround(s.pitch * 80.0f), -127L, 127L)));
        e.dyn[1] = uint8_t(std::clamp(std::lround(s.jaw * 15.0f), 0L, 15L) | (std::clamp(std::lround(s.beat * 15.0f), 0L, 15L) << 4));
        e.slow_n = 3; e.slow[0] = s.kind; e.slow[1] = uint8_t(s.mood); e.slow[2] = uint8_t(std::clamp(std::lround(s.hp * 0.5f), 0L, 255L));
        out.push_back(e);
    }
}

void show(World& w, const Replica& rep, double now_ms, float dt) {
    std::vector<Shown> sh;
    rep.sample(now_ms, Cls::Light, sh);
    for (const Shown& s : sh) {
        if (s.slow_n != 2) continue;
        const auto& J = w.centre.junctions();
        for (size_t j = 0; j < J.size(); ++j) if (name_id(J[j].name) == s.id) w.centre.set(int(j), int(s.slow[0]), int(s.slow[1]));
    }
    // the booms: the state is told, the boom moves here as it does there
    std::vector<uint8_t> told(w.gates.size(), 0);
    rep.sample(now_ms, Cls::Gate, sh);
    for (const Shown& s : sh) {
        if (s.slow_n != 1 || s.slow[0] > uint8_t(npc::GateBarrier::Falling)) continue;
        for (size_t k = 0; k < w.gates.size(); ++k) {
            if (name_id(w.gates[k].name) != s.id) continue;
            npc::GateBarrier& g = w.gates[k].g;
            g.st = npc::GateBarrier::St(s.slow[0]);
            if (g.st == npc::GateBarrier::Check) g.t = float(s.slow_tick) * 0.1f + s.slow_age;
            told[k] = 1;
        }
    }
    for (size_t k = 0; k < w.gates.size(); ++k) {
        npc::GateBarrier& g = w.gates[k].g;
        if (!told[k]) { g.st = npc::GateBarrier::Down; g.up = 0.0f; continue; }       // (too far to be told: it is not seen either)
        const float rate = dt / npc::kGateBoomS;
        switch (g.st) {
        case npc::GateBarrier::Rising:  g.up = std::min(1.0f, g.up + rate); break;
        case npc::GateBarrier::Up:      g.up = std::min(1.0f, g.up + rate * 4.0f); break;      // (joined while it was up: it is up)
        case npc::GateBarrier::Falling: g.up = std::max(0.0f, g.up - rate); break;
        default:                        g.up = std::max(0.0f, g.up - rate * 4.0f); break;
        }
    }
    // the doors: each leaf moves here toward what the host says of it (a door never told stays as it was)
    rep.sample(now_ms, Cls::Door, sh);
    for (const Shown& s : sh) {
        const int k = s.slow_n == 2 ? w.door_of(s.id) : -1;      // (by its key, not its place in the list)
        if (k < 0) continue;
        DoorEnt& d = w.doors[size_t(k)];
        uint8_t want = 0; float open = 0.0f;
        door::unpack(s.slow[0], want, open);
        door::follow(d.def, d.st, want, open, dt);
        d.st.rattle = s.slow[1];
    }
    rep.sample(now_ms, Cls::Flare, sh);
    w.flares.clear();
    for (const Shown& s : sh) if (s.has_dyn) w.flares.push_back(s.pos);
    // the sharks: where each is, is told; how its body moves is made here from that (the tail's beat, the bank in a turn)
    rep.sample(now_ms, Cls::Shark, sh);
    std::vector<sk::Shark> next;
    for (const Shown& s : sh) {
        if (!s.has_dyn || s.slow_n != 3 || s.slow[1] > uint8_t(sk::Mood::Held)) continue;
        sk::Shark k;
        bool old = false;
        for (const sk::Shark& o : w.sharks.s) if (o.id == s.id) { k = o; old = true; }
        k.id = s.id; k.kind = s.slow[0] ? 1 : 0; k.mood = sk::Mood(s.slow[1]); k.hp = float(s.slow[2]) * 2.0f;
        const float yaw_was = k.yaw;
        k.pos = s.pos; k.yaw = s.yaw; k.speed = s.speed;
        k.pitch = float(int8_t(s.dyn[0])) / 80.0f;
        k.jaw = float(s.dyn[1] & 15) / 15.0f; k.beat = float(s.dyn[1] >> 4) / 15.0f;
        if (old && dt > 1e-4f) {
            const float rate = sk::wrap_pi(k.yaw - yaw_was) / dt;
            k.yaw_rate += (std::clamp(rate, -3.0f, 3.0f) - k.yaw_rate) * std::min(1.0f, dt * 3.0f);
        }
        const bool down = !sk::alive(k);
        const float roll_goal = down ? 3.14159265f : std::clamp(-k.yaw_rate * (0.35f + 0.09f * k.speed), -0.7f, 0.7f);
        k.roll += (roll_goal - k.roll) * std::min(1.0f, dt * (down ? 1.5f : 2.5f));
        const float hz = k.mood == sk::Mood::Dying ? 2.6f : k.mood == sk::Mood::Dead ? 0.0f : k.speed / (0.62f * sk::kind(k.kind).len) * (k.beat < 0.15f ? 0.35f : 1.0f);
        k.phase += 6.2831853f * hz * dt;
        if (k.phase > 6.2831853f) k.phase -= 6.2831853f;
        next.push_back(k);
    }
    w.sharks.s.swap(next);
}

}  // namespace vibe::server
