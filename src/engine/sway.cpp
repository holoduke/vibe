// SWAY: spring bones for loose cloth and long hair (engine/sway.h).
#include "engine/sway.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace vibe::sway {

int Def::last_row() const {
    int r = 0;
    for (const Chain& k : c) r = std::max(r, k.row + k.bones);
    return r;
}

bool parse(std::string_view text, float scale, Def& out, std::string* why) {
    out = Def{};
    auto fail = [&](const char* m) { if (why) *why = m; out = Def{}; return false; };
    size_t at = 0;
    bool head = false;
    int left = 0;                   // particle lines the chain being read still wants
    while (at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == std::string_view::npos) e = text.size();
        const std::string line(text.substr(at, e - at));
        at = e + 1;
        if (line.empty() || line[0] == '#' || line[0] == '\r') continue;
        if (!head) {
            int ver = 0;
            if (std::sscanf(line.c_str(), "sway %d", &ver) != 1 || ver != 1) return fail("not a sway file (version 1)");
            head = true;
            continue;
        }
        if (line.rfind("chain", 0) == 0) {
            if (left) return fail("a chain with too few joints");
            Chain k;
            unsigned caps = 0;
            if (std::sscanf(line.c_str(), "chain %d %d %f %f %f %f %f %u", &k.row, &k.bones, &k.stiff, &k.zeta, &k.wind, &k.limit, &k.radius, &caps) != 8)
                return fail("a bad chain line");
            if (k.bones < 1 || k.bones > 8 || k.row < kFirstRow || k.row + k.bones > kRows) return fail("a chain outside the sway rows");
            k.caps = caps;
            k.first = int(out.p.size());
            k.limit *= scale; k.radius *= scale;
            out.c.push_back(k);
            left = k.bones + 1;
        } else if (line[0] == 'p') {
            if (!left) return fail("a joint without a chain");
            Particle p;
            if (std::sscanf(line.c_str(), "p %f %f %f %d %f %d %f %d %f %d %f", &p.rest.x, &p.rest.y, &p.rest.z, &p.bone[0], &p.w[0], &p.bone[1], &p.w[1],
                            &p.bone[2], &p.w[2], &p.bone[3], &p.w[3]) != 11)
                return fail("a bad joint line");
            float sum = 0.0f;
            for (int i = 0; i < 4; ++i) {
                if (p.bone[i] < 0 || p.bone[i] >= kFirstRow) return fail("a joint riding on a row that is not the body's");
                p.w[i] = std::max(p.w[i], 0.0f);
                sum += p.w[i];
            }
            if (sum <= 1e-6f) return fail("a joint without weights");
            for (float& w : p.w) w /= sum;
            p.rest *= scale;
            out.p.push_back(p);
            --left;
        }
    }
    if (!head) return fail("empty");
    if (left) return fail("a chain with too few joints");
    return true;
}

void append(Def& to, const Def& more) {
    const int base = int(to.p.size());
    to.p.insert(to.p.end(), more.p.begin(), more.p.end());
    for (Chain k : more.c) { k.first += base; to.c.push_back(k); }
    to.clear.clear();
}

namespace {
glm::vec3 nearest_on(const people_caps::Capsule& k, glm::vec3 p) {
    const glm::vec3 ba = k.b - k.a;
    const float t = std::clamp(glm::dot(p - k.a, ba) / std::max(glm::dot(ba, ba), 1e-10f), 0.0f, 1.0f);
    return k.a + ba * t;
}
// the smallest turn that takes unit a onto unit b
glm::mat3 arc(glm::vec3 a, glm::vec3 b) {
    const float c = glm::dot(a, b);
    if (c > 0.999999f) return glm::mat3(1.0f);
    glm::vec3 ax = glm::cross(a, b);
    if (c < -0.999999f) {           // opposite: half a turn about anything square to a
        ax = glm::cross(a, std::abs(a.x) < 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0));
        ax = glm::normalize(ax);
        return glm::mat3(2.0f * glm::outerProduct(ax, ax)) - glm::mat3(1.0f);
    }
    const float s = glm::length(ax);
    ax /= s;
    const float t = 1.0f - c;
    return glm::mat3(glm::vec3(t * ax.x * ax.x + c, t * ax.x * ax.y + s * ax.z, t * ax.x * ax.z - s * ax.y),
                     glm::vec3(t * ax.x * ax.y - s * ax.z, t * ax.y * ax.y + c, t * ax.y * ax.z + s * ax.x),
                     glm::vec3(t * ax.x * ax.z + s * ax.y, t * ax.y * ax.z - s * ax.x, t * ax.z * ax.z + c));
}
}  // namespace

void fit_clearance(Def& d, const people_caps::Capsule* rest_caps) {
    const int kc = people_caps::kCaps;
    d.clear.assign(d.p.size() * size_t(kc), 1.0f);
    for (const Chain& k : d.c)
        for (int i = k.first; i <= k.first + k.bones; ++i)
            for (int j = 0; j < kc; ++j) {
                const float need = rest_caps[j].r * kCapGrow + k.radius;
                const float have = glm::distance(d.p[size_t(i)].rest, nearest_on(rest_caps[j], d.p[size_t(i)].rest));
                d.clear[size_t(i) * kc + j] = need > 1e-5f ? std::clamp(have / need * 0.98f, 0.0f, 1.0f) : 0.0f;
            }
}

glm::vec3 row_point(const glm::vec4* r, glm::vec3 p) {
    return { glm::dot(glm::vec3(r[0]), p) + r[0].w, glm::dot(glm::vec3(r[1]), p) + r[1].w, glm::dot(glm::vec3(r[2]), p) + r[2].w };
}
glm::mat3 row_turn(const glm::vec4* r) {
    return glm::mat3(glm::vec3(r[0].x, r[1].x, r[2].x), glm::vec3(r[0].y, r[1].y, r[2].y), glm::vec3(r[0].z, r[1].z, r[2].z));
}

void targets(const Def& d, std::span<const glm::vec4> rows, std::vector<glm::vec3>& out) {
    out.resize(d.p.size());
    for (size_t i = 0; i < d.p.size(); ++i) {
        const Particle& p = d.p[i];
        glm::vec3 a(0.0f);
        for (int k = 0; k < 4; ++k)
            if (p.w[k] > 0.0f && size_t(p.bone[k]) * 3 + 2 < rows.size()) a += row_point(&rows[size_t(p.bone[k]) * 3], p.rest) * p.w[k];
        out[i] = a;
    }
}

void step(const Def& d, State& s, std::span<const glm::vec3> target, std::span<const glm::mat3> tilt,
          const people_caps::Capsule* caps, float cap_scale, float unit, const Env& env, float dt, bool near_eye) {
    const size_t n = d.p.size();
    if (target.size() < n || n == 0) return;
    bool reset = !s.live || s.x.size() != n || dt > 0.3f || dt <= 0.0f;
    if (!reset)
        for (const Chain& k : d.c)
            if (glm::distance(target[size_t(k.first)], s.target[size_t(k.first)]) > kJump * std::max(unit, 0.1f)) { reset = true; break; }
    if (reset) {
        if (dt <= 0.0f && s.live && s.x.size() == n) return;          // (a frame without time: as it was)
        s.x.assign(target.begin(), target.begin() + std::ptrdiff_t(n));
        s.target = s.x;
        s.v.assign(n, glm::vec3(0.0f));
        s.blend = 0.0f;
        s.live = true;
        return;
    }
    const float span_t = std::min(dt, kStepMax * float(kStepsMax));
    const int steps = std::clamp(int(std::ceil(span_t / kStepMax - 1e-4f)), 1, kStepsMax);
    const float h = span_t / float(steps);
    const glm::vec3 g(0.0f, -env.gravity, 0.0f);
    const float wl = glm::length(env.wind);
    const glm::vec3 wside = wl > 1e-3f ? glm::cross(glm::vec3(0, 1, 0), env.wind) : glm::vec3(0.0f);
    const bool has_clear = d.clear.size() == n * size_t(people_caps::kCaps);
    for (int st = 0; st < steps; ++st) {
        const float a = float(st + 1) / float(steps);
        const float time = env.time + a * dt;
        for (const Chain& k : d.c) {
            const size_t r = size_t(k.first);
            const float c = 2.0f * k.zeta * std::sqrt(std::max(k.stiff, 0.0f));
            s.x[r] = glm::mix(s.target[r], target[r], a);
            s.v[r] = (target[r] - s.target[r]) / dt;
            for (int j = 1; j <= k.bones; ++j) {
                const size_t i = r + size_t(j);
                const glm::vec3 t = glm::mix(s.target[i], target[i], a), tp = glm::mix(s.target[i - 1], target[i - 1], a);
                const glm::vec3 vt = (target[i] - s.target[i]) / dt;
                const float depth = float(j) / float(k.bones);
                glm::vec3 x = s.x[i], v = s.v[i];
                // the air: the wind in gusts that travel along it, a little across
                glm::vec3 air(0.0f);
                if (wl > 1e-3f) {
                    const float g1 = std::sin(time * 1.9f + glm::dot(x, glm::vec3(0.9f, 0.0f, 0.7f))), g2 = std::sin(time * 0.7f + 1.3f + float(i) * 0.37f);
                    air = env.wind * (0.6f + 0.3f * g1 + 0.2f * g2) + wside * (0.25f * std::sin(time * 2.6f + float(i) * 1.1f));
                }
                const glm::vec3 hang = i < tilt.size() ? g - tilt[i] * g : glm::vec3(0.0f);
                const glm::vec3 acc = k.stiff * (t - x) + c * (vt - v) + k.wind * depth * (air - v) + hang * depth;
                v += acc * h;
                glm::vec3 xn = x + v * h;
                const float len = glm::distance(t, tp);
                const float rad = k.radius * unit;
                for (int it = 0; it < 2; ++it) {
                    // the bone's own length from the joint above
                    const glm::vec3 dv = xn - s.x[i - 1];
                    const float l = glm::length(dv);
                    xn = l > 1e-6f ? s.x[i - 1] + dv * (len / l) : s.x[i - 1] + (t - tp);
                    // outside the person's capsules
                    bool hit = false;
                    for (int cj = 0; caps && k.caps && cj < people_caps::kCaps; ++cj) {
                        if (!(k.caps >> cj & 1u)) continue;
                        const float keep = (caps[cj].r * cap_scale + rad) * (has_clear ? d.clear[i * people_caps::kCaps + size_t(cj)] : 1.0f);
                        if (keep <= 1e-4f) continue;
                        const glm::vec3 q = nearest_on(caps[cj], xn);
                        glm::vec3 o = xn - q;
                        float ol = glm::length(o);
                        if (ol >= keep) continue;
                        if (ol < 1e-5f) { o = t - nearest_on(caps[cj], t); ol = glm::length(o); if (ol < 1e-5f) { o = glm::vec3(0, 0, 1); ol = 1.0f; } }
                        xn = q + o * (keep / ol);
                        hit = true;
                    }
                    if (!hit) break;
                }
                // never far from where the body's own skinning has it
                const float lim = k.limit * unit * depth;
                const glm::vec3 off = xn - t;
                const float ol = glm::length(off);
                if (ol > lim) xn = t + off * (lim / std::max(ol, 1e-6f));
                s.v[i] = (xn - x) / h;
                s.x[i] = xn;
            }
        }
    }
    s.target.assign(target.begin(), target.begin() + std::ptrdiff_t(n));
    s.blend = std::clamp(s.blend + (near_eye ? dt : -dt) / 0.35f, 0.0f, 1.0f);
}

void blended(const State& s, std::span<const glm::vec3> target, std::vector<glm::vec3>& out) {
    out.assign(target.begin(), target.end());
    if (!s.live || s.x.size() != target.size() || s.blend <= 0.0f) return;
    const float b = s.blend * s.blend * (3.0f - 2.0f * s.blend);
    for (size_t i = 0; i < out.size(); ++i) out[i] = glm::mix(target[i], s.x[i], b);
}

void write_rows(const Def& d, std::span<const glm::vec3> pos, std::span<glm::vec4> rows) {
    for (const Chain& k : d.c)
        for (int j = 0; j < k.bones; ++j) {
            const size_t i = size_t(k.first + j), row = size_t(k.row + j) * 3;
            if (row + 2 >= rows.size() || i + 1 >= pos.size()) continue;
            const Particle& lo = d.p[i + 1];
            int best = 0;
            for (int q = 1; q < 4; ++q) if (lo.w[q] > lo.w[best]) best = q;
            glm::mat3 R = size_t(lo.bone[best]) * 3 + 2 < rows.size() ? row_turn(&rows[size_t(lo.bone[best]) * 3]) : glm::mat3(1.0f);
            const glm::vec3 seg = d.p[i + 1].rest - d.p[i].rest, now = pos[i + 1] - pos[i];
            const glm::vec3 from = R * seg;
            const float fl = glm::length(from), nl = glm::length(now);
            if (fl > 1e-6f && nl > 1e-6f) R = arc(from / fl, now / nl) * R;
            const glm::vec3 T = pos[i] - R * d.p[i].rest;
            rows[row + 0] = glm::vec4(R[0][0], R[1][0], R[2][0], T.x);
            rows[row + 1] = glm::vec4(R[0][1], R[1][1], R[2][1], T.y);
            rows[row + 2] = glm::vec4(R[0][2], R[1][2], R[2][2], T.z);
        }
}

}  // namespace vibe::sway
