#include "engine/physics_world.h"
#include "engine/cage_car.h"
#include "engine/static_cells.h"
#include "engine/cpu_prof.h"
#include "engine/thread_prio.h"
#include <Jolt/Jolt.h>
#include <Jolt/Core/UnorderedSet.h>
#include <Jolt/Physics/Body/BodyLockInterface.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/Body.h>
#include <glm/glm.hpp>
#include <condition_variable>
#include <deque>

#include "engine/log.h"

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <cstring>
#include <map>
#include <unordered_map>
#include <glm/gtc/quaternion.hpp>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/PhysicsStepListener.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollector.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cstdio>
#include <string>
#include <chrono>
#include <atomic>
#include <cstdarg>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

JPH_SUPPRESS_WARNINGS

namespace vibe {

namespace {

namespace Layers {
    // Four object layers so bullets and sparks can be made transparent to
    // each other (the user's request: bullets shouldn't deflect off
    // hit-spark spheres). Broadphase still has just NON_MOVING vs MOVING
    // since the per-pair filtering is what matters for game logic.
    static constexpr JPH::ObjectLayer NON_MOVING = 0;
    static constexpr JPH::ObjectLayer MOVING     = 1;
    static constexpr JPH::ObjectLayer BULLET     = 2;
    static constexpr JPH::ObjectLayer SPARK      = 3;
    // Destructible voxel building. Static, collides with crates/debris so
    // they pile on it, but NOT bullets — bullet-vs-voxel destruction uses a
    // live voxel raycast (VoxelWorld::raycast), so the debounced collision
    // body must not stop bullets at a stale (pre-hole) surface.
    static constexpr JPH::ObjectLayer VOXEL      = 4;
    // The parts of a body that fell (add_ragdoll). They lie on the world and are pushed by what
    // moves, but a BOLT DOES NOT TOUCH THEM: a bolt is a 10 kg body at 220 m/s (2200 N s), a
    // forearm weighs 2 kg - one that struck a body sent it out of sight. A bolt through a body
    // is found by the game (ragdoll.cpp corpse_bolt_hits) and gives it a knock of its own size.
    static constexpr JPH::ObjectLayer CORPSE     = 5;
    // The other cars' bodies (vehicle_set_cars): what moves runs into them, a bolt does not -
    // who sits in a car is hit by the game's own test (npc_bolt_hits), which needs the bolt to
    // get as far as the seat and not stop on the roof's box.
    static constexpr JPH::ObjectLayer CAR        = 6;
    static constexpr JPH::ObjectLayer NUM        = 7;
}

namespace BPLayers {
    static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
    static constexpr JPH::BroadPhaseLayer MOVING(1);
    static constexpr unsigned NUM = 2;
}

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        map_[Layers::NON_MOVING] = BPLayers::NON_MOVING;
        map_[Layers::MOVING]     = BPLayers::MOVING;
        map_[Layers::BULLET]     = BPLayers::MOVING;
        map_[Layers::SPARK]      = BPLayers::MOVING;
        map_[Layers::VOXEL]      = BPLayers::NON_MOVING;  // static
        map_[Layers::CORPSE]     = BPLayers::MOVING;
        map_[Layers::CAR]        = BPLayers::MOVING;
    }
    unsigned int GetNumBroadPhaseLayers() const override { return BPLayers::NUM; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer l) const override {
        return map_[l];
    }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override {
        return "vibe-bp";
    }
#endif
private:
    JPH::BroadPhaseLayer map_[Layers::NUM]{};
};

class ObjectVsBPFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer obj, JPH::BroadPhaseLayer bp) const override {
        switch (obj) {
            case Layers::NON_MOVING:
            case Layers::VOXEL:
                // Static only collides with anything that moves.
                return bp == BPLayers::MOVING;
            case Layers::MOVING:
            case Layers::BULLET:
            case Layers::SPARK:
            case Layers::CORPSE:
            case Layers::CAR:
                // Movables sweep the whole broadphase; pair filter below
                // does the actual game-logic culling.
                return true;
            default:
                return false;
        }
    }
};

class ObjectPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    ObjectPairFilterImpl() {
        // Precomputed symmetric collision matrix — ShouldCollide is called
        // thousands of times per frame across narrowphase pairs; a flat
        // table lookup beats the if-cascade by ~5-8 instructions per pair.
        //   STATIC vs MOVING / BULLET / SPARK : yes (world is solid)
        //   MOVING vs MOVING/BULLET/SPARK     : yes (crates collide with everything)
        //   BULLET vs BULLET                  : no  (bullets ignore each other)
        //   BULLET vs SPARK                   : no  (bullets pass through sparks)
        //   SPARK  vs SPARK                   : no  (sparks streak through each other)
        //   STATIC vs STATIC                  : no
        //   VOXEL  vs anything but MOVING     : no  (bullets carve via raycast)
        const bool yes = true;
        // STATIC
        matrix_[Layers::NON_MOVING][Layers::MOVING] = yes;
        matrix_[Layers::NON_MOVING][Layers::BULLET] = yes;
        matrix_[Layers::NON_MOVING][Layers::SPARK]  = yes;
        // MOVING
        matrix_[Layers::MOVING][Layers::NON_MOVING] = yes;
        matrix_[Layers::MOVING][Layers::MOVING]     = yes;
        matrix_[Layers::MOVING][Layers::BULLET]     = yes;
        matrix_[Layers::MOVING][Layers::SPARK]      = yes;
        matrix_[Layers::MOVING][Layers::VOXEL]      = yes;
        // BULLET
        matrix_[Layers::BULLET][Layers::NON_MOVING] = yes;
        matrix_[Layers::BULLET][Layers::MOVING]     = yes;
        // SPARK
        matrix_[Layers::SPARK][Layers::NON_MOVING]  = yes;
        matrix_[Layers::SPARK][Layers::MOVING]      = yes;
        // VOXEL
        matrix_[Layers::VOXEL][Layers::MOVING]      = yes;
        // CORPSE: the world, what moves, other bodies - not bolts, not sparks
        for (JPH::ObjectLayer o : { Layers::NON_MOVING, Layers::MOVING, Layers::VOXEL, Layers::CORPSE }) { matrix_[Layers::CORPSE][o] = yes; matrix_[o][Layers::CORPSE] = yes; }
        // CAR: what moves and bodies that lie about - not bolts, not sparks
        for (JPH::ObjectLayer o : { Layers::MOVING, Layers::CORPSE }) { matrix_[Layers::CAR][o] = yes; matrix_[o][Layers::CAR] = yes; }
    }

    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a >= Layers::NUM || b >= Layers::NUM) return false;
        return matrix_[a][b];
    }

private:
    bool matrix_[Layers::NUM][Layers::NUM]{};
};

void trace_callback(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    log::infof("[jolt] %s", buf);
}

#ifdef JPH_ENABLE_ASSERTS
bool assert_callback(const char* expr, const char* msg, const char* file, JPH::uint line) {
    log::errorf("[jolt assert] %s:%u (%s) %s", file, line, expr, msg ? msg : "");
    return true;
}
#endif

std::atomic<int> g_init_count{0};

void global_init_once() {
    if (g_init_count.fetch_add(1) == 0) {
        JPH::RegisterDefaultAllocator();
        JPH::Trace = &trace_callback;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = &assert_callback;
#endif
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        log::info("[jolt] global init complete");
    }
}

void global_shutdown_if_last() {
    if (g_init_count.fetch_sub(1) == 1) {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
        log::info("[jolt] global shutdown complete");
    }
}

// The user data of a body add_static_box(es) made: the only kind remove_static_box removes (a static cell's body,
// a vehicle's, a mesh instance's belong to their own owners, who keep their BodyID).
constexpr uint64_t kLooseStaticBox = 0x5374426F78ull;     // ("StBox")

} // namespace

struct PhysicsWorld::Impl {
    JPH::PhysicsSystem system;
    PhysicsWorld::GroundRelief relief;      // [ruts 2026-12-05] the tyre ruts the wheels feel (set_ground_relief)
    // 32 MB temp scratch — at 100 dyn props with up to 6 collision_steps
    // the constraint solver fits comfortably; previously 16 MB was tight
    // enough to occasionally fall back to the heap allocator.
    JPH::TempAllocatorImpl temp_alloc{ 32 * 1024 * 1024 };
    // THE PHYSICS' OWN WORKERS: FEW, AND ONE STEP ABOVE NORMAL (2026-12-10). There was one for every core but one
    // (15 on a 16-thread machine) at normal priority, beside the engine's own job, streaming and navigation
    // threads. A step is 0.1 - 0.2 ms of work, cut into a job per thread; the frame thread runs what it can and
    // then waits for the jobs the workers took - and with the machine busy (a build beside the game) one of 15
    // workers was off its core for a time slice in 50 - 100 frames a lap: `+physics` 20 - 44 ms. Three workers
    // are plenty for this world's bodies, fewer threads to wait for, and above normal they keep their core
    // (engine/thread_prio.h). VIBE_PHYS_THREADS=<n>: that many workers; -1: as before, all cores, normal priority.
    struct Jobs {
        JPH::JobSystemThreadPool pool;
        Jobs() {
            static const char* e = std::getenv("VIBE_PHYS_THREADS");      // VIBE_PHYS_THREADS=<n>: the physics' worker threads (0: the frame thread alone); -1: one a core, normal priority, as before 2026-12-10 (to compare)
            const int hc = static_cast<int>(std::thread::hardware_concurrency());
            const int want = e ? std::atoi(e) : std::clamp(hc / 4, 1, 3);
            if (want >= 0) pool.SetThreadInitFunction([](int) { vibe::thread_prio::above_normal(); });
            pool.Init(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, want < 0 ? std::max(1, hc - 1) : std::min(want, std::max(1, hc - 1)));
        }
    } job_system;

    BPLayerInterfaceImpl bp_layer_iface;
    ObjectVsBPFilterImpl obj_vs_bp;
    ObjectPairFilterImpl obj_pairs;

    // Single static body for the destructible voxel shape (rebuilt on carve).
    JPH::BodyID voxel_body;   // invalid until set_voxel_collision runs
    // Per-cell static box compounds (vegetation trunks + rocks), kept so a
    // cell can be rebuilt when blasts destroy trees in it.
    struct BoxCell { JPH::BodyID body; std::vector<PhysicsWorld::StaticBox> boxes; };
    // Terrain heightfield (region-updatable via SetHeights for craters).
    JPH::BodyID hf_body;
    std::thread hf_thread;            // add_static_heightfield_async
    int hf_samples = 0, hf_block = 8;
    std::map<std::pair<int, int>, BoxCell> box_cells;
    float box_cell = 128.0f;
    // Hash of the last voxel-collision geometry pushed. Lets us skip the
    // whole RemoveBody+DestroyBody+rebuild + AddShape×N storm when the
    // greedy decomposition produced the same boxes (e.g. carves outside
    // the collision-build radius, or no carves between two cadence ticks).
    size_t voxel_shape_hash = 0;
    struct Ragdoll { std::vector<JPH::BodyID> bodies; std::vector<JPH::Ref<JPH::Constraint>> joints; JPH::BodyID floor, ground; };
    std::unordered_map<uint32_t, Ragdoll> ragdolls;
    std::unordered_map<uint32_t, JPH::BodyID> corpse_cars;     // (corpse_cars_set)
    struct CorpsePin { uint32_t rag, car; JPH::Ref<JPH::Constraint> c; };
    std::vector<CorpsePin> corpse_pins;                         // (ragdoll_pin_to_corpse_car)
    std::unordered_map<uint32_t, JPH::BodyID> ids;
    // Reverse lookup so raycast hits → user id is O(1) instead of a
    // linear walk over `ids`. Keyed on BodyID's internal index value
    // (BodyID has no GetIndexAndSequenceNumber on older Jolt versions
    // — store the full GetIndex() which is the broadphase-stable key).
    std::unordered_map<uint32_t, uint32_t> id_by_body_index;
    uint32_t next_id = 1;
    // Triangle-mesh pieces (mesh_pieces_build_async) and the bodies standing them about.
    std::vector<JPH::RefConst<JPH::Shape>> mesh_pieces;
    std::vector<uint8_t> mesh_ready;
    mutable std::mutex mesh_mutex;
    std::thread mesh_thread;
    std::unordered_map<uint32_t, JPH::BodyID> mesh_bodies;
    uint32_t next_mesh = 1;
    // VIBE_LOG_PHYS=1 (step()): the step's time, logged every 2 s with what the world holds.
    double step_ms_sum = 0.0, step_ms_max = 0.0, cage_ms_sum = 0.0;
    int    step_n = 0;
    void log_stats(const char* extra);

    // THE STATIC WORLD BY CELL (static_set_group, static_stream; static_cells.h). `gen` changes with the
    // cell's boxes; `built` is the gen its live body has (0: none), `queued` the gen a worker job is making.
    // Two sets on the same grid: [0] the boxes (by group), [1] the rock formations' mesh placements (their own
    // body per cell: a rock's friction). `missing`: built while a piece's shape was not there yet; `pieces_at`:
    // pieces_ready when it was built (a cell is made again when more pieces have come).
    struct SCell {
        std::vector<PhysicsWorld::StaticBox> g[PhysicsWorld::kStaticGroups];
        std::vector<PhysicsWorld::StaticMesh> m;
        std::vector<glm::vec3> t[PhysicsWorld::kStaticGroups];       // (triangles, three corners each: static_set_triangles)
        JPH::BodyID body;
        uint32_t gen = 1, built = 0, queued = 0, pieces_at = 0;
        bool missing = false;
        double needed_t = 0.0;            // (when something last needed it: a cell is let go 10 s after that)
        size_t boxes() const { size_t n = m.size(); for (const auto& v : g) n += v.size(); for (const auto& v : t) n += v.size() / 3; return n; }
    };
    static constexpr int kSets = 2;
    std::unordered_map<int64_t, SCell> scells_[kSets];
    std::unordered_map<int64_t, SCell>& scells = scells_[0];
    float scell = 128.0f;
    std::atomic<uint32_t> pieces_ready{0};          // (the mesh thread counts each piece it finishes)
    std::unordered_map<int64_t, static_cells::CellNeed> sneed;      // (last static_stream's)
    std::vector<PhysicsWorld::StreamPlace> places;                  // (the last places given: step() looks again with them before each step)
    struct SJob { int set; int64_t key; uint32_t gen; std::vector<PhysicsWorld::StaticBox> boxes; std::vector<PhysicsWorld::StaticMesh> meshes; uint32_t pieces_at; std::vector<glm::vec3> tris; };
    struct SDone { int set; int64_t key; uint32_t gen; JPH::RefConst<JPH::Shape> shape; JPH::RVec3 org; bool missing; uint32_t pieces_at; };
    std::thread sc_thread;
    std::mutex sc_m;
    std::condition_variable sc_cv;
    bool sc_stop = false;
    std::deque<SJob> sc_jobs;
    std::vector<SDone> sc_done;
    // (VIBE_LOG_PHYS: since the last line)
    double sc_ms_max = 0.0;           // the longest static_stream call (the stream-in hitch on the main thread)
    int sc_made = 0, sc_freed = 0, sc_now = 0, sc_fail_logged = 0;
    // A cell's body from its boxes and mesh placements (any thread). Null when it has none. `missing`: a piece's shape was not ready.
    JPH::RefConst<JPH::Shape> scell_shape(const std::vector<PhysicsWorld::StaticBox>& boxes, const std::vector<PhysicsWorld::StaticMesh>& meshes,
                                          JPH::RVec3& org, bool& missing, const std::vector<glm::vec3>* tris = nullptr);
    static void scell_gather(const SCell& c, std::vector<PhysicsWorld::StaticBox>& out) {
        out.clear(); out.reserve(c.boxes());
        for (const auto& v : c.g) out.insert(out.end(), v.begin(), v.end());
    }
    static void scell_gather_tris(const SCell& c, std::vector<glm::vec3>& out) {
        out.clear();
        for (const auto& v : c.t) out.insert(out.end(), v.begin(), v.end());
    }
    void scell_install(int set, int64_t key, SCell& c, uint32_t gen, JPH::RefConst<JPH::Shape> shape, JPH::RVec3 org, bool missing, uint32_t pieces_at);
    void scell_free(SCell& c);
    void scell_build_now(int set, int64_t key, SCell& c);
    void sc_worker();
};

// One line of what the physics world holds (VIBE_LOG_PHYS): bodies by kind, the static shapes'
// memory (the heightfields apart: the home tile's alone is tens of MB), and the step's time.
void PhysicsWorld::Impl::log_stats(const char* extra) {
    Impl& I = *this;
    JPH::BodyIDVector ids;
    I.system.GetBodies(ids);
    const JPH::BodyLockInterfaceNoLock& li = I.system.GetBodyLockInterfaceNoLock();
    int n_static = 0, n_dyn = 0, n_kin = 0;
    size_t bytes_static = 0, bytes_hf = 0;
    JPH::Shape::VisitedShapes seen;
    for (const JPH::BodyID& id : ids) {
        JPH::BodyLockRead lk(li, id);
        if (!lk.Succeeded()) continue;
        const JPH::Body& b = lk.GetBody();
        if (b.IsStatic()) {
            ++n_static;
            const JPH::Shape::Stats s = b.GetShape()->GetStatsRecursive(seen);
            (b.GetShape()->GetSubType() == JPH::EShapeSubType::HeightField ? bytes_hf : bytes_static) += s.mSizeBytes;
        } else if (b.IsKinematic()) ++n_kin; else ++n_dyn;
    }
    log::infof("[phys] bodies %d (static %d, dynamic %d, kinematic %d; limit %d), static shapes %.1f MB (heightfields %.1f MB), step avg %.3f ms (cage car %.3f) max %.3f ms over %d%s",
               int(ids.size()), n_static, n_dyn, n_kin, int(I.system.GetMaxBodies()), double(bytes_static) / 1048576.0, double(bytes_hf) / 1048576.0,
               I.step_n ? I.step_ms_sum / I.step_n : 0.0, I.step_n ? I.cage_ms_sum / I.step_n : 0.0, I.step_ms_max, I.step_n, extra ? extra : "");
    I.cage_ms_sum = 0.0;
    if (!I.scells_[0].empty() || !I.scells_[1].empty()) {
        size_t live[2] = {}, items_live[2] = {}, items_all[2] = {};
        for (int s = 0; s < kSets; ++s)
            for (const auto& kv : I.scells_[s]) { const size_t b = kv.second.boxes(); items_all[s] += b; if (!kv.second.body.IsInvalid()) { ++live[s]; items_live[s] += b; } }
        log::infof("[phys] static cells %zu of %zu live (%zu of %zu boxes), rock cells %zu of %zu (%zu of %zu placements); made %d (%d at once), freed %d; longest stream call %.2f ms",
                   live[0], I.scells_[0].size(), items_live[0], items_all[0], live[1], I.scells_[1].size(), items_live[1], items_all[1],
                   I.sc_made, I.sc_now, I.sc_freed, I.sc_ms_max);
        I.sc_made = I.sc_now = I.sc_freed = 0; I.sc_ms_max = 0.0;
    }
    I.step_ms_sum = I.step_ms_max = 0.0; I.step_n = 0;
}

PhysicsWorld::PhysicsWorld() {
    global_init_once();
    impl_ = std::make_unique<Impl>();
    impl_->system.Init(
        /*maxBodies*/        2048,
        /*numBodyMutexes*/   0,
        /*maxBodyPairs*/     4096,
        /*maxContactConstraints*/ 2048,
        impl_->bp_layer_iface,
        impl_->obj_vs_bp,
        impl_->obj_pairs);
    impl_->system.SetGravity(JPH::Vec3(0, -25.0f, 0));
    // Tune the constraint solver. Default is 10 velocity / 2 position
    // iterations — fine for tall stacks of crates, overkill for our
    // shallow piles. 4 vel / 1 pos still resolves crate-on-floor stably
    // and shaves a measurable slice of step time at 100 dyn bodies.
    JPH::PhysicsSettings ps = impl_->system.GetPhysicsSettings();
    ps.mNumVelocitySteps = 4;
    ps.mNumPositionSteps = 1;
    impl_->system.SetPhysicsSettings(ps);
    log::info("PhysicsWorld initialized (Jolt)");
}

PhysicsWorld::~PhysicsWorld() {
    finish_async();          // (a heightfield still being built on its thread: joined before the world goes)
    if (impl_ && impl_->mesh_thread.joinable()) impl_->mesh_thread.join();
    if (impl_ && impl_->sc_thread.joinable()) {      // (the static cells' worker)
        { std::lock_guard<std::mutex> lk(impl_->sc_m); impl_->sc_stop = true; }
        impl_->sc_cv.notify_all();
        impl_->sc_thread.join();
    }
    vehicle_remove();
    impl_.reset();
    global_shutdown_if_last();
}

void PhysicsWorld::add_static_heightfield_async(std::vector<float> samples, int dim,
                                                glm::vec2 origin_xz, float cell_size) {
    finish_async();
    impl_->hf_thread = std::thread([this, s = std::move(samples), dim, origin_xz, cell_size]() {
        add_static_heightfield(s.data(), dim, origin_xz, cell_size);
    });
}

void PhysicsWorld::finish_async() {
    if (impl_ && impl_->hf_thread.joinable()) impl_->hf_thread.join();
}

// Triangle-mesh pieces (physics_world.h): built on a worker thread, one MeshShape each.
void PhysicsWorld::mesh_pieces_build_async(std::vector<std::vector<glm::vec3>> pieces) {
    if (impl_->mesh_thread.joinable()) impl_->mesh_thread.join();
    {
        std::lock_guard<std::mutex> lk(impl_->mesh_mutex);
        impl_->mesh_pieces.assign(pieces.size(), nullptr);
        impl_->mesh_ready.assign(pieces.size(), 0);
    }
    impl_->mesh_thread = std::thread([this, P = std::move(pieces)]() {
        for (size_t i = 0; i < P.size(); ++i) {
            const std::vector<glm::vec3>& t = P[i];
            if (t.size() < 3) { std::lock_guard<std::mutex> lk(impl_->mesh_mutex); impl_->mesh_ready[i] = 2; continue; }      // (2: no shape, for good)
            JPH::TriangleList tl;
            tl.reserve(t.size() / 3);
            for (size_t k = 0; k + 2 < t.size(); k += 3)
                tl.push_back(JPH::Triangle(JPH::Float3(t[k].x, t[k].y, t[k].z), JPH::Float3(t[k + 1].x, t[k + 1].y, t[k + 1].z),
                                           JPH::Float3(t[k + 2].x, t[k + 2].y, t[k + 2].z)));
            JPH::MeshShapeSettings ms(tl);
            ms.mActiveEdgeCosThresholdAngle = 0.996195f;      // (5 degrees: no snagging on the seams of a smooth rock)
            JPH::ShapeSettings::ShapeResult sr = ms.Create();
            if (sr.HasError()) { log::errorf("[jolt] mesh piece %zu: %s", i, sr.GetError().c_str()); std::lock_guard<std::mutex> lk(impl_->mesh_mutex); impl_->mesh_ready[i] = 2; continue; }
            std::lock_guard<std::mutex> lk(impl_->mesh_mutex);
            impl_->mesh_pieces[i] = sr.Get();
            impl_->mesh_ready[i] = 1;
            impl_->pieces_ready.fetch_add(1);         // (the static cells waiting for it are made again: static_stream)
        }
    });
}

bool PhysicsWorld::mesh_piece_ready(int piece) const {
    std::lock_guard<std::mutex> lk(impl_->mesh_mutex);
    return piece >= 0 && size_t(piece) < impl_->mesh_ready.size() && impl_->mesh_ready[size_t(piece)] == 1;
}

bool PhysicsWorld::mesh_piece_failed(int piece) const {
    std::lock_guard<std::mutex> lk(impl_->mesh_mutex);
    return piece < 0 || (size_t(piece) < impl_->mesh_ready.size() && impl_->mesh_ready[size_t(piece)] == 2);
}

uint32_t PhysicsWorld::add_mesh_instance(int piece, glm::vec3 pos, float yaw, float scale, float tilt) {
    JPH::RefConst<JPH::Shape> base;
    {
        std::lock_guard<std::mutex> lk(impl_->mesh_mutex);
        if (piece < 0 || size_t(piece) >= impl_->mesh_ready.size() || impl_->mesh_ready[size_t(piece)] != 1) return 0;
        base = impl_->mesh_pieces[size_t(piece)];
    }
    JPH::RefConst<JPH::Shape> shape = base;
    if (std::abs(scale - 1.0f) > 1e-4f) shape = new JPH::ScaledShape(base, JPH::Vec3::sReplicate(scale));
    JPH::BodyCreationSettings bcs(shape, JPH::RVec3(pos.x, pos.y, pos.z), JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yaw) * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), tilt),
                                  JPH::EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.8f;          // (rough rock)
    bcs.mRestitution = 0.05f;
    const JPH::BodyID id = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) return 0;
    const uint32_t h = impl_->next_mesh++;
    impl_->mesh_bodies[h] = id;
    return h;
}

void PhysicsWorld::remove_mesh_instance(uint32_t h) {
    auto it = impl_->mesh_bodies.find(h);
    if (it == impl_->mesh_bodies.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    bi.RemoveBody(it->second);
    bi.DestroyBody(it->second);
    impl_->mesh_bodies.erase(it);
}

void PhysicsWorld::step(float dt) {
    vibe::thread_prio::Watch off_cpu("+physics");
    { CPU_SCOPE("+ph-async"); finish_async(); }      // (the +ph- scopes: what a slow +physics was - 2026-12-10)
    if (dt <= 0.0f) return;
    static const bool log_phys = std::getenv("VIBE_LOG_PHYS") != nullptr;
    const auto t_step = std::chrono::steady_clock::now();
    struct Timed {
        PhysicsWorld::Impl& I; std::chrono::steady_clock::time_point t0;
        ~Timed() {
            if (!log_phys) return;
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            I.step_ms_sum += ms; I.step_ms_max = std::max(I.step_ms_max, ms);
            if (++I.step_n >= 240) I.log_stats(nullptr);
        }
    } timed{ *impl_, t_step };
    // (the static cells once more, with the frame's places: a body put somewhere new since - a car teleported, a
    //  ragdoll made, a bolt fired - has the cells it needs now under it before the step, not a frame later)
    { CPU_SCOPE("+ph-static"); static_stream(impl_->places.data(), impl_->places.size()); }
    vehicle_keep_prev();
    constexpr float kFixed = 1.0f / 60.0f;
    int collision_steps = 1;
    int subdivisions = std::max(1, static_cast<int>(std::ceil(dt / kFixed)));
    float sub_dt = dt / subdivisions;
    for (int i = 0; i < subdivisions; ++i) {
        // (the cage-driven car first: its own substeps; then Jolt's body for it is moved to where it is)
        const auto t_cage = std::chrono::steady_clock::now();
        { CPU_SCOPE("+ph-cage"); cage_step(sub_dt); }
        if (log_phys) impl_->cage_ms_sum += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_cage).count();
        CPU_SCOPE("+ph-jolt");
        impl_->system.Update(sub_dt, collision_steps,
                             &impl_->temp_alloc, &impl_->job_system.pool);
    }
}

int PhysicsWorld::body_count() const {
    return static_cast<int>(impl_->system.GetNumBodies());
}

// Shared convex-radius derivation. Jolt's default 0.05 fails on shapes
// thinner than that; we scale to box size, clamp to a 0.001 floor (so a
// 1 mm slab doesn't underflow), and cap at 0.04. Callers below stamp the
// same value out for static + dyn + batch + voxel paths.
static constexpr float calc_box_convex_radius(float min_he) {
    float r = min_he * 0.4f;
    if (r > 0.04f) r = 0.04f;
    if (r < 0.001f) r = 0.001f;
    return r;
}

void PhysicsWorld::add_static_box(glm::vec3 c, glm::vec3 he) {
    // Runtime calls are still allowed but cost a broadphase mutex per
    // body — flag it so future batch-spawn callers prefer add_static_boxes.
    log::warn("[jolt] add_static_box() called at runtime — prefer "
              "add_static_boxes() for batch efficiency");
    float min_he = std::min({he.x, he.y, he.z});
    float convex_radius = calc_box_convex_radius(min_he);
    JPH::BoxShapeSettings ss(JPH::Vec3(he.x, he.y, he.z), convex_radius);
    ss.SetEmbedded();
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) {
        log::errorf("[jolt] static box shape: %s", sr.GetError().c_str());
        return;
    }
    JPH::BodyCreationSettings bcs(sr.Get(),
                                  JPH::RVec3(c.x, c.y, c.z),
                                  JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static,
                                  Layers::NON_MOVING);
    bcs.mUserData = kLooseStaticBox;      // (remove_static_box takes only these: see there)
    impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
}

void PhysicsWorld::add_static_boxes(const StaticBox* boxes, size_t count) {
    if (count == 0) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    // Two-step: first allocate all bodies (bi.CreateBody, no add), then
    // batch-add via AddBodiesPrepare + AddBodiesFinalize. The prepare/
    // finalize pair takes the broadphase mutex once for the whole batch
    // instead of per body, which is the dominant cost when 150+ static
    // brushes are loaded at level start.
    std::vector<JPH::BodyID> ids;
    ids.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        glm::vec3 he = boxes[i].half_extents;
        float min_he = std::min({he.x, he.y, he.z});
        float convex_radius = calc_box_convex_radius(min_he);
        JPH::BoxShapeSettings ss(JPH::Vec3(he.x, he.y, he.z), convex_radius);
        ss.SetEmbedded();
        JPH::ShapeSettings::ShapeResult sr = ss.Create();
        if (sr.HasError()) {
            log::errorf("[jolt] static box shape (batch %zu): %s",
                        i, sr.GetError().c_str());
            continue;
        }
        glm::vec3 c = boxes[i].center;
        JPH::BodyCreationSettings bcs(sr.Get(),
                                      JPH::RVec3(c.x, c.y, c.z),
                                      JPH::Quat::sIdentity(),
                                      JPH::EMotionType::Static,
                                      Layers::NON_MOVING);
        bcs.mUserData = kLooseStaticBox;      // (remove_static_box takes only these: see there)
        if (JPH::Body* body = bi.CreateBody(bcs)) {
            ids.push_back(body->GetID());
        }
    }
    if (ids.empty()) return;
    JPH::BodyInterface::AddState state =
        bi.AddBodiesPrepare(ids.data(), static_cast<int>(ids.size()));
    bi.AddBodiesFinalize(ids.data(), static_cast<int>(ids.size()),
                          state, JPH::EActivation::DontActivate);
}

bool PhysicsWorld::remove_static_box(glm::vec3 c, glm::vec3 he) {
    struct Found : JPH::CollideShapeBodyCollector {
        std::vector<JPH::BodyID> ids;
        void AddHit(const JPH::BodyID& id) override { ids.push_back(id); }
    } found;
    const JPH::Vec3 jc(c.x, c.y, c.z);
    impl_->system.GetBroadPhaseQuery().CollideAABox(JPH::AABox(jc - JPH::Vec3::sReplicate(0.02f), jc + JPH::Vec3::sReplicate(0.02f)), found);
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (const JPH::BodyID& id : found.ids) {
        // ONLY A BODY THIS FUNCTION'S SIDE MADE (2026-12-07, the crash at speed on the test PC): a static cell holding one
        // box is a bare box body at that box's centre too. Taken here, the cell kept its dead BodyID; when the cell was
        // freed or rebuilt it destroyed that id - by then the slot of the box just added in its place (Jolt reuses the
        // last freed slot first, and DestroyBody does not check the sequence number), a body still in the broadphase:
        // the next step's tree rebuild read the freed slot (a worker of the physics, null + 0x5EB). A cell's box is
        // taken out of its cell below, and the cell rebuilt by its owner.
        if (bi.GetUserData(id) != kLooseStaticBox) continue;
        if (bi.GetMotionType(id) != JPH::EMotionType::Static) continue;
        JPH::RefConst<JPH::Shape> shape = bi.GetShape(id);
        if (!shape || shape->GetSubType() != JPH::EShapeSubType::Box) continue;
        const JPH::Vec3 h = static_cast<const JPH::BoxShape*>(shape.GetPtr())->GetHalfExtent();
        const JPH::RVec3 p = bi.GetCenterOfMassPosition(id);
        if (std::abs(float(p.GetX()) - c.x) > 0.01f || std::abs(float(p.GetY()) - c.y) > 0.01f || std::abs(float(p.GetZ()) - c.z) > 0.01f) continue;
        if (std::abs(h.GetX() - he.x) > 0.01f || std::abs(h.GetY() - he.y) > 0.01f || std::abs(h.GetZ() - he.z) > 0.01f) continue;
        bi.RemoveBody(id);
        bi.DestroyBody(id);
        return true;
    }
    // (the static world by cell: the box is taken out of its cell, and a live cell is rebuilt at once)
    const int64_t key = static_cells::key_of(static_cells::cell_of(c.x, impl_->scell), static_cells::cell_of(c.z, impl_->scell));
    if (auto it = impl_->scells.find(key); it != impl_->scells.end())
        for (auto& v : it->second.g)
            for (size_t i = 0; i < v.size(); ++i) {
                const StaticBox& b = v[i];
                if (glm::any(glm::greaterThan(glm::abs(b.center - c), glm::vec3(0.01f))) || glm::any(glm::greaterThan(glm::abs(b.half_extents - he), glm::vec3(0.01f)))) continue;
                v.erase(v.begin() + std::ptrdiff_t(i));
                ++it->second.gen;
                if (!it->second.body.IsInvalid()) impl_->scell_build_now(0, key, it->second);
                return true;
            }
    return false;
}

// Many small static boxes (tree trunks, rocks) merged into one static
// compound body per `cell` metres of XZ - keeps the body count far below
// Jolt's max_bodies (16k individual boxes exhausted it and the terrain
// heightfield then failed to create).
void PhysicsWorld::add_static_box_compounds(const StaticBox* boxes, size_t count, float cell) {
    if (count == 0) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    std::map<std::pair<int, int>, std::vector<size_t>> cells;
    for (size_t i = 0; i < count; ++i)
        cells[{ int(std::floor(boxes[i].center.x / cell)), int(std::floor(boxes[i].center.z / cell)) }].push_back(i);
    std::vector<JPH::BodyID> ids;
    impl_->box_cell = cell;
    for (const auto& kv : cells) {
        auto& bc = impl_->box_cells[kv.first];
        for (size_t i : kv.second) bc.boxes.push_back(boxes[i]);
    }
    for (const auto& kv : cells) {
        glm::vec3 org(0.0f);
        for (size_t i : kv.second) org += boxes[i].center;
        org /= float(kv.second.size());
        JPH::StaticCompoundShapeSettings cs;
        for (size_t i : kv.second) {
            glm::vec3 he = boxes[i].half_extents;
            float cr = calc_box_convex_radius(std::min({ he.x, he.y, he.z }));
            glm::vec3 p = boxes[i].center - org;
            cs.AddShape(JPH::Vec3(p.x, p.y, p.z), JPH::Quat::sIdentity(),
                        new JPH::BoxShapeSettings(JPH::Vec3(he.x, he.y, he.z), cr));
        }
        JPH::ShapeSettings::ShapeResult sr = cs.Create();
        if (sr.HasError()) { log::errorf("[jolt] compound: %s", sr.GetError().c_str()); continue; }
        JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(org.x, org.y, org.z), JPH::Quat::sIdentity(),
                                      JPH::EMotionType::Static, Layers::NON_MOVING);
        if (JPH::Body* body = bi.CreateBody(bcs)) {
            ids.push_back(body->GetID());
            impl_->box_cells[kv.first].body = body->GetID();
        }
    }
    if (ids.empty()) return;
    JPH::BodyInterface::AddState st = bi.AddBodiesPrepare(ids.data(), int(ids.size()));
    bi.AddBodiesFinalize(ids.data(), int(ids.size()), st, JPH::EActivation::DontActivate);
    log::infof("[jolt] %zu static boxes merged into %zu compound bodies", count, ids.size());
}

void PhysicsWorld::clear_static_box_compounds() {
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (auto& kv : impl_->box_cells)
        if (!kv.second.body.IsInvalid()) { bi.RemoveBody(kv.second.body); bi.DestroyBody(kv.second.body); }
    impl_->box_cells.clear();
}

size_t PhysicsWorld::remove_compound_boxes_at(const glm::vec2* xz, size_t n, float tol) {
    if (n == 0 || impl_->box_cells.empty()) return 0;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const float cell = impl_->box_cell;
    size_t removed = 0;
    std::map<std::pair<int, int>, bool> dirty;
    for (size_t k = 0; k < n; ++k) {
        auto key = std::make_pair(int(std::floor(xz[k].x / cell)), int(std::floor(xz[k].y / cell)));
        auto it = impl_->box_cells.find(key);
        if (it == impl_->box_cells.end()) continue;
        auto& v = it->second.boxes;
        const size_t before = v.size();
        v.erase(std::remove_if(v.begin(), v.end(), [&](const StaticBox& b) {
                    float dx = b.center.x - xz[k].x, dz = b.center.z - xz[k].y;
                    return dx * dx + dz * dz < tol * tol;
                }), v.end());
        if (v.size() != before) { removed += before - v.size(); dirty[key] = true; }
    }
    for (const auto& kv : dirty) {
        auto& bc = impl_->box_cells[kv.first];
        if (!bc.body.IsInvalid()) { bi.RemoveBody(bc.body); bi.DestroyBody(bc.body); bc.body = JPH::BodyID(); }
        if (bc.boxes.empty()) continue;
        glm::vec3 org(0.0f);
        for (const auto& b : bc.boxes) org += b.center;
        org /= float(bc.boxes.size());
        JPH::StaticCompoundShapeSettings cs;
        for (const auto& b : bc.boxes) {
            float cr = calc_box_convex_radius(std::min({ b.half_extents.x, b.half_extents.y, b.half_extents.z }));
            glm::vec3 p = b.center - org;
            cs.AddShape(JPH::Vec3(p.x, p.y, p.z), JPH::Quat::sIdentity(),
                        new JPH::BoxShapeSettings(JPH::Vec3(b.half_extents.x, b.half_extents.y, b.half_extents.z), cr));
        }
        JPH::ShapeSettings::ShapeResult sr = cs.Create();
        if (sr.HasError()) continue;
        JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(org.x, org.y, org.z), JPH::Quat::sIdentity(),
                                      JPH::EMotionType::Static, Layers::NON_MOVING);
        bc.body = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    }
    return removed;
}

// ===================== THE STATIC WORLD BY CELL (physics_world.h, static_cells.h) =====================

JPH::RefConst<JPH::Shape> PhysicsWorld::Impl::scell_shape(const std::vector<StaticBox>& boxes, const std::vector<StaticMesh>& meshes,
                                                          JPH::RVec3& org, bool& missing, const std::vector<glm::vec3>* tris) {
    missing = false;
    // (the rocks' pieces that are there; a piece still being built is left out and the cell made again later)
    std::vector<std::pair<const StaticMesh*, JPH::RefConst<JPH::Shape>>> ms;
    if (!meshes.empty()) {
        std::lock_guard<std::mutex> lk(mesh_mutex);
        for (const StaticMesh& m : meshes) {
            if (m.piece < 0 || size_t(m.piece) >= mesh_ready.size()) continue;
            const uint8_t r = mesh_ready[size_t(m.piece)];
            if (r == 0) { missing = true; continue; }
            if (r != 1) continue;                                   // (failed for good)
            JPH::RefConst<JPH::Shape> s = mesh_pieces[size_t(m.piece)];
            if (std::abs(m.scale - 1.0f) > 1e-4f) s = new JPH::ScaledShape(s, JPH::Vec3::sReplicate(m.scale));
            ms.push_back({ &m, s });
        }
    }
    // (a box thinner than 1 mm on any side is no box: Jolt's BoxShapeSettings refuses it - the old body-per-box path
    //  skipped it that way - and made directly it gives contacts with no normal: NaN in the car that touched it)
    std::vector<StaticBox> okb;
    okb.reserve(boxes.size());
    for (const StaticBox& b : boxes)
        if (std::min({ b.half_extents.x, b.half_extents.y, b.half_extents.z }) >= 0.001f && std::isfinite(b.center.x + b.center.y + b.center.z)) okb.push_back(b);
    const std::vector<StaticBox>& bx = okb;
    const bool has_tris = tris && tris->size() >= 3;
    if (bx.empty() && ms.empty() && !has_tris) return nullptr;
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const StaticBox& b : bx) { lo = glm::min(lo, b.center - b.half_extents); hi = glm::max(hi, b.center + b.half_extents); }
    for (const auto& m : ms) { lo = glm::min(lo, m.first->pos); hi = glm::max(hi, m.first->pos); }
    if (has_tris) for (const glm::vec3& v : *tris) { lo = glm::min(lo, v); hi = glm::max(hi, v); }
    const glm::vec3 o = 0.5f * (lo + hi);         // (the sub-shapes' places are floats about the cell's middle)
    org = JPH::RVec3(o.x, o.y, o.z);
    // (triangles - a surface no box tiling makes smooth: the stone bridge's deck - as one mesh about o)
    JPH::RefConst<JPH::Shape> tri_shape;
    if (has_tris) {
        JPH::TriangleList tl;
        tl.reserve(tris->size() / 3);
        for (size_t k = 0; k + 2 < tris->size(); k += 3) {
            const glm::vec3 p0 = (*tris)[k] - o, p1 = (*tris)[k + 1] - o, p2 = (*tris)[k + 2] - o;
            tl.push_back(JPH::Triangle(JPH::Float3(p0.x, p0.y, p0.z), JPH::Float3(p1.x, p1.y, p1.z), JPH::Float3(p2.x, p2.y, p2.z)));
        }
        JPH::MeshShapeSettings mss(tl);
        mss.mActiveEdgeCosThresholdAngle = 0.996195f;      // (5 degrees: no snagging on the seams of a smooth surface)
        JPH::ShapeSettings::ShapeResult r = mss.Create();
        if (r.HasError()) log::errorf("[jolt] static cell triangles: %s", r.GetError().c_str());
        else tri_shape = r.Get();
    }
    if (bx.empty() && ms.empty()) {
        if (!tri_shape) return nullptr;
        return new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), tri_shape);
    }
    auto box = [](const StaticBox& b) {
        const glm::vec3 he = b.half_extents;
        return new JPH::BoxShape(JPH::Vec3(he.x, he.y, he.z), calc_box_convex_radius(std::min({ he.x, he.y, he.z })));
    };
    auto turn = [](const StaticMesh& m) { return JPH::Quat::sRotation(JPH::Vec3::sAxisY(), m.yaw) * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), m.tilt); };
    if (bx.size() == 1 && ms.empty() && !tri_shape) {
        org = JPH::RVec3(bx[0].center.x, bx[0].center.y, bx[0].center.z);
        return box(bx[0]);
    }
    JPH::StaticCompoundShapeSettings cs;
    if (tri_shape) cs.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), tri_shape);
    for (const StaticBox& b : bx) {
        const glm::vec3 p = b.center - o;
        cs.AddShape(JPH::Vec3(p.x, p.y, p.z), JPH::Quat::sIdentity(), box(b));
    }
    for (const auto& m : ms) {          // (as add_mesh_instance stood one: turned about the vertical, then tilted about its own x)
        const glm::vec3 p = m.first->pos - o;
        cs.AddShape(JPH::Vec3(p.x, p.y, p.z), turn(*m.first), m.second);
    }
    if (bx.empty() && ms.size() == 1 && !tri_shape) {          // (a compound needs two: one rock alone is its own body, as before)
        org = JPH::RVec3(ms[0].first->pos.x, ms[0].first->pos.y, ms[0].first->pos.z);
        return new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), turn(*ms[0].first), ms[0].second);
    }
    JPH::ShapeSettings::ShapeResult sr = cs.Create();
    if (sr.HasError()) { log::errorf("[jolt] static cell: %s", sr.GetError().c_str()); return nullptr; }
    return sr.Get();
}

void PhysicsWorld::Impl::scell_free(SCell& c) {
    if (c.body.IsInvalid()) return;
    JPH::BodyInterface& bi = system.GetBodyInterface();
    bi.RemoveBody(c.body);
    bi.DestroyBody(c.body);
    c.body = JPH::BodyID();
    c.built = 0;
    ++sc_freed;
}

void PhysicsWorld::Impl::scell_install(int set, int64_t key, SCell& c, uint32_t gen, JPH::RefConst<JPH::Shape> shape, JPH::RVec3 org, bool missing, uint32_t pieces_at) {
    // (the old body goes in the same breath as the new one comes: no step sees the cell empty)
    if (!c.body.IsInvalid()) { --sc_freed; scell_free(c); }
    c.built = gen;
    c.missing = missing; c.pieces_at = pieces_at;
    if (!shape) return;                      // (no boxes left: nothing to stand)
    JPH::BodyInterface& bi = system.GetBodyInterface();
    JPH::BodyCreationSettings bcs(shape, org, JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
    if (set == 1) { bcs.mFriction = 0.8f; bcs.mRestitution = 0.05f; }      // (rough rock: as add_mesh_instance)
    JPH::Body* b = bi.CreateBody(bcs);
    if (!b) {
        if (sc_fail_logged++ < 4)
            log::errorf("[jolt] static cell (%d, %d): no body (%u of %u in use)", static_cells::key_x(key), static_cells::key_z(key),
                        system.GetNumBodies(), system.GetMaxBodies());
        c.built = 0;
        return;
    }
    bi.AddBody(b->GetID(), JPH::EActivation::DontActivate);
    c.body = b->GetID();
    ++sc_made;
}

void PhysicsWorld::Impl::scell_build_now(int set, int64_t key, SCell& c) {
    std::vector<StaticBox> all;
    scell_gather(c, all);
    JPH::RVec3 org;
    bool missing = false;
    const uint32_t pa = pieces_ready.load();
    std::vector<glm::vec3> tris;
    scell_gather_tris(c, tris);
    JPH::RefConst<JPH::Shape> s = scell_shape(all, c.m, org, missing, &tris);
    scell_install(set, key, c, c.gen, s, org, missing, pa);
    ++sc_now;
}

void PhysicsWorld::Impl::sc_worker() {
    for (;;) {
        SJob job;
        {
            std::unique_lock<std::mutex> lk(sc_m);
            sc_cv.wait(lk, [&] { return sc_stop || !sc_jobs.empty(); });
            if (sc_stop) return;
            job = std::move(sc_jobs.front());
            sc_jobs.pop_front();
        }
        SDone d{ job.set, job.key, job.gen, nullptr, JPH::RVec3::sZero(), false, job.pieces_at };
        d.shape = scell_shape(job.boxes, job.meshes, d.org, d.missing, &job.tris);
        std::lock_guard<std::mutex> lk(sc_m);
        sc_done.push_back(std::move(d));
    }
}

void PhysicsWorld::static_set_group(int group, const StaticBox* boxes, size_t count) {
    if (group < 0 || group >= kStaticGroups) return;
    Impl& I = *impl_;
    for (auto& kv : I.scells)
        if (!kv.second.g[group].empty()) { kv.second.g[group].clear(); ++kv.second.gen; }
    for (size_t i = 0; i < count; ++i) {
        const StaticBox& b = boxes[i];
        const int64_t k = static_cells::key_of(static_cells::cell_of(b.center.x, I.scell), static_cells::cell_of(b.center.z, I.scell));
        Impl::SCell& c = I.scells[k];
        if (c.g[group].empty()) ++c.gen;
        c.g[group].push_back(b);
    }
    // (cells with nothing left and no body are forgotten; one with a body goes when its rebuild - empty - lands)
    for (auto it = I.scells.begin(); it != I.scells.end();)
        if (it->second.boxes() == 0 && it->second.body.IsInvalid()) it = I.scells.erase(it); else ++it;
}

size_t PhysicsWorld::static_remove_at(int group, const glm::vec2* xz, size_t n, float tol) {
    if (group < 0 || group >= kStaticGroups || n == 0) return 0;
    Impl& I = *impl_;
    size_t removed = 0;
    std::vector<int64_t> dirty;
    for (size_t k = 0; k < n; ++k) {
        // (a box's centre within tol of the point: its cell, or a neighbour when the point is near an edge)
        const int x0 = static_cells::cell_of(xz[k].x - tol, I.scell), x1 = static_cells::cell_of(xz[k].x + tol, I.scell);
        const int z0 = static_cells::cell_of(xz[k].y - tol, I.scell), z1 = static_cells::cell_of(xz[k].y + tol, I.scell);
        for (int cz = z0; cz <= z1; ++cz)
            for (int cx = x0; cx <= x1; ++cx) {
                const int64_t key = static_cells::key_of(cx, cz);
                auto it = I.scells.find(key);
                if (it == I.scells.end()) continue;
                auto& v = it->second.g[group];
                const size_t before = v.size();
                v.erase(std::remove_if(v.begin(), v.end(), [&](const StaticBox& b) {
                            const float dx = b.center.x - xz[k].x, dz = b.center.z - xz[k].y;
                            return dx * dx + dz * dz < tol * tol;
                        }), v.end());
                if (v.size() != before) { removed += before - v.size(); ++it->second.gen; dirty.push_back(key); }
            }
    }
    // (what was there is gone NOW: a bolt flies through where the tree stood)
    for (int64_t key : dirty) {
        Impl::SCell& c = I.scells[key];
        if (!c.body.IsInvalid() && c.built != c.gen) I.scell_build_now(0, key, c);
    }
    return removed;
}

void PhysicsWorld::static_set_triangles(int group, const glm::vec3* corners, size_t count) {
    if (group < 0 || group >= kStaticGroups) return;
    Impl& I = *impl_;
    for (auto& kv : I.scells)
        if (!kv.second.t[group].empty()) { kv.second.t[group].clear(); ++kv.second.gen; }
    for (size_t i = 0; i + 2 < count; i += 3) {
        const glm::vec3 c = (corners[i] + corners[i + 1] + corners[i + 2]) / 3.0f;       // (a triangle goes to the cell of its middle)
        Impl::SCell& cell = I.scells[static_cells::key_of(static_cells::cell_of(c.x, I.scell), static_cells::cell_of(c.z, I.scell))];
        if (cell.t[group].empty()) ++cell.gen;
        cell.t[group].insert(cell.t[group].end(), corners + i, corners + i + 3);
    }
    for (auto it = I.scells.begin(); it != I.scells.end();)
        if (it->second.boxes() == 0 && it->second.body.IsInvalid()) it = I.scells.erase(it); else ++it;
}

void PhysicsWorld::static_set_meshes(const StaticMesh* meshes, size_t count) {
    Impl& I = *impl_;
    auto& cells = I.scells_[1];
    std::unordered_map<int64_t, std::vector<StaticMesh>> fresh;
    for (size_t i = 0; i < count; ++i) {
        const StaticMesh& m = meshes[i];
        if (m.piece < 0) continue;
        fresh[static_cells::key_of(static_cells::cell_of(m.pos.x, I.scell), static_cells::cell_of(m.pos.z, I.scell))].push_back(m);
    }
    // (only a cell whose list is not the same as before changes: the rock streaming hands the whole list over often)
    auto same = [](const std::vector<StaticMesh>& a, const std::vector<StaticMesh>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].piece != b[i].piece || a[i].pos != b[i].pos || a[i].yaw != b[i].yaw || a[i].scale != b[i].scale || a[i].tilt != b[i].tilt) return false;
        return true;
    };
    for (auto& kv : cells)
        if (!fresh.count(kv.first) && !kv.second.m.empty()) { kv.second.m.clear(); ++kv.second.gen; }
    for (auto& kv : fresh) {
        Impl::SCell& c = cells[kv.first];
        if (same(c.m, kv.second)) continue;
        c.m = std::move(kv.second);
        ++c.gen;
    }
    for (auto it = cells.begin(); it != cells.end();)
        if (it->second.boxes() == 0 && it->second.body.IsInvalid()) it = cells.erase(it); else ++it;
}

void PhysicsWorld::static_stream(const StreamPlace* places, size_t n) {
    Impl& I = *impl_;
    if (I.scells_[0].empty() && I.scells_[1].empty()) return;
    if (places != I.places.data()) I.places.assign(places, places + n);
    const auto t0 = std::chrono::steady_clock::now();
    if (!I.sc_thread.joinable()) I.sc_thread = std::thread([this] { impl_->sc_worker(); });
    // Where the static world is needed: the places given, and every body here that moves.
    std::vector<static_cells::Centre> cs;
    cs.reserve(n + I.ids.size() + 16);
    for (size_t i = 0; i < n; ++i) cs.push_back({ places[i].pos.x, places[i].pos.z, places[i].want, places[i].urgent });
    const JPH::BodyInterface& bi = I.system.GetBodyInterfaceNoLock();
    auto body = [&](const JPH::BodyID& id) {
        if (id.IsInvalid() || !bi.IsAdded(id)) return;
        const JPH::RVec3 p = bi.GetPosition(id);
        const float sp = bi.GetLinearVelocity(id).Length();
        static_cells::Centre c{ float(p.GetX()), float(p.GetZ()), 0.0f, 0.0f };
        static_cells::body_radii(sp, c.want, c.urgent);
        cs.push_back(c);
    };
    for (const auto& kv : I.ids) body(kv.second);
    for (const auto& kv : I.ragdolls) if (!kv.second.bodies.empty()) body(kv.second.bodies[0]);
    {   // (and whatever else is awake: the vehicle, the cage car's body, a ragdoll's limbs)
        JPH::BodyIDVector act;
        I.system.GetActiveBodies(JPH::EBodyType::RigidBody, act);
        for (const JPH::BodyID& id : act) body(id);
    }
    static_cells::needs(cs.data(), cs.size(), I.scell, 64.0f, I.sneed);

    // What the worker finished: put in where it is still wanted and still current.
    std::vector<Impl::SDone> done;
    { std::lock_guard<std::mutex> lk(I.sc_m); done.swap(I.sc_done); }
    for (Impl::SDone& d : done) {
        auto& cells = I.scells_[d.set];
        auto it = cells.find(d.key);
        if (it == cells.end() || it->second.gen != d.gen || it->second.built == d.gen) continue;
        if (it->second.queued == d.gen) it->second.queued = 0;
        auto nd = I.sneed.find(d.key);
        if (nd == I.sneed.end() || nd->second.need < static_cells::kKeep) continue;
        I.scell_install(d.set, d.key, it->second, d.gen, d.shape, d.org, d.missing, d.pieces_at);
    }
    // Out of reach: freed. Not current and wanted: built (at once when needed now, else on the worker, nearest first).
    const uint32_t pieces_now = I.pieces_ready.load();
    const double now_s = std::chrono::duration<double>(t0.time_since_epoch()).count();
    std::vector<std::pair<float, std::pair<int, int64_t>>> ask;
    for (int set = 0; set < Impl::kSets; ++set) {
    auto& cells = I.scells_[set];
    for (auto it = cells.begin(); it != cells.end();) {
        Impl::SCell& c = it->second;
        auto nd = I.sneed.find(it->first);
        const uint8_t need = nd == I.sneed.end() ? static_cells::kNone : nd->second.need;
        // (built while one of its rocks' shapes was not there, and more have come since: made again)
        if (c.missing && c.built == c.gen && c.pieces_at != pieces_now) { ++c.gen; c.missing = false; }
        // (let go only after 10 s unneeded: a parked car that wakes and sleeps again made its cell come and go each time)
        if (need != static_cells::kNone) c.needed_t = now_s;
        if (need == static_cells::kNone && now_s - c.needed_t < 10.0) { ++it; continue; }
        if (need == static_cells::kNone) {
            I.scell_free(c);
            if (c.boxes() == 0) { it = cells.erase(it); continue; }
        } else if (c.built != c.gen && need >= static_cells::kWant) {
            if (need == static_cells::kUrgent) {
                // (VIBE_LOG_PHYS: each cell that had to be made on the spot, and how near the nearest that needed it was -
                //  0 m: something was already over it, i.e. the cell came late)
                static const bool lg = std::getenv("VIBE_LOG_PHYS") != nullptr;
                if (lg) log::infof("[phys] %s cell (%d, %d) made at once (%zu items), nearest need %.1f m%s", set ? "rock" : "static", static_cells::key_x(it->first), static_cells::key_z(it->first),
                                   c.boxes(), double(nd->second.dist), c.queued == c.gen ? ", the worker had it queued" : "");
                I.scell_build_now(set, it->first, c);
            }
            else if (c.queued != c.gen) ask.push_back({ nd->second.dist, { set, it->first } });
        } else if (c.built != c.gen && c.boxes() == 0) I.scell_free(c);    // (emptied: nothing to wait for)
        ++it;
    }
    }
    if (!ask.empty()) {
        std::sort(ask.begin(), ask.end());
        std::vector<Impl::SJob> jobs;
        for (const auto& a : ask) {
            Impl::SCell& c = I.scells_[a.second.first][a.second.second];
            Impl::SJob j{ a.second.first, a.second.second, c.gen, {}, c.m, pieces_now };
            Impl::scell_gather(c, j.boxes);
            Impl::scell_gather_tris(c, j.tris);
            c.queued = c.gen;
            jobs.push_back(std::move(j));
        }
        { std::lock_guard<std::mutex> lk(I.sc_m); for (auto& j : jobs) I.sc_jobs.push_back(std::move(j)); }
        I.sc_cv.notify_one();
    }
    I.sc_ms_max = std::max(I.sc_ms_max, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void PhysicsWorld::set_voxel_collision(const StaticBox* boxes, size_t count) {
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();

    // Hash-based early-out: the cadenced voxel-collision rebuild is
    // called every ~0.5 s while the player is near the tower, but the
    // box list often doesn't change between ticks (no carves, or carves
    // outside the rebuild radius). Hashing once and bailing skips the
    // RemoveBody+DestroyBody+AddShape×N storm — typically 2-5 ms saved
    // per avoided rebuild.
    size_t h = std::hash<size_t>{}(count);
    auto mix = [&](float v) {
        // Cheap commutativity-breaking mix; bit_cast keeps the entire
        // mantissa in the hash so two near-identical box configs don't
        // alias.
        uint32_t bits;
        std::memcpy(&bits, &v, sizeof(bits));
        h ^= std::hash<uint32_t>{}(bits) + 0x9e3779b9 + (h << 6) + (h >> 2);
    };
    for (size_t i = 0; i < count; ++i) {
        mix(boxes[i].center.x);      mix(boxes[i].center.y);      mix(boxes[i].center.z);
        mix(boxes[i].half_extents.x); mix(boxes[i].half_extents.y); mix(boxes[i].half_extents.z);
    }
    if (h == impl_->voxel_shape_hash && !impl_->voxel_body.IsInvalid()) {
        return;     // geometry unchanged — skip rebuild
    }

    // Tear down the previous voxel body.
    if (!impl_->voxel_body.IsInvalid()) {
        bi.RemoveBody(impl_->voxel_body);
        bi.DestroyBody(impl_->voxel_body);
        impl_->voxel_body = JPH::BodyID();
    }
    if (count == 0) { impl_->voxel_shape_hash = h; return; }

    // Build each box shape, collect (shape, center). StaticCompoundShape
    // needs >= 2 sub-shapes; for 0/1 we special-case.
    std::vector<JPH::RefConst<JPH::Shape>> shapes;
    std::vector<JPH::Vec3> centers;
    shapes.reserve(count);
    centers.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        glm::vec3 he = boxes[i].half_extents;
        float min_he = std::min({he.x, he.y, he.z});
        float cr = calc_box_convex_radius(min_he);
        JPH::BoxShapeSettings ss(JPH::Vec3(he.x, he.y, he.z), cr);
        ss.SetEmbedded();
        JPH::ShapeSettings::ShapeResult sr = ss.Create();
        if (sr.HasError()) {
            log::errorf("[jolt] voxel box shape %zu: %s",
                        i, sr.GetError().c_str());
            continue;
        }
        shapes.push_back(sr.Get());
        centers.push_back(JPH::Vec3(boxes[i].center.x, boxes[i].center.y,
                                    boxes[i].center.z));
    }
    if (shapes.empty()) return;

    JPH::RefConst<JPH::Shape> final_shape;
    if (shapes.size() == 1) {
        // Single box: wrap nothing, place the body at the box center.
        final_shape = shapes[0];
        JPH::BodyCreationSettings bcs(final_shape, centers[0],
                                      JPH::Quat::sIdentity(),
                                      JPH::EMotionType::Static,
                                      Layers::VOXEL);
        if (JPH::Body* b = bi.CreateBody(bcs)) {
            bi.AddBody(b->GetID(), JPH::EActivation::DontActivate);
            impl_->voxel_body = b->GetID();
        }
        impl_->voxel_shape_hash = h;
        return;
    }
    JPH::StaticCompoundShapeSettings css;
    css.SetEmbedded();
    for (size_t i = 0; i < shapes.size(); ++i) {
        css.AddShape(centers[i], JPH::Quat::sIdentity(), shapes[i]);
    }
    JPH::ShapeSettings::ShapeResult cr = css.Create();
    if (cr.HasError()) {
        log::errorf("[jolt] voxel compound shape: %s", cr.GetError().c_str());
        return;
    }
    JPH::BodyCreationSettings bcs(cr.Get(), JPH::RVec3(0, 0, 0),
                                  JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static,
                                  Layers::VOXEL);
    if (JPH::Body* b = bi.CreateBody(bcs)) {
        bi.AddBody(b->GetID(), JPH::EActivation::DontActivate);
        impl_->voxel_body = b->GetID();
    }
    impl_->voxel_shape_hash = h;
}

void PhysicsWorld::add_static_heightfield(const float* samples, int dim,
                                           glm::vec2 origin_xz, float cell_size) {
    if (samples == nullptr || dim <= 0) return;
    // Jolt's HeightFieldShape requires the block size to:
    //   - be in the range [2, 8] (asserted by Jolt — outside that the
    //     shape Create() returns an error and the body is never added,
    //     so the player falls through forever);
    //   - divide mSampleCount = sample_count (= dim+1), not dim.
    // Pick the largest valid block size that divides sample_count.
    const int sample_count = dim + 1;
    int block_size = 2;
    for (int b = 8; b >= 2; b >>= 1) {
        if (sample_count % b == 0) { block_size = b; break; }
    }

    JPH::HeightFieldShapeSettings ss(
        samples, JPH::Vec3(origin_xz.x, 0.0f, origin_xz.y),
        JPH::Vec3(cell_size, 1.0f, cell_size),
        sample_count);
    ss.mBlockSize = static_cast<JPH::uint32>(block_size);
    ss.SetEmbedded();
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) {
        log::errorf("[jolt] heightfield shape: %s", sr.GetError().c_str());
        return;
    }
    JPH::BodyCreationSettings bcs(
        sr.Get(),
        JPH::RVec3(0.0f, 0.0f, 0.0f),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        Layers::NON_MOVING);
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    // Replace (not stack) a previous heightfield: sculpt-stroke refreshes
    // used to add a new body each time, leaving the old surface colliding.
    if (!impl_->hf_body.IsInvalid()) {
        bi.RemoveBody(impl_->hf_body);
        bi.DestroyBody(impl_->hf_body);
        impl_->hf_body = JPH::BodyID();
    }
    JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) {
        log::error("[jolt] heightfield body create failed");
    } else {
        impl_->hf_body = id;
        impl_->hf_samples = sample_count;
        impl_->hf_block = block_size;
        log::infof("[jolt] heightfield: %dx%d samples, block=%d, cell=%.1fm",
                   sample_count, sample_count, block_size, cell_size);
    }
}

void PhysicsWorld::update_heightfield_region(const float* heights, int stride,
                                             int x0, int z0, int x1, int z1, int hx0, int hz0) {
    finish_async();
    if (impl_->hf_body.IsInvalid() || !heights) return;
    const int bs = impl_->hf_block, n = impl_->hf_samples;
    // SetHeights needs block-aligned start / size inside the sample grid.
    int ax0 = std::max(0, (x0 / bs) * bs), az0 = std::max(0, (z0 / bs) * bs);
    int ax1 = std::min(n, ((x1 + bs) / bs) * bs), az1 = std::min(n, ((z1 + bs) / bs) * bs);
    if (ax1 <= ax0 || az1 <= az0) return;
    const int w = ax1 - ax0, h = az1 - az0;
    std::vector<float> region(size_t(w) * size_t(h));
    for (int z = 0; z < h; ++z)
        std::memcpy(region.data() + size_t(z) * size_t(w),
                    heights + size_t(az0 - hz0 + z) * size_t(stride) + size_t(ax0 - hx0), size_t(w) * sizeof(float));
    {
        JPH::BodyLockWrite lock(impl_->system.GetBodyLockInterface(), impl_->hf_body);
        if (!lock.Succeeded()) return;
        JPH::Body& body = lock.GetBody();
        auto* hf = static_cast<JPH::HeightFieldShape*>(const_cast<JPH::Shape*>(body.GetShape()));
        hf->SetHeights(JPH::uint(ax0), JPH::uint(az0), JPH::uint(w), JPH::uint(h),
                       region.data(), w, impl_->temp_alloc);
    }
    impl_->system.GetBodyInterface().NotifyShapeChanged(impl_->hf_body, JPH::Vec3::sZero(), false,
                                                        JPH::EActivation::DontActivate);
}

uint32_t PhysicsWorld::add_dynamic_box(glm::vec3 c, glm::vec3 he,
                                       glm::vec3 euler_rad, float density) {
    float min_he = std::min({he.x, he.y, he.z});
    float convex_radius = calc_box_convex_radius(min_he);
    JPH::BoxShapeSettings ss(JPH::Vec3(he.x, he.y, he.z), convex_radius);
    ss.SetEmbedded();
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) {
        log::errorf("[jolt] dyn box shape: %s", sr.GetError().c_str());
        return 0;
    }
    glm::quat gq = glm::quat(euler_rad);
    JPH::Quat jq(gq.x, gq.y, gq.z, gq.w);

    JPH::BodyCreationSettings bcs(sr.Get(),
                                  JPH::RVec3(c.x, c.y, c.z), jq,
                                  JPH::EMotionType::Dynamic,
                                  Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateMassAndInertia;
    bcs.mMassPropertiesOverride.mMass = density * he.x * he.y * he.z * 8.0f;

    JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::Activate);
    uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

uint32_t PhysicsWorld::add_dynamic_cylinder_ccd(glm::vec3 c, float radius,
                                                float half_length,
                                                glm::quat orientation,
                                                glm::vec3 linvel, float mass) {
    // Jolt's CylinderShape requires its convex radius to be smaller than both
    // the cylinder's radius and half-length. Default convex radius is 0.05;
    // for a 6-cm bullet that's already too large.
    float convex_radius = std::min({0.02f, radius * 0.4f, half_length * 0.4f});
    JPH::CylinderShapeSettings ss(half_length, radius, convex_radius);
    ss.SetEmbedded();
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) {
        log::errorf("[jolt] dyn cylinder shape: %s", sr.GetError().c_str());
        return 0;
    }
    JPH::Quat jq(orientation.x, orientation.y, orientation.z, orientation.w);

    JPH::BodyCreationSettings bcs(sr.Get(),
                                  JPH::RVec3(c.x, c.y, c.z), jq,
                                  JPH::EMotionType::Dynamic,
                                  Layers::BULLET);
    // *** Industry-standard CCD for fast small bodies. *** Jolt sweep-casts
    // the cylinder along its motion at the start of each step and reports the
    // first contact instead of integrating-then-resolving. Eliminates tunnel-
    // through against any thicker target.
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    bcs.mLinearVelocity = JPH::Vec3(linvel.x, linvel.y, linvel.z);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = mass;
    // Suppress bullet tumble: a thin cylinder has highly anisotropic inertia,
    // so any glancing contact spins it up enough that subsequent flight
    // veers off the firing axis. Strong angular drag dissipates that spin
    // each step; linear CCD behaviour is unaffected.
    bcs.mAngularDamping = 2.0f;
    // Jolt's per-body default cap is 500 m/s — anything above asserts/clamps
    // on creation. Raise it so the bullet-speed slider's 600 m/s upper bound
    // lands inside the legal range with comfortable headroom.
    bcs.mMaxLinearVelocity = 1000.0f;

    JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::Activate);
    uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

uint32_t PhysicsWorld::add_dynamic_sphere(glm::vec3 c, float radius,
                                          glm::vec3 linvel, float mass,
                                          float restitution, float friction) {
    JPH::SphereShapeSettings ss(radius);
    ss.SetEmbedded();
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) {
        log::errorf("[jolt] sphere shape: %s", sr.GetError().c_str());
        return 0;
    }
    JPH::BodyCreationSettings bcs(sr.Get(),
                                  JPH::RVec3(c.x, c.y, c.z),
                                  JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Dynamic,
                                  Layers::SPARK);
    bcs.mLinearVelocity = JPH::Vec3(linvel.x, linvel.y, linvel.z);
    bcs.mRestitution = restitution;
    bcs.mFriction = friction;
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = mass;
    // Particles are tiny + numerous — Discrete motion quality is fine and
    // far cheaper than the LinearCast path used for bullets.
    bcs.mMotionQuality = JPH::EMotionQuality::Discrete;

    JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(
        bcs, JPH::EActivation::Activate);
    uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

uint32_t PhysicsWorld::add_ragdoll(const RagdollPart* parts, size_t n, glm::vec3 linvel,
                                   const glm::vec3* floor_point, glm::vec3 floor_normal,
                                   const float* ground, int ground_n, glm::vec2 ground_origin, float ground_cell) {
    if (n == 0 || n > 32) return 0;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    Impl::Ragdoll rg;
    if (ground && ground_n >= 4) {          // the real ground under it, as a height field (as a car's: vehicle_set_ground)
        int block = 2;
        for (int b = 8; b >= 2; b >>= 1) if (ground_n % b == 0) { block = b; break; }
        JPH::HeightFieldShapeSettings ss(ground, JPH::Vec3(ground_origin.x, 0.0f, ground_origin.y), JPH::Vec3(ground_cell, 1.0f, ground_cell), JPH::uint32(ground_n));
        ss.mBlockSize = JPH::uint32(block);
        JPH::ShapeSettings::ShapeResult sr = ss.Create();
        if (sr.HasError()) log::errorf("[jolt] a body's ground: %s", sr.GetError().c_str());
        else {
            JPH::BodyCreationSettings gb(sr.Get(), JPH::RVec3(0.0f, 0.0f, 0.0f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
            gb.mFriction = 0.9f;
            rg.ground = bi.CreateAndAddBody(gb, JPH::EActivation::DontActivate);
        }
    }
    if (floor_point) {
        const glm::vec3 nrm = glm::normalize(floor_normal);
        const glm::vec3 ax = glm::cross(glm::vec3(0, 1, 0), nrm);
        const float sn = glm::length(ax);
        const glm::quat q = sn < 1e-5f ? glm::quat(1, 0, 0, 0) : glm::angleAxis(std::atan2(sn, nrm.y), ax / sn);
        const float thick = 0.5f;
        JPH::BoxShapeSettings fs(JPH::Vec3(8.0f, thick, 8.0f), 0.02f);
        fs.SetEmbedded();
        JPH::ShapeSettings::ShapeResult fr = fs.Create();
        if (!fr.HasError()) {
            const glm::vec3 c = *floor_point - nrm * thick;
            JPH::BodyCreationSettings fb(fr.Get(), JPH::RVec3(c.x, c.y, c.z), JPH::Quat(q.x, q.y, q.z, q.w),
                                         JPH::EMotionType::Static, Layers::NON_MOVING);
            fb.mFriction = 0.9f;
            if (JPH::Body* b = bi.CreateBody(fb)) { bi.AddBody(b->GetID(), JPH::EActivation::DontActivate); rg.floor = b->GetID(); }
        }
    }
    const uint32_t id = impl_->next_id++;
    JPH::Ref<JPH::GroupFilterTable> filter = new JPH::GroupFilterTable(static_cast<JPH::uint>(n));
    // No part collides with another of the same body: in a living pose they overlap (forearms
    // across the chest, thighs side by side) and would be thrown apart. The joint limits keep the shape.
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
            filter->DisableCollision(static_cast<JPH::CollisionGroup::SubGroupID>(i), static_cast<JPH::CollisionGroup::SubGroupID>(j));
    auto perp = [](glm::vec3 d) {
        const glm::vec3 o = std::abs(d.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        return glm::normalize(glm::cross(d, o));
    };
    for (size_t i = 0; i < n; ++i) {
        const RagdollPart& p = parts[i];
        glm::vec3 d = p.b - p.a;
        const float len = std::max(glm::length(d), 1e-3f);
        d /= len;
        // the capsule's axis is its local y
        const glm::vec3 ax = glm::cross(glm::vec3(0, 1, 0), d);
        const float sn = glm::length(ax), cs = d.y;
        const glm::quat q = sn < 1e-5f ? (cs > 0.0f ? glm::quat(1, 0, 0, 0) : glm::quat(0, 1, 0, 0))
                                       : glm::angleAxis(std::atan2(sn, cs), ax / sn);
        const float rad = std::min(p.radius, len * 0.49f);
        JPH::CapsuleShapeSettings ss(std::max(len * 0.5f - rad, 0.005f), rad);
        ss.SetEmbedded();
        const glm::vec3 c = (p.a + p.b) * 0.5f;
        JPH::ShapeSettings::ShapeResult sr;
        if (p.box && glm::dot(p.box_half, p.box_half) > 1e-6f) {
            // the capsule and the flesh it does not hold, one rigid shape (in the part's frame: y along the capsule)
            const glm::quat qi = glm::inverse(q);
            const glm::vec3 lc = qi * (p.box_center - c);
            const glm::quat lq = glm::normalize(qi * p.box_rot);
            const glm::vec3 he = glm::max(p.box_half, glm::vec3(0.012f));
            JPH::StaticCompoundShapeSettings cs;
            cs.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), &ss);
            JPH::Ref<JPH::BoxShapeSettings> bs = new JPH::BoxShapeSettings(JPH::Vec3(he.x, he.y, he.z), std::min({ he.x, he.y, he.z, 0.01f }));
            cs.AddShape(JPH::Vec3(lc.x, lc.y, lc.z), JPH::Quat(lq.x, lq.y, lq.z, lq.w), bs);
            sr = cs.Create();
        } else sr = ss.Create();
        if (sr.HasError()) { log::errorf("[jolt] ragdoll shape: %s", sr.GetError().c_str()); rg.bodies.push_back(JPH::BodyID()); continue; }
        JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(c.x, c.y, c.z), JPH::Quat(q.x, q.y, q.z, q.w),
                                      JPH::EMotionType::Dynamic, Layers::CORPSE);
        // (VIBE_TEST_BOLTS_HIT_BODIES=1: as it was - a bolt's own body strikes the parts. To show the fault.)
        static const bool kOld = std::getenv("VIBE_TEST_BOLTS_HIT_BODIES") != nullptr;
        if (kOld) bcs.mObjectLayer = Layers::MOVING;
        bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = p.mass;
        // (whatever hits it: a body does not leave faster than one thrown by a blast)
        if (!kOld) { bcs.mMaxLinearVelocity = 25.0f; bcs.mMaxAngularVelocity = 30.0f; }
        bcs.mLinearVelocity = JPH::Vec3(linvel.x, linvel.y, linvel.z);
        bcs.mLinearDamping = 0.08f;
        bcs.mAngularDamping = 0.55f;
        bcs.mFriction = 0.9f;
        bcs.mRestitution = 0.05f;
        bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;        // (a thrown limb must not pass through the ground)
        bcs.mCollisionGroup = JPH::CollisionGroup(filter, id, static_cast<JPH::CollisionGroup::SubGroupID>(i));
        JPH::Body* body = bi.CreateBody(bcs);
        if (!body) { rg.bodies.push_back(JPH::BodyID()); continue; }       // (the body limit)
        bi.AddBody(body->GetID(), JPH::EActivation::Activate);
        rg.bodies.push_back(body->GetID());
    }
    for (size_t i = 0; i < n; ++i) {
        const RagdollPart& p = parts[i];
        if (p.parent < 0 || size_t(p.parent) >= i || rg.bodies[i].IsInvalid() || rg.bodies[p.parent].IsInvalid()) continue;
        const glm::vec3 d = glm::normalize(p.b - p.a + glm::vec3(0.0f, 1e-6f, 0.0f));
        const JPH::RVec3 at(p.a.x, p.a.y, p.a.z);
        JPH::Ref<JPH::Constraint> c;
        if (p.hinge) {
            glm::vec3 ax = glm::normalize(p.axis);
            glm::vec3 nr = d - ax * glm::dot(d, ax);
            nr = glm::dot(nr, nr) < 1e-6f ? perp(ax) : glm::normalize(nr);
            JPH::HingeConstraintSettings hs;
            hs.mPoint1 = hs.mPoint2 = at;
            hs.mHingeAxis1 = hs.mHingeAxis2 = JPH::Vec3(ax.x, ax.y, ax.z);
            hs.mNormalAxis1 = hs.mNormalAxis2 = JPH::Vec3(nr.x, nr.y, nr.z);
            hs.mLimitsMin = std::min(p.lim_min, 0.0f);
            hs.mLimitsMax = std::max(p.lim_max, 0.0f);
            hs.mMaxFrictionTorque = p.friction;
            // (a heavy trunk on light limbs: more solver passes, so a limit holds under a shot's knock)
            hs.mNumVelocityStepsOverride = 16; hs.mNumPositionStepsOverride = 4;
            JPH::Body* b1 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(rg.bodies[p.parent]);
            JPH::Body* b2 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(rg.bodies[i]);
            if (b1 && b2) c = hs.Create(*b1, *b2);
        } else {
            JPH::SwingTwistConstraintSettings st;
            st.mPosition1 = st.mPosition2 = at;
            if (glm::dot(p.twist1, p.twist1) > 0.5f && glm::dot(p.twist2, p.twist2) > 0.5f) {
                // anatomical: the cone round a direction fixed in the parent, the twist from the child's own reference
                st.mTwistAxis1 = JPH::Vec3(p.twist1.x, p.twist1.y, p.twist1.z);
                st.mPlaneAxis1 = JPH::Vec3(p.plane1.x, p.plane1.y, p.plane1.z);
                st.mTwistAxis2 = JPH::Vec3(p.twist2.x, p.twist2.y, p.twist2.z);
                st.mPlaneAxis2 = JPH::Vec3(p.plane2.x, p.plane2.y, p.plane2.z);
                // (Jolt's constraint space is x twist, y normal, z plane: the swing about y - TOWARD the plane
                //  axis, fore/aft - is bounded by mPlaneHalfConeAngle, the swing about the plane axis by the normal's.
                //  Measured: with them the other way round a neck went to 1.43 of its sideways limit = 43/30.)
                st.mPlaneHalfConeAngle = p.cone;           // fore/aft
                st.mNormalHalfConeAngle = p.cone_side;     // sideways
                st.mTwistMinAngle = p.twist_min;
                st.mTwistMaxAngle = p.twist_max;
            } else {
                const glm::vec3 pl = perp(d);
                st.mTwistAxis1 = st.mTwistAxis2 = JPH::Vec3(d.x, d.y, d.z);
                st.mPlaneAxis1 = st.mPlaneAxis2 = JPH::Vec3(pl.x, pl.y, pl.z);
                st.mNormalHalfConeAngle = st.mPlaneHalfConeAngle = p.cone;
                st.mTwistMinAngle = -0.5f;
                st.mTwistMaxAngle = 0.5f;
            }
            st.mMaxFrictionTorque = p.friction;
            st.mNumVelocityStepsOverride = 16; st.mNumPositionStepsOverride = 4;
            JPH::Body* b1 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(rg.bodies[p.parent]);
            JPH::Body* b2 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(rg.bodies[i]);
            if (b1 && b2) c = st.Create(*b1, *b2);
        }
        if (c) { impl_->system.AddConstraint(c); rg.joints.push_back(c); }
    }
    impl_->ragdolls.emplace(id, std::move(rg));
    return id;
}

bool PhysicsWorld::ragdoll_part(uint32_t id, size_t part, glm::vec3& pos, glm::quat& rot) const {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end() || part >= it->second.bodies.size() || it->second.bodies[part].IsInvalid()) return false;
    JPH::RVec3 p;
    JPH::Quat q;
    impl_->system.GetBodyInterface().GetPositionAndRotation(it->second.bodies[part], p, q);
    pos = glm::vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
    rot = glm::quat(q.GetW(), q.GetX(), q.GetY(), q.GetZ());
    return true;
}

void PhysicsWorld::ragdoll_impulse(uint32_t id, size_t part, glm::vec3 impulse, glm::vec3 at) {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end() || part >= it->second.bodies.size() || it->second.bodies[part].IsInvalid()) return;
    impl_->system.GetBodyInterface().AddImpulse(it->second.bodies[part], JPH::Vec3(impulse.x, impulse.y, impulse.z),
                                                JPH::RVec3(at.x, at.y, at.z));
}

float PhysicsWorld::gravity() const { return impl_->system.GetGravity().Length(); }

bool PhysicsWorld::water_float_h(BodyHandle h, float surface_y, glm::vec3 fluid_vel, float buoyancy, float dt) {
    if (h == 0 || dt <= 0.0f) return false;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return false;
    const JPH::RVec3 p = bi.GetCenterOfMassPosition(id);
    return bi.ApplyBuoyancyImpulse(id, JPH::RVec3(p.GetX(), surface_y, p.GetZ()), JPH::Vec3::sAxisY(), buoyancy, 0.5f, 0.05f,
                                   JPH::Vec3(fluid_vel.x, fluid_vel.y, fluid_vel.z), impl_->system.GetGravity(), dt);
}

bool PhysicsWorld::body_state_h(BodyHandle h, glm::vec3& out_pos, glm::vec3& out_vel) const {
    if (h == 0) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return false;
    const JPH::RVec3 p = bi.GetCenterOfMassPosition(id);
    const JPH::Vec3 v = bi.GetLinearVelocity(id);
    out_pos = glm::vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
    out_vel = glm::vec3(v.GetX(), v.GetY(), v.GetZ());
    return true;
}

void PhysicsWorld::ragdoll_set_velocity(uint32_t id, size_t part, glm::vec3 v) {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end() || part >= it->second.bodies.size() || it->second.bodies[part].IsInvalid()) return;
    impl_->system.GetBodyInterface().SetLinearVelocity(it->second.bodies[part], JPH::Vec3(v.x, v.y, v.z));
}

float PhysicsWorld::ragdoll_limit_speed(uint32_t id, float max_speed) {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end()) return 0.0f;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    float top = 0.0f;
    for (const JPH::BodyID& b : it->second.bodies) {
        if (b.IsInvalid()) continue;
        const JPH::Vec3 v = bi.GetLinearVelocity(b);
        const float sp = v.Length();
        top = (std::max)(top, sp);
        if (sp > max_speed && sp > 1e-4f) bi.SetLinearVelocity(b, v * (max_speed / sp));
    }
    return top;
}

glm::vec3 PhysicsWorld::ragdoll_part_velocity(uint32_t id, size_t part) const {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end() || part >= it->second.bodies.size() || it->second.bodies[part].IsInvalid()) return glm::vec3(0.0f);
    const JPH::Vec3 v = impl_->system.GetBodyInterface().GetLinearVelocity(it->second.bodies[part]);
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

bool PhysicsWorld::ragdoll_active(uint32_t id) const {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end()) return false;
    for (const JPH::BodyID& b : it->second.bodies)
        if (!b.IsInvalid() && impl_->system.GetBodyInterface().IsActive(b)) return true;
    return false;
}

void PhysicsWorld::remove_ragdoll(uint32_t id) {
    auto it = impl_->ragdolls.find(id);
    if (it == impl_->ragdolls.end()) return;
    for (auto& c : it->second.joints) impl_->system.RemoveConstraint(c);
    for (auto p = impl_->corpse_pins.begin(); p != impl_->corpse_pins.end();) {
        if (p->rag == id) { impl_->system.RemoveConstraint(p->c); p = impl_->corpse_pins.erase(p); } else ++p;
    }
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (!it->second.ground.IsInvalid()) {
        if (bi.IsAdded(it->second.ground)) bi.RemoveBody(it->second.ground);
        bi.DestroyBody(it->second.ground);
    }
    if (!it->second.floor.IsInvalid()) {
        if (bi.IsAdded(it->second.floor)) bi.RemoveBody(it->second.floor);
        bi.DestroyBody(it->second.floor);
    }
    for (const JPH::BodyID& b : it->second.bodies) {
        if (b.IsInvalid()) continue;
        if (bi.IsAdded(b)) bi.RemoveBody(b);
        bi.DestroyBody(b);
    }
    impl_->ragdolls.erase(it);
}

// What a fallen body lies on besides the world (physics_world.h "WHAT A FALLEN BODY LIES ON").
void PhysicsWorld::corpse_props_add(const CorpseProp* boxes, size_t n) {
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (size_t i = 0; i < n; ++i) {
        const glm::vec3 he = glm::max(boxes[i].half_extents, glm::vec3(0.02f));
        JPH::BoxShapeSettings ss(JPH::Vec3(he.x, he.y, he.z), calc_box_convex_radius(std::min({ he.x, he.y, he.z })));
        ss.SetEmbedded();
        JPH::ShapeSettings::ShapeResult sr = ss.Create();
        if (sr.HasError()) continue;
        const glm::vec3 c = boxes[i].center;
        const JPH::Quat q = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), boxes[i].yaw);
        // (static, in the CORPSE layer: only the bodies that fell meet it)
        JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(c.x, c.y, c.z), q, JPH::EMotionType::Static, Layers::CORPSE);
        bcs.mFriction = 0.8f;
        bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    }
}

void PhysicsWorld::corpse_cars_set(const CorpseCar* cars, size_t n, float dt) {
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    std::unordered_map<uint32_t, bool> seen;
    for (size_t i = 0; i < n; ++i) {
        const CorpseCar& c = cars[i];
        if (!c.boxes || !c.n_boxes) continue;
        const glm::quat gq = glm::normalize(glm::quat_cast(glm::mat3(c.body)));
        if (!std::isfinite(c.body[3].x + c.body[3].y + c.body[3].z + gq.x + gq.y + gq.z + gq.w)) continue;
        const JPH::Quat q(gq.x, gq.y, gq.z, gq.w);
        const JPH::RVec3 p(c.body[3].x, c.body[3].y, c.body[3].z);
        seen[c.key] = true;
        auto it = impl_->corpse_cars.find(c.key);
        if (it == impl_->corpse_cars.end()) {
            JPH::StaticCompoundShapeSettings cs;
            for (size_t b = 0; b < c.n_boxes; ++b) {
                const StaticBox& sb = c.boxes[b];
                const JPH::Vec3 he((std::max)(sb.half_extents.x, 0.05f), (std::max)(sb.half_extents.y, 0.05f), (std::max)(sb.half_extents.z, 0.05f));
                cs.AddShape(JPH::Vec3(sb.center.x, sb.center.y, sb.center.z), JPH::Quat::sIdentity(), new JPH::BoxShape(he, 0.03f));
            }
            JPH::ShapeSettings::ShapeResult sr = cs.Create();
            if (sr.HasError()) continue;
            JPH::BodyCreationSettings bcs(sr.Get(), p, q, JPH::EMotionType::Kinematic, Layers::CORPSE);
            bcs.mFriction = 0.6f;
            const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::Activate);
            if (!id.IsInvalid()) impl_->corpse_cars.emplace(c.key, id);
            continue;
        }
        const JPH::RVec3 was = bi.GetPosition(it->second);
        // (2026-12-03: a drawn car that JUMPS - its view corrected, its model's level changed - is put there, not driven
        //  there: moved 2 m in a frame it struck a body lying beside it at 120 m/s. No car drives 45 m/s.)
        if ((p - was).Length() > 4.0f || dt <= 1e-4f || (p - was).Length() > 45.0f * (std::max)(dt, 1.0f / 240.0f)) {
            bi.SetPositionAndRotation(it->second, p, q, JPH::EActivation::Activate);
            bi.SetLinearAndAngularVelocity(it->second, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        } else bi.MoveKinematic(it->second, p, q, (std::max)(dt, 1.0f / 240.0f));
        // (a body held in it is kept awake while the car moves: asleep, the car would drive away from it)
        if ((p - was).Length() > 1e-3f)
            for (const auto& pin : impl_->corpse_pins)
                if (pin.car == c.key)
                    if (auto r = impl_->ragdolls.find(pin.rag); r != impl_->ragdolls.end())
                        for (const JPH::BodyID& b : r->second.bodies) if (!b.IsInvalid()) bi.ActivateBody(b);
    }
    for (auto it = impl_->corpse_cars.begin(); it != impl_->corpse_cars.end();) {
        if (seen.count(it->first)) { ++it; continue; }
        for (auto p = impl_->corpse_pins.begin(); p != impl_->corpse_pins.end();) {
            if (p->car == it->first) { impl_->system.RemoveConstraint(p->c); p = impl_->corpse_pins.erase(p); } else ++p;
        }
        bi.RemoveBody(it->second); bi.DestroyBody(it->second);
        it = impl_->corpse_cars.erase(it);
    }
}

size_t PhysicsWorld::corpse_cars_count() const { return impl_->corpse_cars.size(); }

bool PhysicsWorld::ragdoll_pin_to_corpse_car(uint32_t rag, size_t part, uint32_t car_key, float slack) {
    auto r = impl_->ragdolls.find(rag);
    auto c = impl_->corpse_cars.find(car_key);
    if (r == impl_->ragdolls.end() || c == impl_->corpse_cars.end() || part >= r->second.bodies.size() || r->second.bodies[part].IsInvalid()) return false;
    JPH::Body* b1 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(c->second);
    JPH::Body* b2 = impl_->system.GetBodyLockInterfaceNoLock().TryGetBody(r->second.bodies[part]);
    if (!b1 || !b2) return false;
    JPH::DistanceConstraintSettings ds;
    ds.mSpace = JPH::EConstraintSpace::WorldSpace;
    ds.mPoint1 = ds.mPoint2 = b2->GetCenterOfMassPosition();
    ds.mMinDistance = 0.0f;
    ds.mMaxDistance = (std::max)(slack, 0.0f);
    JPH::Ref<JPH::Constraint> k = ds.Create(*b1, *b2);
    if (!k) return false;
    impl_->system.AddConstraint(k);
    impl_->corpse_pins.push_back({ rag, car_key, k });
    return true;
}

PhysicsWorld::RayHit PhysicsWorld::raycast_static(glm::vec3 origin, glm::vec3 direction, float max_distance) const {
    RayHit out{};
    JPH::RRayCast ray(JPH::RVec3(origin.x, origin.y, origin.z), JPH::Vec3(direction.x, direction.y, direction.z) * max_distance);
    JPH::RayCastResult res;
    struct StillOnly final : JPH::ObjectLayerFilter {
        bool ShouldCollide(JPH::ObjectLayer l) const override { return l == Layers::NON_MOVING || l == Layers::VOXEL; }
    } still_only;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, res, JPH::BroadPhaseLayerFilter(), still_only)) return out;
    out.hit = true;
    out.distance = res.mFraction * max_distance;
    out.position = origin + direction * out.distance;
    JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), res.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Vec3 n = lock.GetBody().GetWorldSpaceSurfaceNormal(res.mSubShapeID2, JPH::RVec3(out.position.x, out.position.y, out.position.z));
        out.normal = glm::vec3(n.GetX(), n.GetY(), n.GetZ());
        out.dynamic = lock.GetBody().GetMotionType() == JPH::EMotionType::Dynamic;
    }
    return out;
}

PhysicsWorld::RayHit PhysicsWorld::raycast_shot(glm::vec3 origin, glm::vec3 direction, float max_distance) const {
    RayHit out{};
    JPH::RRayCast ray(JPH::RVec3(origin.x, origin.y, origin.z), JPH::Vec3(direction.x, direction.y, direction.z) * max_distance);
    JPH::RayCastResult res;
    struct BoltSees final : JPH::ObjectLayerFilter {          // (what a bolt's layer collides with: the pair filter's BULLET row)
        bool ShouldCollide(JPH::ObjectLayer l) const override { return l == Layers::NON_MOVING || l == Layers::MOVING; }
    } bolt_sees;
    if (!impl_->system.GetNarrowPhaseQuery().CastRay(ray, res, JPH::BroadPhaseLayerFilter(), bolt_sees)) return out;
    out.hit = true;
    out.distance = res.mFraction * max_distance;
    out.position = origin + direction * out.distance;
    JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), res.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Vec3 n = lock.GetBody().GetWorldSpaceSurfaceNormal(res.mSubShapeID2, JPH::RVec3(out.position.x, out.position.y, out.position.z));
        out.normal = glm::vec3(n.GetX(), n.GetY(), n.GetZ());
        out.dynamic = lock.GetBody().GetMotionType() == JPH::EMotionType::Dynamic;
    }
    return out;
}

void PhysicsWorld::remove_body(uint32_t id) {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    // (a body that could not be created - the body limit - has an invalid id: destroying it crashed)
    if (!it->second.IsInvalid()) {
        if (bi.IsAdded(it->second)) bi.RemoveBody(it->second);
        bi.DestroyBody(it->second);
        impl_->id_by_body_index.erase(it->second.GetIndex());
    }
    impl_->ids.erase(it);
}

PhysicsWorld::RayHit PhysicsWorld::raycast(glm::vec3 origin, glm::vec3 direction,
                                           float max_distance) const {
    RayHit out{};
    JPH::RRayCast ray(JPH::RVec3(origin.x, origin.y, origin.z),
                      JPH::Vec3(direction.x, direction.y, direction.z) * max_distance);
    JPH::RayCastResult res;
    // Rays see the world, not the shots flying through it: without this a
    // bolt's impact point (re-cast along its aim line) landed on the NEXT
    // bolt still in flight on the same line - sparks and scorch marks in
    // mid-air in front of the target when firing fast.
    struct WorldOnly final : JPH::ObjectLayerFilter {
        bool ShouldCollide(JPH::ObjectLayer l) const override { return l != Layers::BULLET && l != Layers::SPARK; }
    } world_only;
    bool hit = impl_->system.GetNarrowPhaseQuery().CastRay(ray, res, JPH::BroadPhaseLayerFilter(), world_only);
    if (!hit) return out;

    out.hit = true;
    out.distance = res.mFraction * max_distance;
    out.position = origin + direction * out.distance;

    // BodyLockRead uses GetBodyLockInterface directly — no BodyInterface
    // needed. The previous `GetBodyInterface()` acquire took a mutex per
    // raycast for nothing (the `(void)bi` was just suppressing the unused
    // warning).
    JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), res.mBodyID);
    if (lock.Succeeded()) {
        const JPH::Body& body = lock.GetBody();
        JPH::Vec3 n = body.GetWorldSpaceSurfaceNormal(res.mSubShapeID2,
                                                      JPH::RVec3(out.position.x,
                                                                 out.position.y,
                                                                 out.position.z));
        out.normal = glm::vec3(n.GetX(), n.GetY(), n.GetZ());
        if (body.GetMotionType() == JPH::EMotionType::Dynamic) {
            out.dynamic = true;
            // O(1) lookup via reverse map (was a linear walk over `ids`).
            auto rit = impl_->id_by_body_index.find(res.mBodyID.GetIndex());
            if (rit != impl_->id_by_body_index.end()) out.body_id = rit->second;
        }
    }
    return out;
}

void PhysicsWorld::apply_impulse(uint32_t id, glm::vec3 impulse) {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return;
    // Single-threaded mutations between Update() — same justification as
    // get_linear_velocity / get_body_world_matrix above; no body-mutex
    // needed.
    impl_->system.GetBodyInterfaceNoLock().AddImpulse(
        it->second, JPH::Vec3(impulse.x, impulse.y, impulse.z));
}

// Read-only queries use GetBodyInterfaceNoLock(): all our physics
// mutations (Update, AddImpulse, remove_body, spawn) happen on the main
// thread between Update() calls, so no other thread is racing with these
// reads. GetBodyInterface() takes a body mutex per call, which at 100+
// bodies × multiple queries/frame is a measurable fraction of CPU time.

glm::vec3 PhysicsWorld::get_linear_velocity(uint32_t id) const {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return glm::vec3(0.0f);
    JPH::Vec3 v = impl_->system.GetBodyInterfaceNoLock().GetLinearVelocity(it->second);
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

bool PhysicsWorld::is_body_active(uint32_t id) const {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return false;
    return impl_->system.GetBodyInterfaceNoLock().IsActive(it->second);
}

bool PhysicsWorld::get_body_world_matrix(uint32_t id, glm::mat4& out) const {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return false;
    // Single GetWorldTransform call returns position+rotation as one
    // RMat44, vs separate GetPosition + GetRotation which lock the body
    // mutex twice.
    JPH::RMat44 m = impl_->system.GetBodyInterfaceNoLock().GetWorldTransform(it->second);
    out = glm::mat4(
        m(0,0), m(1,0), m(2,0), m(3,0),
        m(0,1), m(1,1), m(2,1), m(3,1),
        m(0,2), m(1,2), m(2,2), m(3,2),
        m(0,3), m(1,3), m(2,3), m(3,3));
    return true;
}

// --- BodyHandle fast-path: caller stores the cached BodyID once, all
// subsequent reads skip the unordered_map.find. JPH::BodyID's underlying
// storage is a uint32 (index + sequence), so we can just round-trip it.

PhysicsWorld::BodyHandle PhysicsWorld::handle_of(uint32_t id) const {
    auto it = impl_->ids.find(id);
    if (it == impl_->ids.end()) return 0;
    return it->second.GetIndexAndSequenceNumber();
}

bool PhysicsWorld::get_body_world_matrix_h(BodyHandle h, glm::mat4& out) const {
    if (h == 0) return false;
    JPH::BodyID bid(h);
    // A removed body (evicted crate, expired spark) must report false:
    // GetWorldTransform returns identity for it, which callers drew at the
    // world origin (decals) instead of reaping. IsAdded also rejects a
    // stale handle whose slot was reused (sequence number mismatch).
    if (!impl_->system.GetBodyInterfaceNoLock().IsAdded(bid)) return false;
    JPH::RMat44 m = impl_->system.GetBodyInterfaceNoLock().GetWorldTransform(bid);
    out = glm::mat4(
        m(0,0), m(1,0), m(2,0), m(3,0),
        m(0,1), m(1,1), m(2,1), m(3,1),
        m(0,2), m(1,2), m(2,2), m(3,2),
        m(0,3), m(1,3), m(2,3), m(3,3));
    return true;
}

bool PhysicsWorld::is_body_active_h(BodyHandle h) const {
    if (h == 0) return false;
    return impl_->system.GetBodyInterfaceNoLock().IsActive(JPH::BodyID(h));
}

glm::vec3 PhysicsWorld::get_linear_velocity_h(BodyHandle h) const {
    if (h == 0) return glm::vec3(0.0f);
    JPH::Vec3 v = impl_->system.GetBodyInterfaceNoLock().GetLinearVelocity(JPH::BodyID(h));
    return glm::vec3(v.GetX(), v.GetY(), v.GetZ());
}

void PhysicsWorld::apply_impulse_h(BodyHandle h, glm::vec3 impulse) {
    if (h == 0) return;
    impl_->system.GetBodyInterfaceNoLock().AddImpulse(
        JPH::BodyID(h), JPH::Vec3(impulse.x, impulse.y, impulse.z));
}

// =====================================================================================
// The vehicle (PhysicsWorld::vehicle_*): Jolt's wheeled vehicle - a rigid body on four
// suspended wheels, with an engine, a clutch, a gearbox, two differentials and tyres whose
// grip falls off as they slip. One vehicle at a time.
// =====================================================================================
struct PhysicsWorld::VehicleImpl {
    VehicleDesc desc;                  // (what it was made from: the gearbox's rule reads it)
    float pedal = 0.0f;                // the throttle, evened out
    float over_t = 0.0f;               // how long the engine has been over the speed to change up at
    bool  own_shift = false;           // a change up of our own is under way (vehicle_input)
    int   own_gear = 0; float own_t = 0.0f;
    bool  burnout = false;             // vehicle_burnout: the front brakes hold, the rear tyres spin
    // The air on the car, every physics step: downforce along the car's own down, drag against its motion.
    struct Aero : JPH::PhysicsStepListener {
        JPH::BodyID body; float down = 0.0f, drag = 0.0f;
        void OnStep(const JPH::PhysicsStepListenerContext& c) override {
            JPH::BodyInterface& bi = c.mPhysicsSystem->GetBodyInterfaceNoLock();
            if (body.IsInvalid() || !bi.IsActive(body)) return;
            const JPH::Vec3 v = bi.GetLinearVelocity(body);
            const float sp = v.Length();
            if (sp < 1.0f) return;
            const JPH::Quat q = bi.GetRotation(body);
            const float vf = v.Dot(q * JPH::Vec3(0, 0, -1));
            bi.AddForce(body, -(q * JPH::Vec3(0, 1, 0)) * (down * vf * vf) - v * (drag * sp));
        }
    };
    // Where it was before the last physics step: the picture is drawn between the two
    // (vehicle_state_prev). Not valid across a teleport.
    PhysicsWorld::VehicleState prev{};
    bool prev_valid = false;
    Aero aero;
    JPH::BodyID body;
    JPH::Ref<JPH::VehicleConstraint> constraint;

    JPH::Ref<JPH::VehicleCollisionTester> tester;
    JPH::BodyID patch;                 // the ground under it, outside the home tile's heightfield
    JPH::BodyID obstacles;             // what stands near it (trees, rails, buildings)
    // The wheels' ground: everything but the obstacles. A wheel is a cylinder swept down its
    // suspension; beside a guard rail or a wall it found the rail's side as "ground" - a
    // contact on a vertical face, with the tyre's whole grip pushing into it. The car hung on
    // the rail it was sliding along. What stands beside the road is for the body to hit.
    struct WheelGround : JPH::BodyFilter {
        JPH::BodyID skip, self;       // (self: the car's own body - the tester's own filter, which this one replaces, left it out)
        std::vector<JPH::BodyID> cars;      // (the other cars: vehicle_set_cars)
        bool other(const JPH::BodyID& id) const { for (const JPH::BodyID& c : cars) if (c == id) return true; return false; }
        bool ShouldCollide(const JPH::BodyID& id) const override { return id != skip && id != self && !other(id); }
        bool ShouldCollideLocked(const JPH::Body& b) const override { return b.GetID() != skip && b.GetID() != self && !other(b.GetID()); }
    };
    struct OtherCar { JPH::BodyID id; bool seen = false; };
    std::unordered_map<uint32_t, OtherCar> cars;      // the other cars' bodies, by their keys (vehicle_set_cars)
    WheelGround wheel_ground;
    std::vector<float> patch_samples;  // (Jolt keeps a pointer for the shape's life only: kept anyway)
    // (a test's record: the cage's side contacts - normal under 45 degrees from level - of the last steps, with what they
    //  were on and whether the floor rule let them by; PhysicsWorld::vehicle_debug_walls takes them)
    struct WallHit { JPH::BodyID body; glm::vec3 q{0.0f}, n{0.0f}; float depth = 0.0f; int leaf = -1; bool floor = false; };
    std::vector<WallHit> wall_hits;
    bool record_walls = false;         // (on from the first vehicle_debug_walls: nothing is kept for a game that does not ask)
    // OFF-ROAD (VehicleDesc long_travel .. air_control): the ground under each wheel (its share of
    // the grip, its drag: vehicle_set_surface), the static weight on each wheel (N), the length of
    // the step being taken (the tyres' load is an impulse per step).
    float surf_grip[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, surf_drag[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float wheel_load[4] = { 3000.0f, 3000.0f, 3000.0f, 3000.0f };
    float step_dt = 1.0f / 120.0f;
    // Every step: the ground's drag at each wheel that touches it, the progressive bump stops.
    struct Extra : JPH::PhysicsStepListener {
        VehicleImpl* v = nullptr;
        void OnStep(const JPH::PhysicsStepListenerContext& c) override;
    };
    Extra extra;
    // WHAT THE BODY TOUCHES (vehicle_take_contacts): Jolt's contact callbacks come from its worker
    // threads, hence the lock. Only contacts of the car's own body; the wheels are not bodies.
    struct Contacts : JPH::ContactListener {
        JPH::BodyID car;
        std::mutex m;
        std::vector<PhysicsWorld::VehicleContact> list;
        std::vector<JPH::BodyID> other;           // (what each touched: a key is found for it later)
        void record(const JPH::Body& b1, const JPH::Body& b2, const JPH::ContactManifold& mf, bool fresh) {
            const bool first = b1.GetID() == car;
            if (!first && b2.GetID() != car) return;
            if (mf.mRelativeContactPointsOn1.empty()) return;
            const JPH::Body& me = first ? b1 : b2;
            const JPH::Body& ot = first ? b2 : b1;
            if (ot.IsDynamic()) return;      // (loose things: crates, debris - the car's own fallen pieces - do not damage it)
            JPH::RVec3 p = mf.GetWorldSpaceContactPointOn1(0);
            for (JPH::uint i = 1; i < mf.mRelativeContactPointsOn1.size(); ++i) p += JPH::Vec3(mf.GetWorldSpaceContactPointOn1(i) - mf.GetWorldSpaceContactPointOn1(0)) / float(mf.mRelativeContactPointsOn1.size());
            const JPH::Vec3 n = first ? mf.mWorldSpaceNormal : -mf.mWorldSpaceNormal;          // (out of the car, toward the other)
            const JPH::Vec3 vm = me.GetPointVelocityCOM(JPH::Vec3(p - me.GetCenterOfMassPosition()));
            const JPH::Vec3 vo = ot.IsStatic() ? JPH::Vec3::sZero() : ot.GetPointVelocityCOM(JPH::Vec3(p - ot.GetCenterOfMassPosition()));
            const JPH::Vec3 rel = vm - vo;
            const float closing = rel.Dot(n);
            const float slide = (rel - n * closing).Length();
            if (fresh ? (closing < 1.0f && slide < 1.0f) : slide < 1.0f) return;
            PhysicsWorld::VehicleContact c;
            c.point = glm::vec3(float(p.GetX()), float(p.GetY()), float(p.GetZ()));
            c.normal = glm::vec3(n.GetX(), n.GetY(), n.GetZ());
            c.closing = closing; c.slide = slide; c.fresh = fresh;
            std::lock_guard<std::mutex> lk(m);
            if (list.size() >= 256) return;
            list.push_back(c); other.push_back(ot.GetID());
        }
        void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& mf, JPH::ContactSettings&) override { record(a, b, mf, true); }
        void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& mf, JPH::ContactSettings&) override { record(a, b, mf, false); }
    };
    Contacts contacts;
    // THE CAGE-DRIVEN CAR (VehicleDesc::cage, engine/cage_car.h): the cage is simulated in step(),
    // before each of Jolt's updates; Jolt keeps a body that is moved, not simulated (kinematic),
    // with the car's boxes at the cage's rigid frame - so bolts, crates, bodies and fallen pieces
    // meet the car - and answers the cage's questions: what the boxes touch (one query a step),
    // where the ground is under each wheel (a ray each).
    std::unique_ptr<cage_car::Car> cage;
    JPH::RefConst<JPH::Shape> cage_shape;
    double cage_ms = 0.0;
    struct CageWorld : cage_car::World {
        PhysicsWorld::Impl* impl = nullptr;
        VehicleImpl* v = nullptr;
        float dt = 1.0f / 120.0f;
        struct Layers2 : JPH::ObjectLayerFilter {
            bool cars = true;
            bool ShouldCollide(JPH::ObjectLayer l) const override { return l == Layers::NON_MOVING || (cars && l == Layers::CAR); }
        };
        struct NotSelf : JPH::BodyFilter {
            JPH::BodyID self;
            bool ShouldCollide(const JPH::BodyID& id) const override { return id != self; }
            bool ShouldCollideLocked(const JPH::Body& b) const override { return b.GetID() != self; }
        };
        void collide(const cage_car::Car& car, std::vector<cage_car::Contact>& out) override {
            const glm::mat4 P = car.pose();
            const glm::quat gq = glm::normalize(glm::quat_cast(glm::mat3(P)));
            const JPH::RMat44 com = JPH::RMat44::sRotationTranslation(JPH::Quat(gq.x, gq.y, gq.z, gq.w), JPH::RVec3(P[3].x, P[3].y, P[3].z))
                                        .PreTranslated(v->cage_shape->GetCenterOfMass());
            JPH::CollideShapeSettings s;
            // (speculative: what the car will reach within this step is found now - at 20 m/s that is 17 cm. Found
            //  only once it was inside, a blow sank the car into what it hit and was pushed out slowly - the
            //  cage never met it hard enough to bend)
            s.mMaxSeparationDistance = std::clamp((glm::length(car.velocity()) + 5.0f) * dt * 1.5f, 0.03f, 0.6f);
            s.mBackFaceMode = JPH::EBackFaceMode::IgnoreBackFaces;
            JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> col;
            Layers2 lf;
            NotSelf bf; bf.self = v->body;
            impl->system.GetNarrowPhaseQuery().CollideShape(v->cage_shape, JPH::Vec3::sReplicate(1.0f), com, s, JPH::RVec3::sZero(), col,
                                                            JPH::BroadPhaseLayerFilter(), lf, bf);
            // (the deepest few)
            std::sort(col.mHits.begin(), col.mHits.end(), [](const JPH::CollideShapeResult& a, const JPH::CollideShapeResult& b) { return a.mPenetrationDepth > b.mPenetrationDepth; });
            // A FLOOR IS GROUND, NOT A WALL (2026-12-05; the owner: "signs when hitting it makes the car almost stop" - beside
            // the road the car was stopped by edges nobody can see as walls). The car's ground is its patch (jeep.cpp
            // car_ground: a paved place's top, and round it the ground coming up to it over 1.5 m - a kerb a wheel rolls
            // over) and its obstacles leave out the walkers' floors that lie under the wheels (jeep_feed_world). But this
            // query sees the static cells too, which hold those same floors (a slab's box, an access road's 2 m pieces) and
            // the paved places' tops as triangles: their edges, low beside the road, met the car's body as walls of
            // friction 0.5 - 30 to 60 km/h lost at once. The same rule as jeep_feed_world's: a static box under 0.45 m above
            // the car's origin, wider than 0.48 m both ways and longer than 4 m one way, or a static triangle that faces up
            // (a top) and lies under that line, is no wall to the body - the patch and the wheels' rays carry the car.
            const float floor_line = P[3].y + 0.45f;
            auto floor_edge = [&](const JPH::CollideShapeResult& r) {
                if (r.mBodyID2 == v->obstacles || r.mBodyID2 == v->patch) return false;
                for (const auto& kv : v->cars) if (kv.second.id == r.mBodyID2) return false;
                JPH::BodyLockRead lock(impl->system.GetBodyLockInterfaceNoLock(), r.mBodyID2);
                if (!lock.Succeeded() || !lock.GetBody().IsStatic()) return false;
                const JPH::Body& b = lock.GetBody();
                JPH::SubShapeID rem;
                const JPH::Shape* leaf = b.GetShape()->GetLeafShape(r.mSubShapeID2, rem);
                if (!leaf) return false;
                if (leaf->GetSubType() == JPH::EShapeSubType::Box) {
                    const JPH::TransformedShape ts = b.GetTransformedShape();
                    JPH::SubShapeID rem2;
                    const JPH::AABox bb = ts.mShape->GetSubShapeTransformedShape(r.mSubShapeID2, JPH::Vec3(ts.mShapePositionCOM), ts.mShapeRotation, ts.GetShapeScale(), rem2).GetWorldSpaceBounds();
                    const JPH::Vec3 h = 0.5f * bb.GetSize();
                    return bb.mMax.GetY() < floor_line && h.GetX() > 0.24f && h.GetZ() > 0.24f && (h.GetX() > 2.0f || h.GetZ() > 2.0f);
                }
                if (leaf->GetSubType() == JPH::EShapeSubType::Mesh) {
                    JPH::Shape::SupportingFace face;
                    b.GetTransformedShape().GetSupportingFace(r.mSubShapeID2, -r.mPenetrationAxis, JPH::RVec3::sZero(), face);
                    if (face.size() < 3) return false;
                    const JPH::Vec3 fn = (face[1] - face[0]).Cross(face[2] - face[0]);
                    if (fn.LengthSq() < 1e-12f || std::abs(fn.Normalized().GetY()) < 0.7f) return false;
                    float top = -1e30f; for (const JPH::Vec3& q : face) top = std::max(top, q.GetY());
                    return top < floor_line;
                }
                return false;
            };
            // A SEAM IS NO EDGE (2026-12-05; a guard rail struck at 20 degrees at 100 km/h: 70 % of the speed gone in 0.1 s).
            // A rail, a wall, a bridge's parapet of columns are rows of boxes, each touching or running into the next. A car
            // pressed a little into the row (its body dents, the push out is gentle) reached the next box's leading edge
            // and got the minimal way out of THAT box - back along the row: a wall across its way at every joint. The
            // normal of a box's contact is taken face by face (a corner's is two or three faces' mix): a face with solid
            // behind it - a point 6 cm beyond it, at the contact, inside another box of the static world - is no surface
            // and leaves the normal; what is left is the face that is one (the rail's front). All of it covered: let by.
            Layers2 lfs; lfs.cars = false;
            auto seam_fix = [&](const JPH::CollideShapeResult& r, JPH::Vec3& n) {
                JPH::Quat rot; JPH::Vec3 cen, he;
                {
                    JPH::BodyLockRead lock(impl->system.GetBodyLockInterfaceNoLock(), r.mBodyID2);
                    if (!lock.Succeeded() || !lock.GetBody().IsStatic()) return true;
                    const JPH::Body& b = lock.GetBody();
                    JPH::SubShapeID rem;
                    const JPH::Shape* leaf = b.GetShape()->GetLeafShape(r.mSubShapeID2, rem);
                    if (!leaf || leaf->GetSubType() != JPH::EShapeSubType::Box) return true;
                    const JPH::TransformedShape ts = b.GetTransformedShape();
                    JPH::SubShapeID rem2;
                    const JPH::TransformedShape bs = ts.mShape->GetSubShapeTransformedShape(r.mSubShapeID2, JPH::Vec3(ts.mShapePositionCOM), ts.mShapeRotation, ts.GetShapeScale(), rem2);
                    rot = bs.mShapeRotation; cen = JPH::Vec3(bs.mShapePositionCOM); he = static_cast<const JPH::BoxShape*>(leaf)->GetHalfExtent();
                }
                const JPH::Quat inv = rot.Conjugated();
                const JPH::Vec3 nl = inv * n, ql = inv * (JPH::Vec3(r.mContactPointOn2) - cen);
                float m[3] = { nl.GetX(), nl.GetY(), nl.GetZ() };
                bool changed = false;
                for (int k = 0; k < 3; ++k) {
                    if (std::abs(m[k]) < 0.1f) continue;
                    float p[3];
                    for (int j = 0; j < 3; ++j) {
                        const float in = std::max(he[j] - 0.05f, 0.0f);
                        p[j] = j == k ? (m[k] > 0.0f ? 1.0f : -1.0f) * (he[j] + 0.06f) : std::clamp(ql[j], -in, in);
                    }
                    JPH::AllHitCollisionCollector<JPH::CollidePointCollector> pc;
                    impl->system.GetNarrowPhaseQuery().CollidePoint(JPH::RVec3(cen + rot * JPH::Vec3(p[0], p[1], p[2])), pc, JPH::BroadPhaseLayerFilter(), lfs, bf);
                    for (const JPH::CollidePointResult& h : pc.mHits) {      // (boxes only: an open mesh - a deck - is "inside" by a ray's count below it)
                        JPH::BodyLockRead lk(impl->system.GetBodyLockInterfaceNoLock(), h.mBodyID);
                        JPH::SubShapeID rm;
                        const JPH::Shape* lf_ = lk.Succeeded() ? lk.GetBody().GetShape()->GetLeafShape(h.mSubShapeID2, rm) : nullptr;
                        if (lf_ && lf_->GetSubType() == JPH::EShapeSubType::Box) { m[k] = 0.0f; changed = true; break; }
                    }
                }
                if (!changed) return true;
                const JPH::Vec3 mv(m[0], m[1], m[2]);
                if (mv.LengthSq() < 0.05f * 0.05f) return false;
                n = rot * mv.Normalized();
                return true;
            };
            size_t taken = 0;
            for (size_t i = 0; i < col.mHits.size() && taken < 24; ++i) {
                const JPH::CollideShapeResult& r = col.mHits[i];
                const JPH::Vec3 ax = r.mPenetrationAxis;
                if (ax.LengthSq() < 1e-12f) continue;
                const JPH::Vec3 n = -ax.Normalized();
                const bool floor = n.GetY() < 0.7f && floor_edge(r);
                if (v->record_walls && n.GetY() < 0.7f && v->wall_hits.size() < 64) {
                    VehicleImpl::WallHit w; w.body = r.mBodyID2; w.q = glm::vec3(float(r.mContactPointOn2.GetX()), float(r.mContactPointOn2.GetY()), float(r.mContactPointOn2.GetZ()));
                    w.n = glm::vec3(n.GetX(), n.GetY(), n.GetZ()); w.depth = r.mPenetrationDepth; w.floor = floor;
                    JPH::BodyLockRead lk(impl->system.GetBodyLockInterfaceNoLock(), r.mBodyID2);
                    if (lk.Succeeded()) { JPH::SubShapeID rm; if (const JPH::Shape* lf_ = lk.GetBody().GetShape()->GetLeafShape(r.mSubShapeID2, rm)) w.leaf = int(lf_->GetSubType()); }
                    v->wall_hits.push_back(w);
                }
                if (floor) continue;      // (a contact from above - the car on a floor - stays: it carries it)
                JPH::Vec3 nn = n;
                if (!seam_fix(r, nn)) continue;
                ++taken;
                cage_car::Contact c;
                c.p = glm::vec3(float(r.mContactPointOn1.GetX()), float(r.mContactPointOn1.GetY()), float(r.mContactPointOn1.GetZ()));
                c.q = glm::vec3(float(r.mContactPointOn2.GetX()), float(r.mContactPointOn2.GetY()), float(r.mContactPointOn2.GetZ()));
                c.n = glm::vec3(nn.GetX(), nn.GetY(), nn.GetZ());
                // (a rail or a wall: the car slides along it - as the rigid car did, friction 0.03)
                c.friction = r.mBodyID2 == v->obstacles ? 0.05f : 0.5f;
                c.depth = r.mPenetrationDepth;
                c.ground = r.mBodyID2 != v->obstacles;
                for (const auto& kv : v->cars) if (kv.second.id == r.mBodyID2) { c.other = kv.first + 1u; c.friction = 0.10f; c.ground = false; break; }   // (painted steel on steel slides: 0.25 held a scraping car to the other, 2026-12-04)
                out.push_back(c);
            }
        }
        bool ray(glm::vec3 from, glm::vec3 dir, float len, float& t, glm::vec3& n) override {
            const JPH::RRayCast rc{ JPH::RVec3(from.x, from.y, from.z), JPH::Vec3(dir.x, dir.y, dir.z) * len };
            JPH::RayCastResult hit;
            Layers2 lf; lf.cars = false;
            if (!impl->system.GetNarrowPhaseQuery().CastRay(rc, hit, JPH::BroadPhaseLayerFilter(), lf, v->wheel_ground)) return false;
            t = hit.mFraction * len;
            const JPH::RVec3 at = rc.GetPointOnRay(hit.mFraction);
            JPH::BodyLockRead lock(impl->system.GetBodyLockInterfaceNoLock(), hit.mBodyID);
            if (lock.Succeeded()) { const JPH::Vec3 nn = lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, at); n = glm::vec3(nn.GetX(), nn.GetY(), nn.GetZ()); }
            else n = glm::vec3(0.0f, 1.0f, 0.0f);
            PhysicsWorld::relief_on_hit(impl->relief, from, dir, t, n);      // ([ruts] the wheel in a rut, over its berm)
            return true;
        }
    };
};

void PhysicsWorld::VehicleImpl::Extra::OnStep(const JPH::PhysicsStepListenerContext& c) {
    VehicleImpl& V = *v;
    V.step_dt = std::max(c.mDeltaTime, 1e-5f);
    JPH::BodyInterface& bi = c.mPhysicsSystem->GetBodyInterfaceNoLock();
    if (V.body.IsInvalid() || !V.constraint || !bi.IsActive(V.body)) return;
    const JPH::Vec3 vel = bi.GetLinearVelocity(V.body);
    const float sp = vel.Length();
    const JPH::RMat44 T = bi.GetWorldTransform(V.body);
    const JPH::Vec3 up = T.GetAxisY();
    for (JPH::uint w = 0; w < 4; ++w) {
        const JPH::Wheel* wh = V.constraint->GetWheel(w);
        if (!wh->HasContact()) continue;
        // the ground's drag (sand, mud, snow): against the motion, at the tyre, fading out at a crawl
        if (V.surf_drag[w] > 0.0f && sp > 0.05f)
            bi.AddForce(V.body, -vel / sp * (V.surf_drag[w] * V.wheel_load[w] * std::min(1.0f, sp / 1.5f)), wh->GetContactPosition());
        // the bump stop: over the last third of the bump travel, as the square
        if (V.desc.bump_stop > 0.0f) {
            const JPH::WheelSettings* ws = wh->GetSettings();
            const float zone = std::max(0.33f * V.desc.suspension_travel_up, 0.01f);
            const float comp = (ws->mSuspensionMinLength + zone - wh->GetSuspensionLength()) / zone;
            if (comp > 0.0f) bi.AddForce(V.body, up * (V.desc.bump_stop * 3.0f * V.wheel_load[w] * std::min(comp, 1.5f) * std::min(comp, 1.5f)), T * ws->mPosition);
        }
    }
}

// [ruts 2026-12-05] THE TYRE RUTS UNDER THE WHEELS (engine/soil_field.h; set_ground_relief). The ground's shapes are the land,
// the shelf and the pads; the ruts are in none of them - the field the ground is drawn with lays them on the point a wheel
// meets the ground: raised by the relief there (along the wheel's own way down), its normal tilted by the relief's slope. A
// rut's wall then leans the wheel's contact toward the rut's floor: the steering is tugged into the groove, and a berm
// lifts the wheel as it climbs it.
void PhysicsWorld::set_ground_relief(GroundRelief f) { impl_->relief = std::move(f); }
namespace {
// The rigid car's wheels: Jolt's own tester, then the relief on what it found.
class ReliefTester final : public JPH::VehicleCollisionTester {
public:
    ReliefTester(JPH::VehicleCollisionTester* inner, const PhysicsWorld::GroundRelief* relief) : inner_(inner), relief_(relief) {}
    bool Collide(JPH::PhysicsSystem& ps, const JPH::VehicleConstraint& vc, JPH::uint w, JPH::RVec3Arg origin, JPH::Vec3Arg dir, const JPH::BodyID& vid,
                 JPH::Body*& body, JPH::SubShapeID& sub, JPH::RVec3& cp, JPH::Vec3& cn, float& len) const override {
        if (!inner_->Collide(ps, vc, w, origin, dir, vid, body, sub, cp, cn, len)) return false;
        lay(dir, cp, cn, len);
        return true;
    }
    void PredictContactProperties(JPH::PhysicsSystem& ps, const JPH::VehicleConstraint& vc, JPH::uint w, JPH::RVec3Arg origin, JPH::Vec3Arg dir, const JPH::BodyID& vid,
                                  JPH::Body*& body, JPH::SubShapeID& sub, JPH::RVec3& cp, JPH::Vec3& cn, float& len) const override {
        inner_->PredictContactProperties(ps, vc, w, origin, dir, vid, body, sub, cp, cn, len);
        lay(dir, cp, cn, len);
    }
private:
    void lay(JPH::Vec3Arg dir, JPH::RVec3& cp, JPH::Vec3& cn, float& len) const {
        const glm::vec3 d(dir.GetX(), dir.GetY(), dir.GetZ());
        const glm::vec3 at(float(cp.GetX()), float(cp.GetY()), float(cp.GetZ()));
        float t = 1.0f; glm::vec3 n(cn.GetX(), cn.GetY(), cn.GetZ());
        if (!PhysicsWorld::relief_on_hit(*relief_, at - d, d, t, n)) return;
        const float up = 1.0f - t;                    // (how far back along the wheel's way the contact came)
        cp -= JPH::Vec3(d.x, d.y, d.z) * up;
        len = std::max(len - up, 0.0f);
        cn = JPH::Vec3(n.x, n.y, n.z);
    }
    JPH::Ref<JPH::VehicleCollisionTester> inner_;
    const PhysicsWorld::GroundRelief* relief_;
};
}  // namespace

uint32_t PhysicsWorld::vehicle_create(const VehicleDesc& d) {
    vehicle_remove();
    vehicle_ = std::make_unique<VehicleImpl>();
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    // The body: a few boxes, the centre of mass low between the axles.
    JPH::StaticCompoundShapeSettings cs;
    for (const StaticBox& b : d.boxes)
        cs.AddShape(JPH::Vec3(b.center.x, b.center.y, b.center.z), JPH::Quat::sIdentity(),
                    new JPH::BoxShape(JPH::Vec3(b.half_extents.x, b.half_extents.y, b.half_extents.z), 0.03f));
    // Over each axle a box out to the tyres' outer faces: on its side or its roof the car lies
    // on its wheels and arches, not on the narrower tub with the wheels sunk in the ground.
    for (int ax = 0; ax < 2; ++ax) {
        const glm::vec3 wl = d.wheel_pos[ax * 2], wr = d.wheel_pos[ax * 2 + 1];
        const float half_w = 0.5f * std::abs(wr.x - wl.x) + 0.5f * d.wheel_width;
        cs.AddShape(JPH::Vec3(0.0f, wl.y + 0.24f, 0.5f * (wl.z + wr.z)), JPH::Quat::sIdentity(),
                    new JPH::BoxShape(JPH::Vec3(half_w, 0.20f, d.wheel_radius * 0.95f), 0.03f));
    }
    // THE ROUND CABIN (2026-12-05, cage_car.h outline): over the stations whose roof is within 15 cm of the
    // top, a convex hull of the cage's corners with the belt line and the crowned roof - a roll turns over
    // a round section, not from one flat face to the next (VIBE_OLD_OUTLINE=1: none).
    if (d.cage && d.cage_nodes.size() >= 8 && d.cage_nodes.size() % 4 == 0 && !std::getenv("VIBE_OLD_OUTLINE")) {
        const std::vector<glm::vec3> op = cage_car::outline_points(d.cage_nodes);
        const std::vector<cage_car::OutlinePoint> ol = cage_car::outline(d.cage_nodes);
        float top = -1e9f;
        for (size_t s = 0; s < d.cage_nodes.size() / 4; ++s) top = std::max(top, d.cage_nodes[4 * s + 2].y);
        const auto cabin = [&](int s) { return d.cage_nodes[size_t(4 * s + 2)].y > top - 0.15f; };
        JPH::Array<JPH::Vec3> pts;
        for (size_t i = 0; i < d.cage_nodes.size(); ++i) if (cabin(int(i / 4))) pts.push_back(JPH::Vec3(op[i].x, op[i].y, op[i].z));
        for (size_t i = 0; i < ol.size(); ++i) if (cabin(ol[i].station)) { const glm::vec3& q = op[d.cage_nodes.size() + i]; pts.push_back(JPH::Vec3(q.x, q.y, q.z)); }
        if (pts.size() >= 8) {
            JPH::ConvexHullShapeSettings hs(pts, 0.02f);
            if (JPH::ShapeSettings::ShapeResult hr = hs.Create(); !hr.HasError()) cs.AddShape(JPH::Vec3::sZero(), JPH::Quat::sIdentity(), hr.Get());
        }
    }
    JPH::ShapeSettings::ShapeResult sr0 = cs.Create();
    if (sr0.HasError()) { log::errorf("[jolt] vehicle shape: %s", sr0.GetError().c_str()); vehicle_.reset(); return 0; }
    // THE CAGE-DRIVEN CAR: the cage simulates; Jolt has a body that is moved to where the cage is.
    if (d.cage && d.cage_nodes.size() >= 8 && !d.cage_beams.empty()) {
        cage_car::Params p;
        p.d = d; p.nodes = d.cage_nodes; p.beams = d.cage_beams;
        p.chassis_k = d.chassis_k; p.chassis_damp = d.chassis_damp;
        const glm::mat4 pose = glm::translate(glm::mat4(1.0f), d.position) * glm::rotate(glm::mat4(1.0f), d.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        vehicle_->cage = std::make_unique<cage_car::Car>();
        vehicle_->cage->init(p, pose);
        {
            const glm::vec3 cl = glm::transpose(glm::mat3(pose)) * (vehicle_->cage->com() - glm::vec3(pose[3]));
            log::infof("[cage] made: centre of mass at height %.2f m, z %.2f (wanted %.2f, %.2f)", cl.y, cl.z, d.com_height, d.wheel_pos[2].z + (d.wheel_pos[0].z - d.wheel_pos[2].z) * d.front_weight);
        }
        vehicle_->cage_shape = sr0.Get();
        vehicle_->desc = d;
        JPH::BodyCreationSettings kb(sr0.Get(), JPH::RVec3(d.position.x, d.position.y, d.position.z),
                                     JPH::Quat::sRotation(JPH::Vec3::sAxisY(), d.yaw), JPH::EMotionType::Kinematic, Layers::MOVING);
        kb.mFriction = 0.6f; kb.mRestitution = 0.12f;
        vehicle_->body = bi.CreateAndAddBody(kb, JPH::EActivation::Activate);
        if (vehicle_->body.IsInvalid()) { vehicle_.reset(); return 0; }
        vehicle_->wheel_ground.self = vehicle_->body;
        return 1;
    }
    // The centre of mass where a car's is: low, between the axles. The boxes' own is that of
    // a solid block of their shape - too high and too far forward: the car rolled about a
    // point at window height and tipped over far too easily.
    const float z_f0 = d.wheel_pos[0].z, z_r0 = d.wheel_pos[2].z;
    const JPH::Vec3 com_want(0.0f, d.com_height, z_r0 + (z_f0 - z_r0) * d.front_weight);
    JPH::OffsetCenterOfMassShapeSettings ocs(com_want - sr0.Get()->GetCenterOfMass(), sr0.Get());
    JPH::ShapeSettings::ShapeResult sr = ocs.Create();
    if (sr.HasError()) { log::errorf("[jolt] vehicle shape: %s", sr.GetError().c_str()); vehicle_.reset(); return 0; }
    JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(d.position.x, d.position.y, d.position.z),
                                  JPH::Quat::sRotation(JPH::Vec3::sAxisY(), d.yaw), JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = d.mass;
    bcs.mLinearDamping = 0.02f; bcs.mAngularDamping = 0.10f;
    bcs.mFriction = 0.6f; bcs.mRestitution = 0.12f;
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    // (a rail is a row of boxes end to end, the body a set of boxes too: without this a corner
    //  catches on the joint between two of them as if it were a step)
    bcs.mEnhancedInternalEdgeRemoval = true;
    bcs.mAllowSleeping = true;
    // The game's gravity is 25 m/s2 (for the feel of the player's jumps). A vehicle built from
    // real numbers - mass, springs, tyres, engine - only behaves like one under the Earth's:
    // at 25 it sat on its bump stops, cornered at 2.5 g and stalled on the slightest hill.
    // So the vehicle falls at 9.81, and everything below is sized for that.
    // (2026-11-27: the fall is the desc's own - VehicleDesc::gravity - so that a car can land
    //  sooner than the Earth's 9.81 would let it; the springs and tyres below follow it)
    const float grav = std::clamp(d.gravity, 4.0f, 30.0f);
    bcs.mGravityFactor = grav / std::max(impl_->system.GetGravity().Length(), 0.1f);
    JPH::Body* body = bi.CreateBody(bcs);
    if (!body) { vehicle_.reset(); return 0; }
    // (the centre of mass: where the engine, gearbox and frame are - low, a little forward)
    {
        JPH::MotionProperties* mp = body->GetMotionProperties();
        (void)mp;
    }
    bi.AddBody(body->GetID(), JPH::EActivation::Activate);
    vehicle_->body = body->GetID();

    JPH::VehicleConstraintSettings vs;
    vs.mUp = JPH::Vec3(0, 1, 0);
    vs.mForward = JPH::Vec3(0, 0, -1);                  // (the model's front is -z)
    vs.mMaxPitchRollAngle = JPH::JPH_PI;                // it may roll over
    const float com_z = sr.Get()->GetCenterOfMass().GetZ();
    for (int i = 0; i < 4; ++i) {
        JPH::WheelSettingsWV* w = new JPH::WheelSettingsWV;
        const bool front = i < 2;
        w->mPosition = JPH::Vec3(d.wheel_pos[i].x, d.wheel_pos[i].y + d.suspension_rest, d.wheel_pos[i].z);
        w->mSuspensionDirection = JPH::Vec3(0, -1, 0);
        w->mSteeringAxis = JPH::Vec3(0, 1, 0);
        w->mWheelUp = JPH::Vec3(0, 1, 0);
        w->mWheelForward = JPH::Vec3(0, 0, -1);
        // The spring, from the weight this wheel carries (the body's centre of mass is not
        // midway between the axles): stiff enough to swing at suspension_hz under that
        // weight, and as long as it takes to stand at the rest length under it. (Jolt's
        // frequency setting uses the mass the constraint sees at the wheel, which is much
        // less than the weight on it: the springs sat on their stops.)
        const float z_f = d.wheel_pos[0].z, z_r = d.wheel_pos[2].z;
        const float share_f = glm::clamp((z_r - com_z) / (z_r - z_f), 0.3f, 0.7f);
        const float m_w = 0.5f * d.mass * (front ? share_f : 1.0f - share_f);
        // (The game's gravity is not the Earth's - 25 m/s2, for the feel of the jumps - so the
        //  weight is taken from the physics, not from 9.81. The spring is stiffer by as much:
        //  the same sag as on Earth at suspension_hz, which is what the eye judges.)
        const float om = 6.2831853f * d.suspension_hz * std::sqrt(grav / 9.81f);
        const float sag = grav / (om * om);
        w->mSuspensionMinLength = d.suspension_rest - d.suspension_travel_up;
        w->mSuspensionMaxLength = d.suspension_rest + sag;
        // (long travel: the spring compressed by a preload at full droop, so it stands at the
        //  rest length with only travel_down of droop left - a soft spring that does not sag)
        if (d.long_travel) {
            const float down = std::max(d.suspension_travel_down, 0.02f);
            w->mSuspensionMaxLength = d.suspension_rest + down;
            w->mSuspensionPreloadLength = std::max(0.0f, sag - down);
        }
        vehicle_->wheel_load[i] = m_w * grav;
        w->mSuspensionSpring.mMode = JPH::ESpringMode::StiffnessAndDamping;
        w->mSuspensionSpring.mStiffness = m_w * om * om;
        w->mSuspensionSpring.mDamping = 2.0f * d.suspension_damping * m_w * om;
        w->mRadius = d.wheel_radius;
        w->mWidth = d.wheel_width;
        w->mInertia = 0.5f * d.wheel_mass * d.wheel_radius * d.wheel_radius;
        w->mAngularDamping = 0.25f;
        w->mMaxSteerAngle = front ? d.max_steer : 0.0f;
        w->mMaxBrakeTorque = front ? d.brake_torque : d.brake_torque * 0.6f;
        w->mMaxHandBrakeTorque = front ? 0.0f : d.handbrake_torque;
        // An all-terrain tyre: peak grip a little past 6 % slip, then it lets go.
        // (Grip is friction x weight, and the weight here is 2.5 x the Earth's: with a real
        //  tyre's friction the jeep cornered at 2.5 g and never slid. The friction is scaled so
        //  that the grip is a real tyre's in m/s2.)
        const float gk = d.grip * 9.81f / grav;
        // The tyre, as measured ones are (the "magic formula" shape): grip rises steeply with
        // slip, peaks - at about 12 % along, 8 degrees across - and then falls off only
        // gently: a sliding tyre still holds four fifths of its best. (It fell to half: once
        // past the peak the car ploughed straight on, whatever the wheel did.)
        w->mLongitudinalFriction.Clear();
        w->mLongitudinalFriction.AddPoint(0.00f, 0.00f);
        w->mLongitudinalFriction.AddPoint(0.04f, 0.80f * gk);
        w->mLongitudinalFriction.AddPoint(0.12f, 1.12f * gk);
        // (flat_slide: what is past the peak stays nearly at it - loose ground, all-terrain tyres)
        const float fs = std::clamp(d.flat_slide, 0.0f, 1.0f);
        w->mLongitudinalFriction.AddPoint(0.30f, (1.00f + 0.08f * fs) * gk);
        w->mLongitudinalFriction.AddPoint(1.00f, (0.86f + 0.16f * fs) * gk);
        w->mLateralFriction.Clear();
        w->mLateralFriction.AddPoint(0.0f, 0.00f);
        w->mLateralFriction.AddPoint(2.0f, 0.62f * gk);
        w->mLateralFriction.AddPoint(5.0f, 1.00f * gk);
        w->mLateralFriction.AddPoint(8.0f, 1.08f * gk);
        w->mLateralFriction.AddPoint(14.0f, (1.02f + 0.04f * fs) * gk);
        w->mLateralFriction.AddPoint(30.0f, (0.92f + 0.12f * fs) * gk);
        w->mLateralFriction.AddPoint(90.0f, (0.82f + 0.18f * fs) * gk);
        (void)front;
        vs.mWheels.push_back(w);
    }
    // Anti-roll bars, front and rear.
    { JPH::VehicleAntiRollBar b; b.mLeftWheel = 0; b.mRightWheel = 1; b.mStiffness = d.antiroll; vs.mAntiRollBars.push_back(b); }
    { JPH::VehicleAntiRollBar b; b.mLeftWheel = 2; b.mRightWheel = 3; b.mStiffness = d.antiroll * 0.7f; vs.mAntiRollBars.push_back(b); }
    JPH::WheeledVehicleControllerSettings* cs2 = new JPH::WheeledVehicleControllerSettings;
    cs2->mEngine.mMaxTorque = d.engine_torque;
    cs2->mEngine.mMinRPM = d.engine_idle_rpm;
    cs2->mEngine.mMaxRPM = d.engine_max_rpm;
    cs2->mEngine.mInertia = d.engine_inertia;
    // The torque curve, from where the engine pulls hardest: weaker below it, falling off to
    // the limit (the jeep's four: peak at 0.35 - 0.72, 1.0, 0.92, 0.60 as it was).
    {
        const float pk = std::clamp(d.torque_peak, 0.15f, 0.85f);
        cs2->mEngine.mNormalizedTorque.Clear();
        cs2->mEngine.mNormalizedTorque.AddPoint(0.0f, 0.80f - 0.23f * pk);
        cs2->mEngine.mNormalizedTorque.AddPoint(pk, 1.0f);
        cs2->mEngine.mNormalizedTorque.AddPoint(pk + (1.0f - pk) * 0.6f, 0.93f);
        cs2->mEngine.mNormalizedTorque.AddPoint(1.0f, 0.60f + 0.28f * (pk - 0.35f) / 0.5f);
    }
    cs2->mTransmission.mMode = JPH::ETransmissionMode::Auto;
    cs2->mTransmission.mGearRatios = { 3.60f, 2.10f, 1.40f, 1.00f };
    if (!d.gears.empty()) { cs2->mTransmission.mGearRatios.clear(); for (float g : d.gears) cs2->mTransmission.mGearRatios.push_back(g); }
    cs2->mTransmission.mReverseGearRatios = { -3.40f };
    cs2->mTransmission.mSwitchTime = d.shift_time;
    cs2->mTransmission.mClutchReleaseTime = d.shift_time * 0.7f;
    cs2->mTransmission.mSwitchLatency = std::max(0.25f, d.shift_time * 1.3f);      // (no second change right after one)
    cs2->mTransmission.mShiftUpRPM = d.shift_up_rpm(0.0f);       // (vehicle_input moves both with the pedal)
    cs2->mTransmission.mShiftDownRPM = d.shift_down_rpm(0.0f);
    vehicle_->desc = d;
    cs2->mTransmission.mClutchStrength = 12.0f;
    // Four-wheel drive: a differential on each axle, 40 % of the torque to the front.
    cs2->mDifferentials.resize(2);
    cs2->mDifferentials[0].mLeftWheel = 0; cs2->mDifferentials[0].mRightWheel = 1;
    cs2->mDifferentials[0].mDifferentialRatio = d.final_drive; cs2->mDifferentials[0].mEngineTorqueRatio = d.front_drive;
    cs2->mDifferentials[0].mLimitedSlipRatio = d.lsd_ratio;
    cs2->mDifferentials[1].mLeftWheel = 2; cs2->mDifferentials[1].mRightWheel = 3;
    cs2->mDifferentials[1].mDifferentialRatio = d.final_drive; cs2->mDifferentials[1].mEngineTorqueRatio = 1.0f - d.front_drive;
    cs2->mDifferentials[1].mLimitedSlipRatio = d.lsd_ratio;
    cs2->mDifferentialLimitedSlipRatio = d.lsd_center;
    vs.mController = cs2;

    vehicle_->constraint = new JPH::VehicleConstraint(*body, vs);
    // The tyre's curves ARE the grip. Jolt's default takes the mean of the tyre's friction and
    // that of the body it stands on - made for contacts between solids; on the home tile's
    // heightfield (friction 0.2 by default) it left a tyre with under half its grip.
    vehicle_->constraint->SetCombineFriction([](JPH::uint, float&, float&, const JPH::Body&, const JPH::SubShapeID&) {});
    // One tyre has one grip to spend: what it uses along (spinning under power, locked under
    // the brake) it has not across. (Jolt limits the two separately: a wheel spinning freely
    // still held the car sideways at full strength - no power slide, no locked-wheel plough.)
    // (a burnout: the rear tyres hold a little over half as much along - they spin up under the
    //  engine against the front brakes, and the car does not creep away while they do)
    VehicleImpl* const vimpl = vehicle_.get();
    static_cast<JPH::WheeledVehicleController*>(vehicle_->constraint->GetController())->SetTireMaxImpulseCallback(
        [vimpl](JPH::uint wheel, float& out_long, float& out_lat, float susp, float f_long, float f_lat, float slip_long, float, float) {
            // (the ground's share of the grip, and a tyre pressed down harder grips less per newton:
            //  weight thrown onto the outer wheels in a bend is worth less than it costs the inner)
            float k = wheel < 4 ? vimpl->surf_grip[wheel] : 1.0f;
            if (vimpl->desc.load_sensitivity > 0.0f && wheel < 4) {
                const float nominal = vimpl->wheel_load[wheel] * vimpl->step_dt;
                const float r = std::clamp(susp / std::max(nominal, 1e-3f), 0.25f, 3.0f);
                k *= std::pow(r, -vimpl->desc.load_sensitivity);
            }
            out_long = susp * f_long * k * (vimpl->burnout && wheel >= 2 ? 0.55f : 1.0f);
            const float spent = std::clamp((slip_long - 0.10f) / 0.30f, 0.0f, 1.0f);
            out_lat = susp * f_lat * k * (1.0f - 0.45f * spent);
        });
    vehicle_->aero.body = body->GetID();
    vehicle_->aero.down = d.downforce; vehicle_->aero.drag = d.drag;
    impl_->system.AddStepListener(&vehicle_->aero);
    vehicle_->extra.v = vehicle_.get();
    impl_->system.AddStepListener(&vehicle_->extra);
    vehicle_->contacts.car = body->GetID();
    impl_->system.SetContactListener(&vehicle_->contacts);      // (the only contact listener: nothing else listens)
    vehicle_->tester = new JPH::VehicleCollisionTesterCastCylinder(Layers::MOVING, 0.08f);
    vehicle_->wheel_ground.self = body->GetID();
    vehicle_->tester->SetBodyFilter(&vehicle_->wheel_ground);
    // [ruts 2026-12-05] the rigid car's wheels feel the tyre ruts too: its tester's contact raised by the relief there
    vehicle_->tester = new ReliefTester(vehicle_->tester, &impl_->relief);

    vehicle_->constraint->SetVehicleCollisionTester(vehicle_->tester);
    impl_->system.AddConstraint(vehicle_->constraint);
    impl_->system.AddStepListener(vehicle_->constraint);
    return 1;
}

void PhysicsWorld::vehicle_remove() {
    if (!vehicle_) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (vehicle_->constraint) {
        impl_->system.RemoveStepListener(vehicle_->constraint);
        impl_->system.RemoveStepListener(&vehicle_->aero);
        impl_->system.RemoveStepListener(&vehicle_->extra);
        impl_->system.SetContactListener(nullptr);
        impl_->system.RemoveConstraint(vehicle_->constraint);
    }
    for (JPH::BodyID id : { vehicle_->body, vehicle_->patch, vehicle_->obstacles })
        if (!id.IsInvalid()) { bi.RemoveBody(id); bi.DestroyBody(id); }
    for (auto& kv : vehicle_->cars) { bi.RemoveBody(kv.second.id); bi.DestroyBody(kv.second.id); }
    vehicle_.reset();
}

bool PhysicsWorld::vehicle_exists() const { return vehicle_ && !vehicle_->body.IsInvalid(); }

void PhysicsWorld::vehicle_input(float forward, float right, float brake, float handbrake, float dt, float pedal) {
    if (!vehicle_exists()) return;
    if (vehicle_->cage) { vehicle_->cage->input(forward, right, brake, handbrake, pedal); return; }
    auto* c = static_cast<JPH::WheeledVehicleController*>(vehicle_->constraint->GetController());
    VehicleImpl& V = *vehicle_;
    JPH::VehicleTransmission& tr = c->GetTransmission();
    dt = std::clamp(dt, 1e-4f, 0.1f);
    // THE BOX CHANGES AS A DRIVER WOULD (VehicleDesc::shift_up_rpm / shift_down_rpm): early when
    // the pedal is only held, at the top of the engine's range with the pedal down, and down a
    // gear when it is floored at low revs.
    V.pedal += (std::clamp(pedal < 0.0f ? forward : pedal, 0.0f, 1.0f) - V.pedal) * std::min(1.0f, dt * 8.0f);
    const float up = V.desc.shift_up_rpm(V.pedal);
    // (what the engine would turn if no wheel slipped: a change up needs the ROAD to ask for it
    //  too. Spinning wheels alone take the engine up there; a change then, and the next gear
    //  finds the car at half the speed - the box went 1-2-1-2 through every wheelspin.)
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const float along = std::abs(bi.GetLinearVelocity(V.body).Dot(bi.GetRotation(V.body) * JPH::Vec3(0.0f, 0.0f, -1.0f)));
    const float road_rpm = along / (6.2831853f * (std::max)(V.desc.wheel_radius, 0.1f)) * 60.0f * std::abs(tr.GetCurrentRatio()) * V.desc.final_drive;
    const bool road_ok = V.desc.road_asks_up(road_rpm, V.pedal);      // (the rules are VehicleDesc's: the cage-driven car goes by them too)
    tr.mShiftUpRPM = road_ok ? up : 1e9f;
    tr.mShiftDownRPM = V.desc.shift_down_rpm(V.pedal);
    // Jolt's automatic does not change up while a driven tyre slips more than a tenth or the
    // engine's speed is not rising - and a car under full power has its tyres right there (they
    // grip best at 0.12): every car ran into its limiter and stayed on it until the slip
    // happened to fall. So a change up that is due and has not come within a tenth of a second
    // is made here. The box is ours for that change (drive cut for shift_time, the clutch let
    // in over 0.7 of it, the throttle following the clutch so the engine does not race), then
    // the automatic's again.
    if (V.own_shift) {
        V.own_t += dt;
        const float clutch = V.desc.clutch_in(V.own_t);
        tr.Set(V.own_gear, clutch);
        if (forward > 0.0f) forward *= clutch;
        if (clutch >= 1.0f) { tr.mMode = JPH::ETransmissionMode::Auto; V.own_shift = false; }
    } else {
        const int g = tr.GetCurrentGear();
        const bool due = g >= 1 && g < int(tr.mGearRatios.size()) && forward > 0.0f && tr.GetClutchFriction() >= 1.0f && c->GetEngine().GetCurrentRPM() > up && road_ok;
        V.over_t = due ? V.over_t + dt : 0.0f;
        if (V.over_t > 0.10f) {
            V.over_t = 0.0f; V.own_shift = true; V.own_gear = g + 1; V.own_t = 0.0f;
            tr.mMode = JPH::ETransmissionMode::Manual;
            tr.Set(V.own_gear, 0.0f);
            forward = 0.0f;
        }
    }
    c->SetDriverInput(forward, right, brake, handbrake);
    if (forward != 0.0f || right != 0.0f || brake != 0.0f || handbrake != 0.0f)
        impl_->system.GetBodyInterface().ActivateBody(vehicle_->body);
}

void PhysicsWorld::vehicle_keep_prev() {
    if (vehicle_exists()) vehicle_->prev_valid = vehicle_state(vehicle_->prev);
}

// The state before the last step(): with vehicle_state() the two ends between which a frame
// that falls between two physics steps is drawn. false: there is none (just made, or moved by hand).
bool PhysicsWorld::vehicle_state_prev(VehicleState& s) const {
    if (!vehicle_exists() || !vehicle_->prev_valid) return false;
    s = vehicle_->prev;
    return true;
}

bool PhysicsWorld::vehicle_state(VehicleState& s) const {
    if (!vehicle_exists()) return false;
    if (vehicle_->cage) {
        const cage_car::Car& C = *vehicle_->cage;
        s.body = C.pose();
        s.velocity = C.velocity(); s.angular_velocity = C.angular_velocity();
        for (int i = 0; i < 4; ++i) {
            const auto& W = C.wheel(i);
            s.wheel[i] = W.xf; s.wheel_contact[i] = W.contact; s.wheel_spin[i] = W.spin; s.wheel_slip[i] = W.slip; s.suspension[i] = W.len;
        }
        s.steer = C.steer(); s.rpm = C.rpm(); s.gear = C.gear(); s.shifting = C.shifting(); s.active = !C.asleep();
        s.flex = C.flex();
        return true;
    }
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::RMat44 m = bi.GetWorldTransform(vehicle_->body);
    auto to_glm = [](const JPH::RMat44& t) {
        glm::mat4 g(1.0f);
        for (int c = 0; c < 3; ++c) { const JPH::Vec3 v = t.GetColumn3(c); g[c] = glm::vec4(v.GetX(), v.GetY(), v.GetZ(), 0.0f); }
        const JPH::RVec3 p = t.GetTranslation();
        g[3] = glm::vec4(float(p.GetX()), float(p.GetY()), float(p.GetZ()), 1.0f);
        return g;
    };
    s.body = to_glm(m);
    const JPH::Vec3 v = bi.GetLinearVelocity(vehicle_->body), w = bi.GetAngularVelocity(vehicle_->body);
    s.velocity = glm::vec3(v.GetX(), v.GetY(), v.GetZ());
    s.angular_velocity = glm::vec3(w.GetX(), w.GetY(), w.GetZ());
    for (int i = 0; i < 4; ++i) {
        // (the wheel mesh: axle along +x, up +y)
        s.wheel[i] = to_glm(vehicle_->constraint->GetWheelWorldTransform(JPH::uint(i), JPH::Vec3::sAxisX(), JPH::Vec3::sAxisY()));
        const JPH::Wheel* wh = vehicle_->constraint->GetWheel(JPH::uint(i));
        s.wheel_contact[i] = wh->HasContact();
        s.wheel_spin[i] = wh->GetAngularVelocity();
        s.suspension[i] = wh->GetSuspensionLength();
        const auto* wv = static_cast<const JPH::WheelWV*>(wh);
        s.wheel_slip[i] = std::max(std::abs(wv->mLongitudinalSlip), std::abs(wv->mLateralSlip) * 0.1f);
    }
    s.steer = vehicle_->constraint->GetWheel(0)->GetSteerAngle();
    const auto* c = static_cast<const JPH::WheeledVehicleController*>(vehicle_->constraint->GetController());
    s.rpm = c->GetEngine().GetCurrentRPM();
    s.gear = c->GetTransmission().GetCurrentGear();
    s.active = bi.IsActive(vehicle_->body);
    return true;
}

void PhysicsWorld::vehicle_teleport(glm::vec3 position, float yaw, float roll) {
    if (!vehicle_exists()) return;
    vehicle_->prev_valid = false;
    const JPH::Quat jq = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), yaw) * JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), roll);
    if (vehicle_->cage) {
        vehicle_->cage->teleport(glm::translate(glm::mat4(1.0f), position) * glm::rotate(glm::mat4(1.0f), yaw, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::rotate(glm::mat4(1.0f), roll, glm::vec3(0.0f, 0.0f, 1.0f)));
        impl_->system.GetBodyInterface().SetPositionAndRotation(vehicle_->body, JPH::RVec3(position.x, position.y, position.z), jq, JPH::EActivation::Activate);
        return;
    }
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    bi.SetPositionAndRotation(vehicle_->body, JPH::RVec3(position.x, position.y, position.z), jq, JPH::EActivation::Activate);
    bi.SetLinearAndAngularVelocity(vehicle_->body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
}

void PhysicsWorld::vehicle_shift(glm::vec3 delta) {
    if (!vehicle_exists()) return;
    vehicle_->prev_valid = false;
    if (vehicle_->cage) vehicle_->cage->shift(delta);
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const JPH::RVec3 p = bi.GetPosition(vehicle_->body);
    bi.SetPosition(vehicle_->body, p + JPH::RVec3(delta.x, delta.y, delta.z), JPH::EActivation::DontActivate);
}

void PhysicsWorld::vehicle_burnout(bool on) {
    if (vehicle_exists() && vehicle_->cage) { vehicle_->cage->set_burnout(on); vehicle_->burnout = on; return; }
    if (!vehicle_exists() || vehicle_->burnout == on) return;
    vehicle_->burnout = on;
    // The brake input works on every wheel by its own settings' torque: the rear wheels' is
    // taken away for the burnout (and given back after), so the pedal holds the front only.
    for (JPH::uint i = 2; i < 4; ++i) {
        auto* ws = const_cast<JPH::WheelSettings*>(vehicle_->constraint->GetWheel(i)->GetSettings());
        static_cast<JPH::WheelSettingsWV*>(ws)->mMaxBrakeTorque = on ? 0.0f : vehicle_->desc.brake_torque * 0.6f;
    }
    // ... and the front axle is out of the drive for as long: Jolt couples the engine to the mean
    // speed of every wheel on a differential, the front ones too (even with no torque share), so
    // the two held front wheels kept the engine at its idle while the rear ones spun - no revs.
    // All the torque to the rear, the engine against the rear wheels alone.
    auto* c = static_cast<JPH::WheeledVehicleController*>(vehicle_->constraint->GetController());
    auto& diffs = c->GetDifferentials();
    if (diffs.size() >= 2) {
        diffs[0].mLeftWheel = on ? -1 : 0; diffs[0].mRightWheel = on ? -1 : 1;
        diffs[0].mEngineTorqueRatio = on ? 0.0f : vehicle_->desc.front_drive;
        diffs[1].mEngineTorqueRatio = on ? 1.0f : 1.0f - vehicle_->desc.front_drive;
    }
}

void PhysicsWorld::vehicle_push(glm::vec3 impulse) {
    if (!vehicle_exists()) return;
    if (vehicle_->cage) { vehicle_->cage->impulse(impulse, vehicle_->cage->com()); return; }
    impl_->system.GetBodyInterface().AddImpulse(vehicle_->body, JPH::Vec3(impulse.x, impulse.y, impulse.z));
}

void PhysicsWorld::vehicle_impulse(glm::vec3 impulse, glm::vec3 at) {
    if (!vehicle_exists()) return;
    if (vehicle_->cage) { vehicle_->cage->impulse(impulse, at); return; }
    impl_->system.GetBodyInterface().AddImpulse(vehicle_->body, JPH::Vec3(impulse.x, impulse.y, impulse.z), JPH::RVec3(at.x, at.y, at.z));
}

// The ground under the vehicle where the home tile's heightfield does not reach: a square of
// `n` x `n` samples `cell` metres apart, its first sample at `origin`. A sample of 1e30 or more
// is a hole (no ground there: the home tile's own heightfield has it). Replaces the last one.
void PhysicsWorld::vehicle_set_ground(std::vector<float> samples, int n, glm::vec2 origin, float cell) {
    if (!vehicle_) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (!vehicle_->patch.IsInvalid()) { bi.RemoveBody(vehicle_->patch); bi.DestroyBody(vehicle_->patch); vehicle_->patch = JPH::BodyID(); }
    if (n < 4 || samples.size() != size_t(n) * size_t(n)) return;
    for (float& h : samples) if (h >= 1e30f) h = JPH::HeightFieldShapeConstants::cNoCollisionValue;
    vehicle_->patch_samples = std::move(samples);
    int block = 2;
    for (int b = 8; b >= 2; b >>= 1) if (n % b == 0) { block = b; break; }
    JPH::HeightFieldShapeSettings ss(vehicle_->patch_samples.data(), JPH::Vec3(origin.x, 0.0f, origin.y), JPH::Vec3(cell, 1.0f, cell), JPH::uint32(n));
    ss.mBlockSize = JPH::uint32(block);
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) { log::errorf("[jolt] vehicle ground: %s", sr.GetError().c_str()); return; }
    JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(0.0f, 0.0f, 0.0f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
    bcs.mFriction = 0.9f;
    vehicle_->patch = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
}

// What stands near the vehicle: boxes, each turned by `yaw` about the vertical. Replaces the last set.
void PhysicsWorld::vehicle_set_obstacles(const OrientedBox* boxes, size_t count) {
    if (!vehicle_) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (!vehicle_->obstacles.IsInvalid()) { bi.RemoveBody(vehicle_->obstacles); bi.DestroyBody(vehicle_->obstacles); vehicle_->obstacles = JPH::BodyID(); }
    if (!count) return;
    const auto t_ob = std::chrono::steady_clock::now();
    struct LogOb { size_t n; std::chrono::steady_clock::time_point t0; ~LogOb() {
        static const bool lg = std::getenv("VIBE_LOG_PHYS") != nullptr;
        if (lg) log::infof("[phys] vehicle obstacles: %zu boxes in %.2f ms", n, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    } } log_ob{ count, t_ob };
    JPH::StaticCompoundShapeSettings cs;
    for (size_t i = 0; i < count; ++i) {
        const OrientedBox& b = boxes[i];
        const JPH::Vec3 he(std::max(b.half_extents.x, 0.03f), std::max(b.half_extents.y, 0.03f), std::max(b.half_extents.z, 0.03f));
        cs.AddShape(JPH::Vec3(b.center.x, b.center.y, b.center.z), JPH::Quat::sRotation(JPH::Vec3::sAxisY(), b.yaw),
                    new JPH::BoxShape(he, std::min(0.02f, 0.5f * std::min({ he.GetX(), he.GetY(), he.GetZ() }))));
    }
    JPH::ShapeSettings::ShapeResult sr = cs.Create();
    if (sr.HasError()) { log::errorf("[jolt] vehicle obstacles: %s", sr.GetError().c_str()); return; }
    JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(0.0f, 0.0f, 0.0f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::NON_MOVING);
    // Nearly no friction: a car's flank slides along a rail or a wall. With 0.5 (against the
    // body's 0.6) the rail held the corner that touched it - the car turned into the rail and
    // crawled along it at 10 - 20 km/h on full throttle.
    bcs.mFriction = 0.03f;
    bcs.mRestitution = 0.10f;
    vehicle_->obstacles = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    vehicle_->wheel_ground.skip = vehicle_->obstacles;
}

// WHAT THE PHYSICS HAS WITHIN `r` OF `p` (2026-12-05; a test's question - what did the car meet there): one line
// for each body - its layer, how it moves, its shape (for a compound: the part that is near, and its box), its
// bounds, what it is to the simulated car (its body, its ground patch, its obstacles), and for a heightfield its
// height straight under or over `p`. Not for a frame's work: it locks bodies and allocates.
void PhysicsWorld::debug_bodies_near(glm::vec3 p, float r, std::vector<std::string>& out) const {
    out.clear();
    if (!impl_) return;
    static const char* const kLayer[] = { "NON_MOVING", "MOVING", "BULLET", "SPARK", "VOXEL", "CORPSE", "CAR" };
    auto layer_name = [](JPH::ObjectLayer l) { return l < sizeof(kLayer) / sizeof(kLayer[0]) ? kLayer[l] : "?"; };
    auto shape_name = [](JPH::EShapeSubType t) {
        switch (t) {
            case JPH::EShapeSubType::Box: return "box"; case JPH::EShapeSubType::Sphere: return "sphere"; case JPH::EShapeSubType::Capsule: return "capsule";
            case JPH::EShapeSubType::Cylinder: return "cylinder"; case JPH::EShapeSubType::ConvexHull: return "convex hull"; case JPH::EShapeSubType::Mesh: return "mesh";
            case JPH::EShapeSubType::HeightField: return "heightfield"; case JPH::EShapeSubType::StaticCompound: return "static compound";
            case JPH::EShapeSubType::MutableCompound: return "mutable compound"; case JPH::EShapeSubType::Scaled: return "scaled"; case JPH::EShapeSubType::RotatedTranslated: return "rotated";
            default: return "other";
        }
    };
    JPH::SphereShape sphere(std::max(r, 0.01f));
    JPH::CollideShapeSettings cs; cs.mMaxSeparationDistance = 0.0f;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> col;
    impl_->system.GetNarrowPhaseQuery().CollideShape(&sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(JPH::RVec3(p.x, p.y, p.z)), cs, JPH::RVec3::sZero(), col);
    const JPH::BodyLockInterface& li = impl_->system.GetBodyLockInterface();
    std::vector<JPH::BodyID> seen;
    for (const JPH::CollideShapeResult& h : col.mHits) {
        if (std::find(seen.begin(), seen.end(), h.mBodyID2) != seen.end()) continue;
        seen.push_back(h.mBodyID2);
        JPH::BodyLockRead lock(li, h.mBodyID2);
        if (!lock.Succeeded()) continue;
        const JPH::Body& b = lock.GetBody();
        const JPH::AABox wb = b.GetWorldSpaceBounds();
        std::string who;
        if (vehicle_) {
            if (h.mBodyID2 == vehicle_->body) who = " = the simulated car's body";
            else if (h.mBodyID2 == vehicle_->patch) who = " = the simulated car's ground patch";
            else if (h.mBodyID2 == vehicle_->obstacles) who = " = the simulated car's obstacles";
        }
        char part[200] = "";
        JPH::SubShapeID rem;
        const JPH::Shape* leaf = b.GetShape()->GetLeafShape(h.mSubShapeID2, rem);
        if (leaf && leaf != b.GetShape()) {
            const JPH::TransformedShape ts = b.GetTransformedShape();
            JPH::SubShapeID rem2;
            const JPH::TransformedShape sub = ts.mShape->GetSubShapeTransformedShape(h.mSubShapeID2, JPH::Vec3(ts.mShapePositionCOM), ts.mShapeRotation, ts.GetShapeScale(), rem2);
            const JPH::AABox sb = sub.GetWorldSpaceBounds();
            std::snprintf(part, sizeof(part), "; the part near: %s (%.2f, %.2f, %.2f) - (%.2f, %.2f, %.2f)", shape_name(leaf->GetSubType()),
                          double(sb.mMin.GetX()), double(sb.mMin.GetY()), double(sb.mMin.GetZ()), double(sb.mMax.GetX()), double(sb.mMax.GetY()), double(sb.mMax.GetZ()));
        }
        char hf[96] = "";
        if (b.GetShape()->GetSubType() == JPH::EShapeSubType::HeightField) {
            const JPH::RRayCast rc{ JPH::RVec3(p.x, p.y + 20.0f, p.z), JPH::Vec3(0.0f, -60.0f, 0.0f) };
            JPH::RayCastResult rr;
            if (b.GetTransformedShape().CastRay(rc, rr)) std::snprintf(hf, sizeof(hf), "; its height here %.2f", double(p.y + 20.0f - 60.0f * rr.mFraction));
            else std::snprintf(hf, sizeof(hf), "; no height here (a hole)");
        }
        char line[640];
        std::snprintf(line, sizeof(line), "body %u%s: %s, %s, %s, bounds (%.1f, %.1f, %.1f) - (%.1f, %.1f, %.1f), the contact %.2f m into it at (%.2f, %.2f, %.2f)%s%s",
                      h.mBodyID2.GetIndex(), who.c_str(), layer_name(b.GetObjectLayer()), b.IsStatic() ? "static" : b.IsKinematic() ? "kinematic" : "dynamic", shape_name(b.GetShape()->GetSubType()),
                      double(wb.mMin.GetX()), double(wb.mMin.GetY()), double(wb.mMin.GetZ()), double(wb.mMax.GetX()), double(wb.mMax.GetY()), double(wb.mMax.GetZ()),
                      double(h.mPenetrationDepth + r), double(h.mContactPointOn2.GetX()), double(h.mContactPointOn2.GetY()), double(h.mContactPointOn2.GetZ()), part, hf);
        out.emplace_back(line);
    }
}

// (the test's record of the cage's side contacts since the last call - VehicleImpl::wall_hits - one line each)
void PhysicsWorld::vehicle_debug_walls(std::vector<std::string>& out) {
    out.clear();
    if (!vehicle_) return;
    vehicle_->record_walls = true;
    for (const auto& w : vehicle_->wall_hits) {
        char line[320];
        std::snprintf(line, sizeof(line), "side contact on body %u%s (leaf shape %d) at (%.2f, %.2f, %.2f), normal (%.2f, %.2f, %.2f), depth %.3f: %s",
                      w.body.GetIndex(), w.body == vehicle_->obstacles ? " = its obstacles" : w.body == vehicle_->patch ? " = its ground patch" : "", w.leaf,
                      double(w.q.x), double(w.q.y), double(w.q.z), double(w.n.x), double(w.n.y), double(w.n.z), double(w.depth), w.floor ? "a floor's edge - let by" : "met");
        out.emplace_back(line);
    }
    vehicle_->wall_hits.clear();
}

// The other cars (physics_world.h): kinematic bodies, moved to where each is said to be.
void PhysicsWorld::vehicle_set_cars(const CarBody* cars, size_t count, float dt) {
    if (!vehicle_exists()) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    VehicleImpl& V = *vehicle_;
    for (auto& kv : V.cars) kv.second.seen = false;
    bool changed = false;
    for (size_t i = 0; i < count; ++i) {
        const CarBody& c = cars[i];
        if (!c.boxes || !c.n_boxes) continue;
        const glm::quat gq = glm::normalize(glm::quat_cast(glm::mat3(c.body)));
        const JPH::Quat q(gq.x, gq.y, gq.z, gq.w);
        const JPH::RVec3 p(c.body[3].x, c.body[3].y, c.body[3].z);
        if (!std::isfinite(c.body[3].x + c.body[3].y + c.body[3].z + gq.x + gq.y + gq.z + gq.w)) continue;
        auto it = V.cars.find(c.key);
        if (it == V.cars.end()) {
            JPH::StaticCompoundShapeSettings cs;
            for (size_t b = 0; b < c.n_boxes; ++b) {
                const StaticBox& sb = c.boxes[b];
                const JPH::Vec3 he((std::max)(sb.half_extents.x, 0.05f), (std::max)(sb.half_extents.y, 0.05f), (std::max)(sb.half_extents.z, 0.05f));
                cs.AddShape(JPH::Vec3(sb.center.x, sb.center.y, sb.center.z), JPH::Quat::sIdentity(), new JPH::BoxShape(he, 0.03f));
            }
            JPH::ShapeSettings::ShapeResult sr = cs.Create();
            if (sr.HasError()) { log::errorf("[jolt] another car's shape: %s", sr.GetError().c_str()); continue; }
            JPH::BodyCreationSettings bcs(sr.Get(), p, q, JPH::EMotionType::Kinematic, Layers::CAR);
            // (metal on metal slides: with more a car that brushed another was held by it)
            bcs.mFriction = 0.25f; bcs.mRestitution = 0.12f;
            const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::Activate);
            if (id.IsInvalid()) continue;
            VehicleImpl::OtherCar oc; oc.id = id; oc.seen = true;
            V.cars.emplace(c.key, oc);
            changed = true;
            continue;
        }
        it->second.seen = true;
        const JPH::RVec3 was = bi.GetPosition(it->second.id);
        // (it jumped - lent to another car, put somewhere: there at once, with no speed)
        if ((p - was).Length() > 4.0f || dt <= 1e-4f) {
            bi.SetPositionAndRotation(it->second.id, p, q, JPH::EActivation::Activate);
            bi.SetLinearAndAngularVelocity(it->second.id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
        } else bi.MoveKinematic(it->second.id, p, q, (std::max)(dt, 1.0f / 240.0f));
    }
    for (auto it = V.cars.begin(); it != V.cars.end();) {
        if (it->second.seen) { ++it; continue; }
        bi.RemoveBody(it->second.id); bi.DestroyBody(it->second.id);
        it = V.cars.erase(it);
        changed = true;
    }
    if (changed) {
        V.wheel_ground.cars.clear();
        for (const auto& kv : V.cars) V.wheel_ground.cars.push_back(kv.second.id);
    }
}

void PhysicsWorld::vehicle_angular_impulse(glm::vec3 impulse) {
    if (!vehicle_exists()) return;
    if (vehicle_->cage) { vehicle_->cage->angular_impulse(impulse); return; }
    impl_->system.GetBodyInterface().AddAngularImpulse(vehicle_->body, JPH::Vec3(impulse.x, impulse.y, impulse.z));
}

void PhysicsWorld::vehicle_set_surface(const float grip[4], const float drag[4]) {
    if (!vehicle_) return;
    for (int w = 0; w < 4; ++w) { vehicle_->surf_grip[w] = std::clamp(grip[w], 0.05f, 2.0f); vehicle_->surf_drag[w] = std::clamp(drag[w], 0.0f, 2.0f); }
    if (vehicle_->cage) vehicle_->cage->set_surface(grip, drag);
}

void PhysicsWorld::vehicle_take_contacts(std::vector<VehicleContact>& out) {
    out.clear();
    if (!vehicle_) return;
    VehicleImpl& V = *vehicle_;
    if (V.cage) {
        for (const cage_car::Hit& h : V.cage->hits()) {
            VehicleContact c; c.point = h.point; c.normal = h.normal; c.closing = h.closing; c.slide = h.slide; c.fresh = h.fresh; c.other_car = h.other;
            out.push_back(c);
        }
        V.cage->hits().clear();
        return;
    }
    std::lock_guard<std::mutex> lk(V.contacts.m);
    out.swap(V.contacts.list);
    for (size_t i = 0; i < out.size() && i < V.contacts.other.size(); ++i)
        for (const auto& kv : V.cars) if (kv.second.id == V.contacts.other[i]) { out[i].other_car = kv.first + 1u; break; }
    V.contacts.other.clear();
    V.contacts.list.clear();
}

} // namespace vibe

namespace vibe {

void PhysicsWorld::vehicle_set_cage_shape(const std::vector<float>& rest, const std::vector<glm::vec3>& local) {
    if (vehicle_ && vehicle_->cage) vehicle_->cage->set_shape(rest, local);
}

bool PhysicsWorld::vehicle_is_cage() const { return vehicle_ && vehicle_->cage; }
float PhysicsWorld::vehicle_cage_yaw_inertia() const {
    if (!vehicle_ || !vehicle_->cage) return 0.0f;
    const glm::vec3 up = vehicle_->cage->rotation()[1];
    return glm::dot(up, vehicle_->cage->inertia() * up);
}

double PhysicsWorld::vehicle_take_cage_ms() {
    if (!vehicle_) return 0.0;
    const double t = vehicle_->cage_ms;
    vehicle_->cage_ms = 0.0;
    return t;
}

bool PhysicsWorld::vehicle_cage_nodes(std::vector<glm::vec3>& out) const {
    out.clear();
    if (!vehicle_ || !vehicle_->cage) return false;
    out = vehicle_->cage->nodes_world();
    return true;
}

}  // namespace vibe

namespace vibe {

// One of step()'s pieces for the cage-driven car: its own substeps, then Jolt's body for it moved to
// where it is (asleep: put there, not moved, so it does not wake what lies on it).
void PhysicsWorld::cage_step(float dt) {
    if (!vehicle_ || !vehicle_->cage || vehicle_->body.IsInvalid()) return;
    const auto t0 = std::chrono::steady_clock::now();
    VehicleImpl::CageWorld w; w.impl = impl_.get(); w.v = vehicle_.get(); w.dt = dt;
    vehicle_->cage->step(dt, w);
    const glm::mat4 P = vehicle_->cage->pose();
    const glm::quat q = glm::normalize(glm::quat_cast(glm::mat3(P)));
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (vehicle_->cage->asleep()) bi.SetPositionAndRotation(vehicle_->body, JPH::RVec3(P[3].x, P[3].y, P[3].z), JPH::Quat(q.x, q.y, q.z, q.w), JPH::EActivation::DontActivate);
    else bi.MoveKinematic(vehicle_->body, JPH::RVec3(P[3].x, P[3].y, P[3].z), JPH::Quat(q.x, q.y, q.z, q.w), dt);
    vehicle_->cage_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (static const bool lg = std::getenv("VIBE_LOG_CAGE") != nullptr; lg) {
        static int n = 0;
        if (++n % 120 == 0) {
            const auto& C = *vehicle_->cage;
            log::infof("[cage] v (%.2f %.2f %.2f) body contacts %zu loads %.0f %.0f %.0f %.0f spins %.1f %.1f %.1f %.1f asleep %d com (%.2f %.2f %.2f) in fwd %.2f brake %.2f hand %.2f drive %.0f burnout %d resets %d",
                       C.velocity().x, C.velocity().y, C.velocity().z, C.body_contacts(), C.wheel(0).load, C.wheel(1).load, C.wheel(2).load, C.wheel(3).load,
                       C.wheel(0).spin, C.wheel(1).spin, C.wheel(2).spin, C.wheel(3).spin, int(C.asleep()), C.com().x, C.com().y, C.com().z, C.debug_input().x, C.debug_input().y, C.debug_input().z, C.debug_input().w, int(vehicle_->burnout), C.resets());
        }
    }
}

}  // namespace vibe

namespace vibe {

bool PhysicsWorld::vehicle_take_cage_bent(std::vector<glm::vec3>& local, std::vector<float>& rest) {
    if (!vehicle_ || !vehicle_->cage) return false;
    return vehicle_->cage->take_bent(local, rest);
}

}  // namespace vibe

namespace vibe {

bool PhysicsWorld::vehicle_take_cage_overload(std::vector<float>& per_point, std::vector<glm::vec3>& local, std::vector<float>* per_beam) {
    if (!vehicle_ || !vehicle_->cage) return false;
    return vehicle_->cage->take_overload(per_point, local, per_beam);
}

}  // namespace vibe

namespace vibe {

void PhysicsWorld::vehicle_local_impulse(glm::vec3 impulse, glm::vec3 at, float radius) {
    if (!vehicle_exists()) return;
    if (vehicle_->cage) { vehicle_->cage->local_impulse(impulse, at, radius); return; }
    vehicle_impulse(impulse, at);
}

}  // namespace vibe

namespace vibe {

void PhysicsWorld::vehicle_cage_morph(const std::vector<glm::vec3>& local, float seconds) {
    if (vehicle_ && vehicle_->cage) vehicle_->cage->morph_to(local, seconds);
}

void PhysicsWorld::vehicle_wheel_off(int w, bool off) {
    if (vehicle_ && vehicle_->cage) vehicle_->cage->wheel_off(w, off);
}

}  // namespace vibe

// ---- THE LOOSE PIECES OF ROADSIDE THINGS (2026-12-04; engine/prop_break.h, vk_engine/places/roadside_break.cpp) ----
namespace vibe {

uint32_t PhysicsWorld::add_debris_compound(const StaticBox* boxes, size_t n, glm::vec3 pos, glm::quat rot, float mass, glm::vec3 linvel, glm::vec3 angvel) {
    if (!boxes || n == 0 || !(mass > 0.0f)) return 0;
    JPH::StaticCompoundShapeSettings cs;
    for (size_t i = 0; i < n; ++i) {
        const glm::vec3 h = glm::max(boxes[i].half_extents, glm::vec3(0.012f));
        const float r = std::min(0.05f, 0.4f * std::min({ h.x, h.y, h.z }));
        cs.AddShape(JPH::Vec3(boxes[i].center.x, boxes[i].center.y, boxes[i].center.z), JPH::Quat::sIdentity(), new JPH::BoxShapeSettings(JPH::Vec3(h.x, h.y, h.z), r));
    }
    JPH::ShapeSettings::ShapeResult sr = cs.Create();
    if (sr.HasError()) { log::errorf("[jolt] a loose piece: %s", sr.GetError().c_str()); return 0; }
    JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(pos.x, pos.y, pos.z), JPH::Quat(rot.x, rot.y, rot.z, rot.w), JPH::EMotionType::Dynamic, Layers::MOVING);
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;      // (the shape's spread of mass, scaled to `mass`)
    bcs.mMassPropertiesOverride.mMass = mass;
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;        // (a thin pole thrown at 20 m/s must not pass through the ground)
    bcs.mLinearVelocity = JPH::Vec3(linvel.x, linvel.y, linvel.z);
    bcs.mAngularVelocity = JPH::Vec3(angvel.x, angvel.y, angvel.z);
    bcs.mFriction = 0.7f; bcs.mRestitution = 0.15f;
    const JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (bid.IsInvalid()) return 0;
    const uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

uint32_t PhysicsWorld::add_ground_patch(const float* heights, int n, glm::vec2 origin, float cell) {
    if (!heights || n < 4) return 0;
    int block = 2;
    for (int b = 8; b >= 2; b >>= 1) if (n % b == 0) { block = b; break; }
    if (n % block != 0) return 0;
    JPH::HeightFieldShapeSettings ss(heights, JPH::Vec3(origin.x, 0.0f, origin.y), JPH::Vec3(cell, 1.0f, cell), JPH::uint32(n));
    ss.mBlockSize = JPH::uint32(block);
    JPH::ShapeSettings::ShapeResult sr = ss.Create();
    if (sr.HasError()) { log::errorf("[jolt] a ground patch: %s", sr.GetError().c_str()); return 0; }
    // (2026-12-05) In the VOXEL layer: the loose pieces (MOVING) and bodies lie on it - NOT the driven car. In
    // NON_MOVING the cage's contact query and its wheels' rays met it: a second ground 31 m across, the formula's
    // ground at full detail, laid where the struck sign flies - straight in front of the car that struck it - and
    // not the car's own ground (its patch, decks, pads, the regions' tiles): the car ran into it and nearly
    // stopped ("signs when hitting it makes the car almost stop").
    JPH::BodyCreationSettings gb(sr.Get(), JPH::RVec3(0.0f, 0.0f, 0.0f), JPH::Quat::sIdentity(), JPH::EMotionType::Static, Layers::VOXEL);
    gb.mFriction = 0.8f;
    const JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(gb, JPH::EActivation::DontActivate);
    if (bid.IsInvalid()) return 0;
    const uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

}  // namespace vibe

// ---- THE TYRE WALLS (2026-12-05; engine/tyre_wall.h, vk_engine/places/tyre_walls.cpp) ----
namespace vibe {

uint32_t PhysicsWorld::add_tyre_stack(int n, float r, float hh, glm::vec3 foot, glm::quat rot, float mass, glm::vec2 inertia,
                                      float restitution, float friction, glm::vec3 v, glm::vec3 w, bool awake) {
    if (n < 1 || !(mass > 0.0f) || !(r > 0.0f) || !(hh > 0.0f)) return 0;
    JPH::StaticCompoundShapeSettings cs;
    const float cr = std::min(0.035f, 0.5f * hh);          // (rounded shoulders)
    for (int k = 0; k < n; ++k)
        cs.AddShape(JPH::Vec3(0.0f, hh * float(2 * k + 1), 0.0f), JPH::Quat::sIdentity(), new JPH::CylinderShapeSettings(hh, r, cr));
    JPH::ShapeSettings::ShapeResult sr = cs.Create();
    if (sr.HasError()) { log::errorf("[jolt] a tyre stack: %s", sr.GetError().c_str()); return 0; }
    JPH::BodyCreationSettings bcs(sr.Get(), JPH::RVec3(foot.x, foot.y, foot.z), JPH::Quat(rot.x, rot.y, rot.z, rot.w), JPH::EMotionType::Dynamic, Layers::MOVING);
    // (the stack's mass and inertia about its middle: each tyre's own plus its distance from the middle)
    const float yc = hh * float(n);
    float off = 0.0f;
    for (int k = 0; k < n; ++k) { const float d = hh * float(2 * k + 1) - yc; off += mass * d * d; }
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
    bcs.mMassPropertiesOverride.mMass = mass * float(n);
    bcs.mMassPropertiesOverride.mInertia = JPH::Mat44::sScale(JPH::Vec3(inertia.y * float(n) + off, inertia.x * float(n), inertia.y * float(n) + off));
    bcs.mMotionQuality = JPH::EMotionQuality::LinearCast;
    bcs.mApplyGyroscopicForce = true;
    bcs.mMaxAngularVelocity = 160.0f;          // (rolling at 20 m/s is 63 rad/s - Jolt's default would hold it to 47)
    bcs.mLinearDamping = 0.02f; bcs.mAngularDamping = 0.06f;
    bcs.mLinearVelocity = JPH::Vec3(v.x, v.y, v.z);
    bcs.mAngularVelocity = JPH::Vec3(w.x, w.y, w.z);
    bcs.mFriction = friction; bcs.mRestitution = restitution;
    const JPH::BodyID bid = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, awake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    if (bid.IsInvalid()) return 0;
    const uint32_t id = impl_->next_id++;
    impl_->ids.emplace(id, bid);
    impl_->id_by_body_index[bid.GetIndex()] = id;
    return id;
}

bool PhysicsWorld::body_motion_h(BodyHandle h, glm::vec3& v, glm::vec3& w) const {
    if (h == 0) return false;
    const JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return false;
    JPH::Vec3 lv, av;
    bi.GetLinearAndAngularVelocity(id, lv, av);
    v = glm::vec3(lv.GetX(), lv.GetY(), lv.GetZ()); w = glm::vec3(av.GetX(), av.GetY(), av.GetZ());
    return true;
}

void PhysicsWorld::set_body_motion_h(BodyHandle h, glm::vec3 v, glm::vec3 w) {
    if (h == 0) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return;
    bi.SetLinearAndAngularVelocity(id, JPH::Vec3(v.x, v.y, v.z), JPH::Vec3(w.x, w.y, w.z));
}

void PhysicsWorld::set_body_pose_h(BodyHandle h, glm::vec3 origin, glm::quat rot, bool wake) {
    if (h == 0) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return;
    bi.SetPositionAndRotation(id, JPH::RVec3(origin.x, origin.y, origin.z), JPH::Quat(rot.x, rot.y, rot.z, rot.w).Normalized(),
                              wake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
}

void PhysicsWorld::apply_impulse_at_h(BodyHandle h, glm::vec3 impulse, glm::vec3 at) {
    if (h == 0) return;
    JPH::BodyInterface& bi = impl_->system.GetBodyInterfaceNoLock();
    const JPH::BodyID id(h);
    if (!bi.IsAdded(id)) return;
    bi.AddImpulse(id, JPH::Vec3(impulse.x, impulse.y, impulse.z), JPH::RVec3(at.x, at.y, at.z));
}

}  // namespace vibe
