// THE CAGE-DRIVEN CAR (cage_car.h).
#include "engine/cage_car.h"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/norm.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>

namespace vibe::cage_car {

namespace {
constexpr float kTwoPi = 6.28318530718f;
glm::mat3 outer(glm::vec3 a, glm::vec3 b) { return glm::mat3(a * b.x, a * b.y, a * b.z); }       // a b^T
bool finite3(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
// The engine's torque for a share of its top speed (the same curve as PhysicsWorld's vehicle).
float torque_curve(float pk, float r) {
    pk = std::clamp(pk, 0.15f, 0.85f);
    const float x[4] = { 0.0f, pk, pk + (1.0f - pk) * 0.6f, 1.0f };
    const float y[4] = { 0.80f - 0.23f * pk, 1.0f, 0.93f, 0.60f + 0.28f * (pk - 0.35f) / 0.5f };
    r = std::clamp(r, 0.0f, 1.0f);
    for (int i = 0; i < 3; ++i)
        if (r <= x[i + 1]) return y[i] + (y[i + 1] - y[i]) * (r - x[i]) / std::max(x[i + 1] - x[i], 1e-4f);
    return y[3];
}
std::atomic<float> g_body_grip{ 1.0f };
constexpr float kDigMax = 1.0f;          // the most a hard blow adds to a body point's grip (body_grip_mu)
constexpr float kDigFade = 0.4f;         // s: how long that takes to go
}  // namespace

void  set_body_grip(float s) { g_body_grip.store(std::clamp(std::isfinite(s) ? s : 1.0f, 0.0f, 3.0f), std::memory_order_relaxed); }
float body_grip() { return g_body_grip.load(std::memory_order_relaxed); }
float body_grip_mu(float g, float flat, float dig, float old_mu, float s) {
    const float rule = 0.9f * std::pow(std::clamp(g, 0.05f, 1.5f), 1.5f) * (1.0f - 0.3f * std::clamp(flat, 0.0f, 1.0f)) + kDigMax * std::clamp(dig, 0.0f, 1.0f);
    return std::clamp(old_mu + s * (rule - old_mu), 0.0f, 3.0f);
}


tyre::Params brush_tyre(const PhysicsWorld::VehicleDesc& d, bool rear, float load_ref, float mu) {
    tyre::Params tp;
    tp.radius = d.wheel_radius; tp.load_ref = load_ref;
    tp.load_power = std::max(d.load_sensitivity, 0.0f);
    // A SOFT ROAD TYRE (2026-12-04, the comparison bench tests/test_car_compare.cpp): about 19 of its load per radian
    // of slip angle at real weight (under the game's heavier fall the same push per angle is 19 x 9.81 / gravity of
    // the load it carries here), front and rear alike - so it grips best at 10 - 15 degrees and turns in over a
    // quarter of a second, and it keeps nearly all of that grip sliding on past the peak (a wide top, not a cliff).
    // Before: 60 a radian at the front and 79 at the rear - the peak at 3 degrees, the car on rails until it let go
    // at once; with the stiffness the steering's lock at speed was too small to show any slip, and a slide came with
    // no warning. VIBE_OLD_TYRE_FEEL=1: as before (60 / 1.32, the slide's fall as below without the * 0.3 and + 0.05).
    static const bool old_feel = std::getenv("VIBE_OLD_TYRE_FEEL") != nullptr;
    const float flat = std::clamp(d.flat_slide, 0.0f, 1.0f);
    tp.slide_fade = std::clamp(0.05f + 1.2f * d.slide_drop, 0.0f, 0.6f) * (1.0f - 0.5f * flat) * (old_feel ? 1.0f : 0.3f);
    tp.slide_ratio = std::min(1.0f, 0.94f + 0.04f * flat + (old_feel ? 0.0f : 0.05f));
    if (old_feel) tp.stiff_lat = 60.0f * (rear ? 1.32f : 1.0f);
    else tp.stiff_lat = 19.0f * 9.81f / std::clamp(d.gravity, 4.0f, 30.0f);
    tp.mu = 1.0f; tp.mu = mu / tyre::peak_share(tp);
    return tp;
}

float brush_peak_angle(const PhysicsWorld::VehicleDesc& d) {
    const float grav = std::clamp(d.gravity, 4.0f, 30.0f);
    const tyre::Params tp = brush_tyre(d, false, 4000.0f, d.grip * 1.08f * 9.81f / grav);
    const tyre::Surface road;
    float best = 0.0f, at = 0.0f;
    for (int i = 1; i <= 120; ++i) {
        const float a = 0.005f * float(i);
        const float f = std::abs(tyre::force(tp, road, tp.load_ref, 0.0f, std::tan(a), 0.0f, 20.0f * std::tan(a)).fy);
        if (f > best * 1.002f) { best = f; at = a; }
    }
    return at;
}

namespace {
// (a switch in the environment set to 0: the way it was before, for a comparison)
bool env_off(const char* name) { const char* e = std::getenv(name); return e && e[0] == '0'; }
}  // namespace

std::vector<OutlinePoint> outline(const std::vector<glm::vec3>& nodes) {
    std::vector<OutlinePoint> o;
    if (nodes.size() < 8 || nodes.size() % 4 != 0) return o;
    const int S = int(nodes.size() / 4);
    float top = -1e9f;      // (the cabin only: the stations whose roof is within 15 cm of the top - the bonnet and the boot
                            //  keep their corners, so a blow at either end meets what it met before)
    for (int s = 0; s < S; ++s) top = std::max(top, nodes[size_t(4 * s + 2)].y);
    for (int s = 0; s < S; ++s) {
        const glm::vec3* q = &nodes[size_t(4 * s)];          // lower left, lower right, upper left, upper right
        if (q[2].y - q[0].y < 0.2f || q[2].y < top - 0.15f) continue;
        const auto at = [&](glm::vec4 w) { return w[0] * q[0] + w[1] * q[1] + w[2] * q[2] + w[3] * q[3]; };
        // the belt line, either side: 40 % of the way up, out at the lower corner's width
        for (int side = 0; side < 2; ++side) {
            OutlinePoint p; p.station = s;
            p.w[side] = 0.6f; p.w[2 + side] = 0.4f;
            p.off = glm::vec3(q[side].x - at(p.w).x, 0.0f, 0.0f);
            o.push_back(p);
        }
        // the roof's crown: three points across it, up to 4 cm over the corners (the mesh's top)
        for (int i = -1; i <= 1; ++i) {
            const float u = 0.5f * float(i), t = 0.5f * (u + 1.0f);
            OutlinePoint p; p.station = s;
            p.w[2] = 1.0f - t; p.w[3] = t;
            p.off = glm::vec3(0.0f, 0.04f * (1.0f - u * u), 0.0f);
            o.push_back(p);
        }
    }
    return o;
}

std::vector<glm::vec3> outline_points(const std::vector<glm::vec3>& nodes) {
    std::vector<glm::vec3> r = nodes;
    for (const OutlinePoint& p : outline(nodes)) {
        const glm::vec3* q = &nodes[size_t(4 * p.station)];
        r.push_back(p.w[0] * q[0] + p.w[1] * q[1] + p.w[2] * q[2] + p.w[3] * q[3] + p.off);
    }
    return r;
}

std::vector<glm::vec3> Car::contact_points_world() const {
    std::vector<glm::vec3> r = nodes_world();
    for (const OutlinePoint& p : outline_) {
        const size_t b = size_t(4 * p.station);
        if (b + 3 >= ns_) continue;
        r.push_back(org_ + p.w[0] * x_[b] + p.w[1] * x_[b + 1] + p.w[2] * x_[b + 2] + p.w[3] * x_[b + 3] + R_ * p.off);
    }
    return r;
}

void Car::init(const Params& p, const glm::mat4& pose) {
    P_ = p;
    {
        static const bool old_outline = std::getenv("VIBE_OLD_OUTLINE") != nullptr;      // VIBE_OLD_OUTLINE=1: the car touches the world with its cage's corners only (no belt line, no crowned roof)
        outline_ = old_outline ? std::vector<OutlinePoint>{} : outline(P_.nodes);
    }
    for (bool& o : off_) o = false;
    const auto& d = P_.d;
    x0_ = P_.nodes;
    ns_ = x0_.size();
    const float zf = d.wheel_pos[0].z, zr = d.wheel_pos[2].z;
    const float ty = d.com_height, tz = zr + (zf - zr) * d.front_weight;
    // THE CORE (2026-12-04, round 3): with all its mass on the shell's 32 corners the car turned like a hollow
    // box - its roll inertia was 1.2 - 2.2 times a solid box of its size (pitch and yaw 1.1 - 1.5): a kerb or a
    // blow at the sill rolled it too little. A real car's mass is spread through it (engine, axles, seats,
    // people), so part of it is moved into one hidden point per station, at the centre line and the height of
    // the centre of mass, held at a fixed mix of that station's four corners (solve_core). How much: what
    // brings the roll inertia to core_roll times a solid box of the body (the body's box from the cage's
    // corners, as car_damage::build_cage sets them in from it). VIBE_CAR_CORE=0 / core_roll 0: none.
    const int S = int(ns_ / 4);
    core_w_.clear();
    const char* ce = std::getenv("VIBE_CAR_CORE");      // VIBE_CAR_CORE=0: no hidden core mass in the driven car (all on the shell, as before 2026-12-04)
    if (P_.core_roll > 0.0f && !(ce && ce[0] == '0') && ns_ % 4 == 0 && S >= 2) {
        for (int s = 0; s < S; ++s) {
            const glm::vec3* q = &x0_[size_t(4 * s)];
            const float yl = 0.5f * (q[0].y + q[1].y), yu = 0.5f * (q[2].y + q[3].y);
            const float t = yu - yl > 1e-3f ? std::clamp((ty - yl) / (yu - yl), 0.0f, 1.0f) : 0.0f;
            core_w_.push_back(glm::vec4(0.5f * (1.0f - t), 0.5f * (1.0f - t), 0.5f * t, 0.5f * t));
        }
        for (int s = 0; s < S; ++s) {
            const glm::vec4 cw = core_w_[size_t(s)];
            glm::vec3 p(0.0f);
            for (int k = 0; k < 4; ++k) p += cw[k] * x0_[size_t(4 * s + k)];
            x0_.push_back(p);
        }
    }
    M_ = std::max(d.mass, 100.0f);
    // THE MASS in the points: as much where the car is heavy - low (engine, frame, axles) and
    // toward the end the weight sits over - so that its centre is at com_height and front_weight.
    // (a weight per point: its share x (1 + a (y - mean) + b (z - mean)), a and b found by a few Newton steps,
    //  every weight kept within 0.25 .. 4 of its share: a centre of mass the points cannot reach is got as
    //  near as that allows - never a point of almost no mass, which a blow would throw at any speed)
    std::vector<float> w;
    const auto fit = [&](float core) {      // (core: the share of the mass in the core points; returns the roll inertia)
        const size_t N = x0_.size();
        w.assign(N, 1.0f);
        float ym = 0.0f, zm = 0.0f;
        for (size_t i = 0; i < ns_; ++i) { ym += x0_[i].y; zm += x0_[i].z; }
        ym /= float(ns_); zm /= float(ns_);
        const float bs = (N > ns_ ? 1.0f - core : 1.0f) / float(ns_), bc = N > ns_ ? core / float(N - ns_) : 0.0f;
        float ca = 0.0f, cb = 0.0f;
        for (int it = 0; it < 12; ++it) {
            for (size_t i = 0; i < N; ++i) w[i] = (i < ns_ ? bs : bc) * std::clamp(1.0f + ca * (x0_[i].y - ym) + cb * (x0_[i].z - zm), 0.25f, 4.0f);
            float sw = 0.0f, my = 0.0f, mz = 0.0f, vy = 0.0f, vz = 0.0f;
            for (size_t i = 0; i < N; ++i) { sw += w[i]; my += w[i] * x0_[i].y; mz += w[i] * x0_[i].z; }
            my /= sw; mz /= sw;
            for (size_t i = 0; i < N; ++i) { vy += w[i] * (x0_[i].y - my) * (x0_[i].y - my); vz += w[i] * (x0_[i].z - mz) * (x0_[i].z - mz); }
            vy = std::max(vy / sw, 1e-4f); vz = std::max(vz / sw, 1e-4f);
            ca += (ty - my) / vy * 0.8f; cb += (tz - mz) / vz * 0.8f;
        }
        float sw = 0.0f;
        for (float v : w) sw += v;
        m_.resize(N); im_.resize(N);
        c0_ = glm::vec3(0.0f);
        for (size_t i = 0; i < N; ++i) { m_[i] = M_ * w[i] / sw; im_[i] = 1.0f / m_[i]; c0_ += m_[i] * x0_[i]; }
        c0_ /= M_;
        float roll = 0.0f;      // (about the car's length, through the centre of mass)
        for (size_t i = 0; i < N; ++i) { const glm::vec3 r = x0_[i] - c0_; roll += m_[i] * (r.x * r.x + r.y * r.y); }
        return roll;
    };
    core_share_ = 0.0f;
    if (x0_.size() > ns_) {
        // the body's box: the cage's corners are set in from it by build_cage (the sills 0.15 of its height up,
        // the roof 4 cm down); the widest corner is the body's side
        glm::vec3 lo = x0_[0], hi = x0_[0];
        for (size_t i = 0; i < ns_; ++i) { lo = glm::min(lo, x0_[i]); hi = glm::max(hi, x0_[i]); }
        const float W = hi.x - lo.x, H = (hi.y - lo.y + 0.04f) / 0.85f;
        const float want = P_.core_roll * M_ * (W * W + H * H) / 12.0f;
        // (the roll inertia is near linear in the core's share: two fits find the share, a third is kept)
        const float r0 = fit(0.0f), r5 = fit(0.5f);
        core_share_ = r0 - r5 > 1e-3f ? std::clamp(0.5f * (r0 - want) / (r0 - r5), 0.0f, 0.75f) : 0.0f;
        if (core_share_ <= 0.0f) { x0_.resize(ns_); core_w_.clear(); }
    }
    fit(core_share_);
    const size_t N = x0_.size();
    rest_.resize(P_.beams.size());
    for (size_t b = 0; b < P_.beams.size(); ++b) rest_[b] = std::max(glm::distance(x0_[P_.beams[b].first], x0_[P_.beams[b].second]), 0.01f);
    rest0_ = rest_;
    // WHAT A BEAM YIELDS AT IS A FORCE, set by the car's weight (2026-12-04): the structure gives way at
    // crush_g times the car's weight, carried by crush_paths beams side by side - so a beam's yield strain
    // is that force over its stiffness and length, never above the 1.2 % every beam had before. At one
    // strain for all, a stiff shell (2e7 N/m and more) held several times its crash energy as a spring
    // and gave it back: 0.42 of the speed out of a wall at 60 km/h, a dent of 4 cm.
    yield_.assign(P_.beams.size(), kYieldStrain);
    trip_ = !env_off("VIBE_CAR_TRIP"); trips_ = 0;
    trip_pivot_ = !env_off("VIBE_CAR_PIVOT");      // VIBE_CAR_PIVOT=0: a kerb stops the wheel's foot sideways only (the car turned about its middle and hopped, as before 2026-12-04 round 3)
    shove_ = !env_off("VIBE_CAR_SHOVE");
    for (bool& b : ghad_) b = false;
    for (bool& b : held_) b = false;
    crush_ = P_.crush_g > 0.0f && !env_off("VIBE_CAR_CRUSH");
    if (crush_) {
        const float fy = P_.crush_g * 9.81f * M_ / std::max(P_.crush_paths, 1.0f);
        for (size_t b = 0; b < yield_.size(); ++b) yield_[b] = std::clamp(fy / (std::max(P_.chassis_k, 1.0f) * rest0_[b]), std::min(P_.crush_min, kYieldStrain), kYieldStrain);
    }
    over_.assign(ns_, 0.0f);
    dig_.assign(ns_, 0.0f);
    over_b_.assign(P_.beams.size(), 0.0f);
    x_.resize(N); v_.assign(N, glm::vec3(0.0f));
    // (the points are kept relative to an origin near them - org_, moved with the car every step: in
    //  world co-ordinates a kilometre and more from home a float holds a tenth of a millimetre, and a
    //  substep's movement at a crawl is less than that - the car could not start to move)
    org_ = glm::vec3(pose[3]);
    for (size_t i = 0; i < N; ++i) x_[i] = glm::vec3(pose * glm::vec4(x0_[i], 1.0f)) - org_;
    // THE WHEELS: each hangs on the two lower points of its side at the stations either side of it
    grav_ = std::clamp(d.gravity, 4.0f, 30.0f);
    mu_ = d.grip * 1.08f * 9.81f / grav_;          // (the grip in m/s2 the numbers say, under any gravity: as Jolt's vehicle)
    const float com_z = c0_.z;
    for (int wi = 0; wi < 4; ++wi) {
        const int side = d.wheel_pos[wi].x < 0.0f ? 0 : 1;
        int s0 = 0;
        for (int s = 0; s + 1 < S; ++s) if (x0_[size_t(4 * s)].z <= d.wheel_pos[wi].z) s0 = s;
        const int s1 = std::min(s0 + 1, S - 1);
        const float z0 = x0_[size_t(4 * s0)].z, z1 = x0_[size_t(4 * s1)].z;
        const float t = s1 == s0 ? 0.0f : std::clamp((d.wheel_pos[wi].z - z0) / (z1 - z0), 0.0f, 1.0f);
        wn_[wi][0] = 4 * s0 + side; wn_[wi][1] = 4 * s1 + side;
        ww_[wi][0] = 1.0f - t; ww_[wi][1] = t;
        const glm::vec3 mount = d.wheel_pos[wi] + glm::vec3(0.0f, d.suspension_rest, 0.0f);
        woff_[wi] = mount - (ww_[wi][0] * x0_[size_t(wn_[wi][0])] + ww_[wi][1] * x0_[size_t(wn_[wi][1])]);
        // the spring, as for Jolt's vehicle (physics_world.cpp vehicle_create)
        const bool front = wi < 2;
        const float share_f = std::clamp((zr - com_z) / (zr - zf), 0.3f, 0.7f);
        const float m_w = 0.5f * M_ * (front ? share_f : 1.0f - share_f);
        const float om = kTwoPi * d.suspension_hz * std::sqrt(grav_ / 9.81f);
        const float sag = grav_ / (om * om);
        kw_[wi] = m_w * om * om;
        cw_[wi] = 2.0f * d.suspension_damping * m_w * om;
        minl_[wi] = d.suspension_rest - d.suspension_travel_up;
        maxl_[wi] = d.suspension_rest + sag;
        float preload = 0.0f;
        if (d.long_travel) { maxl_[wi] = d.suspension_rest + std::max(d.suspension_travel_down, 0.02f); preload = std::max(0.0f, sag - std::max(d.suspension_travel_down, 0.02f)); }
        nat_[wi] = maxl_[wi] + preload;
        load0_[wi] = m_w * grav_;
        wheel_[wi].len = d.suspension_rest;
        // THE BRUSH TYRE (tyre_brush.h): sized so that its peak is the grip the tyre before it had (mu_ x the
        // load), its numbers given at the weight this wheel carries; what it loses sliding fast is the kind's
        // slide_drop (and a little for every tyre); all-terrain tyres (flat_slide) hold on past the peak.
        tp_[wi] = brush_tyre(d, wi >= 2, std::max(load0_[wi], 100.0f), mu_);
        ts_[wi] = tyre::State{}; hold_[wi] = 1.0f; abs_[wi] = 1.0f;
    }
    // THE HANDBRAKE'S MOST (2026-12-05): 0.8 of the torque that holds a rear wheel still at its standing load (its
    // grip x load x radius) - the kinds' handbrake_torque was 2 - 4 times that (the saloon's 5600 Nm 3.7 times), so the
    // rear axle was locked solid at the first touch and the car spun. Now on a straight the rear wheels drag (the car
    // slows at about 0.4 g, not the brakes' 1.1 - 1.4) and in a bend, where the inner rear wheel carries less, that
    // wheel locks and the tail steps out (test_car_limits [car_hand]). The reference's is about half of it.
    // VIBE_OLD_HANDBRAKE=1: the kind's own torque, the clutch in, the axles held together.
    hand_max_ = 0.8f * mu_ * load0_[2] * d.wheel_radius;
    declutched_ = false;
    wI_ = 0.5f * std::max(d.wheel_mass, 5.0f) * d.wheel_radius * d.wheel_radius;
    gear_ = 1; rpm_ = d.engine_idle_rpm; shift_t_ = -1.0f; over_t_ = 0.0f;
    q_ = glm::quat_cast(glm::mat3(pose));
    frame();
    asleep_ = false; still_t_ = 0.0f;
    good_ = pose;
}

void Car::input(float forward, float right, float brake, float handbrake, float pedal) {
    if (std::abs(forward - fwd_) > 0.01f || std::abs(right - right_) > 0.01f || (brake > 0.01f && std::abs(brake - brake_) > 0.01f)) wake();
    fwd_ = std::clamp(forward, -1.0f, 1.0f);
    right_ = std::clamp(right, -1.0f, 1.0f);
    brake_ = std::clamp(brake, 0.0f, 1.0f);
    hand_ = std::clamp(handbrake, 0.0f, 1.0f);
    pedal_ = std::clamp(pedal < 0.0f ? std::max(forward, 0.0f) : pedal, 0.0f, 1.0f);
}

void Car::set_surface(const float grip[4], const float drag[4]) {
    for (int w = 0; w < 4; ++w) { surf_grip_[w] = std::clamp(grip[w], 0.05f, 2.0f); surf_drag_[w] = std::clamp(drag[w], 0.0f, 2.0f); }
}

// The rigid frame from the points: the centre of mass, the rotation that fits the points as built
// best (its polar part: an iteration warm-started from the last), the velocity and the spin.
void Car::frame() {
    const size_t N = x_.size();
    c_ = glm::vec3(0.0f); v_cm_ = glm::vec3(0.0f);
    for (size_t i = 0; i < N; ++i) { c_ += m_[i] * x_[i]; v_cm_ += m_[i] * v_[i]; }
    c_ /= M_; v_cm_ /= M_;
    glm::mat3 A(0.0f);
    for (size_t i = 0; i < N; ++i) A += m_[i] * outer(x_[i] - c_, x0_[i] - c0_);
    for (int it = 0; it < 12; ++it) {
        const glm::mat3 R = glm::mat3_cast(q_);
        const glm::vec3 om = (glm::cross(R[0], A[0]) + glm::cross(R[1], A[1]) + glm::cross(R[2], A[2])) *
                             (1.0f / (std::abs(glm::dot(R[0], A[0]) + glm::dot(R[1], A[1]) + glm::dot(R[2], A[2])) + 1e-9f));
        const float wl = glm::length(om);
        if (!(wl > 1e-9f)) break;
        q_ = glm::normalize(glm::angleAxis(wl, om / wl) * q_);
    }
    R_ = glm::mat3_cast(q_);
    glm::vec3 L(0.0f);
    glm::mat3 I(0.0f);
    for (size_t i = 0; i < N; ++i) {
        const glm::vec3 r = x_[i] - c_;
        L += m_[i] * glm::cross(r, v_[i]);
        I += m_[i] * (glm::dot(r, r) * glm::mat3(1.0f) - outer(r, r));
    }
    Iinv_ = glm::inverse(I);
    w_ = Iinv_ * L;
}

glm::mat4 Car::pose() const {
    glm::mat4 m(R_);
    m[3] = glm::vec4(org_ + c_ - R_ * c0_, 1.0f);
    return m;
}

// Where wheel `wi` hangs (relative to the origin): on its two points - the chassis' flex moves it -
// but only a quarter of the way from where the rigid frame says: a bent cage turns a wheel a little,
// it does not tear it off its line.
glm::vec3 Car::mount_of(int wi) const {
    const glm::vec3 on_nodes = ww_[wi][0] * x_[size_t(wn_[wi][0])] + ww_[wi][1] * x_[size_t(wn_[wi][1])] + R_ * woff_[wi];
    const glm::vec3 rigid = c_ + R_ * (P_.d.wheel_pos[wi] + glm::vec3(0.0f, P_.d.suspension_rest, 0.0f) - c0_);
    return rigid + 0.25f * (on_nodes - rigid);
}

void Car::apply_at(int wi, glm::vec3 J) {
    for (int k = 0; k < 2; ++k) { const size_t n = size_t(wn_[wi][k]); v_[n] += J * (ww_[wi][k] * im_[n]); }
}

void Car::step(float dt, World& world) {
    if (dt <= 0.0f || x_.empty()) return;
    hits_.reserve(16);
    if (asleep_) return;
    frame();
    {   // (the origin moved to the centre of mass)
        const glm::vec3 s = c_;
        org_ += s;
        for (auto& x : x_) x -= s;
        frame();
    }
    const glm::vec3 up = R_[1];
    const auto& d = P_.d;
    // the ground under each wheel, once a step: a plane (held relative to the origin)
    for (int wi = 0; wi < 4; ++wi) {
        const glm::vec3 a = mount_of(wi);
        float t = 0.0f; glm::vec3 n(0.0f, 1.0f, 0.0f);
        ghit_[wi] = world.ray(org_ + a + up * 0.05f, -up, maxl_[wi] + d.wheel_radius + 0.35f, t, n);
        if (ghit_[wi]) { gp_[wi] = a + up * 0.05f - up * t; gn_[wi] = glm::length(n) > 0.5f ? glm::normalize(n) : glm::vec3(0.0f, 1.0f, 0.0f); }
    }
    // A KERB MET SIDEWAYS STOPS THE WHEEL (2026-12-04). A wheel here is a ray straight down: ground that
    // jumps up under it only pushed it up, so a car sliding sideways into a kerb hopped onto it and never
    // tripped. Where the ground under a wheel that stood on it is higher than the plane of the step before
    // says - a face, not a slope - the wheel's side has met that face: the speed of the wheel's foot along
    // its axle is taken out, as one blow without bounce at half the face's height, on the whole car (the
    // pivot a tripped car turns over). All of it from 14 cm (the rim is against the stone), none under 5 cm
    // (the tyre's wall climbs that); nothing along the wheel's rolling direction - it rolls up a kerb.
    // A WHEEL HELD AGAINST A KERB'S FACE (2026-12-04, round 3). The wheel is one ray down from its middle: once that
    // middle passed the face, the ray stood the wheel on the kerb's top at once - its spring squeezed 15 cm in one
    // step, met at the hard stop, and the car was thrown up and rolled back off the kerb (a hop, not a trip). A
    // tyre that slid sideways into a kerb still stands on the road beside it, its side against the stone: so a
    // wheel that tripped keeps the ground it had (the plane of the step before) and the face holds its foot - the
    // foot's speed into the face is taken out each step, no bounce - until the car's own turning has lifted the
    // foot over the kerb's top, the ground under it is no longer higher, or two seconds have gone.
    for (int wi = 0; wi < 4; ++wi) {
        if (!held_[wi]) continue;
        held_t_[wi] += dt;
        const glm::vec3 hp = held_p_[wi] - org_;
        const glm::vec3 foot = mount_of(wi) - up * (wheel_[wi].len + d.wheel_radius);
        // (let go: the hanging wheel clears the kerb's top - it hopped over -, or the foot has come 0.3 m back from the face;
        //  both by the kerb as it was met, not by the ray: a car rolled over the kerb's edge looks past it, back at the road)
        const bool climbed = glm::dot(foot - (held_top_[wi] - org_), held_n_[wi]) > 0.03f;
        const bool back = glm::dot(foot - (held_q_[wi] - org_), held_dir_[wi]) < -0.30f;
        if (climbed || back || held_t_[wi] > 2.0f || off_[wi] || glm::dot(up, held_n_[wi]) < 0.5f) { held_[wi] = false; ghad_[wi] = false; continue; }
        gp_[wi] = hp; gn_[wi] = held_n_[wi]; ghit_[wi] = true;
        const glm::vec3 fd = held_dir_[wi];
        const glm::vec3 p = foot + held_n_[wi] * 0.07f;
        const float vin = glm::dot(v_at(p), fd);
        if (vin <= 0.0f) continue;
        const glm::vec3 rr = p - c_;
        const float kf = 1.0f / M_ + glm::dot(fd, glm::cross(Iinv_ * glm::cross(rr, fd), rr));
        const glm::vec3 J = fd * (-vin / std::max(kf, 1e-9f));
        const glm::vec3 dw = Iinv_ * glm::cross(rr, J);
        for (size_t i = 0; i < x_.size(); ++i) v_[i] += J / M_ + glm::cross(dw, x_[i] - c_);
        v_cm_ += J / M_; w_ += dw;
    }
    if (trip_) {
        // (hold wheel w on the road it stood on: its plane, the kerb's top as met, its foot at the face, the way in)
        const auto hold = [&](int w, glm::vec3 dir, float rise) {
            held_[w] = true; held_t_[w] = 0.0f;
            held_p_[w] = gorg_ + gwas_[w]; held_n_[w] = gnwas_[w]; held_dir_[w] = dir;
            held_top_[w] = org_ + gp_[w]; held_q_[w] = org_ + gp_[w] - gn_[w] * rise;
            gp_[w] = held_p_[w] - org_; gn_[w] = held_n_[w];
        };
        for (int wi = 0; wi < 4; ++wi) {
            if (!ghit_[wi] || !ghad_[wi] || !wheel_[wi].contact || off_[wi] || held_[wi]) continue;
            const glm::vec3 moved = (org_ - gorg_) + (gp_[wi] - gwas_[wi]);
            const float rise = glm::dot(moved, gnwas_[wi]);
            const float k = std::clamp((rise - 0.05f) / 0.09f, 0.0f, 1.0f);
            if (k <= 0.0f || gn_[wi].y < 0.7f || gnwas_[wi].y < 0.7f) continue;
            glm::vec3 ax = R_[0];
            if (wi < 2) ax = glm::angleAxis(steer_, up) * ax;
            ax -= gn_[wi] * glm::dot(ax, gn_[wi]);
            if (glm::length2(ax) < 0.25f) continue;      // (the car on its side: no wheel's side to meet)
            ax = glm::normalize(ax);
            // (where the blow acts: half way up the face; with the pivot (below) where the tyre stands on the road at the
            //  face's foot - the stone stops its side, the road still carries it: that is the point the car turns over)
            const glm::vec3 p = gp_[wi] - gn_[wi] * ((trip_pivot_ ? 1.0f : 0.5f) * rise);
            const float vs = glm::dot(v_at(p), ax);
            if (std::abs(vs) < 1.0f || glm::dot(moved, ax) * vs <= 0.0f) {      // (toward the face, and not at a crawl)
                // (the other wheel of that side met the kerb in the same step and has stopped this one's foot already:
                //  it is held against the face all the same - else it stood on the kerb's top at once, as above)
                if (trip_pivot_ && k > 0.5f && std::abs(glm::dot(moved, ax)) > 0.02f && std::abs(vs) < 1.0f) {
                    hold(wi, glm::dot(moved, ax) > 0.0f ? ax : -ax, rise);
                }
                continue;
            }
            const glm::vec3 rr = p - c_;
            const float ks = 1.0f / M_ + glm::dot(ax, glm::cross(Iinv_ * glm::cross(rr, ax), rr));
            glm::vec3 J = ax * (-k * vs / std::max(ks, 1e-9f));
            // THE FOOT IS THE PIVOT (2026-12-04, round 3): stopping the foot only sideways turned the car about
            // its centre of mass, so the kerb-side wheels were driven DOWN into the kerb at 4 - 5 m/s; their
            // springs met that at the hard stop and threw the car up and back - the roll was turned into a hop
            // (a saloon was not tipped by a 15 cm kerb below 58 km/h). The rim on the kerb's edge also holds the
            // foot up: the blow is solved for both ways at once - the foot's speed along the axle taken out (by
            // k), its speed down into the kerb taken out - so the car turns ABOUT the foot, its far side lifting,
            // as a tripped car does. (Only ever a push up: where the answer would pull the foot down, the
            // sideways part alone, as before. VIBE_CAR_PIVOT=0: the sideways part alone.)
            if (trip_pivot_) {
                const glm::vec3 u[2] = { ax, gn_[wi] };
                const glm::vec3 vp = v_at(p);
                const float a0 = glm::dot(vp, u[0]), a1 = glm::dot(vp, u[1]);
                const float want0 = (1.0f - k) * a0, want1 = std::max(a1, 0.0f);
                float K[2][2];
                for (int i2 = 0; i2 < 2; ++i2)
                    for (int j2 = 0; j2 < 2; ++j2) K[i2][j2] = glm::dot(u[i2], u[j2]) / M_ + glm::dot(u[i2], glm::cross(Iinv_ * glm::cross(rr, u[j2]), rr));
                const float det = K[0][0] * K[1][1] - K[0][1] * K[1][0];
                if (std::abs(det) > 1e-12f) {
                    const float b0 = want0 - a0, b1 = want1 - a1;
                    const float j0 = (K[1][1] * b0 - K[0][1] * b1) / det, j1 = (K[0][0] * b1 - K[1][0] * b0) / det;
                    if (j1 > 0.0f) J = u[0] * j0 + u[1] * j1;
                }
            }
            const glm::vec3 dw = Iinv_ * glm::cross(rr, J);
            for (size_t i = 0; i < x_.size(); ++i) v_[i] += J / M_ + glm::cross(dw, x_[i] - c_);
            v_cm_ += J / M_; w_ += dw;
            ++trips_;
            if (k > 0.5f && trip_pivot_) {      // (the rim is against the stone: the wheel keeps the road it stood on - above)
                hold(wi, vs > 0.0f ? ax : -ax, rise);
            }
            if (hits_.size() < 64) { Hit h; h.point = org_ + p; h.normal = vs > 0.0f ? ax : -ax; h.closing = k * std::abs(vs); h.fresh = true; hits_.push_back(h); }      // (the damage hears of it as of any blow)
        }
    }
    for (int wi = 0; wi < 4; ++wi) { ghad_[wi] = ghit_[wi]; gwas_[wi] = gp_[wi]; gnwas_[wi] = gn_[wi]; }
    gorg_ = org_;
    // what the body touches, once a step: each held on the three points nearest it
    std::vector<glm::vec3> touch_now;
    raw_.clear();
    world.collide(*this, raw_);
    cc_.clear();
    for (float& d : dig_) d = std::max(0.0f, d - dt / kDigFade);      // (the digging in fades: body_grip_mu)
    for (const Contact& c : raw_) {
        if (!finite3(c.p) || !finite3(c.q) || !finite3(c.n)) continue;
        CContact k{};
        float best[3] = { 1e30f, 1e30f, 1e30f };
        int bi[3] = { 0, 0, 0 };
        for (size_t i = 0; i < ns_; ++i) {
            const float dd = glm::distance2(x_[i], c.p - org_);
            if (dd >= best[2]) continue;
            int j = 2;
            while (j > 0 && dd < best[j - 1]) { best[j] = best[j - 1]; bi[j] = bi[j - 1]; --j; }
            best[j] = dd; bi[j] = int(i);
        }
        float ws = 0.0f;
        for (int j = 0; j < 3; ++j) { k.node[j] = uint8_t(bi[j]); k.w[j] = 1.0f / (std::sqrt(best[j]) + 0.05f); ws += k.w[j]; }
        for (int j = 0; j < 3; ++j) { k.w[j] /= ws; k.off[j] = glm::transpose(R_) * (c.p - org_ - x_[k.node[j]]); }
        k.q = c.q - org_; k.n = glm::normalize(c.n); k.mu = c.friction;
        // (2026-12-04, VIBE_CAR_SHOVE=0 off) ANOTHER CAR SHOVES, IT DOES NOT LIFT: the up-and-down part of a
        //  car-to-car contact is a quarter of what the boxes say - a bonnet's slope or a wheel arch launched
        //  the car that met it. A STANDING FACE of the world (a wall, a rock's side) is slid along: its
        //  friction is 0.25 at most - at the ground's 0.5 a car that grazed a wall at 30 degrees lost half
        //  its speed along it and was turned into it.
        if (shove_) {
            if (c.other != 0 && std::abs(k.n.y) < 0.9f) { k.n.y *= 0.25f; k.n = glm::normalize(k.n); }
            if (c.other == 0 && std::abs(k.n.y) < 0.5f) k.mu = std::min(k.mu, 0.25f);
        }
         k.other = c.other; k.ground = c.ground;
        const glm::vec3 v = v_at(c.p - org_);
        const float closing = -glm::dot(v, k.n);
        // THE BODY'S OWN GRIP (2026-12-07, cage_car.h body_grip_mu): on the ground (not a standing face) the
        // surface's, less on a panel lying flat, more where the point struck hard (it digs in and levers the car
        // over it). Before: the tyres' surface share x the ground's 0.5 everywhere (car_body_grip 0).
        if (k.ground && k.n.y >= 0.5f) {
            const float g = 0.25f * (surf_grip_[0] + surf_grip_[1] + surf_grip_[2] + surf_grip_[3]);
            const float s = body_grip();
            const float old_mu = k.mu * g;
            if (s > 0.0f) {
                if (closing > 2.0f)      // (a blow: 2 m/s nothing, 8 m/s all of it)
                    for (int j = 0; j < 3; ++j) dig_[k.node[j]] = std::max(dig_[k.node[j]], std::min(1.0f, (closing - 2.0f) / 6.0f));
                float dig = 0.0f;
                for (int j = 0; j < 3; ++j) dig += k.w[j] * dig_[k.node[j]];
                const float sq = std::max({ std::abs(glm::dot(k.n, R_[0])), std::abs(glm::dot(k.n, R_[1])), std::abs(glm::dot(k.n, R_[2])) });
                const float flat = std::clamp((sq - 0.9f) / 0.08f, 0.0f, 1.0f);      // (square on a face within ~12 deg)
                k.mu = body_grip_mu(g, flat, dig, old_mu, s);
            } else k.mu = old_mu;
            k.body_mu = true;
        }
        cc_.push_back(k);
        Hit h; h.point = c.p; h.normal = -k.n; h.closing = closing; h.slide = glm::length(v + k.n * closing); h.fresh = closing > 1.0f;
        {   // (a blow only where the body did not touch last step: a car that lies against something, or
            //  rocks in a wedge, is not dented again and again by its own contact - the damage bent the cage
            //  at every step of such a contact before)
            const glm::vec3 lp = glm::transpose(R_) * (c.p - org_ - c_);
            for (const glm::vec3& q : prev_touch_) if (glm::distance(q, lp) < 0.35f) { h.fresh = false; break; }
            // (2026-12-05 review: only a real touch is held. A contact found ahead - the world's speculative
            //  contacts reach 0.6 m at speed - held the spot too, so the real blow a step later came "not
            //  fresh" and the damage fell back on "known by the speed it lost".)
            if (c.depth > -0.03f) touch_now.push_back(lp);
        } h.other = c.other;
        if (hits_.size() < 64 && c.depth > -0.03f) hits_.push_back(h);      // (what is only near, found ahead, is no blow yet)
        if (h.fresh && closing > 2.5f && c.depth > -0.03f) blow_t_ = 0.3f;
    }
    prev_touch_.swap(touch_now);
    const int n_sub = std::clamp(int(std::ceil(dt / std::max(P_.substep, 1e-4f))), 1, 96);
    const float h = dt / float(n_sub);
    for (int s = 0; s < n_sub; ++s) substep(h);
    frame();
    // the wheels as drawn
    const glm::vec3 up2 = R_[1];
    for (int wi = 0; wi < 4; ++wi) {
        const glm::vec3 a = mount_of(wi);
        Wheel& W = wheel_[wi];
        W.spin = wspin_[wi];
        W.roll = std::remainder(W.roll - wspin_[wi] * dt, kTwoPi);
        glm::mat4 m = glm::translate(glm::mat4(1.0f), org_ + a - up2 * W.len) * glm::mat4(R_);
        if (wi < 2) m = m * glm::rotate(glm::mat4(1.0f), steer_, glm::vec3(0.0f, 1.0f, 0.0f));
        W.xf = m * glm::rotate(glm::mat4(1.0f), W.roll, glm::vec3(1.0f, 0.0f, 0.0f));
    }
    compute_flex();
    // a car that stands still with nobody at the controls goes to sleep (costs nothing)
    const bool all_down = (wheel_[0].contact || off_[0]) && (wheel_[1].contact || off_[1]) && (wheel_[2].contact || off_[2]) && (wheel_[3].contact || off_[3]);
    if (glm::length(v_cm_) < 0.05f && glm::length(w_) < 0.05f && std::abs(fwd_) < 0.01f && all_down) still_t_ += dt; else still_t_ = 0.0f;
    if (still_t_ > 1.5f) { asleep_ = true; for (auto& v : v_) v = glm::vec3(0.0f); v_cm_ = w_ = glm::vec3(0.0f); for (float& s : wspin_) s = 0.0f; for (auto& W : wheel_) W.spin = 0.0f; }      // (the wheels' spin as reported too: a sleeping car showed its last spin for ever - tyre smoke and marks from a car standing still)
    // never anything not finite: put back on its frame as built
    blow_t_ = std::max(0.0f, blow_t_ - dt);
    if (!finite()) { teleport(good_); ++resets_; }
    else good_ = pose();
}

void Car::substep(float h) {
    const auto& d = P_.d;
    frame();
    const glm::vec3 up = R_[1], fwd_car = -R_[2];
    // ---- the driver: steering (the front wheels about the car's up), the gearbox, the engine
    steer_ = -right_ * d.max_steer;
    const float v_fwd = glm::dot(v_cm_, fwd_car);
    if (fwd_ < -0.05f && v_fwd < 1.0f) gear_ = -1;
    else if (fwd_ > 0.05f && gear_ < 0 && v_fwd > -1.0f) gear_ = 1;
    const int n_gears = d.gears.empty() ? 4 : int(d.gears.size());
    auto ratio_of = [&](int g) { return g > 0 ? (d.gears.empty() ? (g == 1 ? 3.6f : g == 2 ? 2.1f : g == 3 ? 1.4f : 1.0f) : d.gears[size_t(std::min(g, n_gears) - 1)]) : -3.4f; };
    const float fd0 = burnout_ ? 0.0f : std::clamp(d.front_drive, 0.0f, 1.0f);
    const float wf = 0.5f * (wspin_[0] + wspin_[1]), wr = 0.5f * (wspin_[2] + wspin_[3]);
    const float avg_w = fd0 * wf + (1.0f - fd0) * wr;
    const float idle = d.engine_idle_rpm, top = std::max(d.engine_max_rpm, idle + 100.0f);
    const float thr = std::abs(fwd_);
    // THE GEARBOX, by the rules the rigid vehicle's uses too (VehicleDesc: shift_up_rpm / shift_down_rpm,
    // road_asks_up, clutch_in): a change up is due above the change-up speed, only when the road
    // speed asks for it too (not in a wheelspin), held for a tenth of a second; the drive is cut for
    // the change and the clutch let in over 0.7 of its time, the throttle following it. Down at once.
    const float wheel_rpm = std::abs(avg_w) * std::abs(ratio_of(gear_)) * d.final_drive * 60.0f / kTwoPi;
    const float road_rpm = std::abs(v_fwd) / (kTwoPi * std::max(d.wheel_radius, 0.1f)) * 60.0f * std::abs(ratio_of(gear_)) * d.final_drive;
    // THE HANDBRAKE LETS THE ENGINE GO (2026-12-05): a driver pulling the handbrake on a car whose rear wheels are
    // driven has the clutch down (an automatic's clutch opens as the driven wheels stop). Before, the engine stayed on the
    // locked rear wheels: the box changed down to first on their stopped spin, and let go the wheels had to spin the
    // engine up in first gear at 60 km/h - a second brake after the handbrake. Now, while the handbrake is pulled on a car
    // whose rear axle is driven (not in a burnout - the throttle against the front brakes), the clutch is out and the gear
    // is held; let go, the clutch comes in over its usual time. VIBE_OLD_HANDBRAKE=1: as before (also the torque, below).
    static const bool old_hand = std::getenv("VIBE_OLD_HANDBRAKE") != nullptr;      // VIBE_OLD_HANDBRAKE=1: the handbrake as before 2026-12-05 (the kind's whole torque, the engine left on the locked rear wheels, the axles held together)
    const bool declutch = !old_hand && hand_ > 0.5f && !burnout_ && fd0 < 0.99f;
    const bool reclutch = !declutch && declutched_, opened = declutch && !declutched_;
    float clutch = 1.0f;
    if (reclutch && shift_t_ < 0.0f) shift_t_ = d.shift_time;      // (let go: the clutch comes in as after a change)
    declutched_ = declutch;
    if (declutch) { clutch = 0.0f; over_t_ = 0.0f; }
    else if (shift_t_ >= 0.0f) {
        shift_t_ += h;
        clutch = d.clutch_in(shift_t_);
        if (clutch >= 1.0f) shift_t_ = -1.0f;
    } else if (gear_ >= 1) {
        const bool due = wheel_rpm > d.shift_up_rpm(pedal_) && gear_ < n_gears && fwd_ >= 0.0f && d.road_asks_up(road_rpm, pedal_);      // (also lifting off: a car held at a speed goes up a gear, as the rigid one's automatic does)
        over_t_ = due ? over_t_ + h : 0.0f;
        if (over_t_ > 0.10f) { ++gear_; shift_t_ = 0.0f; over_t_ = 0.0f; clutch = 0.0f; }
        else if (wheel_rpm < d.shift_down_rpm(pedal_) && gear_ > 1) { --gear_; shift_t_ = d.shift_time * 0.5f; clutch = d.clutch_in(shift_t_); }
    }
    const float ratio = ratio_of(gear_);
    // (below the clutch's bite the engine turns as the pedal says, the clutch slipping)
    const float rpm_e = declutch ? idle + thr * 0.42f * (top - idle) : std::max(wheel_rpm, idle + thr * 0.42f * (top - idle));
    float te = 0.0f;
    if (rpm_e < top && thr > 0.0f) te = torque_curve(d.torque_peak, rpm_e / top) * d.engine_torque * thr * clutch;
    float t_axle = te * ratio * d.final_drive;
    if (thr < 0.05f && wheel_rpm > idle) t_axle -= (avg_w >= 0.0f ? 1.0f : -1.0f) * 0.15f * d.engine_torque * std::min(1.0f, wheel_rpm / top) * std::abs(ratio) * d.final_drive * clutch;      // (the engine holds back)
    // THE DIFFERENTIALS, limited-slip as the rigid vehicle's (Jolt's): when one side turns faster than
    // the other by more than the ratio, the torque goes over to the slower side - between the axles
    // (lsd_center) and across each axle (lsd_ratio).
    auto bias = [](float fast_over_slow, float lim) { return std::clamp((fast_over_slow - lim) / lim, 0.0f, 1.0f); };
    auto ratio_ws = [](float a, float b) { const float x = std::abs(a), y = std::abs(b); return (std::min(x, y) > 1.0f) ? std::max(x, y) / std::min(x, y) : 1.0f; };
    float fd = fd0;
    if (fd0 > 0.01f && fd0 < 0.99f && !d.locked_diff) {
        const float b = bias(ratio_ws(wf, wr), d.lsd_center);
        if (std::abs(wf) > std::abs(wr)) fd = fd0 * (1.0f - b); else fd = fd0 + (1.0f - fd0) * b;
    }
    for (int ax = 0; ax < 2; ++ax) {
        const int l = 2 * ax, r = l + 1;
        const float share = t_axle * (ax == 0 ? fd : 1.0f - fd);
        const float b = d.locked_diff ? 0.0f : bias(ratio_ws(wspin_[l], wspin_[r]), d.lsd_ratio);
        const bool left_fast = std::abs(wspin_[l]) > std::abs(wspin_[r]);
        drive_[l] = share * 0.5f * (left_fast ? 1.0f - b : 1.0f + b);
        drive_[r] = share * 0.5f * (left_fast ? 1.0f + b : 1.0f - b);
        if (off_[l]) drive_[l] = 0.0f;
        if (off_[r]) drive_[r] = 0.0f;
    }
    rpm_ += (rpm_e - rpm_) * std::min(1.0f, h * 20.0f);
    // ---- the wheels: springs, anti-roll bars, tyres
    float F[4] = { 0, 0, 0, 0 }, len[4], comp[4] = { 0, 0, 0, 0 };
    const bool use_brush = brush();
    glm::vec3 mount[4];
    bool on[4] = { false, false, false, false };
    for (int wi = 0; wi < 4; ++wi) {
        mount[wi] = mount_of(wi);
        len[wi] = maxl_[wi];
        if (!ghit_[wi] || off_[wi]) continue;              // (a wheel that came off: nothing holds that corner up)
        const float den = glm::dot(up, gn_[wi]);
        if (den < 0.25f) continue;
        const float t = glm::dot(mount[wi] - gp_[wi], gn_[wi]) / den;
        const float l = t - d.wheel_radius;
        if (l >= maxl_[wi]) continue;
        on[wi] = true;
        len[wi] = std::max(l, minl_[wi] - 0.05f);
        const float rate = glm::dot(v_at(mount[wi]), gn_[wi]) / den;          // (the mount coming down: under 0)
        // (speed-sensitive damping: more of it as the car goes faster - the long-travel kinds do not float on the road)
        const float cw = cw_[wi] * (1.0f + d.damping_speed * std::min(glm::length(v_cm_) / 30.0f, 1.0f));
        float f = kw_[wi] * (nat_[wi] - l) - cw * rate;
        if (d.bump_stop > 0.0f) {
            const float zone = std::max(0.33f * d.suspension_travel_up, 0.01f);
            const float k = std::min((minl_[wi] + zone - l) / zone, 1.5f);
            if (k > 0.0f) f += d.bump_stop * 3.0f * load0_[wi] * k * k;
        }
        if (l < minl_[wi]) f += 40.0f * kw_[wi] * (minl_[wi] - l) - (rate < 0.0f ? 4.0f * cw_[wi] * rate : 0.0f);     // (the hard stop)
        F[wi] = std::clamp(f, 0.0f, 8.0f * load0_[wi]);          // (8 times its weight at most: a wheel pushed far past its stop by a bad landing or being put into the ground does not fire the car up)
        comp[wi] = nat_[wi] - l;
    }
    for (int ax = 0; ax < 2; ++ax) {
        const int l = 2 * ax, r = l + 1;
        if (!on[l] || !on[r]) continue;
        const float k = d.antiroll * (ax == 0 ? 1.0f : P_.antiroll_rear) * (comp[l] - comp[r]);
        F[l] = std::max(0.0f, F[l] + k); F[r] = std::max(0.0f, F[r] - k);
    }
    for (int wi = 0; wi < 4; ++wi) {
        Wheel& W = wheel_[wi];
        W.contact = on[wi]; W.len = len[wi]; W.load = F[wi];
        // the wheel's spin: the drive, the brakes
        // (THE FLYWHEEL: through the clutch the engine's inertia is on the driven wheels, by the square of the
        //  gearing - a low gear spins up slowly and the engine holds the wheels back, as the studied car's
        //  drivetrain trades its energy between the engine and the wheels)
        const float share_w = (wi < 2 ? fd : 1.0f - fd) * 0.5f;
        const float Iw = wI_ + std::max(d.engine_inertia, 0.0f) * (ratio * d.final_drive) * (ratio * d.final_drive) * clutch * share_w;
        // (a change of gear or of the clutch changes what the wheel carries of the engine: the energy is
        //  shared, not made - the spin changes so that ½ I w² stays what it was, as the studied gearbox does)
        //  (the clutch opened by the handbrake: the wheel keeps its spin, the engine its own)
        if (Iw_[wi] > 0.0f && std::abs(Iw - Iw_[wi]) > 1e-3f && !opened) wspin_[wi] *= std::sqrt(Iw_[wi] / Iw);
        Iw_[wi] = Iw;
        wspin_[wi] += drive_[wi] / Iw * h;
        float tb = (wi < 2 ? d.brake_torque : d.brake_torque * P_.brake_rear) * brake_ * abs_[wi];      // (abs_: the ABS, below)
        if (burnout_) tb = wi < 2 ? d.brake_torque : 0.0f;
        if (wi >= 2) tb += (old_hand ? d.handbrake_torque : std::min(d.handbrake_torque, hand_max_)) * hand_;
        // THE ROLLING RESISTANCE (2026-12-05): a tyre that rolls loses energy in its flexing rubber - a torque against its
        // spin of Crr x the weight it carries x its radius, with the usual road tyre's Crr (2.5 bar):
        // 0.005 + (0.01 + 0.0095 (v / 100 km/h)^2) / 2.5 - 0.009 at a crawl, 0.013 at 100, 0.024 at 200 km/h. The weight
        // is the real one (the load under 14.2 m/s2 x 9.81 / 14.2, as the grip's). Before, a car on the road met only the
        // air: the saloon went 287 km/h. ON LOOSE GROUND THE SOIL'S DRAG IS THE ROLLING RESISTANCE (the ground rows' `rolling`,
        // surf_drag_: sinking in and pushing the soil, the tyre's own flexing in it), so there it is the soil's alone, never
        // both. The spin, not the ground speed, sets the speed term (the rubber flexes as often as the wheel turns): a rear
        // wheel spinning at 300 km/h on a gravel pad met Crr 0.03 on top of the soil's and the car drifted on the pad where the
        // reference's holds (the comparison bench's gravel lines, 2026-12-05). VIBE_OLD_ROLLING=1: none.
        {
            static const bool old_rolling = std::getenv("VIBE_OLD_ROLLING") != nullptr;      // VIBE_OLD_ROLLING=1: no rolling resistance on the road (as before 2026-12-05)
            if (on[wi] && !old_rolling) {
                const float vk = std::abs(wspin_[wi]) * d.wheel_radius * 3.6f / 100.0f;
                const float crr = (0.005f + (0.01f + 0.0095f * vk * vk) / 2.5f) * (9.81f / grav_);      // (of the load F, under 14.2)
                if (surf_drag_[wi] <= 0.0f) tb += crr * F[wi] * d.wheel_radius;
            }
        }
        if (tb > 0.0f) {
            const float dw = tb * h / Iw;
            wspin_[wi] = std::abs(wspin_[wi]) <= dw ? 0.0f : wspin_[wi] - (wspin_[wi] > 0.0f ? dw : -dw);
        }
        if (!on[wi]) { wspin_[wi] *= 1.0f - std::min(1.0f, 0.3f * h); W.slip = 0.0f; ts_[wi] = tyre::State{}; hold_[wi] = 0.0f; continue; }
        apply_at(wi, up * (F[wi] * h));
        // the tyre: one grip to spend along and across (the friction circle), as impulses that would
        // stop the contact patch sliding, limited by it - Coulomb's rule, no slip curve to go stiff
        const glm::vec3 cp = mount[wi] - up * (len[wi] + d.wheel_radius);
        glm::vec3 v = v_at(cp);
        if (d.tyre_node_speed) {     // (the tyre slips by its own two points' speed - the chassis' flex and all - as the studied car's wheels do)
            const glm::vec3 pn = ww_[wi][0] * x_[size_t(wn_[wi][0])] + ww_[wi][1] * x_[size_t(wn_[wi][1])];
            v = ww_[wi][0] * v_[size_t(wn_[wi][0])] + ww_[wi][1] * v_[size_t(wn_[wi][1])] + glm::cross(w_, cp - pn);
        }
        const glm::vec3 n = gn_[wi];
        glm::vec3 fw = fwd_car;
        if (wi < 2) fw = fwd_car * std::cos(steer_) + glm::cross(up, fwd_car) * std::sin(steer_);
        glm::vec3 fl = fw - n * glm::dot(fw, n);
        fl = glm::length(fl) > 1e-4f ? glm::normalize(fl) : fwd_car;
        const glm::vec3 sd = glm::cross(n, fl);
        const float vl = glm::dot(v, fl), vs = glm::dot(v, sd);
        const glm::vec3 rr = cp - c_;
        const float kl = 1.0f / M_ + glm::dot(fl, glm::cross(Iinv_ * glm::cross(rr, fl), rr));
        const float ks = 1.0f / M_ + glm::dot(sd, glm::cross(Iinv_ * glm::cross(rr, sd), rr));
        const float slip_l = vl - wspin_[wi] * d.wheel_radius;
        float jl = -slip_l / (kl + d.wheel_radius * d.wheel_radius / Iw);
        float js = -vs / ks * 0.85f;
        // THE BRUSH TYRE (2026-12-04; tyre_brush.h; docs/ARCHITECTURE.md "The brush tyre"): a force from the
        // slips, not an impulse that stops the patch - the curve with its peak, the loss of cornering under power
        // and brakes, the aligning torque and the share of the patch that holds all come from the one model.
        // On with VIBE_TYRE_BRUSH=1 / the settings key car_tyre_brush; else the tyre before it (below).
        glm::vec3 twist(0.0f);
        float roll_j = 0.0f;
        if (use_brush) {
            tyre::In ti;
            ti.load = F[wi]; ti.v_lon = vl; ti.v_lat = vs; ti.v_roll = wspin_[wi] * d.wheel_radius; ti.dt = h;
            ti.inv_mass_lon = kl + d.wheel_radius * d.wheel_radius / Iw; ti.inv_mass_lat = ks;
            const tyre::Out to = tyre::step(tp_[wi], tyre::surface_from(surf_grip_[wi], surf_drag_[wi]), ts_[wi], ti);
            jl = to.fx * h * ((burnout_ && wi >= 2) ? 0.55f : 1.0f);      // (a burnout: the rear tyres bite less along)
            js = to.fy * h;
            twist = n * (to.mz * h);
            roll_j = to.f_roll * h;
            hold_[wi] = to.hold;
        }
        float mu = mu_ * surf_grip_[wi];
        if (d.load_sensitivity > 0.0f) mu *= std::pow(std::clamp(F[wi] / std::max(load0_[wi], 1.0f), 0.25f, 3.0f), -d.load_sensitivity);
        // (past the grip's peak a sliding tyre holds a little less - up to slide_drop of it, by how fast the
        //  patch slides: 0.6 .. 4 m/s - and gets it back as the slide slows: a slide is caught, not endless)
        const float vsl = std::sqrt(slip_l * slip_l + vs * vs);
        // (2026-12-04: over 0.8 .. 5.5 m/s, was 0.6 .. 4 - the grip goes more gradually as the slide grows)
        static const bool old_drop = std::getenv("VIBE_OLD_SLIDE") != nullptr;
        const float t_drop = old_drop ? std::clamp((vsl - 0.6f) / 3.4f, 0.0f, 1.0f) : std::clamp((vsl - 0.8f) / 4.7f, 0.0f, 1.0f);
        const float maxj = mu * F[wi] * h * (1.0f - d.slide_drop * t_drop * t_drop * (3.0f - 2.0f * t_drop));
        const float lw = (burnout_ && wi >= 2) ? 1.0f / 0.55f : 1.0f;             // (a burnout: the rear tyres bite less along)
        // (the grip is shared along and across - but what a spinning or locked wheel spends along takes
        //  away at most 45 % of what it holds across, as the rigid vehicle's tyre does: full throttle in a
        //  low gear does not turn the car round on a straight road)
        float slide = 0.0f;
        if (use_brush) slide = std::clamp((0.375f - hold_[wi]) / 0.375f, 0.0f, 1.0f);      // (past the peak: under three bristles of eight still hold)
        else {
        const float js_max = maxj * (1.0f - 0.45f * std::clamp(std::abs(jl) * lw / std::max(maxj, 1e-6f) - 0.0f, 0.0f, 1.0f));
        if (std::abs(js) > js_max) { slide = 1.0f - js_max / std::abs(js); js = js > 0.0f ? js_max : -js_max; }
        const float jl_max = std::sqrt(std::max(maxj * maxj - js * js, 0.30f * maxj * maxj)) / lw;
        if (std::abs(jl) > jl_max) { slide = std::max(slide, 1.0f - jl_max / std::abs(jl)); jl = jl > 0.0f ? jl_max : -jl_max; }
        hold_[wi] = 1.0f;
        }
        apply_at(wi, fl * jl + sd * js);
        {   // (the tyre's force acts at the ground, not at the points it is put on: the moment of the
            //  difference - what rolls the body in a bend and pitches it under the brakes - over the whole cage)
            const glm::vec3 pn = ww_[wi][0] * x_[size_t(wn_[wi][0])] + ww_[wi][1] * x_[size_t(wn_[wi][1])];
            const glm::vec3 dw = Iinv_ * (glm::cross(cp - pn, fl * jl + sd * js) + twist);      // (twist: the brush tyre's aligning torque)
            for (size_t i = 0; i < x_.size(); ++i) v_[i] += glm::cross(dw, x_[i] - c_);
        }
        wspin_[wi] -= jl * d.wheel_radius / Iw;
        wspin_[wi] = std::clamp(wspin_[wi], -400.0f, 400.0f);
        // THE ABS (Params::abs): the slip ratio the brake has left the wheel at, after the tyre; past the tyre's best
        // the brake is eased (fast), under it given back (slower) - the wheel is held about its best slip, never
        // locked. Off under 2 m/s (the car is let stop) and with the brake off.
        {
            static const bool no_abs = std::getenv("VIBE_CAR_ABS") != nullptr && std::getenv("VIBE_CAR_ABS")[0] == '0';
            if (P_.abs > 0.0f && !no_abs && brake_ > 0.01f && std::abs(vl) > 2.0f && !burnout_) {
                const float kap = (wspin_[wi] * d.wheel_radius - vl) / std::abs(vl) * (vl > 0.0f ? 1.0f : -1.0f);      // (under 0: the wheel turns slower than the road)
                const float tgt = -std::max(P_.abs_slip, 0.02f);
                abs_[wi] = std::clamp(abs_[wi] + h * P_.abs * 30.0f * (kap - tgt) / -tgt * (kap < tgt ? 1.0f : 0.25f), 0.05f, 1.0f);
            } else abs_[wi] = 1.0f;
        }
        // the ground's drag (sand, mud, snow)
        if (use_brush) apply_at(wi, fl * roll_j);          // (the brush tyre's own rolling resistance: the same drag, by the load it carries now)
        else if (surf_drag_[wi] > 0.0f && std::abs(vl) > 0.01f)
            apply_at(wi, -fl * ((vl > 0.0f ? 1.0f : -1.0f) * std::min(std::abs(vl) / 1.5f, 1.0f) * surf_drag_[wi] * load0_[wi] * h));
        W.slip = std::max(std::abs(slip_l) / std::max(std::abs(vl), 2.0f), slide * 0.5f);
    }
    // A LOCKED DIFFERENTIAL (VehicleDesc::locked_diff, as the studied car's): the driven wheels' spins are
    // pulled to their average - a wheel in the air does not take all the drive.
    // (2026-12-04: ACROSS EACH DRIVEN AXLE IT IS A SHAFT - the two wheels' spins made one, the faster giving its
    //  momentum to the slower: the reaction torque between them is whatever holds them together, as a locked
    //  differential's is. Pulled together at 60 /s only, the tyres - which set each wheel to its own road speed every
    //  substep - won, and the lock gave no turning moment at all in a bend: no understeer, a tail as free as an open
    //  differential's. Between the axles of a four-wheel drive it stays the pull below. VIBE_OLD_DIFF=1: as before.)
    static const bool old_diff = std::getenv("VIBE_OLD_DIFF") != nullptr;
    if (d.locked_diff && !old_diff) {
        for (int ax = 0; ax < 2; ++ax) {
            const int l = 2 * ax, r = l + 1;
            if ((ax == 0 ? fd0 : 1.0f - fd0) <= 0.01f || off_[l] || off_[r]) continue;
            const float Il = std::max(Iw_[l], 1e-3f), Ir = std::max(Iw_[r], 1e-3f);
            const float w = (Il * wspin_[l] + Ir * wspin_[r]) / (Il + Ir);
            wspin_[l] = wspin_[r] = w;
        }
    }
    // (2026-12-05: not while the handbrake is pulled - as a rally car's handbrake frees its centre coupling: held together,
    //  the locked rear wheels stopped the front ones too, and the handbrake was the full brake, 0.99 g against 0.99)
    if (d.locked_diff && (old_hand || hand_ <= 0.5f)) {
        float sum = 0.0f, n = 0.0f;
        for (int wi = 0; wi < 4; ++wi) if ((wi < 2 ? fd0 : 1.0f - fd0) > 0.01f && !off_[wi]) { sum += wspin_[wi]; n += 1.0f; }
        if (n > 1.0f) for (int wi = 0; wi < 4; ++wi) if ((wi < 2 ? fd0 : 1.0f - fd0) > 0.01f && !off_[wi]) wspin_[wi] += (sum / n - wspin_[wi]) * std::min(1.0f, 60.0f * h);
    }
    // ---- gravity and the air
    // THE WEIGHT ALONG A SLOPE IS THE REAL ONE (2026-12-04, the owner: "make cars better handlable on steep slopes.
    // they dont want to go up"). A car falls at 14.2 m/s2 here (VehicleDesc::gravity: it lands sooner and floats
    // less), and its springs and tyres are sized so that the sag and the grip in m/s2 stay what the numbers say.
    // But on a slope ALL of that fall pulled it back down the hill: 1.45 times what a real car's weight does,
    // against an engine and tyres that are a real car's - a jeep that should climb 45 degrees on grip was done at
    // 36, a rear-driven road car at under 20, and in second gear nothing climbed 24. So, with wheels on the ground,
    // the part of the fall that lies ALONG the ground (under those wheels) is the real 9.81's; the part INTO the
    // ground stays as it was (the springs carry what they were sized for), and in the air it falls as before.
    // VIBE_OLD_SLOPE=1: as before.
    glm::vec3 g(0.0f, -grav_, 0.0f);
    {
        static const bool old_slope = std::getenv("VIBE_OLD_SLOPE") != nullptr;
        glm::vec3 ns(0.0f); int nc = 0;
        for (int wi = 0; wi < 4; ++wi) if (on[wi]) { ns += gn_[wi]; ++nc; }
        if (!old_slope && nc >= 2 && grav_ > 9.81f && glm::dot(ns, ns) > 1e-6f) {
            const glm::vec3 nrm = glm::normalize(ns);
            const glm::vec3 along = g - nrm * glm::dot(g, nrm);
            g -= along * (1.0f - 9.81f / grav_);
        }
    }
    // A SLIDE CAN BE CAUGHT, a little more than before (the same day: "make them a bit easier to control when
    // sliding. just a bit"): while tyres slide, the car's turning about its own up is damped by up to 0.5 a second
    // (all four sliding: a spin winds down a little sooner, the tail comes back a little more willingly).
    {
        static const bool old_slide = std::getenv("VIBE_OLD_SLIDE") != nullptr;
        float sl = 0.0f; int nc = 0;
        for (int wi = 0; wi < 4; ++wi) if (on[wi]) { sl += std::min(wheel_[wi].slip, 1.0f); ++nc; }
        if (!old_slide && nc > 0 && sl > 0.0f) {
            const glm::vec3 dw = up * (-glm::dot(w_, up) * std::min(0.5f * (sl / float(nc)) * h, 0.5f));
            for (size_t i = 0; i < x_.size(); ++i) v_[i] += glm::cross(dw, x_[i] - c_);
        }
    }
    // THE STABILITY HELPER (2026-12-04; tyre_brush.h stability_yaw; with the brush tyre): a turn about the car's
    // up, against the axle that slides sideways more than the other - the rear axle's speed across the car
    // against the front axle's across its steered wheels. Not with the handbrake or in a burnout (a slide asked
    // for), not at a crawl (a doughnut), by the wheels on the ground. VehicleDesc::stability per kind;
    // VIBE_CAR_STAB=0: none.
    stab_now_ = 0.0f;
    if (use_brush && d.stability > 0.0f && hand_ < 0.5f && !burnout_ && tyre::stability_on()) {
        int nc = 0;
        for (int wi = 0; wi < 4; ++wi) nc += on[wi] ? 1 : 0;
        const glm::vec3 across_f = R_[0] * std::cos(steer_) - R_[2] * std::sin(steer_);
        const float v_rear = glm::dot(v_at(0.5f * (mount[2] + mount[3])), R_[0]);
        const float v_front = glm::dot(v_at(0.5f * (mount[0] + mount[1])), across_f);
        tyre::Stability st;
        st.strength = d.stability;
        // (2026-12-04, with the soft tyre: a dead band of 1 m/s, 5 rad/s2 per m/s past it, 5 at most - a key's left-right
        //  at 100 slides about 10 degrees and settles in a second, as the reference game's car does; the round-3 numbers
        //  (0.2, 8, 7) were for the stiff tyre and held the soft one straight. VIBE_OLD_TYRE_FEEL=1: those.)
        static const bool old_feel = std::getenv("VIBE_OLD_TYRE_FEEL") != nullptr;
        if (old_feel) { st.band = 0.2f; st.linear = 8.0f; }
        else { st.band = 1.0f; st.linear = 5.0f; st.cap = 5.0f; }
        stab_now_ = tyre::stability_yaw(st, v_rear, v_front, glm::dot(w_, up), glm::length(v_cm_), thr, nc);
        if (stab_now_ != 0.0f) {
            const glm::vec3 dw = up * (stab_now_ * h);
            for (size_t i = 0; i < x_.size(); ++i) v_[i] += glm::cross(dw, x_[i] - c_);
        }
    }
    const float sp = glm::length(v_cm_), vf = glm::dot(v_cm_, fwd_car);
    const glm::vec3 aero = (-up * (d.downforce * vf * vf) - v_cm_ * (d.drag * sp)) / M_;
    for (auto& v : v_) v += (g + aero) * h;
    // ---- a position step; the beams and the contacts as constraints with compliance (XPBD)
    const size_t N = x_.size();
    static thread_local std::vector<glm::vec3> xp;
    // (a dent being taken: the points moved toward it, no speed - before the step's positions are kept)
    if (morph_t_ > 0.0f && morph_.size() == N) {
        const float k = std::min(1.0f, h / morph_t_);
        glm::vec3 c(0.0f);
        std::vector<glm::vec3> want(N);
        for (size_t i = 0; i < N; ++i) { want[i] = c_ + R_ * (morph_[i] - c0_); c += m_[i] * want[i]; }
        c /= M_;
        for (size_t i = 0; i < N; ++i) x_[i] += (want[i] + (c_ - c) - x_[i]) * k;
        // (the beams take the lengths the points have now: always one shape, nothing to spring from)
        for (size_t b = 0; b < rest_.size(); ++b) rest_[b] = std::clamp(glm::distance(x_[P_.beams[b].first], x_[P_.beams[b].second]), 0.5f * rest0_[b], 1.5f * rest0_[b]);
        morph_t_ -= h;
    }
    static thread_local std::vector<glm::vec3> vpre;
    vpre = v_;
    xp = x_;
    for (size_t i = 0; i < N; ++i) x_[i] += v_[i] * h;
    const float alpha = 1.0f / (std::max(P_.chassis_k, 1.0f) * h * h);
    // A BEAM NEVER PUSHES HARDER THAN ITS YIELD (2026-12-04): what this substep would strain it past its
    // yield, it takes as a new length before it is solved - all of it, not a quarter after the fact. Before,
    // a beam met at crash speed (a centimetre a substep) pushed back with its whole spring for that
    // substep, many times its yield: the car stopped in two frames at 80-100 g whatever its yield was.
    if (crush_)
        for (size_t b = 0; b < P_.beams.size(); ++b) {
            const float L = glm::distance(x_[P_.beams[b].first], x_[P_.beams[b].second]);
            const float lim = yield_[b] * rest0_[b];
            const float over = std::abs(L - rest_[b]) - lim;
            if (over <= 0.0f) continue;
            const float was = rest_[b];
            rest_[b] = std::clamp(L > rest_[b] ? L - lim : L + lim, 0.5f * rest0_[b], 1.5f * rest0_[b]);
            const float moved = std::abs(rest_[b] - was);
            // (the overload counted as before: there a beam's excess was counted again every substep while a
            //  quarter of it went - four times the length it gave in all)
            if (moved > 0.0f) { over_[P_.beams[b].first] += 4.0f * moved; over_[P_.beams[b].second] += 4.0f * moved; over_b_[b] += 4.0f * moved; bent_ = true; }
        }
    for (int it = 0; it < 2; ++it) {
        for (size_t b = 0; b < P_.beams.size(); ++b) {
            const size_t ia = P_.beams[b].first, ib = P_.beams[b].second;
            const glm::vec3 dd = x_[ib] - x_[ia];
            const float L = glm::length(dd);
            if (L < 1e-6f) continue;
            const glm::vec3 nn = dd / L;
            const float dl = -(L - rest_[b]) / (im_[ia] + im_[ib] + alpha);
            x_[ia] -= im_[ia] * dl * nn;
            x_[ib] += im_[ib] * dl * nn;
        }
        if (!core_w_.empty()) solve_core();      // (the hidden core held at its station's corners)
    }
    // THE DENTS ARE THE CAGE'S OWN (2026-11-27): a beam strained past its yield (1.2 %) keeps the excess -
    // its rest length moves by a quarter of the excess over the yield each substep (as the studied car's
    // beams do), within 0.5 .. 1.5 of how it was built. The
    // energy of that is gone, as a bent panel's is; nothing is moved. The damage reads the bent shape
    // from here (take_bent) - it no longer pushes its own dents into the simulation.
    for (size_t b = 0; b < P_.beams.size(); ++b) {
        const float L = glm::distance(x_[P_.beams[b].first], x_[P_.beams[b].second]);
        const float e = (L - rest_[b]) / rest0_[b];
        const float ey = yield_[b];
        if (std::abs(e) <= ey) continue;
        const float excess = (L - rest_[b]) - (e > 0.0f ? ey : -ey) * rest0_[b];
        rest_[b] = std::clamp(rest_[b] + 0.25f * excess, 0.5f * rest0_[b], 1.5f * rest0_[b]);
        over_[P_.beams[b].first] += std::abs(excess); over_[P_.beams[b].second] += std::abs(excess); over_b_[b] += std::abs(excess);      // (the overload: pieces near it lose hit points - take_overload)
        bent_ = true;
    }
    static thread_local std::vector<float> corr;
    corr.assign(cc_.size(), 0.0f);
    glm::vec3 out_sum(0.0f); int out_n = 0;
    for (size_t k = 0; k < cc_.size(); ++k) {
        CContact& c = cc_[k];
        glm::vec3 xc(0.0f);
        for (int j = 0; j < 3; ++j) xc += c.w[j] * (x_[c.node[j]] + R_ * c.off[j]);
        // (what was already inside at the substep's start is pushed out at 1.5 m/s at most (as a physics engine's own depenetration: never a lift of metres in half a second, which was height - energy - put in): a car put into
        //  the ground, or pressed deep in a crash, comes out of it - it is not fired out of it)
        // THE WAY OUT IS RIGID (2026-12-04, round 3): only what the point moved in during this substep is undone at the
        // point; the push out of what was inside already (the 1.5 m/s) moves the whole car, as a change of place, given
        // no speed (below). Pushed out at the point alone, it strained the beams round it every substep, and the cage
        // gave that back as speed: a dented car lying against a wall was spun up to 4 rad/s and 7 m/s along it (54 kJ
        // from nothing), a car in a wedge pressed down onto its bump stops (test_cage_crash, bent+marks).
        glm::vec3 xc0(0.0f);
        for (int j = 0; j < 3; ++j) xc0 += c.w[j] * (xp[c.node[j]] + R_ * c.off[j]);
        const float C0 = glm::dot(xc0 - c.q, c.n);
        const float target = std::min(0.0f, C0 + 1.5f * h);
        float here = target;
        if (C0 < 0.0f) { if (target > C0) { out_sum += c.n * (target - C0); ++out_n; } here = C0; }
        const float C = glm::dot(xc - c.q, c.n) - here;
        if (C >= 0.0f) continue;
        float den = 0.0f;
        for (int j = 0; j < 3; ++j) den += c.w[j] * c.w[j] * im_[c.node[j]];
        const float lam = -C / std::max(den, 1e-9f);
        for (int j = 0; j < 3; ++j) {
            const size_t n = c.node[j];
            const glm::vec3 d = c.n * (c.w[j] * im_[n] * lam);
            tie_add(n, d, x_);      // (the core goes with its corner: tied_m)
        }
        corr[k] = -C;
    }
    if (out_n > 0) { const glm::vec3 dl = out_sum / float(out_n); for (size_t i = 0; i < N; ++i) { x_[i] += dl; xp[i] += dl; } }      // (the way out, rigid: no speed)
    // ---- the velocities from the positions; friction where it touches; the chassis' damping
    for (size_t i = 0; i < N; ++i) v_[i] = (x_[i] - xp[i]) / h;
    for (size_t k = 0; k < cc_.size(); ++k) {
        if (corr[k] <= 0.0f) continue;
        const CContact& c = cc_[k];
        glm::vec3 vc(0.0f);
        float w2 = 0.0f;
        for (int j = 0; j < 3; ++j) { vc += c.w[j] * v_[c.node[j]]; w2 += c.w[j] * c.w[j]; }
        const float vn = glm::dot(vc, c.n);
        const glm::vec3 vt = vc - c.n * vn;
        const float vtl = glm::length(vt);
        glm::vec3 dv(0.0f);
        // NO BOUNCE, NO PUSH-OUT SPEED: the contact may leave the point moving out of what it touches
        // no faster than it was before this substep (0 if it was coming in). Pushing a point out of a
        // penetration is a correction of where it is, not a velocity - kept as velocity it was energy
        // put in at every substep a car lay in something (a wedge, a dented corner in the ground).
        glm::vec3 vc0(0.0f);
        for (int j = 0; j < 3; ++j) vc0 += c.w[j] * vpre[c.node[j]];
        const float vn_allowed = std::max(0.0f, glm::dot(vc0, c.n));
        if (vn > vn_allowed) dv -= c.n * (vn - vn_allowed);
        // (on the ground the body's friction is the ground's - the wheels' surfaces' grip - and soft ground
        //  bleeds its sliding speed away, as sand and mud do: the studied car's ground contact per point)
        //  (2026-12-07: a contact facing up has its own, set once a step - body_grip_mu)
        const float mu_c = c.body_mu ? c.mu : c.ground ? c.mu * 0.25f *(surf_grip_[0] + surf_grip_[1] + surf_grip_[2] + surf_grip_[3]) : c.mu;
        if (vtl > 1e-4f) dv -= vt * (std::min(vtl, mu_c * corr[k] / h) / vtl);
        if (c.ground && vtl > 1e-4f) dv -= vt * std::min(1.0f, 20.0f * 0.25f * (surf_drag_[0] + surf_drag_[1] + surf_drag_[2] + surf_drag_[3]) * h);
        for (int j = 0; j < 3; ++j) {
            const size_t n = c.node[j];
            const glm::vec3 dvn = dv * (c.w[j] / std::max(w2, 1e-6f));
            // (the core was moved with its corner out of what it touches (tie_add): the speed of that move is taken
            //  from it as from the corner - kept, it was speed put in: 2026-12-04 round 3, test_cage_crash)
            tie_add(n, dvn, v_);
        }
    }
    // (the rigid motion as it is now, after this substep's forces: only what moves against it is damped)
    glm::vec3 c2(0.0f), vc2(0.0f), L2(0.0f);
    for (size_t i = 0; i < N; ++i) { c2 += m_[i] * x_[i]; vc2 += m_[i] * v_[i]; }
    c2 /= M_; vc2 /= M_;
    for (size_t i = 0; i < N; ++i) L2 += m_[i] * glm::cross(x_[i] - c2, v_[i]);
    const glm::vec3 w2 = Iinv_ * L2;
    const float damp = std::min(1.0f, P_.chassis_damp * h);
    for (size_t i = 0; i < N; ++i) {
        v_[i] += (vc2 + glm::cross(w2, x_[i] - c2) - v_[i]) * damp;
        const float l2 = glm::length2(v_[i]);
        if (l2 > 150.0f * 150.0f) v_[i] *= 150.0f / std::sqrt(l2);
    }
    // SAFETY NET (a second line, after the causes above were removed): the cage's own shaking - what its
    // points move against its rigid motion - is held under the energy of 2.5 m/s for the whole car; more
    // is taken out, not let grow. Counted in watchdog() (tests, VIBE_LOG_CAGE).
    {
        double e_int = 0.0;
        for (size_t i = 0; i < N; ++i) { const glm::vec3 dvv = v_[i] - (vc2 + glm::cross(w2, x_[i] - c2)); e_int += 0.5 * double(m_[i]) * double(glm::dot(dvv, dvv)); }
        const double cap = 0.5 * double(M_) * 2.5 * 2.5;
        if (e_int > cap && blow_t_ <= 0.0f) {      // (not in the moment after a blow: that is the crush that dents it)
            const float s = float(std::sqrt(cap / e_int));
            for (size_t i = 0; i < N; ++i) { const glm::vec3 r = vc2 + glm::cross(w2, x_[i] - c2); v_[i] = r + (v_[i] - r) * s; }
            ++watchdog_;
        }
    }
}

void Car::teleport(const glm::mat4& pose) {
    frame();
    for (size_t i = 0; i < x_.size(); ++i) {
        glm::vec3 local = glm::transpose(R_) * (x_[i] - c_) + c0_;          // (the shape it has now, dents and all)
        if (!finite3(local)) local = x0_[i];
        x_[i] = glm::vec3(pose * glm::vec4(local, 1.0f)) - glm::vec3(pose[3]);
        v_[i] = glm::vec3(0.0f);
    }
    org_ = glm::vec3(pose[3]);
    for (float& s : wspin_) s = 0.0f;
    for (bool& b : held_) b = false;
    for (tyre::State& s : ts_) s = tyre::State{};
    for (float& a : abs_) a = 1.0f;
    std::fill(dig_.begin(), dig_.end(), 0.0f);
    morph_t_ = 0.0f; morph_.clear();         // (a dent still being taken is not carried into the new place: it morphed a reset car back into it)
    q_ = glm::quat_cast(glm::mat3(pose));
    frame();
    wake();
}

void Car::shift(glm::vec3 dd) { org_ += dd; good_[3] += glm::vec4(dd, 0.0f); }

void Car::impulse(glm::vec3 J, glm::vec3 at) {
    frame();
    const glm::vec3 dw = Iinv_ * glm::cross(at - org_ - c_, J);
    for (size_t i = 0; i < x_.size(); ++i) v_[i] += J / M_ + glm::cross(dw, x_[i] - c_);
    wake();
}

void Car::angular_impulse(glm::vec3 L) {
    frame();
    const glm::vec3 dw = Iinv_ * L;
    for (size_t i = 0; i < x_.size(); ++i) v_[i] += glm::cross(dw, x_[i] - c_);
    wake();
}

void Car::set_shape(const std::vector<float>& rest, const std::vector<glm::vec3>& shell) {
    if (rest.size() != rest_.size()) return;
    const std::vector<glm::vec3> local = shell.size() == ns_ ? with_core(shell) : shell;      // (the damage gives the shell's points: the core follows them)
    if (local.size() == x_.size()) {
        frame();
        glm::vec3 c(0.0f);
        std::vector<glm::vec3> nx(x_.size());
        for (size_t i = 0; i < x_.size(); ++i) { nx[i] = c_ + R_ * (local[i] - c0_); c += m_[i] * nx[i]; }
        c /= M_;
        for (size_t i = 0; i < x_.size(); ++i) if (std::isfinite(nx[i].x + nx[i].y + nx[i].z)) x_[i] = nx[i] + (c_ - c);
    }
    // THE BEAMS TAKE THE SHAPE'S OWN LENGTHS, not the damage's yielded rest lengths: those come out of
    // a few dozen relaxation steps with points held still and lengths clamped, and are not one shape
    // the points can take - given to stiff beams they fought each other every substep, and the
    // position-based step turned the fight into motion that grew until the car was thrown off
    // ("harder and harder till it flies away", 2026-11-27). The shape's own lengths always fit.
    (void)rest;
    if (local.size() == x_.size())
        for (size_t b = 0; b < rest_.size(); ++b) {
            const float l = glm::distance(local[P_.beams[b].first], local[P_.beams[b].second]);
            if (std::isfinite(l) && l > 0.01f) rest_[b] = l;
        }
    wake();
}

float Car::max_beam_strain() const {
    float m = 0.0f;
    for (size_t b = 0; b < P_.beams.size(); ++b)
        m = std::max(m, std::abs(glm::distance(x_[P_.beams[b].first], x_[P_.beams[b].second]) - rest_[b]) / rest_[b]);
    return m;
}

bool Car::finite() const {
    for (size_t i = 0; i < x_.size(); ++i) if (!finite3(x_[i]) || !finite3(v_[i])) return false;
    return finite3(c_);
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

// THE CHASSIS' LIVE FLEX, for the drawn body (cube.vert "A DRIVEN CAR'S LIVE FLEX"): in the car's
// rigid frame, each station's roll against how it was built (left to right, sill and roof pairs)
// fitted by a line along the car - the twist, radians per metre - and each station's height
// against how it was built fitted by a parabola - the bend, metres per metre squared - both about
// the centre of mass's z.
void Car::compute_flex() {
    const size_t N = ns_;
    const int S = int(N / 4);
    flex_ = glm::vec4(0.0f, 0.0f, c0_.z, c0_.y);
    if (S < 3) return;
    const glm::mat3 Rt = glm::transpose(R_);
    float sz = 0.0f, st = 0.0f, szz = 0.0f, szt = 0.0f;
    glm::mat3 A(0.0f); glm::vec3 b(0.0f);
    for (int s = 0; s < S; ++s) {
        glm::vec3 l[4], r[4];
        for (int k = 0; k < 4; ++k) { l[k] = Rt * (x_[size_t(4 * s + k)] - c_) + c0_; r[k] = x0_[size_t(4 * s + k)]; }
        const float th = 0.5f * ((std::atan2(l[1].y - l[0].y, l[1].x - l[0].x) - std::atan2(r[1].y - r[0].y, r[1].x - r[0].x)) +
                                 (std::atan2(l[3].y - l[2].y, l[3].x - l[2].x) - std::atan2(r[3].y - r[2].y, r[3].x - r[2].x)));
        float dy = 0.0f, z = 0.0f;
        for (int k = 0; k < 4; ++k) { dy += 0.25f * (l[k].y - r[k].y); z += 0.25f * r[k].z; }
        z -= c0_.z;
        sz += z; st += th; szz += z * z; szt += z * th;
        const glm::vec3 row(1.0f, z, z * z);
        A += glm::mat3(row * row.x, row * row.y, row * row.z);
        b += row * dy;
    }
    const float n = float(S);
    const float den = szz - sz * sz / n;
    const float twist = den > 1e-6f ? (szt - sz * st / n) / den : 0.0f;
    const float detA = glm::determinant(A);
    const float bend = std::abs(detA) > 1e-9f ? (glm::inverse(A) * b).z : 0.0f;
    if (std::isfinite(twist) && std::isfinite(bend)) flex_ = glm::vec4(std::clamp(twist, -0.2f, 0.2f), std::clamp(bend, -0.2f, 0.2f), c0_.z, c0_.y);
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

float Car::energy(bool beams) const {
    double e = 0.0;
    for (size_t i = 0; i < x_.size(); ++i) e += 0.5 * m_[i] * double(glm::dot(v_[i], v_[i])) + m_[i] * grav_ * double(org_.y + x_[i].y);
    for (int w = 0; w < 4; ++w) {
        e += 0.5 * double(Iw_[w] > 0.0f ? Iw_[w] : wI_) * double(wspin_[w]) * double(wspin_[w]);
        { const double c = double(nat_[w] - wheel_[w].len); e += 0.5 * double(kw_[w]) * c * c; }      // (in the air too: a preloaded spring holds its preload)
    }
    for (size_t b = 0; beams && b < P_.beams.size(); ++b) {
        const double dl = double(glm::distance(x_[P_.beams[b].first], x_[P_.beams[b].second]) - rest_[b]);
        e += 0.5 * double(P_.chassis_k) * dl * dl;
    }
    return float(e);
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

bool Car::take_bent(std::vector<glm::vec3>& local, std::vector<float>& rest) {
    if (!bent_ || morph_t_ > 0.0f) return false;      // (not while a dent is being taken: the damage has that shape already)
    bent_ = false;
    const glm::mat3 Rt = glm::transpose(R_);
    local.resize(ns_);
    for (size_t i = 0; i < ns_; ++i) local[i] = Rt * (x_[i] - c_) + c0_;
    rest = rest_;
    return true;
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

bool Car::take_overload(std::vector<float>& per_point, std::vector<glm::vec3>& local, std::vector<float>* per_beam) {
    bool any = false;
    for (float o : over_) any |= o > 0.0f;
    if (!any) return false;
    per_point = over_;
    std::fill(over_.begin(), over_.end(), 0.0f);
    if (per_beam) *per_beam = over_b_;
    std::fill(over_b_.begin(), over_b_.end(), 0.0f);
    const glm::mat3 Rt = glm::transpose(R_);
    local.resize(ns_);
    for (size_t i = 0; i < ns_; ++i) local[i] = Rt * (x_[i] - c_) + c0_;
    return true;
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

// A CORNER AND ITS SHARE OF THE HIDDEN CORE (2026-12-04, round 3): the core is held at a mix of its station's corners,
// so what moves one corner from outside - a contact, a blow - moves the core by the corner's weight in that mix: the
// corner's mass as a push meets it is its own and that share of the core's.
float Car::tied_m(size_t n) const {
    const size_t s = n / 4;
    return (n < ns_ && s < core_w_.size()) ? m_[n] + core_w_[s][int(n % 4)] * m_[ns_ + s] : m_[n];
}
void Car::tie_add(size_t n, glm::vec3 d, std::vector<glm::vec3>& to) const {
    to[n] += d;
    const size_t s = n / 4;
    if (n < ns_ && s < core_w_.size()) to[ns_ + s] += core_w_[s][int(n % 4)] * d;
}

void Car::local_impulse(
glm::vec3 J, glm::vec3 at, float radius) {
    if (!finite3(J) || !finite3(at) || radius <= 0.0f) return;
    const glm::vec3 p = at - org_;
    std::vector<float> w(x_.size(), 0.0f);
    float ws = 0.0f;
    for (size_t i = 0; i < ns_; ++i) {
        const float d = glm::distance(x_[i], p);
        if (d >= radius) continue;
        const float k = 1.0f - d / radius;
        w[i] = k * k * tied_m(i); ws += w[i];
    }
    if (ws <= 0.0f) { impulse(J, at); return; }
    // (a corner moves with its share of the hidden core, as a contact moves it: on the light corner alone the same
    //  blow drove a door in twice as far - 0.84 m against 0.42 m, an equal car at 60 km/h, round 3)
    for (size_t i = 0; i < ns_; ++i) if (w[i] > 0.0f) tie_add(i, J * (w[i] / ws) / tied_m(i), v_);
    blow_t_ = 0.3f;
    wake();
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

void Car::morph_to(const std::vector<glm::vec3>& local, float seconds) {
    if (local.size() != ns_) return;
    morph_ = with_core(local);      // (the shell's shape; the core follows it)
    morph_t_ = std::max(seconds, 1e-3f);
    wake();
}

}  // namespace vibe::cage_car

namespace vibe::cage_car {

// THE CORE'S SHAPE: the shell's points and, after them, each core point at its station's mix of corners.
std::vector<glm::vec3> Car::with_core(const std::vector<glm::vec3>& shell) const {
    std::vector<glm::vec3> o(shell);
    for (size_t s = 0; s < core_w_.size() && shell.size() == ns_; ++s) {
        glm::vec3 p(0.0f);
        for (int k = 0; k < 4; ++k) p += core_w_[s][k] * shell[4 * s + size_t(k)];
        o.push_back(p);
    }
    return o;
}

// THE CORE HELD (a position constraint, solved with the beams): each core point is where its mix of its station's
// four corners says. The correction is shared by the inverse masses, so it moves no centre of mass and adds no
// spin; the core follows a dent of its station and adds nothing that resists one.
void Car::solve_core() {
    for (size_t s = 0; s < core_w_.size(); ++s) {
        const size_t c = ns_ + s, b = 4 * s;
        const glm::vec4 cw = core_w_[s];
        glm::vec3 mix(0.0f);
        float den = im_[c];
        for (int k = 0; k < 4; ++k) { mix += cw[k] * x_[b + size_t(k)]; den += cw[k] * cw[k] * im_[b + size_t(k)]; }
        const glm::vec3 C = x_[c] - mix;
        const glm::vec3 lam = C / std::max(den, 1e-12f);
        x_[c] -= im_[c] * lam;
        for (int k = 0; k < 4; ++k) x_[b + size_t(k)] += cw[k] * im_[b + size_t(k)] * lam;
    }
}

}  // namespace vibe::cage_car
