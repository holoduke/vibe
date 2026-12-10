// Remote players: the replicated state, its wire form, buffering under bad network conditions,
// event handling, and the pose an observer reconstructs from it - the same code the game runs
// (net_state.h, net_anim.h, CharacterAnimator), with the network replaced by a model of one
// (latency, jitter, loss, duplication, reordering, stalls).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/net/net_anim.h"
#include "fixtures.h"

#include <functional>
#include <limits>
#include <random>

using namespace vibe;
using namespace vibe::anim;
using namespace vibe::net;
using Catch::Matchers::WithinAbs;

namespace {

constexpr float kPi_ = 3.14159265f;
float flat_ground(void*, float, float) { return 0.0f; }

// The sending player: the real controller, driven by a script.
struct Sender {
    game::Player p;
    std::vector<collision::AABB> world{ { glm::vec3(-4000.0f, -1.0f, -4000.0f), glm::vec3(4000.0f, 0.0f, 4000.0f) } };
    game::PlayerInput pin;
    uint16_t shots = 0;
    bool reloading = false, torch = false, teleport = false;
    uint8_t weapon = 0;
    int jumps = 0;
    bool was_ground = true;
    Sender() { p.position = glm::vec3(0.0f, 0.9f, 0.0f); p.on_ground = true; }
    void tick(float dt) {
        game::update_player(p, pin, world, dt);
        if (was_ground && !p.on_ground) ++jumps;
        was_ground = p.on_ground;
    }
    PlayerState state() const {
        PlayerState s;
        s.px = p.position.x; s.py = p.position.y; s.pz = p.position.z;
        s.vx = p.velocity.x; s.vy = p.velocity.y; s.vz = p.velocity.z;
        s.yaw = p.yaw; s.pitch = p.pitch; s.crouch = p.crouch_factor;
        s.flags = uint8_t((p.on_ground ? kFlagGround : 0) | (torch ? kFlagTorch : 0) | (reloading ? kFlagReload : 0) | (teleport ? kFlagTeleport : 0) | kFlagAim);     // (aiming: the weapon is on the view)
        s.weapon = weapon;
        s.move = move_bits(pin);
        s.shot_seq = shots;
        return s;
    }
};

struct LinkParams { float latency_ms = 0, jitter_ms = 0, loss = 0, duplicate = 0; };

struct Packet { float arrive; uint32_t t; PackedState s; };

struct Result {
    int   frames = 0, invalid = 0, extrapolated = 0, teleports = 0;
    float worst_step = 0.0f;          // metres the shown position moved in one frame beyond what its speed explains
    float worst_aim = 0.0f;           // radians between the shown muzzle direction and the sender's aim at that moment
    float worst_hand = 0.0f;
    int   recoils = 0, flights = 0;
    uint32_t dropped = 0;
    float delay_ms = 0.0f;
    std::string end_clip;
};

using SendScript = std::function<void(float t, Sender& s)>;

// Sender at 120 Hz, states at 30 Hz through the link, an observer at 60 fps.
Result observe(const fx::SetFixture& f, const LinkParams& link, float seconds, const SendScript& script, unsigned seed = 1,
               float stall_from = -1.0f, float stall_to = -1.0f) {
    Result r;
    Sender snd;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u01(0.0f, 1.0f);
    std::vector<Packet> wire;
    SnapBuffer buf;
    CharacterAnimator anim(f.set);
    // what the sender really did, for comparison: (time ms, yaw, pitch)
    struct Truth { float t, yaw, pitch; };
    std::vector<Truth> truth;
    const float tick = 1.0f / 120.0f, frame = 1.0f / 60.0f, send_every = 1.0f / 30.0f;
    float next_send = 0.0f, sim_t = 0.0f;
    glm::vec3 last_pos(0.0f);
    bool have_last = false, was_recoil = false, was_reloading = false;
    uint32_t reload_seq = 0;
    const Rig& rig = f.set.runtime->rig();
    for (float now = 0.0f; now < seconds; now += frame) {
        while (sim_t < now) {
            script(sim_t, snd);
            snd.tick(tick);
            sim_t += tick;
            truth.push_back({ sim_t * 1000.0f, snd.p.yaw, snd.p.pitch });
            if (sim_t >= next_send) {
                next_send += send_every;
                const bool stalled = sim_t >= stall_from && sim_t < stall_to;
                const int copies = (u01(rng) < link.loss || stalled) ? 0 : (u01(rng) < link.duplicate ? 2 : 1);
                for (int c = 0; c < copies; ++c)
                    wire.push_back({ sim_t * 1000.0f + link.latency_ms + u01(rng) * link.jitter_ms, uint32_t(sim_t * 1000.0f), pack_state(snd.state()) });
                snd.teleport = false;
            }
        }
        const uint32_t now_ms = uint32_t(now * 1000.0f);
        for (size_t i = 0; i < wire.size();) {                     // deliver in arrival order (the vector is not sorted: reordering)
            if (wire[i].arrive <= now * 1000.0f) { buf.add(wire[i].t, unpack_state(wire[i].s), now_ms); wire.erase(wire.begin() + ptrdiff_t(i)); }
            else ++i;
        }
        const uint32_t delay = buf.delay_ms();
        const uint32_t rt = now_ms > delay ? now_ms - delay : 0u;
        const SnapBuffer::Sample smp = buf.sample(rt);
        if (!smp.valid) continue;
        ++r.frames;
        r.extrapolated += smp.extrapolated;
        r.teleports += smp.teleported;
        CharacterAnimationInput in;
        const RemoteFrame rf = remote_animation_input(smp.s, in);
        in.dt = frame;
        in.ground_height = flat_ground;
        if (in.reloading && !was_reloading) ++reload_seq;
        was_reloading = in.reloading;
        in.reload_seq = reload_seq;
        in.teleported = smp.teleported || !have_last;
        anim.update(in);
        if (!pose_is_valid(anim.model()) || anim.debug().invalid_poses) ++r.invalid;
        // smoothness of the shown position
        const glm::vec3 pos(smp.s.px, smp.s.py, smp.s.pz);
        if (have_last && !smp.teleported) {
            const float sp = glm::length(glm::vec3(smp.s.vx, smp.s.vy, smp.s.vz));
            r.worst_step = std::max(r.worst_step, glm::length(pos - last_pos) - (sp + 4.0f) * frame * 1.5f);
        }
        last_pos = pos;
        have_last = true;
        // the weapon on the sender's aim at the moment shown
        if (!smp.extrapolated && !truth.empty() && in.held == HeldItem::Rifle) {
            size_t k = 0;
            while (k + 1 < truth.size() && truth[k + 1].t <= float(rt)) ++k;
            const Truth& tr = truth[k];
            const glm::vec3 aim(std::sin(tr.yaw) * std::cos(tr.pitch), std::sin(tr.pitch), -std::cos(tr.yaw) * std::cos(tr.pitch));
            const glm::vec3 shown = glm::normalize(glm::mat3(rf.model) * anim.muzzle_direction());      // (the model matrix carries the body's scale: net_anim.h player_body_frame)
            r.worst_aim = std::max(r.worst_aim, std::acos(std::clamp(glm::dot(aim, shown), -1.0f, 1.0f)));
            for (int side = 0; side < 2; ++side) {
                const int hd = rig[side == 0 ? Role::LeftHand : Role::RightHand], fa = rig[side == 0 ? Role::LeftForeArm : Role::RightForeArm],
                          ua = rig[side == 0 ? Role::LeftArm : Role::RightArm];
                const glm::vec3 ph(anim.model()[size_t(hd)][3]), pf(anim.model()[size_t(fa)][3]), pu(anim.model()[size_t(ua)][3]);
                const float reach = glm::length(pf - pu) + glm::length(ph - pf);
                if (glm::length(anim.debug().hand_target[side] - pu) <= reach * 0.98f)
                    r.worst_hand = std::max(r.worst_hand, glm::length(ph - anim.debug().hand_target[side]));
            }
        }
        const bool recoil = anim.debug().recoil > 0.0f;
        // (a new kick while the last is still running restarts it: count rises of the curve's start)
        if (recoil && (!was_recoil || anim.debug().recoil < 0.2f) && !was_recoil) ++r.recoils;
        was_recoil = recoil;
    }
    r.flights = int(anim.debug().flights);
    r.dropped = buf.dropped;
    r.delay_ms = float(buf.delay_ms());
    r.end_clip = anim.debug().clip >= 0 ? f.asset.clips[size_t(anim.debug().clip)].name : "none";
    return r;
}

// Sprint, a long jump with a 180 degree turn in the air, shots, landing, another jump at once,
// then strafing while looking 90 and 180 degrees away from the travel direction.
void combat_script(float t, Sender& s) {
    s.pin = game::PlayerInput{};
    if (t < 3.0f) {
        s.pin.fwd = true; s.pin.sprint = true;
        s.pin.jump = (t > 1.0f && t < 1.1f) || (t > 1.75f && t < 1.85f);
        if (t > 1.3f && t < 1.5f) s.p.yaw = kPi_ * (t - 1.3f) / 0.2f;          // half a turn in 0.2 s, in the air
        if (t > 1.4f && t < 2.6f) s.shots = uint16_t(1 + int((t - 1.4f) * 5.0f));   // five shots a second
    } else if (t < 5.0f) {
        s.pin.right = true;                                                  // strafing, the view 90 degrees off the path
        s.p.pitch = 0.5f * std::sin(t * 2.0f);
    } else if (t < 6.5f) {
        s.pin.back = true;                                                   // running one way, looking the other
    }
}

}  // namespace

TEST_CASE("net: wire form of a player state", "[net]") {
    CHECK(sizeof(PackedState) == 45);      // (protocol 16: the lean byte; 37: the key of the car ridden in; 48: the body; 53: the seat)
    std::mt19937 rng(5);
    std::uniform_real_distribution<float> ang(-20.0f, 20.0f), pit(-1.55f, 1.55f), pos(-90000.0f, 90000.0f), vel(-2000.0f, 2000.0f);
    float worst_yaw = 0.0f, worst_pitch = 0.0f;
    for (int i = 0; i < 5000; ++i) {
        PlayerState s;
        s.px = pos(rng); s.py = pos(rng); s.pz = pos(rng); s.vx = vel(rng); s.vy = vel(rng); s.vz = vel(rng);
        s.yaw = ang(rng); s.pitch = pit(rng); s.crouch = float(i % 11) / 10.0f;
        s.flags = uint8_t(i); s.health = uint8_t(i % 101); s.weapon = uint8_t(i % 2); s.move = uint8_t(i * 7); s.shot_seq = uint16_t(i * 13);
        const PlayerState o = unpack_state(pack_state(s));
        REQUIRE(o.px == s.px); REQUIRE(o.py == s.py); REQUIRE(o.pz == s.pz);         // positions and velocities are exact
        REQUIRE(o.vx == s.vx); REQUIRE(o.vy == s.vy); REQUIRE(o.vz == s.vz);
        REQUIRE(o.flags == s.flags); REQUIRE(o.health == s.health); REQUIRE(o.weapon == s.weapon);
        REQUIRE(o.move == s.move); REQUIRE(o.shot_seq == s.shot_seq);
        worst_yaw = std::max(worst_yaw, std::abs(wrap_angle(o.yaw - s.yaw)));
        worst_pitch = std::max(worst_pitch, std::abs(o.pitch - s.pitch));
        REQUIRE(std::abs(o.crouch - s.crouch) <= 0.5f / 255.0f + 1e-6f);
    }
    // Aim precision: half a quantisation step. At the muzzle (0.72 m from the eye) that is
    // under a twentieth of a millimetre; at 100 m, under 5 mm.
    CHECK(worst_yaw <= 6.2831853f / 65536.0f * 0.5f + 1e-6f);
    CHECK(worst_pitch <= 1.5707963f / 32767.0f * 0.5f + 1e-6f);
    CHECK(worst_yaw * 0.72f < 0.00005f);
    CHECK(worst_yaw * 100.0f < 0.005f);
    // looking straight up / down and angles past a full turn survive
    PlayerState s;
    s.pitch = 1.5607963f; s.yaw = -7.0f * 6.2831853f + 0.3f;
    const PlayerState o = unpack_state(pack_state(s));
    CHECK_THAT(o.pitch, WithinAbs(s.pitch, 1e-4));
    CHECK_THAT(wrap_angle(o.yaw - 0.3f), WithinAbs(0.0f, 1e-4));
}

TEST_CASE("net: states that are not sane never enter the buffer", "[net]") {
    SnapBuffer b;
    PlayerState s;
    CHECK(b.add(100, s, 100));
    PlayerState bad = s;
    bad.px = std::nanf("");
    CHECK_FALSE(b.add(200, bad, 200));
    bad = s; bad.vy = INFINITY;
    CHECK_FALSE(b.add(200, bad, 200));
    bad = s; bad.pz = 1e9f;
    CHECK_FALSE(b.add(200, bad, 200));
    bad = s; bad.health = 200;
    CHECK_FALSE(b.add(200, bad, 200));
    CHECK(b.snaps.size() == 1);
    CHECK(b.dropped == 4);
    CHECK_FALSE(b.add(100, s, 300));           // duplicate
    CHECK_FALSE(b.add(60, s, 300));            // out of order
    CHECK(b.add(133, s, 300));
    CHECK(b.add(5, s, 100000 + 300) == false); // (still in the past of this clock)
    for (uint32_t i = 0; i < 200; ++i) b.add(200 + i * 33, s, 200 + i * 33);
    CHECK(b.snaps.size() <= 64);
}

TEST_CASE("net: events that are not sane are dropped", "[net]") {
    Event ok{};
    ok.kind = Event::Fire; ok.b[2] = -1.0f;
    CHECK(event_is_sane(ok));
    Event e = ok; e.b[2] = 0.0f;                       CHECK_FALSE(event_is_sane(e));     // (no direction)
    e = ok; e.a[0] = std::nanf("");                    CHECK_FALSE(event_is_sane(e));
    e = ok; e.b[1] = 1e30f;                            CHECK_FALSE(event_is_sane(e));
    e = ok; e.kind = 0;                                CHECK_FALSE(event_is_sane(e));
    e = ok; e.kind = 200;                              CHECK_FALSE(event_is_sane(e));
    Event h{}; h.kind = Event::Hit; h.v = 10.0f;       CHECK(event_is_sane(h));
    h.v = std::nanf("");                               CHECK_FALSE(event_is_sane(h));     // (health NaN: never hurt again)
    h.v = -10.0f;                                      CHECK_FALSE(event_is_sane(h));     // (heals)
    h.v = 1000.0f;                                     CHECK_FALSE(event_is_sane(h));     // (kills at any range)
    h.v = 0.0f;                                        CHECK_FALSE(event_is_sane(h));
}

TEST_CASE("net: sampling - interpolation, bounded extrapolation, teleports", "[net]") {
    SnapBuffer b;
    PlayerState a, c;
    a.px = 0.0f; a.vx = 6.0f; a.yaw = 6.2f; a.shot_seq = 3;
    c.px = 0.2f; c.vx = 6.0f; c.yaw = 0.1f; c.shot_seq = 4; c.flags = kFlagGround;
    b.add(1000, a, 1000);
    b.add(1033, c, 1033);
    SnapBuffer::Sample s = b.sample(1016);
    CHECK_FALSE(s.extrapolated);
    CHECK_THAT(s.s.px, WithinAbs(0.097f, 0.01));
    CHECK(std::abs(wrap_angle(s.s.yaw - 6.2f)) < 0.2f);            // the short way round through 2 pi
    CHECK(s.s.shot_seq == 4);                                       // a shot between two states is not lost
    CHECK(b.sample(900).s.px == 0.0f);
    // past the newest state: along the velocity, for a quarter second at most, then standing
    s = b.sample(1133);
    CHECK(s.extrapolated);
    CHECK_THAT(s.s.px, WithinAbs(0.2f + 6.0f * 0.1f, 1e-3));
    s = b.sample(1033 + 5000);
    CHECK_THAT(s.s.px, WithinAbs(0.2f + 6.0f * 0.25f, 1e-3));
    CHECK(s.s.vx == 0.0f);
    CHECK(s.s.move == 0);
    // a respawn: no slide across the map, and it is said
    PlayerState far = c;
    far.px = 300.0f;
    b.add(1066, far, 1066);
    s = b.sample(1050);
    CHECK(s.teleported);
    CHECK(s.s.px == 300.0f);
    // fast flight is movement, not a teleport
    SnapBuffer fl;
    PlayerState f0, f1;
    f0.vx = f1.vx = 2000.0f; f1.px = 66.0f;
    fl.add(0, f0, 0); fl.add(33, f1, 33);
    CHECK_FALSE(fl.sample(16).teleported);
    // the flag alone says so too
    SnapBuffer tf;
    PlayerState t0, t1;
    t1.px = 2.0f; t1.flags = kFlagTeleport;
    tf.add(0, t0, 0); tf.add(33, t1, 33);
    CHECK(tf.sample(16).teleported);
    // a restarted clock (new host) starts the buffer again
    CHECK(b.add(100000, a, 100000));
    CHECK(b.add(10, a, 10));
    CHECK(b.snaps.size() == 1);
}

TEST_CASE("net: the interpolation delay follows the link", "[net]") {
    SnapBuffer b;
    PlayerState s;
    for (uint32_t i = 0; i < 60; ++i) b.add(i * 33, s, i * 33 + 5);
    CHECK(b.delay_ms() == kInterpDelayMs);                          // a LAN: the minimum
    for (uint32_t i = 60; i < 120; ++i) b.add(i * 33, s, i * 33 + 200);
    CHECK(b.delay_ms() >= 250);                                     // a 200 ms link: behind it
    CHECK(b.delay_ms() <= kMaxInterpDelayMs);
    for (uint32_t i = 120; i < 2000; ++i) b.add(i * 33, s, i * 33 + 5);
    CHECK(b.delay_ms() < 130);                                      // and back, slowly
    b.add(2000 * 33, s, 2000 * 33 + 100000);
    CHECK(b.delay_ms() == kMaxInterpDelayMs);                       // never further back than the cap
}

TEST_CASE("net: events - duplicates dropped, order kept, shots wait for the picture", "[net]") {
    EventGate g;
    std::vector<Event> out;
    auto fire = [](uint32_t from, uint16_t seq, uint32_t t) { Event e{}; e.kind = Event::Fire; e.from = from; e.seq = seq; e.t = t; return e; };
    const auto rt = [](uint32_t now) { return [now](uint32_t) { return now; }; };
    CHECK(g.push(fire(7, 1, 1000)));
    CHECK(g.push(fire(7, 2, 1100)));
    CHECK_FALSE(g.push(fire(7, 2, 1100)));       // duplicate
    CHECK_FALSE(g.push(fire(7, 1, 1000)));       // stale repeat
    CHECK(g.push(fire(9, 1, 1050)));             // another sender has its own numbering
    CHECK(g.duplicates == 2);
    g.release(rt(990), out);
    CHECK(out.empty());                           // the picture has not reached any of them
    g.release(rt(1060), out);
    REQUIRE(out.size() == 2);
    CHECK(out[0].from == 7); CHECK(out[0].seq == 1);
    CHECK(out[1].from == 9);
    g.release(rt(1100), out);
    REQUIRE(out.size() == 3);
    CHECK(out[2].seq == 2);
    CHECK(g.waiting() == 0);
    // hits and deaths are gameplay: never held back
    Event h{}; h.kind = Event::Hit; h.from = 7; h.to = 9; h.t = 99999;
    Event d{}; d.kind = Event::Death; d.from = 9; d.t = 99999;
    g.push(h); g.push(d);
    out.clear();
    g.release(rt(0), out);
    CHECK(out.size() == 2);
    // clocks that disagree wildly do not hold a shot for ever
    CHECK(g.push(fire(7, 3, 50000)));
    out.clear();
    g.release(rt(1200), out);
    CHECK(out.size() == 1);
    // the sequence number wraps
    CHECK(g.push(fire(7, 30000, 1900)));
    CHECK(g.push(fire(7, 60000, 1950)));
    CHECK(g.push(fire(7, 65535, 2000)));
    CHECK(g.push(fire(7, 0, 2010)));
    CHECK(g.push(fire(7, 1, 2020)));
    CHECK_FALSE(g.push(fire(7, 65535, 2000)));
    // per-sender picture time: a slow sender's shots wait longer
    EventGate g2;
    g2.push(fire(1, 1, 1000)); g2.push(fire(2, 1, 1000));
    out.clear();
    g2.release([](uint32_t from) { return from == 1 ? 1000u : 800u; }, out);
    REQUIRE(out.size() == 1);
    CHECK(out[0].from == 1);
    // someone who left and comes back starts numbering again
    g.forget(7);
    CHECK(g.push(fire(7, 1, 3000)));
}

TEST_CASE("net: an observer sees the full body, on the aim, through the whole fight", "[net][animator]") {
    fx::SetFixture f;
    const Result r = observe(f, LinkParams{ 5.0f, 3.0f, 0.0f, 0.0f }, 7.5f, combat_script);
    INFO("aim " << r.worst_aim << " rad, hand " << r.worst_hand << " m, step " << r.worst_step << " m, recoils " << r.recoils
         << ", flights " << r.flights << ", delay " << r.delay_ms << " ms");
    CHECK(r.frames > 400);
    CHECK(r.invalid == 0);
    CHECK(r.worst_hand < 0.02f);
    // The weapon follows the replicated aim: off by the recoil climb plus how far the aim moves
    // between two states (the half turn in the air is 15.7 rad/s; elsewhere under a degree).
    CHECK(r.worst_aim < 0.6f);
    CHECK(r.worst_step <= 0.0f);                  // the shown position never jumps
    CHECK(r.flights == 2);                        // both jumps seen as flights
    CHECK(r.recoils >= 5);                        // the shots kicked (6 fired; two close together may merge)
    CHECK(r.end_clip == "idle");
}

TEST_CASE("net: the aim is exact when it is steady or turns slowly", "[net][animator]") {
    fx::SetFixture f;
    const Result r = observe(f, LinkParams{ 20.0f, 10.0f, 0.0f, 0.0f }, 5.0f, [](float t, Sender& s) {
        s.pin = game::PlayerInput{};
        s.pin.right = true;
        s.p.yaw = 1.0f + 0.5f * std::sin(t * 1.5f);            // up to 0.75 rad/s
        s.p.pitch = 0.6f * std::sin(t * 1.1f);
    });
    INFO("aim " << r.worst_aim << " rad");
    CHECK(r.invalid == 0);
    CHECK(r.worst_aim < 0.02f);                   // about a degree, at the muzzle 1.4 cm
    CHECK(r.worst_hand < 0.02f);
}

TEST_CASE("net: latency, jitter, loss, duplication and reordering", "[net][animator]") {
    fx::SetFixture f;
    for (float latency : { 0.0f, 50.0f, 100.0f, 200.0f }) {
        for (float loss : { 0.0f, 0.02f, 0.05f, 0.10f }) {
            LinkParams link{ latency, 0.4f * latency + 10.0f, loss, 0.03f };
            const Result r = observe(f, link, 7.5f, combat_script, unsigned(latency) * 7u + unsigned(loss * 100.0f) + 1u);
            INFO("latency " << latency << " ms, loss " << loss * 100.0f << "%: delay " << r.delay_ms << " ms, extrapolated frames "
                 << r.extrapolated << "/" << r.frames << ", step " << r.worst_step << " m, flights " << r.flights << ", recoils " << r.recoils
                 << ", dropped " << r.dropped);
            CHECK(r.invalid == 0);
            CHECK(r.worst_hand < 0.02f);
            CHECK(r.dropped > 0);                         // duplicates and late packets were thrown away, not played
            CHECK(r.flights >= 1);                        // (a short second hop can fall between lost states at 10 % loss)
            CHECK(r.flights <= 2);
            CHECK(r.recoils >= 4);                        // shots are seen through the shot counter even when states are lost
            CHECK(r.end_clip == "idle");
            // the picture stays behind the data: hardly ever guessed, and never far
            CHECK(r.extrapolated * 5 < r.frames);
            CHECK(r.worst_step < 0.5f);
            CHECK(r.delay_ms >= latency);
        }
    }
}

TEST_CASE("net: a stall, then recovery", "[net][animator]") {
    fx::SetFixture f;
    const Result r = observe(f, LinkParams{ 30.0f, 10.0f, 0.0f, 0.0f }, 7.5f, combat_script, 3, 3.5f, 4.7f);      // 1.2 s without a packet
    INFO("extrapolated " << r.extrapolated << ", step " << r.worst_step);
    CHECK(r.invalid == 0);
    CHECK(r.extrapolated > 30);
    // while nothing arrives the player runs on for a quarter second and stands; when data returns it
    // catches up over the following states (strafing at 8 m/s for a second is 8 m: under the
    // teleport threshold, so it is a fast slide of one interpolation interval, not a snap of the pose)
    CHECK(r.worst_hand < 0.02f);
    CHECK(r.end_clip == "idle");
}

TEST_CASE("net: respawn, late join, weapon switch and reload as seen by an observer", "[net][animator]") {
    fx::SetFixture f;
    // respawn far away at t = 2
    Result r = observe(f, LinkParams{ 10.0f, 5.0f, 0.02f, 0.0f }, 4.0f, [](float t, Sender& s) {
        s.pin = game::PlayerInput{};
        s.pin.fwd = true;
        static bool done = false;
        if (t < 0.1f) done = false;
        if (t >= 2.0f && !done) { done = true; s.p.position = glm::vec3(500.0f, 0.9f, -300.0f); s.p.velocity = glm::vec3(0.0f); s.teleport = true; }
    });
    CHECK(r.invalid == 0);
    CHECK(r.teleports >= 1);
    CHECK(r.worst_step <= 0.0f);                  // the jump itself is flagged, nothing else jumps
    // late join: the first thing ever seen of them is the middle of a jump
    SnapBuffer b;
    PlayerState s;
    s.py = 3.0f; s.vy = 4.0f; s.vz = -9.0f; s.move = kMoveFwd; s.shot_seq = 4000;
    b.add(50000, s, 50010);
    CharacterAnimator a(f.set);
    CharacterAnimationInput in;
    remote_animation_input(b.sample(50005).s, in);
    in.dt = 1.0f / 60.0f; in.teleported = true;
    for (int i = 0; i < 20; ++i) { a.update(in); REQUIRE(pose_is_valid(a.model())); in.teleported = false; }
    CHECK(a.debug().recoil == 0.0f);              // their earlier shots are history, not a kick now
    CHECK(a.debug().air_phase != AirPhase::Ground);
    // tablet / torch / reload flags reach the animator
    s.weapon = 1;
    remote_animation_input(s, in);
    CHECK(in.held == HeldItem::Tablet);
    s.flags = kFlagTorch;
    remote_animation_input(s, in);
    CHECK(in.held == HeldItem::Tablet);            // (a torch is not drawn for others: what they carry besides it is)
    s.weapon = 0; s.flags = kFlagReload | kFlagGround;
    remote_animation_input(s, in);
    CHECK(in.held == HeldItem::Rifle);
    CHECK(in.reloading);
    CHECK(in.grounded);
    CHECK_FALSE(in.aiming);                        // at the ready unless they hold the aim
    s.flags = kFlagAim | kFlagGround;
    remote_animation_input(s, in);
    CHECK(in.aiming);
    CHECK_FALSE(in.reloading);
    CHECK_FALSE(in.first_person);
    // their camera looks where they look
    s.yaw = 0.7f; s.pitch = -0.4f;
    const RemoteFrame rf = remote_animation_input(s, in);
    const glm::vec3 look = -glm::vec3(rf.view_inv[2]);
    CHECK_THAT(look.y, WithinAbs(std::sin(-0.4f), 1e-5));
    CHECK_THAT(look.x, WithinAbs(std::sin(0.7f) * std::cos(0.4f), 1e-5));
    // and the wish direction is rebuilt from their keys in their frame
    s.move = kMoveRight | kMoveSprint;
    remote_animation_input(s, in);
    CHECK_THAT(in.desired_velocity.x, WithinAbs(std::cos(0.7f) * game::kPlayerMove.max_walk_speed * game::pace_mult(true, false, true), 1e-4));
    CHECK_THAT(in.desired_velocity.z, WithinAbs(std::sin(0.7f) * game::kPlayerMove.max_walk_speed * game::pace_mult(true, false, true), 1e-4));
}

TEST_CASE("net: a player's soldier is drawn at kBodyScale of the model, its eyes at its camera; the NPC world's people are the model's size", "[net][player]") {
    // (2026-12-09: the player's eye at 1.68 m, a 1.80 m man - the MetaHumans on the same ruler, engine/mh_people.h drawn_scale; the meshes and the animation stay at 1.66)
    using game::Player;
    CHECK_THAT(Player::kHalfExtents.y + Player::kEyeOffsetStand, WithinAbs(1.68, 0.005));
    CHECK_THAT(Player::kHalfExtents.y + Player::kEyeOffsetStand, WithinAbs(Player::kBodyEyeHeight * Player::kBodyScale, 1e-5));
    CHECK_THAT(Player::kHalfExtents.y + Player::kEyeOffsetCrawl, WithinAbs(Player::kBodyCrawlEyeHeight * Player::kBodyScale, 1e-5));
    for (float crouch : { 0.0f, 0.5f, 1.0f }) {
        for (float scale : { Player::kBodyScale, 1.0f }) {
            PlayerState s;
            s.px = 12.0f; s.py = 3.0f; s.pz = -7.0f; s.yaw = 0.6f; s.pitch = -0.3f; s.crouch = crouch;
            CharacterAnimationInput in;
            const RemoteFrame rf = remote_animation_input(s, in, scale);
            // the model's eye (where the animator hangs the weapon, in the model's units) is the camera's eye in the world
            const glm::vec3 eye_w(rf.model * glm::vec4(in.eye_local, 1.0f));
            CHECK_THAT(eye_w.x, WithinAbs(rf.eye.x, 1e-4));
            CHECK_THAT(eye_w.y, WithinAbs(rf.eye.y, 1e-4));
            CHECK_THAT(eye_w.z, WithinAbs(rf.eye.z, 1e-4));
            CHECK_THAT(glm::length(glm::vec3(rf.model[0])), WithinAbs(scale, 1e-5));
            CHECK_THAT(glm::length(glm::vec3(rf.model[1])), WithinAbs(scale, 1e-5));
            // the feet on the capsule's bottom; standing, the model's own eye height (no crouch for the animator)
            CHECK_THAT(rf.model[3].y, WithinAbs(s.py - Player::kHalfExtents.y, 1e-5));
            CHECK_THAT(in.stand_eye_height, WithinAbs(Player::kBodyEyeHeight, 1e-6));
            if (crouch == 0.0f) CHECK_THAT(in.eye_local.y, WithinAbs(Player::kBodyEyeHeight, 1e-4));
            if (scale == Player::kBodyScale) {      // (a player: their eye is where their own camera is)
                Player p; p.position = glm::vec3(s.px, s.py, s.pz); p.crouch_factor = crouch;
                CHECK_THAT(rf.eye.y, WithinAbs(p.eye_position().y, 1e-4));
            }
        }
    }
    // what is carried, in the view's frame: its place in metres for the smaller body
    glm::mat4 off(1.0f);
    off[3] = glm::vec4(0.2f, -0.3f, -0.5f, 1.0f);
    const glm::mat4 w = held_offset_scaled(off, 0.5f);
    CHECK_THAT(w[3].x, WithinAbs(0.1, 1e-6));
    CHECK_THAT(w[3].z, WithinAbs(-0.25, 1e-6));
    CHECK_THAT(w[0].x, WithinAbs(1.0, 1e-6));
}

TEST_CASE("net: what is sent holds no pose - bytes per player per second", "[net]") {
    // State: 45 bytes (protocol 37: the key of the car ridden in; 48: the body; 53: the seat), 30 times a second from each client; the host relays 60 snapshots a second.
    // (ENet adds its own headers; these are payload sizes, the ones Session::stats() counts.)
    const size_t state_msg = 1 + 4 + 4 + sizeof(PackedState);
    const size_t snap_entry = 4 + 4 + sizeof(PackedState);
    CHECK(state_msg == 54);
    CHECK(snap_entry == 53);
    CHECK(state_msg * 30 == 1620);                // bytes a client sends per second
    CHECK(sizeof(Event) == 43);
    // no field of the state or of an event can carry a bone: the largest is three floats
    CHECK(sizeof(PackedState) < 53 * 4);          // less than one float per joint
}

// ---- cars ----

namespace {
// A car going round a circle of radius r at speed v: where it is and how it moves at time t.
vibe::net::CarState car_on_circle(float t, float r, float v) {
    vibe::net::CarState c;
    const float a = v / r * t;
    c.p[0] = r * std::cos(a); c.p[2] = r * std::sin(a); c.p[1] = 3.0f;
    c.v[0] = -v * std::sin(a); c.v[2] = v * std::cos(a);
    c.w[1] = -v / r;
    c.q[1] = std::sin(-0.5f * a); c.q[3] = std::cos(-0.5f * a);      // turned about y with the bend
    c.flags = vibe::net::kCarDriven;
    for (float& s : c.spin) s = v / 0.4f;
    return c;
}
}  // namespace

TEST_CASE("net: wire form of a car state", "[net][car]") {
    using namespace vibe::net;
    CarState c = car_on_circle(1.3f, 60.0f, 30.0f);
    c.car = 5; c.steer = -0.31f; c.susp[2] = 0.07f; c.susp[3] = -0.11f;
    c.flags = uint8_t(kCarDriven | kCarLights | (kCarContact0 << 3));
    const CarState r = unpack_car(pack_car(c));
    CHECK(r.car == 5);
    CHECK(r.flags == c.flags);
    for (int i = 0; i < 3; ++i) {
        CHECK(r.p[i] == c.p[i]);                                    // places are not rounded: the world is a planet
        CHECK_THAT(r.v[i], WithinAbs(c.v[i], 0.006));
        CHECK_THAT(r.w[i], WithinAbs(c.w[i], 0.0006));
    }
    for (int i = 0; i < 4; ++i) {
        CHECK_THAT(r.q[i], WithinAbs(c.q[i], 1e-4));
        CHECK_THAT(r.susp[i], WithinAbs(c.susp[i], 0.0021));
        CHECK_THAT(r.spin[i], WithinAbs(c.spin[i], 0.006));
    }
    CHECK_THAT(r.steer, WithinAbs(c.steer, 0.0051));
    // nothing that is not a number, no car that does not exist
    CarState bad = c; bad.p[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(car_is_sane(bad));
    bad = c; bad.car = kMaxCars;
    CHECK_FALSE(car_is_sane(bad));
    CarBuffer b;
    CHECK_FALSE(b.add(10, bad, 10));
    CHECK(b.snaps.empty());
}

TEST_CASE("net: a car seen from another machine moves evenly round a bend", "[net][car]") {
    using namespace vibe::net;
    // 108 km/h round a 60 m bend, told 30 times a second, drawn 100 ms late at 144 frames a second.
    const float r = 60.0f, v = 30.0f;
    CarBuffer b;
    for (int i = 0; i < 90; ++i) { const uint32_t t = 1000u + uint32_t(i) * 33u; b.add(t, car_on_circle(float(t) * 0.001f, r, v), t); }
    float worst_off = 0.0f, worst_step = 0.0f, worst_turn = 0.0f;
    CarState last{};
    bool have = false;
    for (uint32_t rt = 1900; rt < 3900; rt += 7) {      // (the buffer keeps the last 64 states)
        const CarBuffer::Sample s = b.sample(rt);
        REQUIRE(s.valid);
        CHECK_FALSE(s.teleported);
        const CarState want = car_on_circle(float(rt) * 0.001f, r, v);
        float off = 0.0f;
        for (int k = 0; k < 3; ++k) off += (s.s.p[k] - want.p[k]) * (s.s.p[k] - want.p[k]);
        worst_off = std::max(worst_off, std::sqrt(off));
        float dq = 0.0f;
        for (int k = 0; k < 4; ++k) dq += s.s.q[k] * want.q[k];
        worst_turn = std::max(worst_turn, 2.0f * std::acos(std::min(1.0f, std::abs(dq))));
        if (have) {
            float st = 0.0f;
            for (int k = 0; k < 3; ++k) st += (s.s.p[k] - last.p[k]) * (s.s.p[k] - last.p[k]);
            worst_step = std::max(worst_step, std::abs(std::sqrt(st) - v * 0.007f));
        }
        last = s.s; have = true;
    }
    INFO("off the true path by " << worst_off << " m, a frame's step off by " << worst_step << " m, turned off by " << worst_turn << " rad");
    CHECK(worst_off < 0.01f);          // (a straight line between the states is 2.3 cm inside the bend)
    CHECK(worst_step < 0.004f);        // every frame moves it by speed x time, to a few millimetres
    CHECK(worst_turn < 0.002f);
}

TEST_CASE("net: a car - lost states, a stall, a jump, a parked car", "[net][car]") {
    using namespace vibe::net;
    const float r = 60.0f, v = 30.0f;
    // every third state lost: still on the path
    CarBuffer b;
    for (int i = 0; i < 60; ++i) {
        if (i % 3 == 1) continue;
        const uint32_t t = 1000u + uint32_t(i) * 33u;
        b.add(t, car_on_circle(float(t) * 0.001f, r, v), t);
    }
    for (uint32_t rt = 1100; rt < 2800; rt += 11) {
        const CarState want = car_on_circle(float(rt) * 0.001f, r, v);
        const CarState got = b.sample(rt).s;
        float off = 0.0f;
        for (int k = 0; k < 3; ++k) off += (got.p[k] - want.p[k]) * (got.p[k] - want.p[k]);
        CHECK(std::sqrt(off) < 0.03f);
    }
    // nothing newer: it goes on for a quarter of a second, then stands - it does not drive off
    const double newest = b.snaps.back().t;
    CarBuffer::Sample s = b.sample(newest + 100);
    CHECK(s.extrapolated);
    s = b.sample(newest + 5000);
    const CarState at = b.snaps.back().s;
    float gone = 0.0f;
    for (int k = 0; k < 3; ++k) gone += (s.s.p[k] - at.p[k]) * (s.s.p[k] - at.p[k]);
    CHECK(std::sqrt(gone) < v * 0.26f);
    CHECK(s.s.v[0] == 0.0f);
    CHECK(s.s.spin[0] == 0.0f);
    // put back on its wheels somewhere else: a jump, not a slide
    CarState far = at;
    far.p[0] += 400.0f;
    b.add(newest + 33, far, newest + 33);
    CHECK(b.sample(newest + 16).teleported);
    // a parked car is told once a second: it stands still in between
    CarBuffer p;
    CarState park;
    park.p[0] = 12.0f; park.p[2] = -7.0f;
    p.add(1000, park, 1000); p.add(2000, park, 2000);
    CHECK(p.sample(1500).s.p[0] == 12.0f);
    CHECK(p.sample(2600).s.p[2] == -7.0f);
    // duplicates and states out of order are dropped
    CHECK_FALSE(p.add(2000, park, 2000));
    CHECK_FALSE(p.add(1500, park, 2000));
    CHECK(p.dropped == 2);
}

TEST_CASE("net: the shared clock is steady under late packets", "[net][car]") {
    using namespace vibe::net;
    // The true offset is 5000 ms; every sample comes in late by 0 - 14 ms (the frame in which a
    // packet is noticed), 60 a second.
    ClockOffset c;
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> late(0.0, 14.0);
    double worst_step = 0.0, last = 0.0;
    for (int i = 0; i < 600; ++i) {
        c.add(5000.0 - late(rng), 16.7);
        if (i > 0) worst_step = std::max(worst_step, std::abs(c.value - last));
        last = c.value;
    }
    CHECK(c.valid);
    CHECK_THAT(c.value, WithinAbs(5000.0, 1.0));          // the least-delayed samples decide
    CHECK(worst_step < 0.01);                             // 1/100 ms a snapshot: a third of a millimetre at 100 km/h
    // a new host: the clock is simply another one
    c.add(90000.0, 16.7);
    CHECK_THAT(c.value, WithinAbs(90000.0, 1e-9));
    // a late packet does not make a car jump: the delay in use follows at 1 % of the time passed
    CarBuffer b;
    b.lag_ms = 180.0f;
    const double d0 = b.delay_now;
    CHECK(b.advance_delay(10.0) - d0 <= 0.1 + 1e-9);
}

TEST_CASE("net: shots at NPCs and their cars taken are events that pass at once", "[net][npc]") {
    using namespace vibe::net;
    // The car that was taken: which agent, its number in every machine's list, kind, paint, place, who gets in.
    NpcCarTaken t;
    t.agent = 97; t.car = 31; t.kind = 2; t.look = 203; t.p[0] = 2540.25f; t.p[1] = 31.5f; t.p[2] = -1201.75f; t.yaw = -2.5f; t.taker = 0xDEADBEEFu;
    const Event e = pack_taken(t);
    CHECK(e.kind == Event::NpcCarTaken);
    const NpcCarTaken u = unpack_taken(e);
    CHECK(u.agent == 97); CHECK(u.car == 31); CHECK(u.kind == 2); CHECK(u.look == 203); CHECK(u.taker == 0xDEADBEEFu);
    CHECK(u.p[0] == t.p[0]); CHECK(u.p[1] == t.p[1]); CHECK(u.p[2] == t.p[2]); CHECK(u.yaw == t.yaw);
    CHECK(taken_is_sane(u, kMaxCars));
    // what is damaged or absurd makes no car
    NpcCarTaken bad = u; bad.car = uint8_t(kMaxCars);
    CHECK_FALSE(taken_is_sane(bad, kMaxCars));
    // every kind of car on the road is a car; one past the last is not
    for (int k = 0; k < vibe::npc::kCarKinds; ++k) { bad = u; bad.kind = uint8_t(k); CHECK(taken_is_sane(bad, kMaxCars)); }
    bad = u; bad.kind = uint8_t(vibe::npc::kCarKinds);
    CHECK_FALSE(taken_is_sane(bad, kMaxCars));
    bad = u; bad.kind = 255;
    CHECK_FALSE(taken_is_sane(bad, kMaxCars));
    bad = u; bad.p[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(taken_is_sane(bad, kMaxCars));
    // every view that may be a car (protocol 22: commuters, ambulances, lorries - two bytes); one past the last is not
    bad = u; bad.agent = uint16_t(vibe::npc::kMaxViews + 37);
    CHECK(taken_is_sane(bad, kMaxCars));
    CHECK(unpack_taken(pack_taken(bad)).agent == bad.agent);
    bad = u; bad.agent = uint16_t(kMaxTakeView);
    CHECK_FALSE(taken_is_sane(bad, kMaxCars));
    // They are gameplay, as hits are: none waits for the picture, none is taken for a repeat
    // (two cars taken by one player carry the same sender).
    EventGate g;
    Event h{}; h.kind = Event::NpcHit; h.from = 5; h.to = 12; h.t = 900000; h.seq = 1;
    Event k = e; k.t = 900000; k.seq = 1;
    Event k2 = k; k2.to += 1u << 8;
    Event ask{}; ask.kind = Event::NpcCarTake; ask.from = 5; ask.to = 40; ask.t = 900000; ask.seq = 1;
    CHECK(g.push(h)); CHECK(g.push(k)); CHECK(g.push(k2)); CHECK(g.push(ask));
    std::vector<Event> out;
    g.release([](uint32_t) { return 0u; }, out);
    REQUIRE(out.size() == 4);
    CHECK(out[0].kind == Event::NpcHit); CHECK(out[3].kind == Event::NpcCarTake);
    CHECK(unpack_taken(out[2]).car == 32);
}

// ---- 2026-12-05: a car is known by its key; remote cars are shown where they are now ----

TEST_CASE("net: a car's key - the same car everywhere, another car never", "[net][car][carkey]") {
    using namespace vibe::net;
    const float red[3] = { 0.62f, 0.022f, 0.018f }, black[3] = { 0.022f, 0.022f, 0.024f };
    const uint16_t a = car_key_startup("assets/sportscar", "car.json", red, 0);
    CHECK(a == car_key_startup("assets/sportscar", "car.json", red, 0));          // worked out alike on every machine
    CHECK(a != car_key_startup("assets/sportscar", "car.json", black, 0));        // another paint: another car
    CHECK(a != car_key_startup("assets/saloon", "car.json", red, 0));
    CHECK(car_key_nth(a, 1) != a); CHECK(car_key_nth(a, 1) != car_key_nth(a, 2)); CHECK(car_key_nth(a, 0) == a);
    CHECK(a != 0); CHECK((a & 0x8000u) == 0);
    // a car taken from the traffic: its record - told again (another place, nobody getting in) it is the same car,
    // the same number for another car (taken while the machines were apart) is not
    NpcCarTaken t; t.agent = 97; t.car = 27; t.kind = 2; t.look = 203; t.taker = 5;
    const uint16_t k = car_key_taken(t);
    CHECK((k & 0x8000u) != 0);
    NpcCarTaken again = t; again.p[0] = 400.0f; again.yaw = 1.0f; again.taker = 0;
    CHECK(car_key_taken(again) == k);
    NpcCarTaken other = t; other.agent = 12; other.look = 14;
    CHECK(car_key_taken(other) != k);
    NpcCarTaken police = t; police.paint = kTakenPolice;
    CHECK(car_key_taken(police) != k);
    CHECK(unpack_taken(pack_taken(police)).paint == kTakenPolice);               // (protocol 36: the paint travels with the record)
    // the key on the wire
    CarState c; c.car = 27; c.key = k;
    CHECK(unpack_car(pack_car(c)).key == k);
}

TEST_CASE("net: a car's number is looked up by its key", "[net][car][carkey]") {
    using namespace vibe::net;
    // The sender's list and ours: the same cars, ours one shorter in front (another set of assets) - and a car
    // number 6 that is another car here (taken from the traffic while apart).
    const std::vector<uint16_t> theirs = { 0x0101, 0x0202, 0x0303, 0x0404, 0x0505, 0x8606, 0x8707 };
    const std::vector<uint16_t> ours   = { 0x0101, 0x0303, 0x0404, 0x0505, 0x8606, 0x8999 };
    auto key_of = [&](int i) { return ours[size_t(i)]; };
    const int n = int(ours.size());
    CHECK(car_index_for(theirs[0], 0, n, key_of) == 0);          // the same number, the same car
    CHECK(car_index_for(theirs[2], 2, n, key_of) == 1);          // the same car under another number
    CHECK(car_index_for(theirs[5], 5, n, key_of) == 4);
    CHECK(car_index_for(theirs[1], 1, n, key_of) == -1);         // no such car here: left alone, not drawn on number 1
    CHECK(car_index_for(theirs[6], 6, n, key_of) == -1);         // past our list
    CHECK(car_index_for(0x8707, 5, n, key_of) == -1);            // number 5 here is another car: not that one
    CHECK(car_index_for(0, 3, n, key_of) == 3);                  // no key: the number (and nothing past the list)
    CHECK(car_index_for(0, 9, n, key_of) == -1);
}

namespace {
// A remote car as the receiver shows it: the sender drives `path` and sends 30 states a second; each comes after
// `transit` ms (+ up to `jitter`, + a lost one in `loss`); the receiver draws `fps` frames a second. Returns the
// distance between what is shown and where the car really is at that moment (after the first second), and the
// largest change of a frame's step against the speed (evenness).
struct ShownError { float mean = 0.0f, worst = 0.0f, step_worst = 0.0f; };
ShownError remote_car_error(bool delayed, double transit, double jitter, int loss, double clock_ahead_ms, double fps, float r, float v) {
    using namespace vibe::net;
    CarBuffer b;
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> jit(0.0, jitter);
    struct Pending { double arrive, t; CarState s; };
    std::vector<Pending> wire;
    int k = 0;
    for (double t = 0.0; t < 12000.0; t += 1000.0 / 30.0, ++k) {
        if (loss > 0 && k % loss == loss - 1) continue;
        // (the sender's stamp: its clock, `clock_ahead_ms` ahead of the receiver's)
        wire.push_back({ t + transit + jit(rng), t + clock_ahead_ms, car_on_circle(float(t) * 0.001f, r, v) });
    }
    std::sort(wire.begin(), wire.end(), [](const Pending& x, const Pending& y) { return x.arrive < y.arrive; });
    size_t next = 0;
    ShownError e;
    double sum = 0.0, last_now = -1.0; int n = 0;
    float last_p[3]{}; int have = 0; float last_step = 0.0f;
    for (double now = 0.0; now < 11000.0; now += 1000.0 / fps) {
        while (next < wire.size() && wire[next].arrive <= now) { b.add(wire[next].t, wire[next].s, now); ++next; }
        const double passed = last_now < 0.0 ? 0.0 : now - last_now;
        last_now = now;
        CarBuffer::Sample s;
        if (delayed) s = b.sample(now - b.advance_delay(passed));
        else s = b.present(now, passed);
        if (!s.valid || now < 1000.0) { have = 0; continue; }
        const CarState truth = car_on_circle(float(now) * 0.001f, r, v);
        float d = 0.0f;
        for (int q = 0; q < 3; ++q) d += (s.s.p[q] - truth.p[q]) * (s.s.p[q] - truth.p[q]);
        d = std::sqrt(d);
        sum += d; ++n; e.worst = std::max(e.worst, d);
        float st = 0.0f;
        for (int q = 0; q < 3; ++q) st += (s.s.p[q] - last_p[q]) * (s.s.p[q] - last_p[q]);
        st = std::sqrt(st) - v * float(passed) * 0.001f;
        if (have >= 2) e.step_worst = std::max(e.step_worst, std::abs(st - last_step));
        if (have >= 1) last_step = st;
        for (int q = 0; q < 3; ++q) last_p[q] = s.s.p[q];
        ++have;
    }
    e.mean = float(sum / std::max(n, 1));
    return e;
}
}  // namespace

TEST_CASE("net: a remote car at 30 m/s is shown where it is, within a metre", "[net][car]") {
    // A LAN: 8 - 30 ms on the way, 144 frames a second, round a 120 m bend at 108 km/h.
    const ShownError now = remote_car_error(false, 8.0, 22.0, 0, 0.0, 144.0, 120.0f, 30.0f);
    const ShownError old = remote_car_error(true, 8.0, 22.0, 0, 0.0, 144.0, 120.0f, 30.0f);
    INFO("shown now: mean " << now.mean << " m, worst " << now.worst << " m, a frame's step changes by " << now.step_worst << " m; as before: mean " << old.mean << ", worst " << old.worst);
    CHECK(old.mean > 2.9f);                  // (100 ms and more in the past: 3 m and more behind)
    CHECK(now.mean < 0.10f);
    CHECK(now.worst < 0.35f);
    CHECK(now.step_worst < 0.03f);           // and it moves evenly: a correction fades, it does not jump
    // every fourth state lost, 60 frames a second
    const ShownError lossy = remote_car_error(false, 8.0, 22.0, 4, 0.0, 60.0, 120.0f, 30.0f);
    INFO("a quarter lost: mean " << lossy.mean << " m, worst " << lossy.worst);
    CHECK(lossy.mean < 0.15f);
    CHECK(lossy.worst < 0.5f);
    // the sender's clock 80 ms ahead of ours: its states come "from the future" - it is shown as it has it now
    const ShownError ahead = remote_car_error(false, 8.0, 22.0, 0, 80.0, 144.0, 120.0f, 30.0f);
    INFO("sender's clock 80 ms ahead: mean " << ahead.mean << " m, worst " << ahead.worst);
    CHECK(ahead.mean < 0.6f);                 // (behind by the quickest way here: that cannot be told from the clocks)
}

TEST_CASE("net: the shared clock closes a large error in seconds, not minutes", "[net][car]") {
    using namespace vibe::net;
    // The first sample came 150 ms late (a long frame at the join); after that they are on time to 14 ms.
    ClockOffset c;
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> late(0.0, 14.0);
    c.add(5000.0 - 150.0, 16.7);
    for (int i = 0; i < 60 * 10; ++i) c.add(5000.0 - late(rng), 16.7);      // ten seconds of snapshots
    CHECK_THAT(c.value, WithinAbs(5000.0, 21.0));     // was 145 ms off after ten seconds at half a millisecond a second
}

TEST_CASE("net: whose settings - the world is the host's, the look of the sky each machine's own", "[net][settings]") {
    using namespace vibe::net;
    // (nothing of the moon, the stars or the sky's look can come from the host: net.h static_asserts that the world
    //  state is the weather and the clock only)
    // a host with a running clock: a client takes it
    CHECK(host_clock_taken(true, true));
    // a host whose clock stands (day and night off: its own fixed sun, not sent) - the client keeps its own clock,
    // so its moon and stars, which only the running clock brings, still show
    CHECK_FALSE(host_clock_taken(true, false));
    // the host takes a client's request whole (a clock set by hand there)
    CHECK(host_clock_taken(false, false));
}

TEST_CASE("net: a client's weather request carries the host's clock while the host has none running", "[net][settings]") {
    using namespace vibe::net;
    struct W { uint8_t day_night = 0; float day_len_min = 0.0f, time_of_day = 0.0f; int8_t preset = -1; };
    W mine; mine.day_night = 1; mine.day_len_min = 30.0f; mine.time_of_day = 23.5f; mine.preset = 4;      // (a client at night with its own clock)
    W host; host.day_night = 0; host.day_len_min = 60.0f; host.time_of_day = 12.0f; host.preset = 1;     // (a host at its fixed noon)
    const W r = world_request(mine, host, true);
    CHECK(r.day_night == 0);                 // the host's clock is not switched on by a client's choice of weather
    CHECK(r.day_len_min == 60.0f);
    CHECK(r.time_of_day == 12.0f);           // nor its sun moved to the client's own time
    CHECK(r.preset == 4);                    // the weather asked for is the client's
    host.day_night = 1;                      // a host with a running clock: the client's is the host's anyway - sent as it is
    const W r2 = world_request(mine, host, true);
    CHECK(r2.day_night == 1); CHECK(r2.time_of_day == 23.5f);
    const W r3 = world_request(mine, W{}, false);      // nothing received from the host yet
    CHECK(r3.day_night == 1);
}

TEST_CASE("net: the car a passenger rides in travels by its key", "[net][carkey]") {
    using namespace vibe::net;
    PlayerState s; s.weapon = uint8_t(2 | ((5 + 1) << 2)); s.ride_key = 0x1234;
    const PlayerState u = unpack_state(pack_state(s));
    CHECK(u.ride_key == 0x1234);
    CHECK((u.weapon >> 2) == 6);
    // here that car is number 3: the passenger is seated in it, not in our number 5
    const uint16_t keys[] = { 0x0101, 0x0202, 0x0303, 0x1234, 0x0505, 0x0606 };
    auto key_of = [&](int i) { return keys[i]; };
    CHECK(car_index_for(u.ride_key, (u.weapon >> 2) - 1, 6, key_of) == 3);
    CHECK(car_index_for(0x7777, 5, 6, key_of) == -1);      // no such car here: seated in none
}

namespace {
// A remote player on foot as the receiver shows it: sprinting at `v` m/s on a weaving circle, stopping dead for a
// second every five; 30 states a second, each `transit` ms (+ up to `jitter`) on the way; `fps` frames a second.
// The path, a state for every millisecond to `ms`: the heading turns at 0.25 + 0.5 sin(0.9 t) rad/s
// (VIBE_TEST_WALK=sprint's weave); every fifth second it stands.
std::vector<PlayerState> walker_path(int ms, float v) {
    using namespace vibe::net;
    std::vector<PlayerState> out;
    double x = 0.0, z = 0.0, yaw = 0.0;
    const double h = 0.001;
    for (int i = 0; i <= ms; ++i) {
        const double s = i * h;
        const bool stand = std::fmod(s, 5.0) >= 4.0;
        yaw += h * (0.25 + 0.5 * std::sin(s * 0.9));
        const double vx = stand ? 0.0 : std::sin(yaw) * v, vz = stand ? 0.0 : -std::cos(yaw) * v;
        PlayerState p; p.px = float(x); p.py = 10.0f; p.pz = float(z); p.vx = float(vx); p.vz = float(vz); p.yaw = float(yaw); p.flags = kFlagGround;
        out.push_back(p);
        x += vx * h; z += vz * h;
    }
    return out;
}
struct WalkError { float mean = 0.0f, worst = 0.0f; };
WalkError remote_walker_error(bool delayed, double transit, double jitter, double fps, float v) {
    using namespace vibe::net;
    SnapBuffer b;
    std::mt19937 rng(5);
    std::uniform_real_distribution<double> jit(0.0, jitter);
    struct Pending { double arrive; uint32_t t; PlayerState s; };
    std::vector<Pending> wire;
    // (the path every millisecond: the truth for any moment)
    const std::vector<PlayerState> path = walker_path(12000, v);
    for (double t = 0.0; t < 12000.0; t += 1000.0 / 30.0) wire.push_back({ t + transit + jit(rng), uint32_t(t), path[size_t(t)] });
    std::sort(wire.begin(), wire.end(), [](const Pending& x, const Pending& y) { return x.arrive < y.arrive; });
    size_t next = 0;
    WalkError e;
    double sum = 0.0, last_now = -1.0; int n = 0;
    for (double now = 0.0; now < 11000.0; now += 1000.0 / fps) {
        while (next < wire.size() && wire[next].arrive <= now) { b.add(wire[next].t, wire[next].s, uint32_t(now)); ++next; }
        const double passed = last_now < 0.0 ? 0.0 : now - last_now;
        last_now = now;
        SnapBuffer::Sample s = delayed ? b.sample(uint32_t(std::max(0.0, now - b.delay_ms()))) : b.present(now, passed);
        if (!s.valid || now < 1000.0) continue;
        const PlayerState& tr = path[size_t(now)];
        const float d = std::sqrt((s.s.px - tr.px) * (s.s.px - tr.px) + (s.s.pz - tr.pz) * (s.s.pz - tr.pz));
        sum += d; ++n; e.worst = std::max(e.worst, d);
    }
    e.mean = float(sum / std::max(n, 1));
    return e;
}
}  // namespace

TEST_CASE("net: a remote player sprinting is shown where they are", "[net][walk]") {
    // A LAN (8 - 30 ms on the way), 144 frames a second, a sprint at 7 m/s that weaves and stops dead each fifth second.
    const WalkError now = remote_walker_error(false, 8.0, 22.0, 144.0, 7.0f);
    const WalkError old = remote_walker_error(true, 8.0, 22.0, 144.0, 7.0f);
    INFO("shown now: mean " << now.mean << " m, worst " << now.worst << " m; as before: mean " << old.mean << " m, worst " << old.worst);
    CHECK(old.mean > 0.5f);                  // (100 ms and more in the past: 0.7 m behind at a sprint, less while it stands)
    CHECK(now.mean < 0.15f);
    CHECK(now.worst < 0.6f);                 // (a dead stop: carried on for the time a state takes to come, then pulled back)
}

TEST_CASE("net: a player running up a slope is shown at its height", "[net][walk]") {
    using namespace vibe::net;
    // The walker's controller keeps its velocity level and sets the body on the ground: vy = 0 is sent while the
    // height climbs 4 m a second (7 m/s up a slope of 0.6).
    SnapBuffer b;
    double sum = 0.0, worst = 0.0; int n = 0; double last = -1.0;
    for (double now = 0.0, ts = 0.0; now < 4000.0; now += 1000.0 / 144.0) {
        while (ts + 12.0 <= now) {      // (each state 12 ms on the way)
            PlayerState s; s.px = float(7.0 * ts * 0.001); s.py = float(0.6 * 7.0 * ts * 0.001); s.vx = 7.0f; s.vy = 0.0f; s.flags = kFlagGround;
            b.add(uint32_t(ts), s, uint32_t(ts + 12.0));
            ts += 1000.0 / 30.0;
        }
        const SnapBuffer::Sample o = b.present(now, last < 0.0 ? 0.0 : now - last);
        last = now;
        if (!o.valid || now < 1000.0) continue;
        const double dy = std::abs(double(o.s.py) - 0.6 * 7.0 * now * 0.001);
        sum += dy; ++n; worst = std::max(worst, dy);
    }
    INFO("height off by: mean " << sum / n << " m, worst " << worst);
    CHECK(sum / n < 0.03);                   // (was 0.3 - 0.6 m in the pair run: the body below its place going up)
    CHECK(worst < 0.06);
}

TEST_CASE("net: a remote shot comes with the body that fires it, at the present", "[net]") {
    using namespace vibe::net;
    EventGate g;
    Event e{}; e.kind = Event::Fire; e.from = 7; e.seq = 1; e.t = 10000; e.b[2] = 1.0f;
    REQUIRE(g.push(e));
    std::vector<Event> out;
    g.release([](uint32_t) { return 10000u - kInterpDelayMs + 15u; }, out);      // (the picture of before: 100 ms behind)
    CHECK(out.empty());                      // held - the flash 0.1 s after the body raised the gun
    g.release([](uint32_t) { return 10015u; }, out);                             // (shown at the present: Session::take_events)
    CHECK(out.size() == 1);
}
