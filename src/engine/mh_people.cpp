// METAHUMAN PEOPLE: the extra joints' rows from the canonical pose (mh_people.h).
#include "engine/mh_people.h"

#include <algorithm>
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
            Re = Ra * glm::mat3_cast(glm::inverse(qpow(twist_about(rel, axis), 1.0f - e.t)));
            break;
        }
        case Kind::TwistLo: {          // (B's twist against A, taken up along A)
            const glm::quat rel = glm::quat_cast(glm::transpose(Ra) * R[size_t(e.b)]);
            Re = Ra * glm::mat3_cast(qpow(twist_about(rel, axis), e.t));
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
