#pragma once
// A car (jeep.cpp): what is kept about each one - its model's parts in jeep_draw_, its kind's
// numbers, its state, its view, its sound, its place on the network. One per car: the players'
// cars (jeep_all_) and the models lent to the NPC traffic (npc_cars_). Shared by jeep.cpp and
// car_damage.cpp (moved here from jeep.cpp, 2026-11-27).
#include "engine/vk_engine.h"
#include "engine/physics_world.h"
#include "engine/car_lamps.h"
#include "npc/car_body.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <future>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::JeepState {
    bool loaded = false;
    std::string dir;                   // assets/<dir>
    size_t draw_first = 0;             // its first part in jeep_draw_
    bool posed = false;                // it stands somewhere (st is valid)
    PhysicsWorld::VehicleDesc tune;    // what kind of car it is
    // Tyre marks (per wheel: points along the ground, strength 0 = the end of a mark) and smoke.
    struct Mark { glm::vec3 p, side; float a; };
    std::vector<Mark> marks[4];
    struct Puff { glm::vec3 p, v; float age, life, size, seed, bright; bool engine = false; };     // (engine: the bonnet's smoke - rises from the car, not kept out of its box)
    std::vector<Puff> puffs;
    // The body's box in the car's frame (between the wheels' outer faces, nose to tail): what smoke stays out of.
    void body_box(float& hx, float& z0, float& z1) const {
        hx = 0.0f; z0 = 0.0f; z1 = 0.0f;
        for (int w = 0; w < 4; ++w) {
            hx = std::max(hx, std::abs(wheel_pos[w].x) + 0.5f * wheel_width);
            z0 = std::min(z0, wheel_pos[w].z - wheel_radius - 0.45f); z1 = std::max(z1, wheel_pos[w].z + wheel_radius + 0.45f);
        }
        hx += 0.12f;
    }
    float puff_acc = 0.0f;
    float dust_acc[4] = {};       // (jeep_marks: the wheels' dust as GPU particles, engine/gpu_particles.h)
    float test_t = 0.0f;
    float tc = 1.0f;                   // traction control: the share of the throttle let through
    // Turbo boost (Sprint, while on the throttle): a tank of 3.2 s of extra push. It fills again by
    // itself once the boost has been off for a moment; run dry, it has to come back to a quarter first.
    float turbo = 1.0f, turbo_idle = 0.0f;
    bool  turbo_dry = false, boosting = false;
    // A burnout (handbrake + throttle from a standstill: jeep_tick): the front brakes hold, the
    // rear wheels spin. Held until the handbrake is let go - then it launches.
    bool  burnout = false;
    float squeal = 0.0f;               // how hard its tyres slide on a hard surface now (jeep_marks): the squeal's level
    // The view widens a few degrees with speed and with the boost (jeep_fov_extra), and shakes a
    // little while boosting.
    float fov_extra = 0.0f, boost_k = 0.0f;
    // Snow lying on it (winter: scene UBO car_snow, scene_ubo.glsl snow_cover): 1 all there, 0 gone.
    // Blown off by driving - speed x time, gone after about a minute - and settling again on a
    // car that stands in falling snow.
    float snow = 1.0f;
    // Its own wetness 0..1 and whether a roof is over it (engine/weather_surface.h car_weather_step;
    // jeep.cpp car_weather_tick): wet in the open in rain, dries under a roof and as it drives.
    // From 2026-12-01 `snow` above is absolute (0..1 of a full cover), not a share of the ground's.
    float wet = 0.0f;
    bool  roofed = false;
    float roof_check = 0.0f;           // (real seconds to the next look up for a roof)
    // Lights: head lights on / off (L), brake lights by the pedal. Where they are (the car's
    // frame), and which drawn parts are lamps (1 head, 2 tail).
    bool      lights_on = false, prev_l = false, prev_mm = false;
    // A VEHICLE'S OWN WORK (2026-12-01, "drive every car": jeep.cpp car_work_tick): an ambulance's siren and
    // light bar, a tipper's body up / down - both on the vehicle function key G (Action::Vehicle) - and the load in it - replicated in net::CarState::extra.
    bool      siren = false, prev_g = false, prev_t = false;
    float     tip = 0.0f, tip_want = 0.0f, load = 0.0f;
    // Its sound (car_audio_tick): the sample set, and what the engine does.
    int       snd_set = -2;            // -2: not asked for yet; -1: none
    bool      snd_running = false, snd_has_last = false;
    float     snd_rpm = 900.0f, snd_load = 0.0f, throttle_in = 0.0f;
    float     snd_vol = 0.0f;                   // the loudness its voice has now: it follows what it should be, never jumps
    bool      snd_far = false;                  // ... and whether it is the cheap far voice
    int       snd_gear = 0;
    glm::vec3 snd_last{0.0f}, snd_vel{0.0f};
    bool      dusk_lit = false;        // its lights were put on by the dusk (once: L still switches them)
    float     brake_in = 0.0f;
    int8_t    dir_brake = 0;       // braking to a stop before going the other way: +1 to go forward, -1 to reverse (jeep_tick)
    glm::vec3 head[2]{ { -0.4f, 0.85f, -1.8f }, { 0.4f, 0.85f, -1.8f } }, tail[2]{ { -0.6f, 0.6f, 1.8f }, { 0.6f, 0.6f, 1.8f } };
    std::vector<uint8_t> kind;         // each drawn part's lamp section (engine/car_lamps.h Section; 0: not a lamp)
    // THE LAMPS AS SECTIONS (2026-12-03; engine/car_lamps.h, vk_engine/car_lamps.cpp). `spots`: the clusters of
    // emitting triangles of the model (the car's frame): middle, axis, half width / height / depth, area, the
    // share of its section's glare it carries. What the car does for them: backing, indicating (1 left, 2
    // right, 3 hazard lights - `hazard_t` seconds of them left after a crash), found from how the body moves.
    struct LampSpot { glm::vec3 p{0.0f}, axis{0.0f, 0.0f, -1.0f}; float hw = 0.05f, hh = 0.05f, hd = 0.02f, area = 0.0f, share = 1.0f; uint8_t sec = 0; };
    std::vector<LampSpot> spots;
    bool      lamp_has_brake = false, lamp_rev = false, lamp_has_prev = false;
    uint8_t   lamp_blink = 0;
    float     hazard_t = 0.0f, lamp_speed = 0.0f, lamp_steer = 0.0f;
    glm::vec2 lamp_p{0.0f}, lamp_f{0.0f, -1.0f};
    car_lamps::Indicate lamp_ind;
    car_lamps::State lamp_state(double now, int test) const {
        car_lamps::State s;
        s.lights = lights_on; s.running = snd_running || driving || net_driven;
        s.braking = braking(); s.reversing = lamp_rev; s.blink = lamp_blink; s.has_brake = lamp_has_brake;
        // (no two cars flash in step: each by its own place in memory)
        s.blink_on = car_lamps::flasher_on(now, float((reinterpret_cast<uintptr_t>(this) >> 6) % 97u) / 97.0f);
        if (test & 1) s.lights = true;
        if (test & 2) s.braking = true;
        if (test & 4) s.blink |= 1;
        if (test & 8) s.blink |= 2;
        if (test & 16) s.reversing = true;
        if (test & 32) s.running = true;
        if (test & 64) s.blink_on = true;
        return s;
    }
    std::vector<uint8_t> painted;      // which drawn parts carry the body's paint
    uint32_t  wheel_hub = 0;           // which parts of the wheel's file sit on the hub carrier and do not spin (bit i: part i - the caliper)
    npc::BodySway sway;                // an NPC car's body on its springs: lean and dive (npc/car_body.h; npc_cars_place)
    car_lamps::BrakeLamp brake_lamp;   // an NPC car's brake lamp: from its smoothed deceleration (engine/car_lamps.h; npc_cars_place)
    int       cam_mode = 1;            // the view: 0 near, 1 medium, 2 far, 3 from the driver's seat (middle mouse button)
    // The chase view's own: how much the car tumbles (0 on its wheels .. 1 rolling / in the air)
    // and the way it is heading on the ground plan, both followed smoothly (jeep_after_sim).
    float     cam_tumble = 0.0f;
    glm::vec2 cam_head{0.0f, -1.0f};
    float     cockpit_yaw = 0.0f, cockpit_pitch = 0.0f;       // the driver's head turned (right mouse button), seat view
    glm::quat cockpit_q{1.0f, 0.0f, 0.0f, 0.0f};              // the seat view: the body's turn, followed within ~50 ms (jeep_after_sim)
    bool      cockpit_q_set = false;
    float     view_roll = 0.0f;                               // the seat view's roll about the line of sight (jeep_view_roll)
    float     cam_h = 1.45f;
    // The driver: where his hips are (the car's frame), how far his legs are stretched
    // (0 an upright seat .. 1), and the steering wheel's rim radius.
    glm::vec3 hip{-0.4f, 0.76f, 0.42f};
    float     legs = 0.0f, rim_r = 0.18f;
    float     rear_lift = 0.0f;      // (2026-12-03: rear wheels larger than the front ones - car.json wheel_radius_rear, wheel_rear.mesh - are drawn this much higher; the physics has one radius, the front's)
    // THE DRIVER'S EYE (the seat view, and where getting in ends), the car's frame: over this car's own seat,
    // 0.78 m above the hips (2026-12-03, "when stepping in a car the camera position is too low": it was
    // 0.70 for every car - the dashboard filled a third of the picture), held 7 cm under this car's roof and
    // never lower than it was. VIBE_COCKPIT_EYE=<x>,<y>,<z> sets the offset from the hips (jeep.cpp).
    float eye_up = 0.0f;
    glm::vec3 seat_eye() const {
        float roof = 0.0f;
        for (const auto& b : boxes) if (std::abs(b.center.z - hip.z) < b.half_extents.z + 0.2f) roof = std::max(roof, b.center.y + b.half_extents.y);
        float up = 0.78f;
        if (roof > hip.y + 0.5f) up = std::clamp(roof - 0.07f - hip.y, 0.70f, 0.78f);
        if (eye_up > 0.0f) up = eye_up;      // (the car's file says: "eye_up" - a low roof whose lining is well under the body's boxes, the muscle car)
        return hip + glm::vec3(0.0f, up, -0.10f);
    }
    // Where the driver's feet and back go, measured from the car's model and written in its
    // file (docs/animation/actions.md "At the wheel"): "pedal_gas" the middle of the
    // accelerator's pad, "floor_y" the footwell's floor, "foot_rest" x and z of the left heel,
    // "seat_back_deg" how far the backrest leans. has_feet: the file has them.
    glm::vec3 pedal{0.0f};
    glm::vec2 foot_rest{0.0f};
    float     floor_y = 0.0f, back_deg = -1.0f;
    bool      has_feet = false;
    // What is drawn: the body's parts, four wheels' and the steering wheel's - in this order
    // in jeep_draw_. `local`: each part's bounds in its own frame.
    size_t n_body = 0, n_wheel = 0, n_steer = 0;
    // THE FRONT DOORS open. The models have no doors of their own - a body is one skin with
    // the gaps drawn on it - so the two front doors are cut out of body.mesh when the car is
    // loaded: every triangle whose middle lies in the door's box (beside the front seat, from
    // the sill up, from the windscreen pillar back to the one behind the seat) is the door's,
    // outer skin, glass, mirror and inner trim alike. Each turns on a hinge down its front
    // edge. Shut, it is the same triangles in the same place: nothing shows. After the
    // steering wheel in jeep_draw_: the left door's parts, then the right's.
    size_t    n_door[2] = { 0, 0 };
    glm::vec3 door_hinge[2]{};
    float     door[2] = { 0.0f, 0.0f };        // 0 shut .. 1 open
    float     door_want[2] = { 0.0f, 0.0f };   // what somebody getting in or out asks (npc_cars_place)
    float     door_hold = 0.0f;                // the player got in or out: the driver's door stands open this long yet
    float     door_drive[2] = { -1.0f, -1.0f };     // the door as somebody's hand moves it (getting in or out: car_entry.cpp), < 0: by itself
    float     door_open_rad = 1.12f;     // how far a door opens (npc/car_handling.h kCarEntry)
    int       entry_variant = 2;         // how the body gets in (car_entry::Variant)
    float     entry_handle_up = 0.58f, entry_t_in = 1.30f;
    float     lean_rad = 0.70f, lean_out = 0.25f;      // a passenger leaning out to shoot (kCarEntry)
    // DETACHABLE PIECES (car_damage.cpp "PIECES"): the bumpers, the bonnet, the mirrors - cut out of
    // body.mesh at load by the same kind of rule as the doors (car_damage::piece_of). In jeep_draw_
    // after the doors: the parts of piece 3, then 4 .. 10 (car_damage::Piece). n_piece[0..2] unused.
    size_t    n_piece[11] = {};          // (car_damage::kPieces)
    size_t    n_cap[11] = {};        // a dark panel behind piece 1 .. 5, shown once it came off (after the pieces in jeep_draw_)
    glm::vec3 piece_lo[11]{}, piece_hi[11]{};    // each piece's bounds (the car's frame; doors too)
    // THE WINDOWS (car_damage::Window, 2026-11-28): the glass taken out of the body and the pieces at load, one part
    // each, after the caps in jeep_draw_; drawn with the piece that holds it (win_host: 0 the body, a door, the
    // tailgate), gone once broken, a door's wound down by win_down (0 .. 1: a passenger leaning out).
    size_t    n_win[6] = {};
    int       win_host[6] = {};
    glm::vec3 win_lo[6]{}, win_hi[6]{};
    float     win_down[2] = { 0.0f, 0.0f };
    // MACHINES (2026-12-05, engine/machine_drive.h; car.json "axles_extra", "front_pivot"): after the windows in jeep_draw_,
    // the wheels of up to two more rear axles (n_xaxle x 2 copies of the rear wheel's n_xwheel parts, xaxle_dz metres behind
    // the rear one), then an articulated machine's front half (front.mesh, n_front parts, turned about front_pivot).
    size_t    n_xaxle = 0, n_xwheel = 0, n_front = 0;
    float     xaxle_dz[2] = { 0.0f, 0.0f };
    glm::vec3 front_pivot{0.0f};
    size_t    n_parts() const { size_t n = n_body + 4 * n_wheel + n_steer + n_door[0] + n_door[1]; for (int p = 3; p < 11; ++p) n += n_piece[p]; for (int p = 0; p < 11; ++p) n += n_cap[p]; for (int w = 0; w < 6; ++w) n += n_win[w]; return n + 2 * n_xaxle * n_xwheel + n_front; }
    // THE GROUND UNDER EACH WHEEL (jeep.cpp car_surface): its grip and its drag, followed smoothly.
    float     surf_grip[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, surf_drag[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float     water_depth = 0.0f;      // the deepest corner's water over the car's underside (m; jeep.cpp THE CAR IN WATER)
    int       surf_kind[4] = { 0, 0, 0, 0 };
    float     flex_show = 0.0f;                // how much of the cage's live twist and bend the drawn body shows (npc/car_handling.h; 0: none)
    float     air_t = 0.0f;                    // seconds with no wheel on the ground (air control waits for it)
    bool      was_driving = false;
    std::vector<std::pair<glm::vec3, glm::vec3>> local;
    // From jeep.json.
    glm::vec3 wheel_pos[4]{};
    float     wheel_radius = 0.40f, wheel_width = 0.26f;
    glm::vec3 seat{-0.4f, 1.28f, 0.42f}, exit_left{-1.92f, 0.0f, 0.15f}, exit_right{1.92f, 0.0f, 0.15f};
    glm::vec3 steering_hub{-0.4f, 1.0f, -0.02f};
    float     steering_tilt = 38.0f;
    std::vector<PhysicsWorld::StaticBox> boxes;
    // Running.
    bool      spawned = false, driving = false;
    PhysicsWorld::VehicleState st{};
    glm::mat4 body_prev{1.0f};
    float     steer = 0.0f, steer_wheel = 0.0f;
    float     upside_t = 0.0f;
    // The camera.
    float     cam_dist = 4.6f, look_idle = 10.0f;
    float     cam_yaw = 0.0f, orbit_yaw = 0.0f, orbit_pitch = 0.0f;      // the view: behind the jeep, + where the driver looks
    bool      look_held = false;
    bool      look_back = false;          // the controller's look back (R3 held, game/pad_map.h): the view turned round
    glm::vec3 cam_pos{0.0f};
    bool      cam_init = false;
    // The ground patch and the obstacles.
    struct Patch { std::vector<float> h; glm::vec2 org{0.0f}; glm::vec2 centre{0.0f}; };
    std::future<Patch> patch_job;
    // (jeep.cpp) a patch round centre c, rows [j0, j1) - the same on any thread; and THE NEXT CAR'S FIRST PATCH, started
    // while the player walks to it (prefetch_patch; one for all cars, taken by jeep_feed_world when it fits).
    struct PatchPrefetch { std::future<Patch> job; glm::vec2 c{1e9f}; uint32_t rev = ~0u; int line = -3; size_t pads = ~size_t(0); };
    static PatchPrefetch& patch_prefetch() { static PatchPrefetch p; return p; }
    static void patch_start(Patch& P, glm::vec2 c);
    static void patch_rows(Patch& P, int j0, int j1, float wl, const std::vector<DrivePad>& pads, int my_line);
    static void prefetch_patch(VulkanEngine& E);
    // Multiplayer (jeep_net_*): who simulates it. net_mine: this machine, and it tells the
    // others. net_owner: another player's machine (their id) - it is drawn from their states.
    bool      net_mine = false, net_driven = false;      // (net_driven: its owner sits at the wheel)
    uint32_t  net_owner = 0;
    float     net_roll[4]{ 0.0f, 0.0f, 0.0f, 0.0f };     // the wheels' turn, carried on from their speed
    float     net_send = 0.0f;                           // seconds until its next state goes out
    uint16_t  net_key = 0;                               // which car it is, the same on every machine (net_state.h car_key_*: init_jeep, npc_car_make)
    bool      braking() const { return (driving || net_owner != 0) && brake_in > 0.05f; }
    bool      patch_busy = false, patch_valid = false;
    glm::vec2 patch_centre{1e9f};
    glm::vec2 obst_centre{1e9f};
    size_t    obst_sig = 0;
};

}  // namespace vibe
