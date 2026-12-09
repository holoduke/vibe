#pragma once

#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/geometric.hpp>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <vector>

namespace vibe {

// Thin Jolt wrapper. Owns a PhysicsSystem ready for non-player rigid bodies
// (dynamic crates, projectiles, ragdolls). The player movement is *not* run
// through this — Quake-feel needs the custom kinematic code.
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Advance simulation by dt seconds. Internally subdivides if dt is large.
    void step(float dt);

    // Body count snapshot — handy for log diagnostics.
    int body_count() const;

    // Add a static box AABB to the world (for matching the level geometry to Jolt).
    void add_static_box(glm::vec3 center, glm::vec3 half_extents);

    // Batch-add many static boxes in one BodyInterface call. ~10x faster
    // than calling add_static_box per brush at level load (Jolt's
    // AddBodiesPrepare/Finalize amortizes the body-mutex acquire and the
    // broadphase tree rebuild). Bodies stay disabled until prepare returns.
    struct StaticBox { glm::vec3 center; glm::vec3 half_extents; };
    void add_static_boxes(const StaticBox* boxes, size_t count);
    // Removes the static box that was added with this centre and these half extents (to the
    // centimetre) - a sheet of glass that bolts fly through from now on (glass.cpp). False when
    // there is none (a box that went into a compound is not found). It removes only a body add_static_box(es) made;
    // a box in a static cell (static_set_group) is taken out of its cell and the cell rebuilt - never the cell's body
    // itself (2026-12-07: the cell kept the dead id and later destroyed another body in that slot).
    bool remove_static_box(glm::vec3 center, glm::vec3 half_extents);
    void add_static_box_compounds(const StaticBox* boxes, size_t count, float cell = 128.0f);
    // Removes every compound added above (the forest is being re-planted).
    void clear_static_box_compounds();

    // ---- THE WORLD'S STATIC COLLIDERS, STREAMED BY CELL (static_cells.h; docs/ARCHITECTURE.md
    // "Static colliders by cell"). Boxes are handed over in groups and kept in 128 m cells; a cell
    // is ONE static body (a compound of all its boxes, its own bounding-volume tree) only while
    // something needs it: the places given to static_stream() and every body of this world that
    // moves (crates, bolts, sparks, ragdolls, the vehicle). Out of reach it is freed. Raycasts,
    // the vehicle's wheels and everything else query these bodies as any other.
    enum StaticGroup : int { kStaticWorld = 0, kStaticVegetation = 1, kStaticSite = 2, kStaticPaving = 3, kStaticPlaces = 4, kStaticGroups = 5 };      // (kStaticPlaces: the place packages' boxes - package_stream.cpp, set again when the set changes)      // (kStaticPaving: the sloping paved pads' triangles - world.cpp phys_stream_tick)
    // Replaces everything group `group` had (count 0: empties it). Live cells are rebuilt on the worker; the old body stays until then.
    void static_set_group(int group, const StaticBox* boxes, size_t count);
    // Removes the group's boxes whose centre lies within `tol` (XZ) of any point (trees blown down); live cells rebuilt at once.
    size_t static_remove_at(int group, const glm::vec2* xz, size_t n, float tol);
    // The rock formations (rock_formations_gpu.cpp) in the same cells: every placement of a triangle-mesh piece
    // (mesh_pieces_build_async) the world has, handed over whole whenever it changes. A cell's rocks are a second
    // body of that cell (their friction is the rock's, 0.8); only cells whose list changed are rebuilt. A piece
    // whose shape is still being built is added to its cells when it is there.
    // Triangles of group `group` (three corners each, world), each in the cell of its middle; a cell's triangles are one mesh
    // in that cell's body. For a surface boxes cannot make smooth (the stone bridge's deck). Replaces what the group had.
    void static_set_triangles(int group, const glm::vec3* corners, size_t count);
    struct StaticMesh { int piece = -1; glm::vec3 pos{0.0f}; float yaw = 0.0f, scale = 1.0f, tilt = 0.0f; };
    void static_set_meshes(const StaticMesh* meshes, size_t count);
    // A place that needs the static world: the cells within `want` m (built on the worker), within `urgent` m (there before
    // this returns). Called once a frame, before the simulation.
    struct StreamPlace { glm::vec3 pos{0.0f}; float want = 512.0f, urgent = 96.0f; };
    void static_stream(const StreamPlace* places, size_t n);
    // Remove the compound boxes whose centre lies within `tol` (XZ) of any
    // given point and rebuild the affected cells. Returns boxes removed.
    size_t remove_compound_boxes_at(const glm::vec2* xz, size_t n, float tol);
    // Push edited heights (row-major, `stride` floats per row, same indexing
    // as the heightfield samples) for the sample rectangle [x0..x1]x[z0..z1]
    // into the live heightfield in place (craters). Block-aligned inside.
    // `heights` may hold only a part of the grid: its first sample is grid sample (hx0, hz0) - it must
    // then reach the block-aligned rectangle round [x0..x1]x[z0..z1] (blocks are 8 samples).
    void update_heightfield_region(const float* heights, int stride,
                                   int x0, int z0, int x1, int z1, int hx0 = 0, int hz0 = 0);

    // Voxel-building collision: replace the single static body that
    // represents the destructible voxel shape with a fresh one built from
    // `count` world-space boxes (one StaticCompoundShape → one Jolt body,
    // so it never threatens the body cap regardless of box count). Pass
    // count == 0 to just remove the existing body. Called at voxel init and
    // rebuilt after every carve. Projectiles collide with this for
    // shoot-to-destroy; the player uses the same boxes via game::collision.
    void set_voxel_collision(const StaticBox* boxes, size_t count);

    // Triangle-mesh colliders shared by many placements (the rock formations:
    // rock_formations_gpu.cpp). mesh_pieces_build_async() makes one Jolt MeshShape per piece
    // from its triangles (three corners each, in the piece's own axes) on a worker thread;
    // mesh_piece_ready() says when a piece's shape is there. add_mesh_instance() stands a
    // static body of that shape at a place, turned about the vertical and scaled (0 = not
    // ready / failed); remove_mesh_instance() takes it away. Everything collides with these:
    // the car's body and wheels, crates, debris.
    void mesh_pieces_build_async(std::vector<std::vector<glm::vec3>> pieces);
    bool mesh_piece_ready(int piece) const;
    bool mesh_piece_failed(int piece) const;     // (no shape will ever come: too few triangles, or Jolt refused it)
    uint32_t add_mesh_instance(int piece, glm::vec3 pos, float yaw, float scale, float tilt = 0.0f);   // (tilt: then about its own x - rockf::Inst::tilt)
    void remove_mesh_instance(uint32_t id);

    // Add a procedural heightmap as a single Jolt HeightFieldShape static
    // body. `dim` is the cell count per side; `samples` must be of size
    // (dim+1) * (dim+1) and laid out row-major (x outer, z inner — matching
    // Heightmap::at). `origin_xz` is the world-space corner the (0,0) cell
    // sits at; `cell_size` is the world distance between adjacent samples.
    void add_static_heightfield(const float* samples, int dim,
                                glm::vec2 origin_xz, float cell_size);
    // The same on a worker thread (start-up: the 0.7 s build overlaps the
    // texture loading). finish_async() waits for it; step() does too.
    void add_static_heightfield_async(std::vector<float> samples, int dim,
                                      glm::vec2 origin_xz, float cell_size);
    void finish_async();

    // Engine-side body handle (cached BodyID). Storing this on each
    // dynamic prop / particle / projectile lets the read-only queries skip
    // the unordered_map lookup in physics_world.cpp. 0 = invalid.
    //
    // *** HOT PATH ADVISORY ***
    // Any per-frame loop that touches multiple bodies (projectile update,
    // dyn-prop pose cache, particle TTL pass, AABB rebuild, TLAS instance
    // write) MUST cache `handle_of(id)` ONCE at spawn time and call only
    // the `_h` variants below thereafter. The id-keyed overloads
    // (get_body_world_matrix, get_linear_velocity, is_body_active,
    // apply_impulse) walk an unordered_map per call — fine for one-shot
    // queries, ruinous for combat where dozens of bodies are queried
    // every frame. Canonical examples: Projectile::jolt_handle (see
    // combat.cpp), DynamicProp::jolt_handle, Particle::jolt_handle —
    // they're cached at spawn for exactly this reason.
    using BodyHandle = uint32_t;
    BodyHandle handle_of(uint32_t id) const;
    bool get_body_world_matrix_h(BodyHandle h, glm::mat4& out) const;
    bool is_body_active_h(BodyHandle h) const;
    glm::vec3 get_linear_velocity_h(BodyHandle h) const;
    void apply_impulse_h(BodyHandle h, glm::vec3 impulse);

    // Spawn a dynamic box; returns an opaque body id (uint32_t).
    // `euler_radians` is XYZ Euler order (pitch, yaw, roll) — pass {0,0,0} for upright.
    uint32_t add_dynamic_box(glm::vec3 center, glm::vec3 half_extents,
                             glm::vec3 euler_radians = glm::vec3(0.0f),
                             float density = 1000.0f);

    // Spawn a dynamic cylinder (axis = Y in local space) with continuous
    // collision detection (Jolt's `LinearCast` motion quality). The body is
    // sweep-cast at the start of each physics step, so a fast projectile
    // CANNOT tunnel through a thinner box between ticks. Used for bullets.
    //   `orientation` is the quaternion that rotates the local +Y axis to the
    //   firing direction (so the cylinder points along travel).
    //   `linear_velocity` is set at creation (m/s, world space).
    //   `mass` is in kg (explicit, not density-derived).
    uint32_t add_dynamic_cylinder_ccd(glm::vec3 center,
                                      float radius, float half_length,
                                      glm::quat orientation,
                                      glm::vec3 linear_velocity,
                                      float mass);

    // Spawn a small dynamic sphere — used as a hit-effect particle. Bounces
    // realistically off everything in the world via Jolt's collision response
    // (this is exactly the "particles bounce off material and ground/walls"
    // requirement). `restitution` 0..1 (0=no bounce, 1=perfectly elastic).
    uint32_t add_dynamic_sphere(glm::vec3 center, float radius,
                                glm::vec3 linear_velocity,
                                float mass,
                                float restitution = 0.5f,
                                float friction = 0.4f);

    // World matrix (translation + rotation) for rendering. False if id missing.
    bool get_body_world_matrix(uint32_t id, glm::mat4& out) const;

    // True if the body is awake (Jolt is still simulating it). When a dynamic
    // body settles and Jolt sleeps it, its transform stops changing — callers
    // can skip recomputing per-frame derived state (AABB, render matrix). False
    // for unknown ids and for sleeping bodies.
    bool is_body_active(uint32_t id) const;

    // Current linear velocity in world space (m/s). Returns (0,0,0) if id is
    // missing. Used by projectile bookkeeping to detect bounce / impact.
    glm::vec3 get_linear_velocity(uint32_t id) const;

    // A ragdoll: capsules joined at their ends. Part i is the capsule from `a` to `b` (world);
    // it hangs on part `parent` (which comes before it; -1 for the first) at `a`. `hinge`: the
    // joint only bends about `axis` between lim_min and lim_max (rad, 0 = as it is now);
    // otherwise it may swing `cone` radians any way from how it is now, and twist a little.
    // Parts that are joined do not collide with each other.
    // ANATOMICAL CONES (2026-12-01, engine/ragdoll_joints.h): with `twist1` set (non-zero) the cone
    // is not round the limb as it is now but round `twist1` (world, fixed in the parent), fore/aft
    // half-angle `cone` toward `plane1`, sideways `cone_side`; `twist2`/`plane2` are the child's own
    // axis and twist reference (world, fixed in the child); twist between twist_min and twist_max.
    // `friction`: the joint's friction torque (N m).
    struct RagdollPart {
        glm::vec3 a{0.0f}, b{0.0f};
        float radius = 0.05f, mass = 5.0f;
        int   parent = -1;
        bool  hinge = false;
        glm::vec3 axis{1.0f, 0.0f, 0.0f};
        float lim_min = 0.0f, lim_max = 0.0f, cone = 0.6f;
        glm::vec3 twist1{0.0f}, plane1{0.0f}, twist2{0.0f}, plane2{0.0f};
        float cone_side = 0.6f, twist_min = -0.5f, twist_max = 0.5f, friction = 4.0f;
        // Flesh the capsule does not hold (2026-12-01): a box with it in the same body (world, at creation) -
        // the foot on the shin, the hand on the forearm, the skull on the neck, the buttocks on the pelvis.
        bool box = false;
        glm::vec3 box_center{0.0f}, box_half{0.0f};
        glm::quat box_rot{1.0f, 0.0f, 0.0f, 0.0f};
    };
    // `floor_point` / `floor_normal`: a floor of its own under it (a slab 16 m across through
    // that point), for where the ground the game stands on is not the physics' ground - the
    // paved road, the world beyond the home terrain. Removed with the ragdoll.
    // `ground` (2026-11-30): THE REAL GROUND under it instead - a height field of ground_n x
    // ground_n heights (rows along z) from ground_origin, ground_cell apart, as a car has under
    // it (vehicle_set_ground): the body lies on the slope, the kerb, the pad's edge as they are.
    // With it the flat slab is made only if floor_point is given too (a floor in a building
    // that the physics does not have).
    uint32_t add_ragdoll(const RagdollPart* parts, size_t n, glm::vec3 linear_velocity,
                         const glm::vec3* floor_point = nullptr, glm::vec3 floor_normal = glm::vec3(0.0f, 1.0f, 0.0f),
                         const float* ground = nullptr, int ground_n = 0, glm::vec2 ground_origin = glm::vec2(0.0f), float ground_cell = 0.5f);
    bool ragdoll_part(uint32_t id, size_t part, glm::vec3& pos, glm::quat& rot) const;   // centre + orientation
    void ragdoll_impulse(uint32_t id, size_t part, glm::vec3 impulse, glm::vec3 at);
    void ragdoll_set_velocity(uint32_t id, size_t part, glm::vec3 v);      // (a body that was moving when it became the physics')
    bool ragdoll_active(uint32_t id) const;
    // (2026-12-03, npc/hit_physics.h) No part of it faster than `max_speed` (a body that was shot falls - whatever
    // pushed it); the fastest part's speed before that. And one part's velocity.
    float ragdoll_limit_speed(uint32_t id, float max_speed);
    glm::vec3 ragdoll_part_velocity(uint32_t id, size_t part) const;
    float gravity() const;      // the world's fall (m/s2; 25, for the feel of a jump - ragdolls and props fall at it)
    // A body in water (2026-11-29): Jolt's own buoyancy - the shape's volume under the plane y = surface_y lifts
    // it by `buoyancy` x its weight when all under (1 neutral, < 1 sinks, > 1 floats) at its centre of buoyancy
    // (so it rights itself and tips as a real one), and the water drags it toward `fluid_vel`. Wakes it if it
    // slept. True if any of it is under. `out_pos`/`out_vel`: where it is and how it moves (for the caller's splash).
    bool water_float_h(BodyHandle h, float surface_y, glm::vec3 fluid_vel, float buoyancy, float dt);
    bool body_state_h(BodyHandle h, glm::vec3& out_pos, glm::vec3& out_vel) const;
    void remove_ragdoll(uint32_t id);
    // WHAT A FALLEN BODY LIES ON BESIDES THE WORLD (layer CORPSE: only ragdolls meet these; a
    // walker, a bolt and the driven car do not). Furniture that has no collider of its own (a
    // chair is sat on, not walked into): boxes turned by `yaw`, made once and kept. And the
    // cars that have no physics (the NPC cars, the parked ones): keyed bodies moved, not
    // simulated (kinematic), given anew while a body lies near them - one in the list is made or
    // moved there over `dt`, one no longer in it is removed.
    struct CorpseProp { glm::vec3 center{0.0f}, half_extents{0.1f}; float yaw = 0.0f; };
    void corpse_props_add(const CorpseProp* boxes, size_t n);
    struct CorpseCar { uint32_t key = 0; glm::mat4 body{1.0f}; const StaticBox* boxes = nullptr; size_t n_boxes = 0; };
    void corpse_cars_set(const CorpseCar* cars, size_t n, float dt);
    size_t corpse_cars_count() const;
    // A body that died in a car is held to it (a seat belt, 2026-12-01): part `part` of ragdoll `rag`
    // stays within `slack` m of where it is now, in the frame of the corpse car `car_key`
    // (corpse_cars_set). While that car moves the ragdoll is kept awake. Removed with either.
    bool ragdoll_pin_to_corpse_car(uint32_t rag, size_t part, uint32_t car_key, float slack);

    // Remove and destroy a previously-added dynamic body.
    void remove_body(uint32_t id);
    // A LOOSE PIECE of something that broke (2026-12-04, roadside_break.cpp: a sign's top with its plate, a lamp's
    // pole): boxes in its own frame as one dynamic body at `pos`/`rot`, of `mass` kg (inertia from the boxes), born
    // moving. And a static height field of n x n heights (rows along z) from `origin`, `cell` apart: the ground under
    // such a piece where the physics has none (beyond the home tile). Both are removed with remove_body.
    uint32_t add_debris_compound(const StaticBox* boxes, size_t n, glm::vec3 pos, glm::quat rot, float mass, glm::vec3 linvel, glm::vec3 angvel);
    uint32_t add_ground_patch(const float* heights, int n, glm::vec2 origin, float cell);
    // THE TYRE WALLS (2026-12-05; engine/tyre_wall.h, vk_engine/places/tyre_walls.cpp): a stack of n tyres (n = 1:
    // one) as one rubber body - n cylinders of radius r and half height hh one over another along its own y, its
    // origin at the middle of its lowest face - each of `mass` kg with `inertia` (about its axis, about a
    // diameter: a hollow tyre's, not a disc's). Linear-cast, gyroscopic force on (a rolling tyre stays up while
    // it is fast). `awake` false: added asleep - it costs nothing until something touches it.
    uint32_t add_tyre_stack(int n, float r, float hh, glm::vec3 foot, glm::quat rot, float mass, glm::vec2 inertia,
                            float restitution, float friction, glm::vec3 v, glm::vec3 w, bool awake);
    bool body_motion_h(BodyHandle h, glm::vec3& v, glm::vec3& w) const;              // velocity and spin
    void set_body_motion_h(BodyHandle h, glm::vec3 v, glm::vec3 w);                   // (wakes it)
    void set_body_pose_h(BodyHandle h, glm::vec3 origin, glm::quat rot, bool wake);   // put there (a correction)
    void apply_impulse_at_h(BodyHandle h, glm::vec3 impulse, glm::vec3 at);           // at a point (world): it turns too

    struct RayHit {
        bool hit = false;
        bool dynamic = false;     // true if a MOVING-layer body was hit
        uint32_t body_id = 0;     // vibe id (only valid if `dynamic`)
        glm::vec3 position{0.0f}; // world-space hit point
        glm::vec3 normal{0.0f};   // surface normal at hit
        float distance = 0.0f;
    };

    // Cast a world-space ray. Returns the closest hit (statics + dynamics).
    RayHit raycast(glm::vec3 origin, glm::vec3 direction, float max_distance) const;
    // Rays that see only what does not move (NON_MOVING and VOXEL layers: the level, the home
    // terrain, buildings, trees): not ragdolls, not the corpse layer's floors and cars, not
    // vehicles or crates. For what must stay where it lands (blood stains).
    RayHit raycast_static(glm::vec3 origin, glm::vec3 direction, float max_distance) const;
    // Rays that see what a bolt meets (NON_MOVING and MOVING: not the voxel tower's debounced body, not
    // bodies, cars or sparks): the laser's straight shot (combat.cpp, hitscan).
    RayHit raycast_shot(glm::vec3 origin, glm::vec3 direction, float max_distance) const;

    // Apply a directional impulse (kg·m/s) to a dynamic body.
    void apply_impulse(uint32_t id, glm::vec3 impulse);

    // ---- The vehicle (one at a time): a wheeled vehicle with suspension, engine, gearbox and
    // tyres (Jolt's VehicleConstraint). Frame: +y up, the front toward -z, wheels 0/1 = front
    // left / right, 2/3 = rear left / right.
    struct VehicleDesc {
        glm::vec3 position{0.0f};          // the body's origin (on the ground under mid-wheelbase)
        float     yaw = 0.0f;
        std::vector<StaticBox> boxes;      // the body, in its own frame
        float     mass = 1250.0f;          // kg
        // The centre of mass: its height above the ground line, and the share of the weight on
        // the front axle. (Not the collision boxes' own: a windscreen and a roll bar weigh
        // little, an engine and a frame much.)
        float     com_height = 0.55f, front_weight = 0.52f;
        float     front_drive = 0.4f;      // share of the engine's torque to the front axle (0: rear-wheel drive)
        std::vector<float> gears;          // forward gear ratios (empty: four, 3.6 .. 1.0)
        glm::vec3 wheel_pos[4];            // wheel centres at rest, in the body's frame
        float     wheel_radius = 0.40f, wheel_width = 0.26f, wheel_mass = 22.0f;
        float     suspension_rest = 0.30f;            // spring length at rest (m)
        float     suspension_travel_up = 0.14f, suspension_travel_down = 0.16f;
        float     suspension_hz = 1.6f, suspension_damping = 0.55f;
        float     antiroll = 2600.0f;
        float     max_steer = 0.58f;                  // rad
        float     engine_torque = 310.0f, engine_max_rpm = 4600.0f, final_drive = 4.4f;
        // THE ENGINE'S CHARACTER AND HOW THE BOX CHANGES (docs/ARCHITECTURE.md "Engines and gearboxes").
        // All as shares of engine_max_rpm, so a kind of car is a handful of numbers.
        //   torque_peak:   where the engine pulls hardest (a truck's low down, a racing engine's high up)
        //   shift_up_full: the change up with the pedal down;  shift_up_easy: when only keeping speed
        //   shift_down_easy / _full: the change down, pedal up / pedal down (the kick-down)
        //   shift_time:    seconds a change takes (the drive is cut that long)
        //   engine_loudness: how loud it is beside the others (car_audio_tick; 1 = a sports car)
        float     engine_idle_rpm = 800.0f, engine_inertia = 0.35f, torque_peak = 0.35f;
        float     shift_up_full = 0.88f, shift_up_easy = 0.45f, shift_down_easy = 0.22f, shift_down_full = 0.40f;
        float     shift_time = 0.30f;
        float     engine_loudness = 0.8f;
        // The speeds the box changes at for a pedal position (0..1). The change down is kept under
        // what the engine turns right after a change up (the widest step between two gears), or the
        // box would go up and down without end.
        float shift_up_rpm(float throttle) const {
            const float t = throttle < 0.0f ? 0.0f : throttle > 1.0f ? 1.0f : throttle;
            return engine_max_rpm * (shift_up_easy + (shift_up_full - shift_up_easy) * t * t);
        }
        float shift_down_rpm(float throttle) const {
            const float t = throttle < 0.0f ? 0.0f : throttle > 1.0f ? 1.0f : throttle;
            float step = 0.6f;                          // (the default four gears' widest step)
            for (size_t i = 0; i + 1 < gears.size(); ++i) { const float r = gears[i + 1] / gears[i]; if (i == 0 || r < step) step = r; }
            const float want = engine_max_rpm * (shift_down_easy + (shift_down_full - shift_down_easy) * t * t);
            const float cap = shift_up_rpm(throttle) * step * 0.72f;      // (0.8: a change up is allowed from 0.8 of the speed by the road - vehicle_input)
            return want < cap ? want : cap;
        }
        // (the rest of the gearbox's rules, shared by the rigid vehicle and the cage-driven car: a change up
        //  needs the ROAD speed to ask for it too - 0.8 of the change-up speed - not a wheelspin alone;
        //  after a change begins the drive is cut shift_time and the clutch comes in over 0.7 of it;
        //  the differentials are limited-slip: lsd_ratio across an axle, lsd_center between the axles)
        bool  road_asks_up(float road_rpm, float throttle) const { return road_rpm > shift_up_rpm(throttle) * 0.80f; }
        float clutch_in(float t) const {
            const float in = shift_time * 0.7f > 0.02f ? shift_time * 0.7f : 0.02f;
            return t < shift_time ? 0.0f : ((t - shift_time) / in < 1.0f ? (t - shift_time) / in : 1.0f);
        }
        float     lsd_ratio = 1.6f, lsd_center = 1.5f;
        float     slide_drop = 0.0f;                   // (the cage-driven car: the share of grip a fast-sliding tyre loses - npc/car_handling.h)
        float     damping_speed = 0.0f;                // (the cage-driven car: the springs' damping grows by this share up to 30 m/s)
        bool      tyre_node_speed = false;             // (the cage-driven car: a tyre slips by its two cage points' own speed, chassis flex and all - not the rigid body's)
        bool      locked_diff = false;                 // (the cage-driven car: the driven wheels' spins pulled to their average - a locked differential - instead of the limited-slip)
        float     brake_torque = 2400.0f, handbrake_torque = 5200.0f;
        float     grip = 1.0f;
        // The air: the force pressing the car down and the one holding it back, in newtons per
        // (m/s) squared. (At 60 m/s a downforce of 1.9 is 6.8 kN: half a sports car's weight.)
        float     downforce = 0.0f, drag = 0.6f;
        // The gravity the car falls at (m/s2; the game's own is 25, for the player's jumps). The
        // springs and the tyres are sized from it so that the sag and the grip in m/s2 stay what
        // the numbers above say: more of it is a car that lands sooner and floats less over a
        // crest, not one that corners harder (docs/ARCHITECTURE.md "Handling, 2026-11-27").
        float     gravity = 9.81f;
        // OFF-ROAD (2026-11-27, docs/ARCHITECTURE.md "Cars: off-road springs, grip by the ground"):
        //   long_travel: the spring is preloaded so the car sits near the end of its droop
        //     (suspension_travel_down below the rest length, travel_up above it) - a soft spring
        //     that does not sag, and most of the travel for the bumps;
        //   bump_stop: a stop that comes in over the last third of the bump travel, rising as the
        //     square (0 none; 1 = three times the wheel's weight at the very end);
        //   load_sensitivity: a tyre loaded more grips less per newton (grip ~ load^(1-s));
        //   flat_slide: the tyre past its peak holds its grip (1) instead of falling to four
        //     fifths (0) - loose ground, all-terrain tyres;
        //   air_control: how much the driver can turn the car in the air (jeep.cpp).
        bool      long_travel = false;
        float     bump_stop = 0.0f, load_sensitivity = 0.0f, flat_slide = 0.0f, air_control = 0.0f;
        // THE CAGE-DRIVEN CAR (engine/cage_car.h, docs/ARCHITECTURE.md "Cars driven by the cage"): when
        // `cage` is set and the cage is given, the vehicle is the cage of points and beams, not Jolt's
        // rigid vehicle. chassis_k: a beam's stiffness (N/m); chassis_damp: 1/s, how fast what moves
        // against the rigid motion dies away (the chassis' flex).
        bool      cage = false;
        std::vector<glm::vec3> cage_nodes;
        std::vector<std::pair<uint8_t, uint8_t>> cage_beams;
        float     chassis_k = 3.0e7f, chassis_damp = 30.0f;
        // THE BRUSH TYRE AND THE STABILITY HELPER (2026-12-04; engine/tyre_brush.h; the cage-driven car).
        //   tyre_model: -1 the game's switch (tyre::use_brush), 0 the tyre before it, 1 the brush tyre;
        //   stability:  how much of the stability helper this kind gets (0 none; tyre::kind_stability).
        int       tyre_model = -1;
        float     stability = 1.0f;
    };
    struct VehicleState {
        glm::mat4 body{1.0f};
        glm::mat4 wheel[4];                // world; the wheel mesh's axle is +x
        bool      wheel_contact[4]{};
        float     wheel_spin[4]{}, wheel_slip[4]{}, suspension[4]{};
        glm::vec3 velocity{0.0f}, angular_velocity{0.0f};
        float     steer = 0.0f, rpm = 0.0f;
        int       gear = 0;
        bool      shifting = false;          // a change of gear under way (the cage car; engine/traction.h)
        bool      active = false;
        glm::vec4 flex{0.0f};              // the cage-driven car: the chassis' live twist and bend (cage_car.h Car::flex)
    };
    struct OrientedBox { glm::vec3 center; glm::vec3 half_extents; float yaw; };
    uint32_t vehicle_create(const VehicleDesc& d);
    void     vehicle_remove();
    bool     vehicle_exists() const;
        // `pedal`: how far the DRIVER has the throttle down (0..1) - what the gearbox goes by; `forward` is what
    // reaches the engine (traction control may have taken some away). Under 0: the same as forward.
    void     vehicle_input(float forward, float right, float brake, float handbrake, float dt = 1.0f / 60.0f, float pedal = -1.0f);
    bool     vehicle_state(VehicleState& out) const;
    bool     vehicle_state_prev(VehicleState& out) const;      // before the last step (for drawing between two steps)
    void     vehicle_keep_prev();                             // (step() calls it)
    void     vehicle_teleport(glm::vec3 position, float yaw, float roll = 0.0f);      // (roll: about its own length - tests: dropped on its roof)
    void     vehicle_shift(glm::vec3 delta);
    void     vehicle_impulse(glm::vec3 impulse, glm::vec3 at);
    void     vehicle_push(glm::vec3 impulse);                                         // ... through its centre of mass: it does not turn or pitch (tests: a car set rolling)
    void     vehicle_angular_impulse(glm::vec3 impulse);              // world (air control)
    void     vehicle_local_impulse(glm::vec3 impulse, glm::vec3 at, float radius);    // the cage-driven car: a blow spread over the points near `at` (else as vehicle_impulse)
    void     vehicle_cage_morph(const std::vector<glm::vec3>& local, float seconds);       // the cage-driven car takes that shape (the car's frame) over `seconds`, given no speed (a blow's dent)
    void     vehicle_wheel_off(int wheel, bool off = true);       // the cage-driven car: that wheel has come off (no spring, tyre or drive there; 2026-11-28)
    // THE GROUND UNDER EACH WHEEL (jeep.cpp car_surface): a share of the tyre's grip (1 asphalt) and
    // a drag (rolling resistance, as a share of the wheel's weight: sand, mud, snow). Kept until changed.
    void     vehicle_set_surface(const float grip[4], const float drag[4]);
    // WHAT THE BODY TOUCHED in the steps since the last call (car_damage.cpp): where (world), the way
    // out of the car toward what it touched, the speed the two met at along it and slid along it.
    // `fresh`: a contact that began; else one that went on. `other_car`: the other car's key + 1
    // (vehicle_set_cars), 0 anything else.
    struct VehicleContact { glm::vec3 point{0.0f}, normal{0.0f}; float closing = 0.0f, slide = 0.0f; bool fresh = false; uint32_t other_car = 0; };
    void     vehicle_take_contacts(std::vector<VehicleContact>& out);
    void     debug_bodies_near(glm::vec3 p, float r, std::vector<std::string>& out) const;      // (a test's question: every body within r of p, one line each - layer, shape, bounds, what it is to the simulated car)
    void     vehicle_debug_walls(std::vector<std::string>& out);      // (the same: the simulated car's side contacts since the last call, with the body each was on)
    // The cage-driven car only (else nothing / false / 0): its beams' rest lengths and its points' shape (a dent, the car's frame); whether the
    // vehicle is one; the time its simulation took since the last call (ms); its points (world).
    void     vehicle_set_cage_shape(const std::vector<float>& rest, const std::vector<glm::vec3>& local);
    bool     vehicle_take_cage_bent(std::vector<glm::vec3>& local, std::vector<float>& rest);      // the cage bent for good since the last call: its shape (the car's frame) and rest lengths
    bool     vehicle_take_cage_overload(std::vector<float>& per_point, std::vector<glm::vec3>& local, std::vector<float>* per_beam = nullptr);      // the beams' overload per point since the last call (pieces lose hit points by it)
    bool     vehicle_is_cage() const;
    float    vehicle_cage_yaw_inertia() const;      // the cage-driven car's inertia about its up axis (kg m2; 0: not a cage) - car_crash's blows (2026-12-04)
    double   vehicle_take_cage_ms();
    bool     vehicle_cage_nodes(std::vector<glm::vec3>& out) const;
    // A burnout (the handbrake and the throttle held together at a standstill): the brake holds
    // the FRONT wheels only and the rear tyres bite less along, so the rear wheels spin up while
    // the car stays put. Off again: the brakes and the tyres are as made.
    void     vehicle_burnout(bool on);
    void     vehicle_set_ground(std::vector<float> samples, int n, glm::vec2 origin, float cell);
    void     vehicle_set_obstacles(const OrientedBox* boxes, size_t count);
    // THE OTHER CARS, as the vehicle meets them: bodies that are moved, not simulated (kinematic) -
    // each a car's collision boxes at the place its owner says it is. Given every frame: a car
    // that is new is made, one that is in the list again is moved there over `dt` (so the
    // vehicle is struck by something that has a speed), one that is no longer in it is removed.
    // The vehicle's wheels do not stand on them. `key`: the same car has the same number.
    struct CarBody { uint32_t key = 0; glm::mat4 body{1.0f}; const StaticBox* boxes = nullptr; size_t n_boxes = 0; };
    void     vehicle_set_cars(const CarBody* cars, size_t count, float dt);
    // [ruts 2026-12-05] THE GROUND'S RELIEF THAT IS IN NO SHAPE: tyre ruts in the soil (engine/soil_field.h - the field the
    // ground is drawn with). Asked by the vehicle's wheels only - the cage car's rays, the rigid car's tester - where they meet
    // the ground: `h` metres up from it there, `slope` (dh/dx, dh/dz). False: nothing here. The car's body does not meet it
    // (a berm is a few centimetres: the wheels carry the car over it). Null: none.
    using GroundRelief = std::function<bool(float x, float z, float& h, glm::vec2& slope)>;
    void     set_ground_relief(GroundRelief f);
    // The point a wheel's ray met the ground at (from, dir, the distance t, the normal n) with the relief laid on it (both
    // changed; false: none here). Public for the tests (tests/test_soil_ruts.cpp).
    static bool relief_on_hit(const GroundRelief& f, glm::vec3 from, glm::vec3 dir, float& t, glm::vec3& n) {
        if (!f || n.y < 0.3f) return false;              // (ground only: a wall's or a kerb's face keeps its own)
        const float down = -dir.y;
        if (down < 0.3f) return false;
        const glm::vec3 at = from + dir * t;
        float h = 0.0f; glm::vec2 s(0.0f);
        if (!f(at.x, at.z, h, s)) return false;
        t = std::max(t - h / down, 0.0f);
        const float ny = std::max(n.y, 0.3f);
        n = glm::normalize(glm::vec3(n.x / ny - s.x, 1.0f, n.z / ny - s.y));
        return true;
    }

private:
    struct Impl;
    void cage_step(float dt);                                   // (the cage-driven car: step())
    std::unique_ptr<Impl> impl_;
    struct VehicleImpl;
    std::unique_ptr<VehicleImpl> vehicle_;
};

} // namespace vibe
