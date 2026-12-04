// THE BRUSH TYRE (tyre_brush.h).
#include "engine/tyre_brush.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace vibe::tyre {

namespace {
// The kinds of ground, in jeep.cpp's order. The holding shares are set so that each ground's PEAK is the share of
// grip that ground had before (a softer bite reaches less of its holding friction at the peak). `key`: the share of grip that kind is given there (kGrip) -
// surface_from finds the row by it.
struct Row { const char* name; float key; Surface s; };
//                                   stiffness hold   slide  load   rolling
constexpr Row kRows[kGroundCount] = {
    { "road",  1.00f, { 1.00f, 1.00f, 1.00f, 0.00f, 0.000f } },
    { "grass", 0.80f, { 0.70f, 0.90f, 0.76f, 0.04f, 0.035f } },      // (a softer bite, and it lets go more once it slides)
    { "sand",  0.68f, { 0.50f, 0.80f, 0.64f, 0.10f, 0.100f } },      // (half the bite; a heavy wheel digs in; it holds the car back)
    { "snow",  0.52f, { 0.60f, 0.65f, 0.48f, 0.02f, 0.045f } },
    { "rock",  0.86f, { 0.90f, 0.92f, 0.84f, 0.00f, 0.012f } },
};
// (the rows by rising key, for surface_from)
constexpr int kByKey[kGroundCount] = { kSnow, kSand, kGrass, kRock, kRoad };

float sat(float x) { return x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x; }

// force() and what step() needs besides: the least stress over what holds, of all bristles (over 1: the
// whole patch slides).
Out force_ex(const Params& p, const Surface& s, float load, float kappa, float tan_a, float v_sx, float v_sy, float& least_use) {
    Out o;
    least_use = 0.0f;
    if (!(load > 1.0f)) { o.hold = 0.0f; return o; }
    const int N = std::clamp(p.elements, 2, 16);
    const float R = std::max(p.radius, 0.05f);
    const float L = patch_length(p, load);
    const float d0 = std::clamp(p.sag, 0.005f, 0.25f) * R;
    const float L0sq = 4.0f * (2.0f * R * d0 - d0 * d0);
    const float ref = std::max(p.load_ref, 1.0f);
    // (a bristle's stiffness, N per metre of patch per metre bent: so that the whole patch at load_ref has
    //  the cornering stiffness asked for - the patch's length squared / 2 is the sum of its bristles' levers)
    const float c_lat = 2.0f * p.stiff_lat * ref / L0sq * s.stiffness;
    const float c_lon = 2.0f * p.stiff_lon * ref / L0sq * s.stiffness;
    const float lf = std::pow(std::clamp(load / ref, 0.25f, 3.0f), -(p.load_power + s.load_power));
    const float vs = std::sqrt(v_sx * v_sx + v_sy * v_sy);
    const float mu_h = std::max(p.mu * s.grip_hold * lf, 1e-3f);
    const float mu_s = std::min(mu_h, p.mu * s.grip_slide * lf * p.slide_ratio * (1.0f - p.slide_fade * vs / (vs + std::max(p.slide_speed, 0.1f))));
    // the load's spread: flat-topped, moved along the patch by the slip ratio; made to sum to the load
    float w[16], wsum = 0.0f;
    const float beta = std::clamp(-p.press_shift * kappa, -0.9f, 0.9f);
    const bool quart = p.shape == 4.0f;
    for (int i = 0; i < N; ++i) {
        const float si = 1.0f - float(2 * i + 1) / float(N);          // +1 at the front .. -1 at the back
        const float a = std::abs(si);
        const float hump = 1.0f - (quart ? a * a * a * a : std::pow(a, std::max(p.shape, 1.0f)));
        w[i] = hump * (1.0f + beta * si);
        wsum += w[i];
    }
    const float seg = L / float(N), half = 0.5f * L;
    // (sliding bristles push against the way the patch slides; when it hardly moves - a car held on a
    //  slope - against the way they are bent)
    const float wv = sat(vs / 0.25f);
    float fx = 0.0f, fy = 0.0f, mz = 0.0f, least = 1e30f;
    int holding = 0;
    for (int i = 0; i < N; ++i) {
        const float x = (float(i) + 0.5f) * seg;                       // from the front edge
        const float cap = load * w[i] / wsum;                          // this bristle's share of the load
        float ex = c_lon * x * kappa * seg, ey = -c_lat * x * tan_a * seg;
        const float e = std::sqrt(ex * ex + ey * ey);
        const float use = e / (cap * mu_h + 1e-6f);
        least = std::min(least, use);
        if (use <= 1.0f) ++holding;
        else {
            float dx = ex / e, dy = ey / e;
            if (wv > 0.0f) {
                dx = dx * (1.0f - wv) - v_sx / vs * wv; dy = dy * (1.0f - wv) - v_sy / vs * wv;
                const float dl = std::sqrt(dx * dx + dy * dy);
                if (dl > 1e-4f) { dx /= dl; dy /= dl; } else { dx = -v_sx / vs; dy = -v_sy / vs; }
            }
            ex = cap * mu_s * dx; ey = cap * mu_s * dy;
        }
        fx += ex; fy += ey;
        mz += ey * (half - x);
    }
    o.fx = fx; o.fy = fy; o.mz = mz;
    o.hold = float(holding) / float(N);
    o.slide_speed = vs;
    o.patch = L;
    least_use = least;
    return o;
}
}  // namespace

const Surface& surface_of(int ground) { return kRows[std::clamp(ground, 0, int(kGroundCount) - 1)].s; }
const char*    ground_name(int ground) { return kRows[std::clamp(ground, 0, int(kGroundCount) - 1)].name; }

Surface surface_from(float grip, float drag) {
    Surface s;
    const Row& lo = kRows[kByKey[0]];
    const Row& hi = kRows[kByKey[kGroundCount - 1]];
    if (grip <= lo.key) {                         // (less than the slipperiest ground: a flat tyre, a bent wheel - that row, scaled)
        s = lo.s;
        const float k = std::max(grip, 0.02f) / lo.key;
        s.grip_hold *= k; s.grip_slide *= k;
    } else if (grip >= hi.key) {
        s = hi.s;
        const float k = grip / hi.key;
        s.grip_hold *= k; s.grip_slide *= k;
    } else {
        for (int i = 0; i + 1 < kGroundCount; ++i) {
            const Row& a = kRows[kByKey[i]];
            const Row& b = kRows[kByKey[i + 1]];
            if (grip > b.key) continue;
            const float t = (grip - a.key) / (b.key - a.key);
            s.stiffness = a.s.stiffness + (b.s.stiffness - a.s.stiffness) * t;
            s.grip_hold = a.s.grip_hold + (b.s.grip_hold - a.s.grip_hold) * t;
            s.grip_slide = a.s.grip_slide + (b.s.grip_slide - a.s.grip_slide) * t;
            s.load_power = a.s.load_power + (b.s.load_power - a.s.load_power) * t;
            break;
        }
    }
    s.rolling = std::max(drag, 0.0f);
    return s;
}

float patch_length(const Params& p, float load) {
    const float R = std::max(p.radius, 0.05f);
    const float d = std::clamp(std::clamp(p.sag, 0.005f, 0.25f) * R * std::max(load, 0.0f) / std::max(p.load_ref, 1.0f), 0.002f * R, 0.25f * R);
    return 2.0f * std::sqrt(2.0f * R * d - d * d);
}

Out force(const Params& p, const Surface& s, float load, float kappa, float tan_a, float v_sx, float v_sy) {
    float least;
    return force_ex(p, s, load, kappa, tan_a, v_sx, v_sy, least);
}

Out step(const Params& p, const Surface& s, State& st, const In& in) {
    if (!(in.load > 1.0f) || !(in.dt > 0.0f)) { st = State{}; Out o; o.hold = 0.0f; return o; }
    const float u = in.v_roll, au = std::abs(u);
    const float sx = u - in.v_lon, sy = in.v_lat;
    // the slips follow the speeds over the relaxation length (a step that rolls further: there at once)
    const float rl_x = std::max(p.relax_lon, 0.01f), rl_y = std::max(p.relax_lat, 0.01f);
    if (au * in.dt >= rl_x) st.kappa = sx / au; else st.kappa += in.dt * (sx - au * st.kappa) / rl_x;
    if (au * in.dt >= rl_y) st.tan_a = sy / au; else st.tan_a += in.dt * (sy - au * st.tan_a) / rl_y;
    if (!std::isfinite(st.kappa)) st.kappa = 0.0f;
    if (!std::isfinite(st.tan_a)) st.tan_a = 0.0f;
    st.kappa = std::clamp(st.kappa, -1.0f, 1.0f);
    st.tan_a = std::clamp(st.tan_a, -1.0f, 1.0f);
    // THE STANDSTILL DAMPING: hardly rolling, the slips are the patch's own displacement - a spring with
    // nothing to still it. A share of the patch's speed is added to them (fading out as the wheel rolls:
    // there the relaxation itself damps), never more than would stop the patch in about two steps.
    const float fade = sat(1.0f - au / std::max(p.low_speed, 0.1f));
    float kx = st.kappa, ky = st.tan_a;
    if (fade > 0.0f) {
        const float ratio = in.load / std::max(p.load_ref, 1.0f);
        float cx = p.damp, cy = p.damp;
        const float Cx = std::max(p.stiff_lon * s.stiffness * std::max(p.load_ref, 1.0f) * ratio, 1.0f);
        const float Cy = std::max(p.stiff_lat * s.stiffness * std::max(p.load_ref, 1.0f) * ratio, 1.0f);
        if (in.inv_mass_lon > 0.0f) cx = std::min(cx, 0.5f / (in.inv_mass_lon * in.dt * Cx));
        if (in.inv_mass_lat > 0.0f) cy = std::min(cy, 0.5f / (in.inv_mass_lat * in.dt * Cy));
        kx = std::clamp(kx + cx * fade * sx, -1.5f, 1.5f);
        ky = std::clamp(ky + cy * fade * sy, -1.5f, 1.5f);
    }
    float least = 0.0f;
    Out o = force_ex(p, s, in.load, kx, ky, in.v_lon - u, in.v_lat, least);
    // (the whole patch slides: the slips are not wound up past where it let go - a wheel that slid to a
    //  stop is not left holding a bend that pushes the car on)
    if (least > 1.05f) { const float k = 1.05f / least; st.kappa *= k; st.tan_a *= k; }
    if (s.rolling > 0.0f) o.f_roll = -(in.v_lon > 0.0f ? 1.0f : -1.0f) * s.rolling * in.load * std::min(std::abs(in.v_lon) / 1.5f, 1.0f);
    return o;
}

float peak_share(const Params& p) {
    Params q = p;
    const Surface road;
    float best = 0.0f;
    const float v = 20.0f;
    for (int i = 1; i <= 60; ++i) {
        const float ta = 0.01f * float(i);
        best = std::max(best, std::abs(force(q, road, q.load_ref, 0.0f, ta, 0.0f, v * ta).fy));
    }
    return std::clamp(best / std::max(q.mu * q.load_ref, 1e-3f), 0.5f, 1.0f);
}

float stability_yaw(const Stability& s, float v_rear, float v_front, float yaw_rate, float speed, float throttle, int wheels_down) {
    if (s.strength <= 0.0f || wheels_down <= 0) return 0.0f;
    // (the tail further to +x than the nose's wheels: the car turns about +y faster than they steer it)
    const float d = v_rear - v_front;
    if ((d > 0.0f) != (yaw_rate > 0.0f)) return 0.0f;      // (it turns LESS than steered: never a turn added)
    const float x = std::abs(d) - s.band;
    if (!(x > 0.0f)) return 0.0f;
    float a = std::min(s.cap, s.linear * x + s.square * x * x) * s.strength;
    a *= 1.0f + (s.off_throttle - 1.0f) * (1.0f - sat(throttle));
    a *= float(std::min(wheels_down, 4)) * 0.25f;
    const float t = sat((speed - s.fade_lo) / std::max(s.fade_hi - s.fade_lo, 0.01f));
    a *= t * t * (3.0f - 2.0f * t);
    return d > 0.0f ? -a : a;
}

float kind_stability(const char* leaf) {
    struct K { const char* dir; float k; };
    static constexpr K kKinds[] = {
        { "muscle", 0.45f },         // (it is meant to step its tail out on the power: the least help)
        { "sportscar", 0.80f }, { "roadster", 0.80f },
        { "jeep", 0.70f }, { "pickup", 0.70f }, { "suv", 0.80f },      // (loose ground: a slide is part of the driving)
        { "truck", 0.80f }, { "tipper", 0.80f },
        { "banger", 0.55f },         // (2026-12-04: a dirt racer, sideways is how it goes round - a little more help than the muscle car)
    };
    if (leaf) for (const K& k : kKinds) if (std::strcmp(k.dir, leaf) == 0) return k.k;
    return 1.0f;
}

namespace {
// (2026-12-04, the comparison bench tests/test_car_compare.cpp: THE BRUSH TYRE IS THE DEFAULT - softened to a road tyre's
// slip, with ABS, the key's lock opened to it and the helper re-tuned, it is nearer the reference game's car than the
// tyre before it on 58 of 62 driving numbers for the car built to its measures, 44 of 57 for the saloon. VIBE_TYRE_OLD=1
// or the settings key car_tyre_old: the tyre before it.) Until then: what the cars drove on when nothing said otherwise
// was the tyre before the brush tyre. (Measured 2026-12-04,
// tests/test_tyre_brush.cpp "[tyre_bench]" and two runs of the game: on a flat floor the brush tyre brakes
// shorter and is caught sooner, but a quick left-right at 100 km/h slides 2.5 - 5 degrees where the tyre
// before it slides 1, and in the game the saloon thrown left and right off the road was tipped to 77 degrees
// where it was tipped to 34. Not yet as easy to hold as what the cars were tuned on: off until it is.)
std::atomic<bool> g_settings_brush{ true };
}  // namespace

bool use_brush() {
    static const bool env_old = std::getenv("VIBE_TYRE_OLD") != nullptr && std::getenv("VIBE_TYRE_OLD")[0] != '0';
    static const bool env_brush = std::getenv("VIBE_TYRE_BRUSH") != nullptr && std::getenv("VIBE_TYRE_BRUSH")[0] != '0';
    if (env_old) return false;
    if (env_brush) return true;
    return g_settings_brush.load(std::memory_order_relaxed);
}
void set_brush_from_settings(bool brush) { g_settings_brush.store(brush, std::memory_order_relaxed); }
bool stability_on() {
    static const bool off = std::getenv("VIBE_CAR_STAB") != nullptr && std::getenv("VIBE_CAR_STAB")[0] == '0';
    return !off;
}

}  // namespace vibe::tyre
