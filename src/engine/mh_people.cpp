// METAHUMAN PEOPLE: the extra joints' rows from the canonical pose (mh_people.h).
#include "engine/mh_people.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace vibe::mhp {

bool parse_rig(std::string_view text, Rig& out, std::string* why) {
    out = Rig{};
    std::istringstream in{ std::string(text) };
    std::string line;
    bool head = false;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string w;
        if (!(l >> w)) continue;
        if (w == "mhrig") { int v = 0; l >> v; head = v == 1; continue; }
        if (w == "eye_m") { l >> out.eye_m; continue; }
        if (w == "sex") { std::string s; l >> s; out.female = s == "f"; continue; }
        if (w == "places") { std::string s; l >> s; out.places = place_bits(s); continue; }
        if (w == "hair") { glm::vec3 c; if (l >> c.r >> c.g >> c.b) out.hair = glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f)); continue; }
        if (w == "girth") { float g = 0.0f; if (l >> g && g > 0.5f && g < 2.0f) out.girth = g; continue; }
        if (w == "tint") {
            std::string s; l >> s;
            const int slot = s == "top" ? 0 : s == "bottom" ? 1 : s == "third" ? 2 : -1;
            glm::vec3 c;
            while (slot >= 0 && out.tint[slot].size() < 32 && (l >> c.r >> c.g >> c.b)) out.tint[slot].push_back(glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f)));
            continue;
        }
        if (w != "extra") continue;
        Extra e;
        std::string kind;
        if (!(l >> e.row >> kind >> e.a >> e.b >> e.t)) { if (why) *why = "bad extra line: " + line; return false; }
        l >> e.name;
        if (kind == "slerp") e.kind = Kind::Slerp;
        else if (kind == "twist_up") e.kind = Kind::TwistUp;
        else if (kind == "twist_lo") e.kind = Kind::TwistLo;
        else if (kind == "rigid") e.kind = Kind::Rigid;
        else { if (why) *why = "unknown kind " + kind; return false; }
        if (e.row < 0 || e.row > 255 || e.a < 0 || e.b < 0) { if (why) *why = "bad joint in: " + line; return false; }
        out.extras.push_back(std::move(e));
    }
    if (!head) { if (why) *why = "not an mhrig 1 file"; return false; }
    out.ok = true;
    return true;
}

uint32_t place_bits(std::string_view words) {
    uint32_t b = 0;
    size_t i = 0;
    while (i < words.size()) {
        size_t j = words.find(',', i);
        if (j == std::string_view::npos) j = words.size();
        const std::string_view w = words.substr(i, j - i);
        if (w == "beach") b |= kBeach;
        else if (w == "beachstaff") b |= kBeachStaff;
        else if (w == "civil") b |= kCivil;
        else if (w == "office") b |= kOffice;
        else if (w == "tech") b |= kTech;
        else if (w == "bartender") b |= kBartender;
        else if (w == "army") b |= kArmy;
        else if (w == "offduty") b |= kOffDuty;
        else if (w == "player") b |= kPlayer;
        else if (w == "medic") b |= kMedic;
        else if (w == "worker") b |= kWorker;
        else if (w == "police") b |= kPolice;
        else if (w == "pilot") b |= kPilot;
        i = j + 1;
    }
    return b;
}

int pick_identity(std::span<const Rig> rigs, std::span<const bool> ok, uint32_t place, bool female, uint32_t h) {
    int fit[kMaxIds];
    int n = 0;
    for (size_t k = 0; k < rigs.size() && k < ok.size() && n < kMaxIds; ++k)
        if (ok[k] && rigs[k].ok && (rigs[k].places & place) && rigs[k].female == female) fit[n++] = int(k);
    return n ? fit[h % uint32_t(n)] : -1;
}

UniformPick pick_uniform(std::span<const Rig> rigs, std::span<const bool> ok, uint32_t place, bool female, uint32_t h) {
    UniformPick fit[2][kMaxIds];
    int n[2] = { 0, 0 };
    for (size_t k = 0; k < rigs.size() && k < ok.size(); ++k) {
        if (!ok[k] || !rigs[k].ok) continue;
        const std::vector<Outfit>& more = rigs[k].outfits.more;
        for (size_t o = 0; o < more.size(); ++o)
            if ((more[o].places & place) && more[o].weight > 0.0f) {
                const int s = rigs[k].female == female ? 0 : 1;
                if (n[s] < kMaxIds) fit[s][n[s]++] = UniformPick{ int(k), int(o) + 1 };
                break;
            }
    }
    const int s = n[0] ? 0 : 1;
    return n[s] ? fit[s][h % uint32_t(n[s])] : UniformPick{};
}

glm::vec3 pick_tint(std::span<const glm::vec3> colours, uint32_t h, glm::vec3 fallback) {
    return colours.empty() ? fallback : colours[h % uint32_t(colours.size())];
}

glm::vec3 pick_tint(const Rig& rig, int slot, uint32_t h, glm::vec3 fallback) {
    if (slot < 0 || slot > 2) return fallback;
    return pick_tint(std::span<const glm::vec3>(rig.tint[slot]), h, fallback);
}

bool parse_outfits(std::string_view text, Outfits& out) {
    out = Outfits{};
    std::istringstream in{ std::string(text) };
    std::string line;
    bool head = false;
    Outfit* cur = nullptr;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string w;
        if (!(l >> w)) continue;
        if (w == "mhoutfits") { int v = 0; l >> v; head = v == 1; continue; }
        if (w == "own") { float x = 1.0f; if (l >> x) out.own = std::max(x, 0.0f); continue; }
        if (w == "outfit") {
            cur = nullptr;
            Outfit o;
            if (!(l >> o.name) || o.name.empty() || int(out.more.size()) >= kMaxOutfits) continue;
            if (!(l >> o.weight)) o.weight = 1.0f;
            o.weight = std::max(o.weight, 0.0f);
            for (std::string f, ws; l >> f >> ws;) {
                if (f == "for") o.places = place_bits(ws);       // (a uniform: "for medic")
                else if (f == "at") o.at = scene_bits(ws);       // (only there: "at day", "at bar")
                else if (f == "hat") o.hat = ws != "0";          // (a hat: the outfit's own hair files)
            }
            out.more.push_back(std::move(o));
            cur = &out.more.back();
            continue;
        }
        if (w == "tint" && cur) {
            std::string s; l >> s;
            const int slot = s == "top" ? 0 : s == "bottom" ? 1 : s == "third" ? 2 : -1;
            glm::vec3 c;
            while (slot >= 0 && cur->tint[slot].size() < 32 && (l >> c.r >> c.g >> c.b)) cur->tint[slot].push_back(glm::clamp(c, glm::vec3(0.0f), glm::vec3(1.0f)));
        }
    }
    if (!head) out = Outfits{};
    return head;
}

uint32_t scene_bits(std::string_view words) {
    uint32_t b = 0;
    size_t i = 0;
    while (i < words.size()) {
        size_t j = words.find(',', i);
        if (j == std::string_view::npos) j = words.size();
        const std::string_view w = words.substr(i, j - i);
        if (w == "day") b |= kAtDay;
        else if (w == "bar") b |= kAtBar;
        i = j + 1;
    }
    return b;
}

int pick_outfit(const Outfits& o, uint32_t h, uint32_t scene) {
    float sum = o.own;
    auto w_of = [scene](const Outfit& x) { return x.places || (x.at && !(x.at & scene)) ? 0.0f : x.weight; };      // (uniforms: only by pick_uniform; an outfit for a scene only there)
    for (const Outfit& x : o.more) sum += w_of(x);
    if (o.more.empty() || sum <= 0.0f) return 0;
    float t = float(h % 4096u) * (1.0f / 4096.0f) * sum - o.own;
    if (t < 0.0f) return 0;
    for (size_t k = 0; k < o.more.size(); ++k) {
        t -= w_of(o.more[k]);
        if (t < 0.0f) return int(k) + 1;
    }
    for (size_t k = o.more.size(); k-- > 0;) if (w_of(o.more[k]) > 0.0f) return int(k) + 1;      // (rounding at the very end)
    return 0;
}

glm::quat twist_about(const glm::quat& q, glm::vec3 axis) {
    const glm::vec3 v(q.x, q.y, q.z);
    const glm::vec3 p = axis * glm::dot(v, axis);
    glm::quat t(q.w, p.x, p.y, p.z);
    const float n = std::sqrt(t.w * t.w + glm::dot(p, p));
    if (n < 1e-6f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);       // (a half turn about a line across the axis: no twist)
    t = glm::quat(t.w / n, t.x / n, t.y / n, t.z / n);
    if (t.w < 0.0f) t = -t;
    return t;
}

namespace {
glm::quat qpow(const glm::quat& q, float s) {          // (q to the power s: the same axis, s of the angle; q.w >= 0)
    return glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), q, s);
}
}  // namespace

void extra_rows(const Rig& rig, std::span<const glm::mat3> R, std::span<const glm::vec3> P, std::span<const glm::vec3> g,
                std::span<const int> parent, std::span<glm::vec4> rows) {
    const int n = int(std::min({ R.size(), P.size(), g.size(), parent.size() }));
    // THE TWIST SHARES (2026-12-08, stage 2, agent "mh2"; docs/ARCHITECTURE.md "MetaHuman people, stage 2"). A limb's roll
    // goes along it, from none where it grows out to all of it at its end: the skin of the upper arm and the thigh
    // from kRootTwist of the bone's own twist (its row, the flesh at the shoulder / hip) through the twist joints
    // (kRootTwist + (1 - kRootTwist) t) to all of it at the elbow / knee; the forearm and the shin from NONE at the
    // elbow / knee (the forearm row loses its own roll against the upper arm: an elbow is a hinge, what the clips
    // keep there - 14 degrees on average, 28 at the 95th percentile - is the forearm's roll, which a forearm makes
    // along its length) through the twist joints (t of the roll of the hand against that) to all of it at the wrist.
    // Before, the bone's own row carried all of its twist: the flesh at the shoulder turned whole with the upper arm
    // (63 degrees at the 95th percentile) while a third of the way down only a third did - the shoulder twisted
    // against the arm. Rows of joints with no twist extras are as written.
    constexpr float kRootTwist = 0.25f;
    thread_local std::vector<glm::mat3> Rt;            // (the rows' own turns after the shares; R where nothing changes)
    Rt.assign(R.begin(), R.begin() + n);
    std::array<uint8_t, 256> kind_of{};                // (1: the root of a twist_up chain, 2: of a twist_lo one)
    for (const Extra& e : rig.extras)
        if (e.a < n && e.b < n && (e.kind == Kind::TwistUp || e.kind == Kind::TwistLo)) kind_of[size_t(e.a)] = e.kind == Kind::TwistUp ? 1 : 2;
    for (int a = 0; a < n; ++a) {
        if (!kind_of[size_t(a)]) continue;
        const int p = parent[size_t(a)];
        int child = -1;
        for (const Extra& e : rig.extras) if (e.a == a && (e.kind == Kind::TwistUp || e.kind == Kind::TwistLo)) { child = e.b; break; }
        const glm::vec3 d = g[size_t(child)] - g[size_t(a)];
        if (p < 0 || p >= n || glm::dot(d, d) < 1e-10f) continue;
        const glm::quat tw = twist_about(glm::quat_cast(glm::transpose(R[size_t(p)]) * R[size_t(a)]), glm::normalize(d));
        Rt[size_t(a)] = R[size_t(a)] * glm::mat3_cast(glm::inverse(qpow(tw, kind_of[size_t(a)] == 1 ? 1.0f - kRootTwist : 1.0f)));
        if (size_t(a) * 3 + 3 > rows.size()) continue;
        const glm::mat3& Re = Rt[size_t(a)];
        const glm::vec3 T = P[size_t(a)] - Re * g[size_t(a)];
        glm::vec4* r = &rows[size_t(a) * 3];
        r[0] = glm::vec4(Re[0][0], Re[1][0], Re[2][0], T.x);
        r[1] = glm::vec4(Re[0][1], Re[1][1], Re[2][1], T.y);
        r[2] = glm::vec4(Re[0][2], Re[1][2], Re[2][2], T.z);
    }
    for (const Extra& e : rig.extras) {
        if (e.a >= n || e.b >= n || size_t(e.row) * 3 + 3 > rows.size()) continue;
        const glm::mat3& Ra = R[size_t(e.a)];
        glm::mat3 Re = Ra;
        glm::vec3 Pe = P[size_t(e.a)] + Ra * (e.rest - g[size_t(e.a)]);
        const glm::vec3 d = g[size_t(e.b)] - g[size_t(e.a)];
        const glm::vec3 axis = glm::dot(d, d) > 1e-10f ? glm::normalize(d) : glm::vec3(0.0f, 1.0f, 0.0f);   // (the bone at rest; rest turns are none)
        switch (e.kind) {
        case Kind::Rigid: break;
        case Kind::Slerp: {
            const glm::quat qa = glm::quat_cast(Ra), qb = glm::quat_cast(R[size_t(e.b)]);
            Re = glm::mat3_cast(glm::slerp(qa, glm::dot(qa, qb) < 0.0f ? -qb : qb, e.t));
            const glm::vec3 Pb = P[size_t(e.b)] + R[size_t(e.b)] * (e.rest - g[size_t(e.b)]);
            Pe = glm::mix(Pe, Pb, e.t);
            break;
        }
        case Kind::TwistUp: {          // (A's twist against its parent, undone toward A's root)
            const int p = parent[size_t(e.a)];
            const glm::mat3 Rp = p >= 0 && p < n ? R[size_t(p)] : glm::mat3(1.0f);
            const glm::quat rel = glm::quat_cast(glm::transpose(Rp) * Ra);
            Re = Ra * glm::mat3_cast(glm::inverse(qpow(twist_about(rel, axis), 1.0f - (kRootTwist + (1.0f - kRootTwist) * e.t))));
            break;
        }
        case Kind::TwistLo: {          // (B's twist against A without A's own roll, taken up along A)
            const glm::mat3& Ra0 = Rt[size_t(e.a)];
            const glm::quat rel = glm::quat_cast(glm::transpose(Ra0) * R[size_t(e.b)]);
            Re = Ra0 * glm::mat3_cast(qpow(twist_about(rel, axis), e.t));
            break;
        }
        }
        const glm::vec3 T = Pe - Re * e.rest;
        glm::vec4* r = &rows[size_t(e.row) * 3];
        r[0] = glm::vec4(Re[0][0], Re[1][0], Re[2][0], T.x);
        r[1] = glm::vec4(Re[0][1], Re[1][1], Re[2][1], T.y);
        r[2] = glm::vec4(Re[0][2], Re[1][2], Re[2][2], T.z);
    }
}

}  // namespace vibe::mhp
