// The security centre: see security.h.
#include "npc/security.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace vibe::npc {

const char* incident_name(IncidentKind k) {
    static const char* n[] = { "explosion", "road crater", "shots fired", "car wreck", "person hit" };
    return int(k) < int(IncidentKind::kCount) ? n[int(k)] : "?";
}

void SecurityCentre::say(const char* fmt, ...) {
    char b[320];
    va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    log_ += b; log_ += '\n';
}
std::string SecurityCentre::take_log() { std::string s; s.swap(log_); return s; }

float SecurityCentre::hold_seconds(IncidentKind kind, float severity) {
    const float s = std::clamp(severity, 0.0f, 1.0f);
    switch (kind) {
    case IncidentKind::RoadCrater: return 90.0f + 90.0f * s;
    case IncidentKind::Explosion:  return 60.0f + 60.0f * s;
    case IncidentKind::CarWreck:   return 90.0f + 60.0f * s;
    case IncidentKind::PersonHit:  return 80.0f + 40.0f * s;
    case IncidentKind::ShotsFired: return 40.0f + 40.0f * s;
    default: return 60.0f;
    }
}

const Incident* SecurityCentre::find(uint32_t id) const {
    for (const Incident& i : inc_) if (i.id == id) return &i;
    return nullptr;
}
int SecurityCentre::open() const {
    int n = 0;
    for (const Incident& i : inc_) n += i.state != Incident::Closed ? 1 : 0;
    return n;
}

uint32_t SecurityCentre::report(IncidentKind kind, glm::vec3 pos, float severity, float radius) {
    severity = std::clamp(severity, 0.0f, 1.0f);
    // (the same place as something being dealt with: one incident)
    for (Incident& i : inc_) {
        if (i.state == Incident::Closed || glm::distance(i.pos, pos) > kMerge + i.radius) continue;
        // (a report that changes nothing - the tenth shot of a burst, the same body seen again - is not logged)
        const bool news = severity > i.severity || (kind == IncidentKind::RoadCrater && i.kind == IncidentKind::Explosion) || radius > i.radius;
        if (severity > i.severity) { i.severity = severity; i.kind = kind; }
        else if (kind == IncidentKind::RoadCrater && i.kind == IncidentKind::Explosion) i.kind = kind;       // (the blast left a hole: that is what stays)
        if (radius > i.radius) { i.radius = radius; if (i.state != Incident::OnScene) i.pos = pos; }
        if (news) say("[security] incident %u: also reported as %s (severity %.2f) - one incident", i.id, incident_name(kind), double(severity));
        return i.id;
    }
    if (int(inc_.size()) >= kMax) {
        // (full: a closed one goes first, else the least bad one that still waits - never one a unit is on)
        int drop = -1;
        for (int k = 0; k < int(inc_.size()); ++k) if (inc_[size_t(k)].state == Incident::Closed) { drop = k; break; }
        if (drop < 0)
            for (int k = 0; k < int(inc_.size()); ++k)
                if (inc_[size_t(k)].state == Incident::Waiting && inc_[size_t(k)].severity < severity && (drop < 0 || inc_[size_t(k)].severity < inc_[size_t(drop)].severity)) drop = k;
        if (drop < 0) { say("[security] %s at (%.0f, %.0f) not taken: %d incidents are being dealt with", incident_name(kind), double(pos.x), double(pos.z), kMax); return 0; }
        inc_.erase(inc_.begin() + drop);
    }
    Incident n;
    n.id = next_id_++; n.kind = kind; n.pos = pos; n.severity = severity; n.radius = std::max(radius, 0.0f); n.time = clock_;
    inc_.push_back(n);
    say("[security] incident %u: %s at (%.0f, %.0f, %.0f), severity %.2f, radius %.1f m", n.id, incident_name(kind), double(pos.x), double(pos.y), double(pos.z), double(severity), double(n.radius));
    return n.id;
}

void SecurityCentre::tick(float dt, const std::vector<SecUnit>& units, std::vector<SecOrder>& out) {
    clock_ += double(dt);
    const auto unit_of = [&](int id) -> const SecUnit* {
        for (const SecUnit& u : units) if (u.id == id) return &u;
        return nullptr;
    };
    // ---- each incident's story, from what its unit says
    for (Incident& i : inc_) {
        i.t_state += dt;
        if (i.state == Incident::Assigned || i.state == Incident::OnScene) {
            const SecUnit* u = unit_of(i.unit);
            if (i.state == Incident::Assigned) {
                if (u && u->state == 2) { i.state = Incident::OnScene; i.t_state = 0.0f; i.answered = true; say("[security] incident %u: unit %d on the scene, %.0f s after the report", i.id, i.unit, clock_ - i.time); }
                else if (!u || !u->able || (u->state == 0 && i.t_state > 1.0f)) {      // (it no longer answers this call)
                    say("[security] incident %u: unit %d lost on its way - waiting again", i.id, i.unit);
                    i.state = Incident::Waiting; i.unit = -1; i.t_state = 0.0f;
                }
            } else if (!u || u->state == 0 || u->state == 1) {                         // (it has left the scene)
                say("[security] incident %u: closed, the scene was held %.0f s", i.id, double(i.t_state));
                i.state = Incident::Closed; i.unit = -1; i.t_state = 0.0f;
            }
        } else if (i.state == Incident::Waiting && i.t_state > kGiveUp) {
            say("[security] incident %u: closed unanswered - nobody could be sent for %.0f s", i.id, double(kGiveUp));
            i.state = Incident::Closed; i.t_state = 0.0f;
        }
    }
    inc_.erase(std::remove_if(inc_.begin(), inc_.end(), [](const Incident& i) { return i.state == Incident::Closed && i.t_state > kKeepClosed; }), inc_.end());
    // ---- dispatch: the worst that waits first (then the oldest); the nearest unit that can go
    std::vector<int> taken;                                            // units given an order this tick
    for (;;) {
        Incident* w = nullptr;
        for (Incident& i : inc_) {
            if (i.state != Incident::Waiting || i.unit == -2) continue;
            if (!w || i.severity > w->severity + 1e-4f || (std::abs(i.severity - w->severity) <= 1e-4f && i.time < w->time)) w = &i;
        }
        if (!w) break;
        const SecUnit* best = nullptr; float bd = 1e30f; Incident* robbed = nullptr;
        for (const SecUnit& u : units) {
            if (!u.able || std::find(taken.begin(), taken.end(), u.id) != taken.end()) continue;
            Incident* its = nullptr;
            for (Incident& i : inc_) if (i.unit == u.id && (i.state == Incident::Assigned || i.state == Incident::OnScene)) its = &i;
            if (u.state == 1) {
                // (on its way to something lesser: it may be turned to this - by a clear margin, so calls do not flip)
                if (!its || its->state != Incident::Assigned || its->severity > w->severity - 0.25f) continue;
            } else if (u.state != 0 || its) continue;
            const float d = glm::distance(u.pos, w->pos) + (u.state == 1 ? 150.0f : 0.0f);      // (a free unit is preferred over turning one)
            if (d < bd) { bd = d; best = &u; robbed = its; }
        }
        if (!best) { w->unit = -2; continue; }                          // (nobody for it now: looked at again next tick)
        if (robbed) {
            say("[security] incident %u: unit %d is turned to incident %u (worse) - waiting again", robbed->id, best->id, w->id);
            robbed->state = Incident::Waiting; robbed->unit = -1; robbed->t_state = 0.0f;
        }
        w->state = Incident::Assigned; w->unit = best->id; w->t_state = 0.0f;
        taken.push_back(best->id);
        SecOrder o;
        o.what = SecOrder::Send; o.unit = best->id; o.incident = w->id; o.pos = w->pos;
        o.hold_s = hold_seconds(w->kind, w->severity);
        o.stand_off = w->radius + 30.0f;
        o.radius = w->radius;
        out.push_back(o);
        say("[security] incident %u (%s): unit %d sent, %.0f m away; holds the scene %.0f s, stops %.0f m short", w->id, incident_name(w->kind), best->id, double(glm::distance(best->pos, w->pos)), double(o.hold_s), double(o.stand_off));
    }
    for (Incident& i : inc_) if (i.unit == -2) i.unit = -1;
}

void SecurityCentre::cannot(uint32_t incident) {
    for (Incident& i : inc_) {
        if (i.id != incident || i.state == Incident::Closed) continue;
        say("[security] incident %u: closed unanswered - the unit cannot get there (too far from the road it drives)", i.id);
        i.state = Incident::Closed; i.unit = -1; i.t_state = 0.0f;
    }
}

std::string SecurityCentre::report_line() const {
    int n[4] = { 0, 0, 0, 0 };
    for (const Incident& i : inc_) ++n[int(i.state)];
    char b[160];
    std::snprintf(b, sizeof(b), "incidents: %d waiting, %d driven to, %d held, %d closed lately", n[0], n[1], n[2], n[3]);
    return b;
}

}  // namespace vibe::npc
