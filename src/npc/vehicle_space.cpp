// One space for every vehicle (npc/vehicle_space.h): the outlines, the guard, the look ahead, sirens.
#include "npc/vehicle_space.h"
#include "npc/brain.h"
#include "npc/hit_physics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vibe::npc {

namespace {
constexpr float kCell = 16.0f;
}

glm::vec2 VBox::fwd() const { return glm::vec2(std::sin(yaw), -std::cos(yaw)); }
glm::vec2 VBox::right() const { return glm::vec2(std::cos(yaw), std::sin(yaw)); }

VBox vs_box(uint32_t key, glm::vec3 pos, float yaw, float hl, float hw, float speed, uint8_t flags) {
    VBox b;
    b.c = glm::vec2(pos.x, pos.z); b.y = pos.y; b.yaw = yaw;
    b.hl = std::min(hl, kVsMaxHalf); b.hw = std::min(hw, kVsMaxHalf);
    b.vel = b.fwd() * speed;
    b.key = key; b.flags = flags;
    return b;
}

float vs_gap(const VBox& a, const VBox& b) {
    if (std::abs(a.y - b.y) > kVsHeight) return 1e9f;
    const glm::vec2 af = a.fwd(), ar = a.right(), bf = b.fwd(), br = b.right();
    const glm::vec2 d = b.c - a.c;
    // (far apart: no need for the axes)
    const float reach = std::sqrt(a.hl * a.hl + a.hw * a.hw) + std::sqrt(b.hl * b.hl + b.hw * b.hw);
    const float dl = glm::length(d);
    if (dl > reach) return dl - reach;
    float best = -1e9f;
    for (const glm::vec2& ax : { af, ar, bf, br }) {
        const float ra = a.hl * std::abs(glm::dot(af, ax)) + a.hw * std::abs(glm::dot(ar, ax));
        const float rb = b.hl * std::abs(glm::dot(bf, ax)) + b.hw * std::abs(glm::dot(br, ax));
        best = std::max(best, std::abs(glm::dot(d, ax)) - ra - rb);
    }
    return best;
}

float follow_speed(float gap, float v_lead, float time_gap, float decel, float stand_off) {
    const float vl = std::max(v_lead, 0.0f);
    const float room = gap - stand_off;
    if (room <= 0.0f) return 0.0f;
    const float v_stop = std::sqrt(vl * vl + 2.0f * decel * room);              // (it can still stop behind it, should it stop dead)
    const float v_gap = vl + (room - time_gap * vl) * 0.5f;                       // (closing on the time gap)
    return std::max(0.0f, std::min(v_stop, v_gap));
}

// ---------------------------------------------------------------- the grid
int64_t VehicleSpace::cell(glm::vec2 p) {
    return (int64_t(int32_t(std::floor(p.x / kCell))) << 32) ^ int64_t(uint32_t(int32_t(std::floor(p.y / kCell))));
}
void VehicleSpace::unlink(int slot) {
    auto it = grid_.find(cell_[size_t(slot)]);
    if (it == grid_.end()) return;
    auto& v = it->second;
    for (size_t i = 0; i < v.size(); ++i) if (v[i] == slot) { v[i] = v.back(); v.pop_back(); break; }
    if (v.empty()) grid_.erase(it);
}
void VehicleSpace::link(int slot) {
    cell_[size_t(slot)] = cell(box_[size_t(slot)].c);
    grid_[cell_[size_t(slot)]].push_back(slot);
}

void VehicleSpace::put(const VBox& b) {
    if (!std::isfinite(b.c.x) || !std::isfinite(b.c.y) || !std::isfinite(b.yaw)) return;
    // (struck by a vehicle - STRUCK in the header: a body now, no longer in anybody's way)
    if (!struck_.empty() && vs_sys(b.key) == VSys::People && struck_.count(b.key)) {
        auto st = slot_.find(b.key);
        if (st != slot_.end()) { const int s = st->second; unlink(s); live_[size_t(s)] = 0; free_.push_back(s); slot_.erase(st); blocked_.erase(b.key); --live_n_; }
        return;
    }
    auto it = slot_.find(b.key);
    if (it != slot_.end()) {
        const int s = it->second;
        const int64_t c = cell(b.c);
        box_[size_t(s)] = b;
        if (c != cell_[size_t(s)]) { unlink(s); link(s); }
        return;
    }
    int s;
    if (!free_.empty()) { s = free_.back(); free_.pop_back(); box_[size_t(s)] = b; live_[size_t(s)] = 1; }
    else { s = int(box_.size()); box_.push_back(b); cell_.push_back(0); live_.push_back(1); }
    slot_[b.key] = s;
    link(s);
    ++live_n_;
}
void VehicleSpace::drop(uint32_t key) {
    if (!struck_.empty()) struck_.erase(key);
    auto it = slot_.find(key);
    if (it == slot_.end()) return;
    const int s = it->second;
    unlink(s);
    live_[size_t(s)] = 0;
    free_.push_back(s);
    slot_.erase(it);
    blocked_.erase(key);
    --live_n_;
}
void VehicleSpace::drop_system(VSys sys) {
    std::vector<uint32_t> keys;
    for (const auto& [k, s] : slot_) if (vs_sys(k) == sys) keys.push_back(k);
    for (uint32_t k : keys) drop(k);
}
const VBox* VehicleSpace::get(uint32_t key) const {
    auto it = slot_.find(key);
    return it == slot_.end() ? nullptr : &box_[size_t(it->second)];
}
void VehicleSpace::clear() {
    box_.clear(); cell_.clear(); live_.clear(); free_.clear(); slot_.clear(); grid_.clear(); blocked_.clear(); in_way_.clear(); asides_.clear(); strikes_.clear(); struck_.clear(); live_n_ = 0;
}

void VehicleSpace::around(glm::vec2 p, float r, std::vector<const VBox*>& out) const {
    out.clear();
    const int x0 = int(std::floor((p.x - r) / kCell)), x1 = int(std::floor((p.x + r) / kCell));
    const int z0 = int(std::floor((p.y - r) / kCell)), z1 = int(std::floor((p.y + r) / kCell));
    if ((x1 - x0 + 1) * (z1 - z0 + 1) > 4096) {          // (a huge radius: look at all)
        for (size_t s = 0; s < box_.size(); ++s) if (live_[s] && glm::distance(box_[s].c, p) <= r) out.push_back(&box_[s]);
        return;
    }
    for (int z = z0; z <= z1; ++z)
        for (int x = x0; x <= x1; ++x) {
            auto it = grid_.find((int64_t(int32_t(x)) << 32) ^ int64_t(uint32_t(int32_t(z))));
            if (it == grid_.end()) continue;
            for (int s : it->second) if (glm::distance(box_[size_t(s)].c, p) <= r) out.push_back(&box_[size_t(s)]);
        }
}

// ---------------------------------------------------------------- the players
void VehicleSpace::set_eyes(const std::vector<glm::vec3>& at, const std::vector<glm::vec2>& dirs) { eyes_ = at; eye_dirs_ = dirs; }
// (the brain's rule - npc/brain.h: one for every system)
bool VehicleSpace::seen(glm::vec3 p, float r) const { return Brain::sees(eyes_, eye_dirs_, p, r); }

// ---------------------------------------------------------------- the guard
bool VehicleSpace::may_move(const VBox& to, uint32_t* blocker, const std::function<bool(const VBox&)>& skip) const {
    const VBox* cur = get(to.key);
    std::vector<const VBox*> nb;
    around(to.c, std::max(to.hl, to.hw) + kVsMaxHalf * 1.42f + 0.5f, nb);
    for (const VBox* o : nb) {
        if (o->key == to.key) continue;
        if (o->owner && o->owner == to.key) continue;          // (its own people at its door)
        if (skip && skip(*o)) continue;                        // (what this one may overlap: the caller's rule)
        const float g = vs_gap(to, *o);
        // (past a PARKED car it may brush - 4 cm, under what the check counts: pulling into a bay between two, the
        //  car's corner swings across the line, and a stop there for good was the car park's jam - the stuck log)
        if (g >= ((o->flags & kVsParked) && !(o->flags & kVsPerson) && !(to.flags & kVsPerson) ? -0.04f : 0.0f)) continue;
        if (cur) {
            // (in it already - put there, or it came into this one: it may stand, or move OUT of it; not stay in it
            //  on the move - two cars in each other driving on together would be a ghost for good)
            //  (OUT: its middle further from the other's - the depth along the shallowest axis is no measure: two in
            //  one place driving on along their lane keep that depth across it)
            const float g0 = vs_gap(*cur, *o);
            const bool still = glm::distance(cur->c, to.c) < 1e-3f && std::abs(std::remainder(cur->yaw - to.yaw, 6.2831853f)) < 1e-4f;
            //  - and no deeper: a car backing out swung its nose further into the next one while its middle went away)
            //  (2026-12-05, OR shallower: two commuters stood in each other's corners in the forest jam; each one's way out
            //  - forward and to the side, round the other's corner - first brought its middle a little nearer the other's,
            //  so each was refused for good, 96 plans in a row. A move that leaves them less deep in each other is a move
            //  OUT; two driving on side by side keep the same depth, so they are still refused.)
            if (g0 < 0.0f && (still || (g >= g0 - 1e-4f && (g > g0 + 2e-4f || glm::distance(to.c, o->c) > glm::distance(cur->c, o->c) + 1e-4f)))) continue;
        }
        // STRUCK (the header): a vehicle that could not have stopped for him
        if (strikes_on_ && (o->flags & kVsPerson) && !(to.flags & (kVsPerson | kVsPhysical)) &&
            (vs_sys(o->key) == VSys::Walker || (vs_sys(o->key) == VSys::People && vs_index(o->key) < strike_limit_))) {
            const bool npc_person = vs_sys(o->key) == VSys::People;
            if (struck_.count(o->key)) { if (npc_person) continue; }
            else {
                const glm::vec2 from = cur ? cur->c : to.c;
                glm::vec2 n = o->c - from;
                const float L = glm::length(n);
                n = L > 1e-4f ? n / L : to.fwd();
                const float closing = hit::speed_at_contact(glm::dot(to.vel - o->vel, n), cur ? vs_gap(*cur, *o) : 0.0f);
                if (closing >= hit::kKnockSpeed) {
                    strikes_.push_back({ o->key, to.key, o->c, o->y, to.vel, closing });
                    if (notes_.size() < 64) notes_.push_back(strikes_.back());
                    struck_.insert(o->key);
                    if (npc_person) continue;
                }
            }
        }
        if (blocker) *blocker = o->key;
        if ((o->flags & kVsPerson) && vs_sys(o->key) == VSys::People && !(to.flags & kVsPerson)) asides_[o->key] = to.key;      // (he is asked to step aside)
        return false;
    }
    return true;
}
void VehicleSpace::unstrike(uint32_t person) { struck_.erase(person); }
bool VehicleSpace::free(const VBox& b, float margin) const {
    std::vector<const VBox*> nb;
    around(b.c, std::max(b.hl, b.hw) + kVsMaxHalf * 1.42f + margin + 0.5f, nb);
    for (const VBox* o : nb) if (o->key != b.key && !(o->owner && o->owner == b.key) && vs_gap(b, *o) < margin) return false;
    return true;
}
void VehicleSpace::note_blocked(uint32_t key, bool blocked, float dt) {
    if (blocked) blocked_[key] += dt;
    else if (!blocked_.empty()) blocked_.erase(key);
}
void VehicleSpace::take_asides(uint32_t lo, uint32_t hi, std::vector<std::pair<uint32_t, uint32_t>>& out) {
    out.clear();
    for (auto it = asides_.begin(); it != asides_.end();) {
        const uint32_t i = vs_index(it->first);
        if (i >= lo && i < hi) { out.push_back(*it); it = asides_.erase(it); }
        else ++it;
    }
}
float VehicleSpace::blocked_for(uint32_t key) const {
    auto it = blocked_.find(key);
    return it == blocked_.end() ? 0.0f : it->second;
}

// ---------------------------------------------------------------- the look along a way
VehicleSpace::Hit VehicleSpace::sweep(const VBox& self, const std::function<bool(float, glm::vec2&, float&)>& at, float range, float step,
                                      float horizon, const std::function<bool(const VBox&)>& skip, float from) const {
    Hit h;
    // (the candidates once: everything within reach of the whole look, moving ones swept along their way)
    std::vector<const VBox*> nb;
    around(self.c, range + kVsMaxHalf * 2.0f + 45.0f * std::max(horizon, 0.0f), nb);
    std::vector<VBox> cand;
    cand.reserve(nb.size());
    for (const VBox* o : nb) {
        if (o->key == self.key || (skip && skip(*o))) continue;
        VBox b = *o;
        if (horizon > 0.0f && glm::dot(b.vel, b.vel) > 0.09f) {
            const glm::vec2 D = b.vel * horizon;
            b.c += 0.5f * D;
            b.hl += 0.5f * std::abs(glm::dot(D, b.fwd()));
            b.hw += 0.5f * std::abs(glm::dot(D, b.right()));
        }
        cand.push_back(b);
    }
    if (cand.empty()) return h;
    step = std::max(step, 0.25f);
    for (float d = from; d <= range + 1e-3f; d += step) {
        VBox s = self;
        if (!at(d, s.c, s.yaw)) break;
        const float rs = std::sqrt(s.hl * s.hl + s.hw * s.hw);
        for (const VBox& o : cand) {
            if (glm::distance(o.c, s.c) > rs + std::sqrt(o.hl * o.hl + o.hw * o.hw)) continue;
            if (vs_gap(s, o) >= 0.0f) continue;
            h.hit = true; h.d = d; h.key = o.key; h.flags = o.flags;
            h.v_along = glm::dot(o.vel, s.fwd());
            return h;
        }
    }
    return h;
}

// ---------------------------------------------------------------- sirens
float VehicleSpace::siren_for(const VBox& me, float range, float lat, bool* behind, float* siren_speed) const {
    std::vector<const VBox*> nb;
    around(me.c, range, nb);
    float best = -1.0f;
    const glm::vec2 mf = me.fwd();
    for (const VBox* s : nb) {
        if (!(s->flags & kVsSiren) || s->key == me.key || std::abs(s->y - me.y) > kVsHeight) continue;
        const glm::vec2 sf = s->fwd(), rel = me.c - s->c;
        const float along = glm::dot(rel, sf);                     // (how far ahead of it along its way)
        const float side = std::abs(rel.x * sf.y - rel.y * sf.x);
        if (along <= 0.0f || side > lat) continue;
        const float same = glm::dot(sf, mf);
        const bool from_behind = same > 0.3f;
        if (!from_behind && same > -0.3f) continue;                  // (across its way: not on it)
        const float d = glm::length(rel);
        if (best < 0.0f || d < best) { best = d; if (behind) *behind = from_behind; if (siren_speed) *siren_speed = glm::length(s->vel); }
    }
    return best;
}
bool VehicleSpace::siren_near(glm::vec2 p, float r, uint32_t self) const {
    std::vector<const VBox*> nb;
    around(p, r, nb);
    for (const VBox* s : nb) if ((s->flags & kVsSiren) && s->key != self) return true;
    return false;
}

// ---------------------------------------------------------------- checks
int VehicleSpace::overlaps(std::vector<std::pair<uint32_t, uint32_t>>* out, float depth) const {
    int n = 0;
    std::vector<const VBox*> nb;
    for (size_t s = 0; s < box_.size(); ++s) {
        if (!live_[s] || (box_[s].flags & kVsPerson)) continue;
        const VBox& a = box_[s];
        around(a.c, std::sqrt(a.hl * a.hl + a.hw * a.hw) + kVsMaxHalf * 1.42f, nb);
        for (const VBox* b : nb) {
            const bool person = (b->flags & kVsPerson) != 0;                                  // (a vehicle in somebody on foot counts too - each such pair once, from the vehicle)
            if (!person && b->key <= a.key) continue;
            if (person && b->owner == a.key) continue;                                      // (his own car, its crew, the bus he boards)
            if (vs_sys(a.key) == VSys::Player && vs_sys(b->key) == VSys::Player) continue;      // (the players' own cars: the physics')
            if (vs_gap(a, *b) < -depth) { ++n; if (out) out->push_back({ a.key, b->key }); }
        }
    }
    return n;
}
std::string VehicleSpace::name(uint32_t key) {
    static const char* k[] = { "?", "traffic", "commuter", "ambulance", "lorry", "player car", "player on foot", "person", "hole", "aircraft", "works" };
    const int s = int(vs_sys(key));
    char b[48];
    std::snprintf(b, sizeof(b), "%s %u", s >= 0 && s < 11 ? k[s] : "?", vs_index(key));
    return b;
}

}  // namespace vibe::npc
