// The cage-driven car's integrator (src/engine/cage_car.h): it stands, stays whole with stiff beams
// and stiff springs at large steps, survives a hard blow, drives and turns the right way, sleeps.
#include "engine/cage_car.h"
#include "engine/car_damage.h"
#include "engine/traction.h"

#include <catch2/catch_test_macros.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <vector>

using namespace vibe;

namespace {
// A flat floor at y = 0: the body's points that reach under it touch it.
struct Floor : cage_car::World {
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.nodes_world())
            if (x.y < 0.03f) { cage_car::Contact c; c.p = x; c.q = glm::vec3(x.x, 0.0f, x.z); c.n = glm::vec3(0, 1, 0); c.friction = 0.6f; out.push_back(c); }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
        if (dir.y >= -1e-4f || from.y < 0.0f) return false;
        t = from.y / -dir.y; n = glm::vec3(0, 1, 0);
        return t <= len;
    }
};
cage_car::Params params(float chassis_k, float hz, float damping) {
    std::vector<glm::vec3> pts;
    for (int i = 0; i <= 10; ++i) for (int j = 0; j <= 6; ++j) for (int k = 0; k <= 22; ++k)
        if (i == 0 || i == 10 || j == 0 || j == 6 || k == 0 || k == 22)
            pts.push_back({ -0.9f + 0.18f * float(i), 0.2f + 0.2333f * float(j), -2.2f + 0.2f * float(k) });
    const car_damage::Cage cage = car_damage::build_cage(pts.data(), pts.size(), { -0.9f, 0.2f, -2.2f }, { 0.9f, 1.6f, 2.2f });
    cage_car::Params p;
    p.nodes = cage.rest;
    for (const auto& b : cage.beams) p.beams.push_back({ b.a, b.b });
    p.chassis_k = chassis_k;
    auto& d = p.d;
    d.mass = 1400.0f; d.gravity = 14.2f; d.com_height = 0.55f; d.front_weight = 0.52f;
    d.wheel_pos[0] = { -0.8f, 0.35f, -1.4f }; d.wheel_pos[1] = { 0.8f, 0.35f, -1.4f };
    d.wheel_pos[2] = { -0.8f, 0.35f, 1.4f };  d.wheel_pos[3] = { 0.8f, 0.35f, 1.4f };
    d.wheel_radius = 0.35f; d.suspension_rest = 0.30f; d.suspension_travel_up = 0.12f; d.suspension_travel_down = 0.10f;
    d.suspension_hz = hz; d.suspension_damping = damping; d.antiroll = 6000.0f;
    d.engine_torque = 400.0f; d.engine_max_rpm = 6500.0f; d.final_drive = 3.9f;
    d.bump_stop = 1.0f;
    return p;
}
float run(cage_car::Car& car, Floor& f, float seconds, float dt) {
    float worst = 0.0f;
    for (float t = 0.0f; t < seconds; t += dt) { car.step(dt, f); worst = std::max(worst, car.max_beam_strain()); }
    return worst;
}
}  // namespace

TEST_CASE("the cage car stands on its four wheels", "[cage_car]") {
    Floor f;
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::mat4(1.0f));
    const float strain = run(car, f, 3.0f, 1.0f / 120.0f);
    REQUIRE(car.finite());
    for (int w = 0; w < 4; ++w) CHECK((car.wheel(w).contact || car.asleep()));
    CHECK(glm::length(car.velocity()) < 0.08f);
    CHECK(std::abs(car.pose()[3].y) < 0.12f);              // (stands about where it was built to)
    CHECK(car.rotation()[1].y > 0.995f);                    // level
    CHECK(strain < 0.01f);
}

TEST_CASE("stiff beams and stiff springs stay whole at large steps", "[cage_car]") {
    for (float dt : { 1.0f / 30.0f, 1.0f / 15.0f }) {
        Floor f;
        cage_car::Car car;
        car.init(params(1.0e10f, 3.2f, 0.75f), glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.3f, 0.0f)));
        car.input(0.0f, 0.0f, 0.0f, 1.0f, 0.0f);             // (parked: the handbrake on)
        const float strain = run(car, f, 4.0f, dt);
        REQUIRE(car.finite());
        CHECK(strain < 0.02f);
        CHECK(glm::length(car.velocity()) < 0.1f);
        CHECK(std::abs(car.pose()[3].y) < 0.15f);
    }
}

TEST_CASE("a hard blow: dropped and slammed into the ground at 25 m/s, spinning", "[cage_car]") {
    Floor f;
    cage_car::Car car;
    const glm::mat4 tilt = glm::rotate(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 4.0f, 0.0f)), 0.7f, glm::normalize(glm::vec3(1.0f, 0.0f, 0.3f)));
    car.init(params(3.0e7f, 1.6f, 0.5f), tilt);
    car.impulse(glm::vec3(0.0f, -25.0f * 1400.0f, 0.0f), car.com());
    car.angular_impulse(glm::vec3(4000.0f, 2000.0f, 0.0f));
    car.input(0.0f, 0.0f, 0.3f, 1.0f, 0.0f);
    float worst = 0.0f, lowest = 1e9f;
    for (int i = 0; i < 960; ++i) {
        car.step(1.0f / 120.0f, f);
        worst = std::max(worst, car.max_beam_strain());
        for (const glm::vec3& x : car.nodes_world()) lowest = std::min(lowest, x.y);
        REQUIRE(car.finite());
    }
    CHECK(worst < 0.25f);                                   // (squeezed, not torn apart)
    CHECK(lowest > -0.5f);                                  // (it does not go through the floor)
    CHECK(car.com().y < 2.0f);                              // (it came down)
    CHECK(glm::length(car.velocity()) < 1.0f);              // (and lies still at the end)
}

TEST_CASE("the cage car drives forward and turns the way it is steered", "[cage_car]") {
    Floor f;
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::mat4(1.0f));
    run(car, f, 1.0f, 1.0f / 120.0f);
    car.input(1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    run(car, f, 3.0f, 1.0f / 120.0f);
    const glm::vec3 fwd = -car.rotation()[2];
    CHECK(glm::dot(car.velocity(), fwd) > 5.0f);           // forward is -z
    CHECK(car.gear() >= 1);
    car.input(0.4f, 1.0f, 0.0f, 0.0f, 0.4f);
    run(car, f, 1.0f, 1.0f / 120.0f);
    CHECK(car.angular_velocity().y < -0.05f);               // steered right: turning clockwise seen from above
    REQUIRE(car.finite());
    // the brakes stop it
    car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    run(car, f, 4.0f, 1.0f / 120.0f);
    CHECK(glm::length(car.velocity()) < 0.5f);
}

TEST_CASE("a cage car left standing goes to sleep and wakes when driven", "[cage_car]") {
    Floor f;
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::mat4(1.0f));
    car.input(0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    run(car, f, 5.0f, 1.0f / 120.0f);
    CHECK(car.asleep());
    car.input(1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(!car.asleep());
}

TEST_CASE("the cage car drives as well 2 km from the origin (floats there hold a tenth of a millimetre)", "[cage_car]") {
    struct FarFloor : Floor {
        void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override { Floor::collide(car, out); }
    } f;
    cage_car::Car car;
    car.init(params(6.0e6f, 1.25f, 0.4f), glm::translate(glm::mat4(1.0f), glm::vec3(1700.0f, 0.0f, 930.0f)));
    run(car, f, 1.0f, 1.0f / 120.0f);
    car.input(0.6f, 0.0f, 0.0f, 0.0f, 0.6f);
    run(car, f, 3.0f, 1.0f / 120.0f);
    CHECK(glm::length(car.velocity()) > 5.0f);
    CHECK(std::abs(car.pose()[3].y) < 0.15f);
}

TEST_CASE("a cage car put deep into the ground comes out of it, it is not fired out", "[cage_car]") {
    Floor f;
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.35f, 0.0f)));
    car.input(0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    float fastest = 0.0f;
    for (int i = 0; i < 360; ++i) { car.step(1.0f / 120.0f, f); fastest = std::max(fastest, glm::length(car.velocity())); }
    REQUIRE(car.finite());
    CHECK(fastest < 8.0f);                                  // (a hard landing's jump, not a launch: 43 m/s before the limits)
    CHECK(car.pose()[3].y > -0.15f);
}

// A SLOPE (2026-12-04, "make cars better handlable on steep slopes. they dont want to go up"): a plane that rises
// toward -z (the way a car faces) at `deg` degrees.
namespace {
struct Slope : cage_car::World {
    glm::vec3 n{ 0.0f, 1.0f, 0.0f };
    explicit Slope(float deg) { const float a = glm::radians(deg); n = glm::vec3(0.0f, std::cos(a), std::sin(a)); }
    void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
        for (const glm::vec3& x : car.nodes_world()) {
            const float h = glm::dot(x, n);
            if (h < 0.03f) { cage_car::Contact c; c.p = x; c.q = x - n * h; c.n = n; c.friction = 0.6f; out.push_back(c); }
        }
    }
    bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& nn) override {
        const float dn = glm::dot(dir, n), h = glm::dot(from, n);
        if (dn >= -1e-4f || h < 0.0f) return false;
        t = h / -dn; nn = n;
        return t <= len;
    }
};
// metres gained along the slope (uphill +) in `seconds` at full throttle from rest
float climb(float deg, float front_drive, float seconds) {
    Slope f(deg);
    cage_car::Car car;
    cage_car::Params p = params(3.0e7f, 1.6f, 0.5f);
    p.d.front_drive = front_drive;
    const glm::mat4 pose = glm::rotate(glm::mat4(1.0f), glm::radians(deg), glm::vec3(1.0f, 0.0f, 0.0f));
    car.init(p, pose);
    const float dt = 1.0f / 120.0f;
    car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    for (float t = 0.0f; t < 1.5f; t += dt) car.step(dt, f);
    const glm::vec3 up_hill(0.0f, std::sin(glm::radians(deg)), -std::cos(glm::radians(deg)));
    const glm::vec3 p0(car.pose()[3]);
    car.input(1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    for (float t = 0.0f; t < seconds; t += dt) car.step(dt, f);
    REQUIRE(car.finite());
    return glm::dot(glm::vec3(car.pose()[3]) - p0, up_hill);
}
}  // namespace

TEST_CASE("a rear-driven car climbs 23 degrees, a four-wheel-driven one 33; held on the brake it stays", "[cage_car][slope]") {
    // (with the whole 14.2 m/s2 pulling it back - as before 2026-12-04 - the rear-driven one spins its wheels and
    //  slides back down even at 20 degrees: -3.8 m in 4 s, measured with VIBE_OLD_SLOPE=1; no traction control here)
    CHECK(climb(20.0f, 0.0f, 4.0f) > 8.0f);
    CHECK(climb(23.0f, 0.0f, 4.0f) > 3.0f);
    CHECK(climb(33.0f, 0.5f, 4.0f) > 2.5f);
    // the brake holds it on 30 degrees
    Slope f(30.0f);
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    car.input(0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    for (int i = 0; i < 180; ++i) car.step(1.0f / 120.0f, f);
    const glm::vec3 p0(car.pose()[3]);
    for (int i = 0; i < 360; ++i) car.step(1.0f / 120.0f, f);
    CHECK(glm::distance(glm::vec3(car.pose()[3]), p0) < 0.15f);
}

// (2026-12-05 review: at a change up the clutch is out and the drivetrain keeps 1/2 I w^2 - a driven wheel's spin jumps
//  x2.5 - 4 for the change. The traction control read that as wheelspin and cut the throttle to 40 % after every change.)
TEST_CASE("traction control: a change of gear is no wheelspin - the control holds through it", "[cage_car][traction]") {
    Floor f;
    cage_car::Car car;
    car.init(params(3.0e7f, 1.6f, 0.5f), glm::mat4(1.0f));
    run(car, f, 1.0f, 1.0f / 120.0f);
    car.input(1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    const float dt = 1.0f / 120.0f, R = 0.35f;
    float tc_held = 1.0f, tc_raw = 1.0f, low_held = 1.0f, low_raw = 1.0f, slip_shift = 0.0f, slip_else = 0.0f;
    int changes = 0, gear = car.gear(), shifting_steps = 0;
    for (float t = 0.0f; t < 14.0f; t += dt) {
        car.step(dt, f);
        if (car.gear() > gear) ++changes;
        gear = car.gear();
        const glm::vec3 fwd = -car.rotation()[2];
        const float v = glm::dot(car.velocity(), fwd);
        if (v < 4.0f) continue;                                         // (as jeep.cpp: from a standstill the wheels may spin)
        float slip = 0.0f;
        for (int w = 0; w < 4; ++w) if (car.wheel(w).contact) slip = std::max(slip, traction::spin_slip(car.wheel(w).spin, R, v));
        (car.shifting() ? slip_shift : slip_else) = std::max(car.shifting() ? slip_shift : slip_else, slip);
        shifting_steps += car.shifting() ? 1 : 0;
        const float cut = traction::cut_for(slip, 0.22f, 2.2f, 0.40f);
        const float held = traction::hold_through_shift(cut, tc_held, car.shifting());
        tc_held += (held - tc_held) * std::min(1.0f, dt * (held < tc_held ? 30.0f : 6.0f));
        tc_raw += (cut - tc_raw) * std::min(1.0f, dt * (cut < tc_raw ? 30.0f : 6.0f));
        low_held = std::min(low_held, tc_held); low_raw = std::min(low_raw, tc_raw);
    }
    INFO("changes up " << changes << ", steps in a change " << shifting_steps << ", spin slip in a change " << slip_shift << ", else " << slip_else
         << "; the control's least share: held " << low_held << ", read through the change " << low_raw);
    REQUIRE(changes >= 2);
    REQUIRE(shifting_steps > 0);
    // (2026-12-05: 3 changes up; spin slip 3.07 in a change, 0.02 else; least share held 1.00, read through 0.42)
    CHECK(slip_else < 0.3f);         // on a dry road at full throttle the wheels do not spin between changes
    CHECK(low_held > 0.95f);         // held: no change of gear cuts the throttle
    CHECK(low_raw < 0.8f);           // what the hold is for: read through, the change looks like wheelspin
}
