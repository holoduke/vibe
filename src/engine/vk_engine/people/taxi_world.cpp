// THE AIRCRAFT THAT TAXI, IN THE GAME (2026-12-03, the owner: "make planes taxi to places").
//
// The sim is npc/taxi.h (the network assets/airfield/taxi.net, the ways, the steering, the reservations, the
// runway's token, the circuit); nothing of it is decided here. Here:
//   * the sim is made once (the network at the airfield's origin, the paving's top as its ground, three aircraft
//     on the apron's free stands 3, 4 and 6) and stepped by the machine that steps the NPC systems; a client
//     apply()s the host's bytes (net kMsgTaxi) and follows;
//   * it is given the shared vehicle space (npc/vehicle_space.h): its aircraft stop for cars, people and the
//     other aircraft, which are put in it here (the flyable ones that stand or roll, the field's own jets on
//     the runway) - and is told when the runway is somebody else's (a player's aircraft on it or low on its
//     approach, the field's jets, a player or a player's car on it);
//   * every aircraft of the sim is a SpacejetFlight (mode Taxi): drawn, shadowed, traced, heard and shot at like
//     the others - airfield.cpp turns its wheels and its nose wheel and burns its exhaust, pilot.cpp
//     synthesises its engine (silent while it is shut down). One that is shot down is lost to the sim
//     (npc::TaxiSim::lose: what it held is free, a new one stands on a free stand later);
//   * its lights: the red beacon while the engines run, navigation lights and the taxi light's lamp after
//     dusk, strobes on the runway and in the air (blobs: fx.cpp through airfield_jet_fx; lights on what is
//     near; the nearest one's taxi / landing light as a cone in the torch's slot).
// With the game's 'Aircraft' off they are still there (they are part of the field, not of the war).
//
// Hooks: VIBE_NO_TAXI=1 (none). VIBE_LOG_TAXI=1 (what every aircraft does, a line an event: "[taxi] ...";
// =2 also every aircraft's state every 5 s). VIBE_TAXI_FAST=1 (movements within seconds of each other).
// VIBE_TAXI_PLANES=<n> (0..3). VIBE_TAXI_FLY=0 (no circuits: they only taxi). VIBE_TAXI_TOUR=<t>[,<t>..]
// (the first movement of aircraft 0, 1, ..: 1 to another stand, 2 hangar and fuel, 3 to the runway and
// back, 4 all of those, 5 a circuit; 0 as the schedule has it). VIBE_TAXI_SHOT=<turn|giveway|hold|stand|
// lineup|climb|final> (a test's picture: the screenshot waits for that moment, the sim stands still and the
// eye is put beside the aircraft). VIBE_TAXI_SHOT_EYE=<ahead>,<right>,<up> (that picture's eye, from the aircraft).
// VIBE_TAXI_TIPS=<out>,<up>,<back> (where the wing tips' lamps are, model units: to try others).
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/airfield.h"
#include "engine/vk_engine/state/environment.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/airfield.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/net/net.h"
#include "npc/taxi.h"
#include "npc/vehicle_space.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vibe {

npc::VehicleSpace* vspace_ptr();        // (vehicle_space_world.cpp)

namespace {
constexpr float kTaxiScale = 1.6f;      // (airfield.cpp kJetScale: the field's aircraft, 9.6 m)
constexpr uint32_t kOtherKey0 = 100;    // (npc/vehicle_space.h VSys::Aircraft: the sim's own are under 100)
constexpr int kOthers = 32;

struct TaxiWorld {
    npc::TaxiNet net;
    std::unique_ptr<npc::TaxiSim> sim;
    bool tried = false;
    float send = 0.0f, say = 0.0f;
    bool night = false, busy = false;
    // VIBE_TAXI_SHOT
    int  shot_state = 0;                // 0 waiting, 1 taken (the sim stands still), 2 given up
    bool tours_sent = false;
};
TaxiWorld& TW() { static TaxiWorld t; return t; }

// (jeep.cpp's daylight_lux, which is that file's own: the light of the day on the ground, lux, for the sun's height)
float daylight_lux(float sun_deg, float direct) {
    if (sun_deg > 0.0f) {
        const float s = std::sin(glm::radians(sun_deg));
        return 400.0f + (100000.0f * s * (0.25f + 0.75f * direct) + 18000.0f * std::sqrt(s));
    }
    if (sun_deg > -6.0f) return 3.0f * std::pow(400.0f / 3.0f, (sun_deg + 6.0f) / 6.0f);
    return std::max(0.25f, 3.0f * std::pow(0.1f, (-6.0f - sun_deg) / 6.0f));
}

int env_int(const char* name, int def) { const char* e = std::getenv(name); return e ? std::atoi(e) : def; }

// The aircraft's frame from the sim's heading, pitch and bank.
void taxi_frame(const npc::TaxiPlane& w, glm::vec3& fwd, glm::vec3& up) {
    const float cp = std::cos(w.pitch);
    fwd = glm::vec3(std::sin(w.yaw) * cp, std::sin(w.pitch), -std::cos(w.yaw) * cp);
    const glm::vec3 right(std::cos(w.yaw), 0.0f, std::sin(w.yaw));
    const glm::vec3 up0 = glm::normalize(glm::cross(right, fwd));
    up = glm::normalize(up0 * std::cos(w.bank) + right * std::sin(w.bank));       // (bank > 0: the right wing down)
}
}  // namespace

bool VulkanEngine::taxi_runway_held() const {
    const TaxiWorld& T = TW();
    return T.sim && T.sim->runway_held();
}

void VulkanEngine::taxi_tick(float dt) {
    static const bool off = std::getenv("VIBE_NO_TAXI") != nullptr;
    static const int  lg = env_int("VIBE_LOG_TAXI", 0);
    if (off || !spacejet_ || spacejet_->meshes.empty() || !airfield_) return;
    TaxiWorld& T = TW();
    AirfieldState& A = *airfield_;
    const float gear_h = spacejet_->half_h * kTaxiScale + A.jet_lift + (A.jet_lift > 0.0f ? 0.02f : 0.0f);
    auto make_sim = [&] {
        npc::TaxiParams P;
        T.sim = std::make_unique<npc::TaxiSim>(T.net, P);
        T.sim->set_ground([](float x, float) { return airfield::level(x) + airfield::kPaveTop; });
        T.sim->set_fast(std::getenv("VIBE_TAXI_FAST") != nullptr);
        T.sim->set_flights(env_int("VIBE_TAXI_FLY", 1) != 0);
        T.tours_sent = false;
    };
    if (!T.tried) {
        T.tried = true;
        if (!T.net.load("assets/airfield/taxi.net", glm::vec2(A.base.x, A.base.z))) {
            log::warnf("[taxi] assets/airfield/taxi.net missing - no aircraft taxi (blender -b --python tools/airfield/make_taxi.py)");
            return;
        }
        if (const std::string bad = T.net.check(); !bad.empty()) { log::warnf("[taxi] the network is not sound, no aircraft taxi: %s", bad.c_str()); return; }
        make_sim();
        const int n = std::clamp(env_int("VIBE_TAXI_PLANES", 3), 0, int(T.net.of_kind(npc::TaxiKind::Stand).size()));
        T.sim->populate(0x7A21u, n);
        log::infof("[taxi] %zu nodes, %zu ways; %d aircraft on the apron's stands", T.net.nodes().size(), T.net.edges().size(), n);
    }
    if (!T.sim) return;
    npc::TaxiSim& M = *T.sim;
    // (circuits only with the game's "Aircraft" on - off by default since 2026-12-07: the owner wants no AI aircraft flying)
    { static const bool fly_env = env_int("VIBE_TAXI_FLY", 1) != 0; M.set_flights(fly_env && game_.aircraft_enabled); }
    const bool home = globe::current().home;

    const net::Role role = net_ ? net_->role() : net::Role::Off;
    if (role == net::Role::Client) {
        std::vector<uint8_t> m;
        if (net_->take_taxi(m) && !M.apply(m.data(), m.size())) log::warnf("[taxi] a damaged state from the host (%zu bytes)", m.size());
    } else if (M.replica()) {
        // (the host is gone: this machine's own from here - the aircraft start again on their stands)
        for (auto& f : spacejet_->flights) if (f.taxi >= 0) { f.dead = true; f.taxi = -1; }
        make_sim();
        T.sim->populate(0x7A21u, std::min(3, int(T.net.of_kind(npc::TaxiKind::Stand).size())));
        log::infof("[taxi] the host is gone: this machine runs the aircraft now");
        return;
    }
    const bool authority = !M.replica() && role != net::Role::Client;

    if (authority) {
        npc::VehicleSpace* S = vspace_ptr();
        M.set_space(S);
        const float sun_deg = env_->sun_elev > -999.0f ? env_->sun_elev : rt_.sun_pitch_deg;
        T.night = sun_deg < 5.0f;
        M.set_night(T.night);
        // THE RUNWAY IS SOMEBODY ELSE'S: the field's own jets on it or on final, a player's aircraft on it or low
        // on its approach, a player or a player's car on it. And the other aircraft that stand or roll: in the space.
        const float x0 = T.net.rwy_x0, x1 = T.net.rwy_x1, rz = T.net.rwy_z, hw = T.net.rwy_hw;
        auto on_runway = [&](glm::vec3 p, float margin) { return p.x > x0 - margin && p.x < x1 + margin && std::abs(p.z - rz) < hw + 6.0f; };
        bool busy = false;
        if (S) for (uint32_t i = 0; i < uint32_t(kOthers); ++i) S->drop(npc::vs_key(npc::VSys::Aircraft, kOtherKey0 + i));
        uint32_t oi = 0;
        for (const auto& f : spacejet_->flights) {
            if (f.dead || f.taxi >= 0) continue;
            const float top = airfield::level(f.pos.x) + airfield::kPaveTop;
            const float agl = f.pos.y - top - gear_h;
            bool grounded = false;
            if (f.flyable) {
                grounded = f.pilot == 0 || f.fm.on_ground || agl < 0.5f;
                if (f.pilot != 0) {
                    if (on_runway(f.pos, 80.0f) && agl < 40.0f) busy = true;
                    // (low near the runway's line within 3 km of it: he may be landing)
                    if (agl < 220.0f && std::abs(f.pos.z - rz) < 260.0f && f.pos.x > x0 - 3000.0f && f.pos.x < x1 + 3000.0f) busy = true;
                }
            } else if (f.mode == JetMode::Base && !f.destroying) {
                if (f.base_phase != 2 && f.base_phase != 3) busy = true;
                grounded = f.base_phase == 0 || f.base_phase >= 5;
            }
            if (S && grounded && !f.destroying && oi < uint32_t(kOthers) && std::abs(agl) < 3.0f) {
                npc::VBox b = npc::vs_box(npc::vs_key(npc::VSys::Aircraft, kOtherKey0 + oi++), glm::vec3(f.pos.x, top, f.pos.z), std::atan2(f.fwd.x, -f.fwd.z),
                                          M.params().half_len, M.params().half_span, f.speed,
                                          uint8_t(f.pilot == 0 && f.flyable ? npc::kVsParked : npc::kVsPhysical));
                S->put(b);
            }
        }
        if (home) {
            if (on_runway(player_.position, 10.0f) && std::abs(player_.position.y - (airfield::level(player_.position.x) + airfield::kPaveTop)) < 4.0f && !pilot_flying()) busy = true;
            for (const JeepState* c : jeep_all_) {
                if (!c || !c->loaded || !c->posed) continue;
                const glm::vec3 p(c->st.body[3]);
                if (on_runway(p, 10.0f) && std::abs(p.y - (airfield::level(p.x) + airfield::kPaveTop)) < 4.0f) busy = true;
            }
        }
        if (busy != T.busy && lg) log::infof("[taxi] the runway is %s", busy ? "somebody else's: nobody of ours enters it" : "free again");
        T.busy = busy;
        M.set_runway_busy(busy);
        // VIBE_TAXI_TOUR: the first movements, by hand
        if (!T.tours_sent) {
            T.tours_sent = true;
            if (const char* e = std::getenv("VIBE_TAXI_TOUR")) {
                int k = 0;
                for (const char* p = e; *p && k < npc::TaxiSim::kMax; ++k) {
                    const int t = std::atoi(p);
                    if (t > 0 && t < int(npc::TaxiSim::kTours) && size_t(k) < M.planes().size()) {
                        const bool ok = M.send(k, npc::TaxiSim::Tour(t));
                        log::infof("[taxi] VIBE_TAXI_TOUR: aircraft %d sent on '%s': %s", k, npc::TaxiSim::tour_name(uint8_t(t)), ok ? "yes" : "it cannot");
                    }
                    p = std::strchr(p, ','); if (!p) break; ++p;
                }
            }
        }
    }

    // ---- the step (a picture's moment: it stands still)
    srv().attach(&M);                              // (the server module steps them - server::Server::step_taxi)
    srv().step_taxi(T.shot_state == 1 ? 0.0f : std::min(dt, 0.05f));
    if (authority && role == net::Role::Host && (T.send -= dt) <= 0.0f) {
        T.send = 0.1f;
        std::vector<uint8_t> m;
        M.serialize(m);
        // (2026-12-03: ten times a second to a client within 800 m of one of them, once a second within 2.8 km, every four seconds beyond)
        if (!m.empty()) { std::vector<glm::vec3> where; for (const npc::TaxiPlane& p : M.planes()) where.push_back(p.pos); srv_send_fleet(*net_, 2, m, where, 800.0f); }
    }
    {
        std::istringstream ls(M.take_log());
        if (lg) for (std::string ln; std::getline(ls, ln);) log::infof("[taxi] %s", ln.c_str());
        if (lg >= 2 && (T.say -= dt) <= 0.0f) {
            T.say = 5.0f;
            for (size_t k = 0; k < M.planes().size(); ++k) log::infof("[taxi] %s", M.describe(int(k)).c_str());
        }
    }

    // ---- the sim's aircraft as flights
    const auto& P = M.planes();
    std::vector<SpacejetFlight*> of(P.size(), nullptr);
    for (auto& f : spacejet_->flights) {
        if (f.dead || f.taxi < 0) continue;
        if (size_t(f.taxi) >= P.size() || P[size_t(f.taxi)].phase == npc::TaxiPlane::Gone) { f.dead = true; f.trail.clear(); continue; }
        if (f.destroying) {
            // (shot down: the sim's aircraft is lost - what it held is free - and this one falls as any other)
            if (authority) M.lose(f.taxi);
            if (lg) log::infof("[taxi] aircraft %d is shot down", f.taxi);
            f.taxi = -1; f.home_base = false;
            continue;
        }
        of[size_t(f.taxi)] = &f;
    }
    for (size_t k = 0; k < P.size(); ++k) {
        const npc::TaxiPlane& w = P[k];
        if (of[k] || w.phase == npc::TaxiPlane::Gone) continue;
        SpacejetFlight f{};
        f.home_base = true; f.mode = JetMode::Taxi; f.scale = kTaxiScale; f.taxi = int(k);
        f.thr = 0.0f; f.ab = 0.0f; f.speed = f.prev_speed = w.speed; f.gear_up = w.gear; f.on_wheels = true;
        f.sortie_max = 0;
        taxi_frame(w, f.fwd, f.up);
        f.pos = w.pos + glm::vec3(0.0f, gear_h, 0.0f);
        f.comp[0] = 0.07f; f.comp[1] = f.comp[2] = 0.11f;
        f.id = ++spacejet_->next_id;
        f.prev_pos = f.pos; f.prev_fwd = f.fwd; f.prev_up = f.up;
        spacejet_->flights.push_back(f);
    }
    // (off home's chart nothing of the field is drawn)
    for (auto& f : spacejet_->flights) if (f.taxi >= 0) f.hidden = !home;

    // ---- VIBE_TAXI_SHOT: a picture of a moment
    static const char* shot = std::getenv("VIBE_TAXI_SHOT");
    if (shot && T.shot_state == 0 && home) {
        opts_.screenshot_after_frames = std::max(opts_.screenshot_after_frames, int(frame_number_) + 2);
        if (opts_.max_frames >= 0) opts_.max_frames = std::max(opts_.max_frames, opts_.screenshot_after_frames + 20);
        const std::string what = shot;
        int who = -1, other = -1;
        for (size_t k = 0; k < P.size() && who < 0; ++k) {
            const npc::TaxiPlane& w = P[k];
            const npc::TaxiKind at_kind = w.at >= 0 ? T.net.nodes()[size_t(w.at)].kind : npc::TaxiKind::Way;
            const bool on_rwy = std::abs(w.pos.z - T.net.rwy_z) < T.net.rwy_hw + 20.0f;
            if (what == "turn") { if (w.phase == npc::TaxiPlane::Taxi && std::abs(w.steer) > 0.30f && w.speed > 3.0f && !on_rwy) who = int(k); }
            else if (what == "giveway") {
                if (w.phase != npc::TaxiPlane::Taxi || w.wait == npc::TaxiPlane::Go || w.wait == npc::TaxiPlane::Runway || w.speed > 1.5f) continue;
                for (size_t j = 0; j < P.size(); ++j)
                    if (j != k && P[j].phase == npc::TaxiPlane::Taxi && P[j].speed > 2.0f && glm::distance(P[j].pos, w.pos) < 75.0f) { who = int(k); other = int(j); }
            }
            else if (what == "hold") { if ((w.wait == npc::TaxiPlane::Runway && M.waited(int(k)) > 1.0f) || (w.phase == npc::TaxiPlane::Dwell && at_kind == npc::TaxiKind::Hold && w.speed < 0.05f)) who = int(k); }
            else if (what == "stand") { if (w.phase == npc::TaxiPlane::Shutdown) who = int(k); }
            else if (what == "lineup") { if (w.phase == npc::TaxiPlane::Dwell && at_kind == npc::TaxiKind::LineUp) who = int(k); }
            else if (what == "climb") { if (w.phase == npc::TaxiPlane::Flight && w.agl > 6.0f && w.agl < 30.0f && w.gear < 0.5f) who = int(k); }
            else if (what == "final") { if (w.phase == npc::TaxiPlane::Flight && w.gear < 0.05f && w.agl < 9.0f && w.agl > 2.0f && w.pitch > -0.2f && w.speed < 90.0f && w.pos.x < T.net.rwy_x1 + 300.0f) who = int(k); }
        }
        if (who >= 0) {
            T.shot_state = 1;
            const npc::TaxiPlane& w = P[size_t(who)];
            const glm::vec3 f(std::sin(w.yaw), 0.0f, -std::cos(w.yaw)), r(-f.z, 0.0f, f.x);
            glm::vec3 at = w.pos + glm::vec3(0.0f, 1.2f, 0.0f), eye;
            float h = 3.2f;
            if (other >= 0) {
                const glm::vec3 o = P[size_t(other)].pos, mid = 0.5f * (o + w.pos);
                glm::vec3 d = o - w.pos; d.y = 0.0f;
                const float l = std::max(glm::length(d), 1.0f);
                const glm::vec3 side(-d.z / l, 0.0f, d.x / l);
                eye = mid + side * (0.40f * l + 13.0f) - d * 0.30f; h = 5.0f; at = mid + glm::vec3(0.0f, 1.0f, 0.0f);
            } else if (what == "hold" || what == "lineup") { eye = w.pos - f * 17.0f + r * 8.0f; h = 4.5f; at = w.pos + f * 10.0f + glm::vec3(0.0f, 1.0f, 0.0f); }
            else if (what == "climb" || what == "final") { eye = w.pos + f * 38.0f + r * 22.0f; eye.y -= w.agl; h = 2.0f; }
            else eye = w.pos + f * 15.0f + r * (w.steer > 0.0f ? -10.0f : 10.0f);
            if (const char* e = std::getenv("VIBE_TAXI_SHOT_EYE")) {       // (VIBE_TAXI_SHOT_EYE=<ahead>,<right>,<up>: the eye from the aircraft, by hand)
                float a = 15.0f, b = 10.0f, c = 3.2f;
                if (std::sscanf(e, "%f,%f,%f", &a, &b, &c) == 3) { eye = w.pos + f * a + r * b; eye.y = w.pos.y - w.agl; h = c; at = w.pos + glm::vec3(0.0f, 1.2f, 0.0f); }
            }
            const float eye_h = player_.eye_position().y - player_.position.y;
            const float ground = airfield::level(eye.x) + airfield::kPaveTop;
            player_.position = glm::vec3(eye.x, std::max(eye.y, ground) + h - eye_h, eye.z);
            const glm::vec3 d = at - player_.eye_position();
            player_.yaw = std::atan2(d.x, -d.z);
            player_.pitch = std::atan2(d.y, glm::length(glm::vec2(d.x, d.z)));
            player_.velocity = glm::vec3(0.0f);
            prev_player_position_ = player_.position; globe_moved_player_ = true;
            opts_.screenshot_after_frames = int(frame_number_) + 150;
            if (opts_.max_frames >= 0) opts_.max_frames = opts_.screenshot_after_frames + 20;
            log::infof("[taxi] the picture (%s): %s", shot, M.describe(who).c_str());
            if (other >= 0) log::infof("[taxi] the picture (%s): %s", shot, M.describe(other).c_str());
        } else if (frame_number_ > 30000) {
            T.shot_state = 2;
            log::warnf("[taxi] VIBE_TAXI_SHOT=%s: it did not happen in 30000 frames", shot);
        }
    }
}

// (spacejets.cpp's loop, mode Taxi) one aircraft's pose and what airfield_jet_state, the sound and the lights need
void VulkanEngine::taxi_fly(SpacejetFlight& f, float dt) {
    (void)dt;
    const TaxiWorld& T = TW();
    if (!T.sim || f.taxi < 0 || size_t(f.taxi) >= T.sim->planes().size() || !airfield_) { f.dead = true; return; }
    const npc::TaxiPlane& w = T.sim->planes()[size_t(f.taxi)];
    const float gear_h = spacejet_->half_h * kTaxiScale + airfield_->jet_lift + (airfield_->jet_lift > 0.0f ? 0.02f : 0.0f);
    taxi_frame(w, f.fwd, f.up);
    f.pos = w.pos + glm::vec3(0.0f, gear_h, 0.0f);
    f.speed = w.speed;
    f.gear_up = w.gear;
    f.turn_g = 0.0f;
    f.taxi_engine = w.engine > 0.01f;
    f.taxi_thr = w.engine; f.taxi_ab = w.burner; f.taxi_steer = w.steer;
    f.taxi_ground = w.agl < 0.25f;
    f.taxi_lights = w.lights;
}

// ---- lights
namespace {
struct TaxiLamp { glm::vec3 p; glm::vec3 c; float r; float reach; };
// The lamps of one aircraft that are lit now. (the model: 15 units long and wide, x S)
template <class Flight>
void taxi_lamps(const Flight& f, float S, float now, std::vector<TaxiLamp>& out) {
    if (!f.taxi_lights) return;
    const glm::vec3 fw = glm::normalize(f.fwd), up = glm::normalize(f.up), rt = glm::normalize(glm::cross(fw, up));
    const float ph = float(f.taxi) * 0.37f;
    // (the wing tips, model units from the middle: out, up, back. VIBE_TAXI_TIPS=<out>,<up>,<back>: to try others)
    static const glm::vec3 tip = [] { glm::vec3 t(6.9f, -0.15f, 5.6f); if (const char* e = std::getenv("VIBE_TAXI_TIPS")) std::sscanf(e, "%f,%f,%f", &t.x, &t.y, &t.z); return t; }();
    if (f.taxi_lights & npc::TaxiPlane::Beacon) {
        // (the red beacon on its back: a flash a second)
        const float t = std::fmod(now + ph, 1.1f);
        if (t < 0.16f) out.push_back({ f.pos + up * (0.95f * S) - fw * (1.0f * S), glm::vec3(1.0f, 0.06f, 0.03f) * 5.0f, 0.22f, 10.0f });
    }
    if (f.taxi_lights & npc::TaxiPlane::Nav) {
        out.push_back({ f.pos - rt * (tip.x * S) - fw * (tip.z * S) + up * (tip.y * S), glm::vec3(1.0f, 0.06f, 0.04f) * 2.2f, 0.13f, 5.0f });
        out.push_back({ f.pos + rt * (tip.x * S) - fw * (tip.z * S) + up * (tip.y * S), glm::vec3(0.05f, 1.0f, 0.20f) * 2.2f, 0.13f, 5.0f });
        out.push_back({ f.pos - fw * (7.3f * S) + up * (0.5f * S), glm::vec3(1.0f) * 1.6f, 0.11f, 4.0f });
    }
    if (f.taxi_lights & npc::TaxiPlane::Strobe) {
        // (white strobes at the wing tips: a double flash)
        const float t = std::fmod(now + ph * 2.0f, 1.3f);
        if (t < 0.05f || (t > 0.14f && t < 0.19f)) {
            out.push_back({ f.pos - rt * (tip.x * S) - fw * (tip.z * S) + up * (tip.y * S), glm::vec3(1.0f) * 9.0f, 0.24f, 12.0f });
            out.push_back({ f.pos + rt * (tip.x * S) - fw * (tip.z * S) + up * (tip.y * S), glm::vec3(1.0f) * 9.0f, 0.24f, 12.0f });
        }
    }
    if (f.taxi_lights & (npc::TaxiPlane::TaxiLight | npc::TaxiPlane::Landing)) {
        // (the lamp on the nose leg; its beam: taxi_spot_light)
        const float k = (f.taxi_lights & npc::TaxiPlane::Landing) ? 8.0f : 4.5f;
        out.push_back({ f.pos + fw * (5.7f * S) - up * (1.0f * S), glm::vec3(1.0f, 0.97f, 0.90f) * k, 0.16f, 0.0f });
    }
}
}  // namespace

void VulkanEngine::taxi_light_blobs(const std::function<void(glm::vec3, float, glm::vec3)>& blob, float now) const {
    if (!spacejet_ || !TW().sim) return;
    static std::vector<TaxiLamp> L;
    const glm::vec3 eye = player_.eye_position();
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying || f.taxi < 0 || f.hidden || !f.taxi_lights) continue;
        const float d = glm::distance(f.pos, eye);
        if (d > 4000.0f) continue;
        L.clear();
        taxi_lamps(f, spacejet_->base_scale * f.scale, now, L);
        // (far off a lamp is still a point: no smaller than a little of the distance)
        for (const TaxiLamp& l : L) blob(l.p, std::max(l.r, d * 0.0016f), l.c);
    }
}

void VulkanEngine::taxi_glow_lights(std::vector<glm::vec4>& out) const {
    if (!spacejet_ || !TW().sim || !TW().night) return;
    static std::vector<TaxiLamp> L;
    const glm::vec3 eye = player_.eye_position();
    const float now = static_cast<float>(glfwGetTime());
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying || f.taxi < 0 || f.hidden || !f.taxi_lights || glm::distance(f.pos, eye) > 300.0f) continue;
        L.clear();
        taxi_lamps(f, spacejet_->base_scale * f.scale, now, L);
        for (const TaxiLamp& l : L) {
            if (l.reach <= 0.0f) continue;
            out.push_back(glm::vec4(l.p, l.reach));
            out.push_back(glm::vec4(l.c * 0.35f, 0.0f));
        }
    }
}

// The taxi light (and, on the runway and coming in, the landing light) of the aircraft nearest the eye: a cone
// from its nose leg, as a car's head lights and the player's own landing light are (jeep.cpp) - weighed
// against the day the same way, so it shows from dusk.
bool VulkanEngine::taxi_spot_light(glm::vec4& pos, glm::vec4& dir, glm::vec4& col) const {
    if (!spacejet_ || !TW().sim || !globe::current().home) return false;
    const glm::vec3 eye = player_.eye_position();
    const SpacejetFlight* best = nullptr; float bd = 450.0f;
    for (const auto& f : spacejet_->flights) {
        if (f.dead || f.destroying || f.taxi < 0 || f.hidden || !(f.taxi_lights & (npc::TaxiPlane::TaxiLight | npc::TaxiPlane::Landing))) continue;
        const float d = glm::distance(f.pos, eye);
        if (d < bd) { bd = d; best = &f; }
    }
    if (!best) return false;
    const float sun_deg = env_->sun_elev > -999.0f ? env_->sun_elev : rt_.sun_pitch_deg;
    const float k = std::min(1.0f, 14.0f / daylight_lux(sun_deg, env_->cloud_direct));
    if (k < 2e-4f) return false;
    const bool landing = (best->taxi_lights & npc::TaxiPlane::Landing) != 0;
    const float S = spacejet_->base_scale * best->scale;
    const glm::vec3 fw = glm::normalize(best->fwd), up = glm::normalize(best->up);
    pos = glm::vec4(best->pos + fw * (5.8f * S) - up * (0.9f * S), landing ? 500.0f : 160.0f);
    dir = glm::vec4(glm::normalize(fw - up * (landing ? 0.07f : 0.10f)), std::cos(glm::radians(landing ? 16.0f : 24.0f)));
    col = glm::vec4(glm::vec3(1.0f, 0.97f, 0.92f) * ((landing ? 140.0f : 55.0f) * k), std::cos(glm::radians(landing ? 7.0f : 11.0f)));
    return true;
}


// (net_audit.cpp, VIBE_LOG_NET) the aircraft that taxi: phase and place
std::string taxi_audit() {
    const TaxiWorld& T = TW();
    if (!T.sim) return "none";
    std::string o = std::to_string(T.sim->planes().size()) + ":";
    for (const npc::TaxiPlane& p : T.sim->planes()) { char t[64]; std::snprintf(t, sizeof(t), " %d (%.1f, %.1f)", int(p.phase), double(p.pos.x), double(p.pos.z)); o += t; }
    return o;
}

}  // namespace vibe
