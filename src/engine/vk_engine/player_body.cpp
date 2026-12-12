// The soldier's body: the local player's own (seen from the eyes) and, through the same code,
// every other player's. A skinned mesh (built with MakeHuman / MPFB in Blender, tools/character/)
// posed by the animation library (src/anim, see docs/animation/architecture.md):
//
//   controller state  ->  anim::CharacterAnimator  ->  joint matrices  ->  bone palette  ->  GPU skinning (cube_skin.vert)
//
// This file only gathers what the animator is told (where the character is, how it moves, where
// it aims, what it holds), skins the result (about 43k vertices) into a per-frame vertex buffer
// and draws it with the ordinary mesh shader. The animator never touches the controller.

#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/rel_view.h"
#include "engine/road_walk.h"
#include "anim/character_animator.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/vk_engine/state/people.h"
#include "engine/fp_body.h"
#include "engine/vk_engine/state/sway.h"
#include "engine/vk_engine/state/body_rt_kinds.h"
#include "engine/net/net_anim.h"
#include "npc/npc.h"
#include "engine/cpu_prof.h"
#include "engine/log.h"
#include "game/tri_collision.h"
#include "engine/seg_pack.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/people/limb_world.h"
#include "anim/joint_limits.h"
#include "anim/limb_guard.h"
#include "engine/vk_engine/state/limb_guard.h"
#include "engine/build_fit.h"
#include "anim/shoulder_girdle.h"
#include "anim/speak_body.h"
#include "engine/talk_calm.h"
#include "engine/people_caps.h"
#include "anim/airborne.h"
#include "engine/vk_engine/player/mbricks_player.h"
#include "engine/vk_engine/player/lafan_prep.h"
#include "engine/vk_engine/player/seat_body.h"
#include "anim/pace_sync.h"
#include "engine/vk_engine/state/player_seat.h"

#include <GLFW/glfw3.h>
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>

namespace vibe {

thread_local const glm::mat4* t_lying_log = nullptr;      // (VIBE_LOG_LYING: this pose's joints into the bed's frame - npc_world.cpp)

namespace {

// A pose of the animator being written (pose_finish -> body_push_pose): how much each hand is held to a point - a build's
// limbs are then fitted to the clip's contacts (engine/build_fit.h). Per thread: NPCs are posed on the job threads.
struct BuildFitIn {
    float hand[2] = { 0.0f, 0.0f }; float seat = 0.0f, drawn = 1.0f; build_fit::Wrap wrap{};      // (seat, drawn: build_fit.h seat_shift; wrap: wrap_fingers)
    float clav_e0[2] = { 0.0f, 0.0f }, clav_drop = -1.0f;      // (the collarbones before the animator's reach, and how far they may sink: build_fit.h Limbs::clav_floor; < 0 no floor)
    float inl[2] = { 0.0f, 0.0f }, inl_top[2] = { 0.0f, 0.0f };      // (each elbow put where the forearm lines up with the held hand, and how high it may go: build_fit.h inline_elbow)
};
thread_local const BuildFitIn* t_build_fit = nullptr;
thread_local bool t_own_view = false;      // (the local player's own body in his own view: the sleeve trim - body_push_pose)
thread_local bool t_player_body = false;   // (the local player's own body, either view: the free arms' log - body_push_pose, VIBE_LOG_GRIP)

// THE METAHUMANS: people_mh's mode (settings; VIBE_MH), and each identity's eye height in metres when its files are there (init_people)
int   g_mh_mode = 1;
float g_mh_eye[kMhIds] = {};
float g_mh_player_eye = mhp::kPlayerEyeMade;      // (the player's own identity's eye as made - "places player": init_people)
// the cast as people_look reads it (init_people; only written there, before anybody is drawn): who each identity is, whether it loaded
mhp::Rig g_mh_cast[kMhIds];
bool     g_mh_live[kMhIds] = {};
// each identity's tile of the skin atlas (cast.txt's third column; its own number without one): the same person in another outfit
// - a soldier in uniform and off duty - is two identities with one skin tile (2026-12-08)
int      g_mh_tile[kMhIds] = {};
// who is seen where in what (engine/mh_people.h Ctx; assets/people_mh/wear.txt, read by init_people)
mhp::Wardrobe g_mh_wear;
std::string   g_mh_names[kMhIds];

float env_float(const char* name, float def) {
    const char* s = std::getenv(name);
    return s ? float(std::atof(s)) : def;
}

double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct GroundProbe { const VulkanEngine* engine; float feet_y; float scale; };      // (scale: PoseJob's - the animator asks in the model's units)

}  // namespace

int VulkanEngine::body_bone(const char* name) const {
    for (size_t i = 0; i < body_bones_.size(); ++i)
        if (body_bones_[i].name == name) return int(i);
    return -1;
}

// Reads one .qchar. with_bones: this is the file the skeleton is taken from (and the scale that
// puts the model's eyes at the player's eye height); every other file must be on that skeleton.
bool VulkanEngine::load_skin_mesh(const char* file, SkinMesh& out, bool with_bones, bool rt_part, std::vector<glm::vec3>* joints) {
    std::string path;
    // (a MetaHuman's files, mh_*: assets/people_mh - git-ignored, tools/character/make_mh_people.py)
    const bool mh = std::strncmp(file, "mh_", 3) == 0;
    static const char* const kDirs[2][2] = { { "assets/character/", "../assets/character/" }, { "assets/people_mh/", "../assets/people_mh/" } };
    for (const char* dir : kDirs[mh ? 1 : 0]) {
        if (segpack::file_or_packed_exists(std::string(dir) + file)) { path = std::string(dir) + file; break; }
    }
    if (path.empty()) return false;
    // (the file, or in a release its packed copy unpacked to the same bytes - engine/seg_pack.h)
    std::vector<uint8_t> bytes;
    if (!segpack::read_file_or_packed(path, bytes)) { log::warnf("[body] %s: cannot be read", file); return false; }
    std::istringstream f(std::string(bytes.begin(), bytes.end()), std::ios::binary);
    bytes = {};
    char magic[4]{};
    uint32_t nb = 0, nv = 0, ni = 0;
    f.read(magic, 4);
    f.read(reinterpret_cast<char*>(&nb), 4);
    f.read(reinterpret_cast<char*>(&nv), 4);
    f.read(reinterpret_cast<char*>(&ni), 4);
    if (std::memcmp(magic, "QCH1", 4) != 0 || nb == 0 || nb > 255 || nv == 0 || nv > 2000000 || ni > 12000000) {
        log::warnf("[body] %s: bad character file", file);
        return false;
    }
    std::vector<BodyBone> bones(nb);
    for (BodyBone& b : bones) {
        char name[32]{};
        int32_t parent = -1;
        f.read(name, 32);
        f.read(reinterpret_cast<char*>(&parent), 4);
        f.read(reinterpret_cast<char*>(&b.head), 12);
        f.read(reinterpret_cast<char*>(&b.tail), 12);
        name[31] = 0;
        b.name = name;
        if (const size_t c = b.name.find(':'); c != std::string::npos) b.name = b.name.substr(c + 1);
        b.parent = parent;
    }
    struct FileVert { float p[3], n[3], uv[2]; uint8_t b[4], w[4]; };
    static_assert(sizeof(FileVert) == 40, "qchar vertex layout");
    std::vector<FileVert> fv(nv);
    f.read(reinterpret_cast<char*>(fv.data()), std::streamsize(nv) * sizeof(FileVert));
    std::vector<uint32_t> idx(ni);
    f.read(reinterpret_cast<char*>(idx.data()), std::streamsize(ni) * 4);
    if (!f.good()) {
        log::warnf("[body] %s: truncated", file);
        return false;
    }
    // (whole triangles, and every index on a vertex that exists: a bad file had the GPU and the
    //  BLAS build read past the vertex buffer; no triangles at all and the skin stream below read
    //  3 indices from an empty list)
    if (ni < 3 || ni % 3 != 0 || std::any_of(idx.begin(), idx.end(), [nv](uint32_t i) { return i >= nv; })) {
        log::warnf("[body] %s: bad triangles", file);
        return false;
    }
    if (with_bones) {
        body_bones_ = std::move(bones);
        // Scale so the model's eyes are at the player's standing eye height.
        float top = 0.0f;
        for (const FileVert& v : fv) top = std::max(top, v.p[1]);
        const int head = body_bone("Head");
        // (the head is not in this mesh: its height is the neck joint plus a head)
        const float model_eye = head >= 0 ? body_bones_[head].head.y + 0.035f : top + 0.13f;
        const float stand_eye = game::Player::kBodyEyeHeight;
        body_scale_ = stand_eye / std::max(model_eye, 0.5f);
        for (BodyBone& b : body_bones_) { b.head *= body_scale_; b.tail *= body_scale_; }
        log::infof("[body] soldier: %u bones, scale %.3f (model eye %.3f m)", nb, body_scale_, model_eye);
    } else {
        // (a MetaHuman's: the 62 first, then the look block's rows and its own extra joints - engine/mh_people.h)
        bool same = bones.size() == body_bones_.size() || (mh && bones.size() > body_bones_.size() && bones.size() <= kSkinBones);
        for (size_t i = 0; same && i < body_bones_.size(); ++i) same = bones[i].name == body_bones_[i].name && bones[i].parent == body_bones_[i].parent;
        if (!same) {
            log::warnf("[body] %s is on another skeleton than the body: not used (export the character again)", file);
            return false;
        }
        if (joints) {                   // (a build's: the same bones, its own joints)
            joints->resize(bones.size());
            for (size_t i = 0; i < bones.size(); ++i) (*joints)[i] = bones[i].head * body_scale_;
        }
    }
    // Two static vertex streams: the rest pose, and each vertex's bones and weights. The GPU
    // skins (cube_skin.vert) with the bone palette of the character being drawn.
    std::vector<Vertex> stream(nv);
    for (uint32_t i = 0; i < nv; ++i)
        stream[i] = { glm::vec3(fv[i].p[0], fv[i].p[1], fv[i].p[2]) * body_scale_, glm::vec3(fv[i].n[0], fv[i].n[1], fv[i].n[2]), glm::vec2(fv[i].uv[0], fv[i].uv[1]) };
    out.rest = create_mesh_from_data(device_, allocator_, graphics_queue_, graphics_queue_family_, stream.data(), nv, idx.data(), ni);
    const uint32_t rt_base = uint32_t(body_rt_rest_.size());
    if (rt_part) {                      // part of the mesh the ray tracer gets (body_rt.cpp)
        body_rt_rest_.insert(body_rt_rest_.end(), stream.begin(), stream.end());
        for (uint32_t i : idx) body_rt_idx_.push_back(rt_base + i);
    }
    for (uint32_t i = 0; i < nv; ++i) {
        float b[4], w[4];
        for (int k = 0; k < 4; ++k) { b[k] = float(std::min<uint8_t>(fv[i].b[k], uint8_t(nb - 1))); w[k] = fv[i].w[k] / 255.0f; }
        stream[i] = { glm::vec3(b[0], b[1], b[2]), glm::vec3(b[3], w[0], w[1]), glm::vec2(w[2], w[3]) };
    }
    out.skin = create_mesh_from_data(device_, allocator_, graphics_queue_, graphics_queue_family_, stream.data(), nv, idx.data(), 3);
    if (rt_part) body_rt_skin_.insert(body_rt_skin_.end(), stream.begin(), stream.end());
    out.index_count = ni;
    out.vertex_count = nv;
    return true;
}

void VulkanEngine::init_player_body() {
    if (!load_skin_mesh("soldier_fp.qchar", body_lod_[0], true)) {
        log::info("[body] no assets/character/soldier_fp.qchar - no visible player body");
        body_bones_.clear();
        return;
    }
    const uint32_t nb = uint32_t(body_bones_.size());
    load_skin_mesh("soldier_fp_lod1.qchar", body_lod_[1], false);
    body_rt_rest_.clear(); body_rt_skin_.clear(); body_rt_idx_.clear();
    load_skin_mesh("soldier_fp_lod2.qchar", body_lod_[2], false, true);
    load_skin_mesh("soldier_head.qchar", head_lod_[0], false);
    load_skin_mesh("soldier_head_lod1.qchar", head_lod_[1], false);
    load_skin_mesh("soldier_head_lod2.qchar", head_lod_[2], false, true);
    // (the ray-traced copies: kind 0 is the soldier as just read; init_people adds a kind for each build - state/body_rt_kinds.h)
    rt_body_kinds().assign(1, RtBodyKind{ 0u, uint32_t(body_rt_rest_.size()), 0u, uint32_t(body_rt_idx_.size()) });
    init_people();
    sway_init();
    init_body_rt();
    log::infof("[body] triangles by level of detail: body %u / %u / %u, head %u / %u / %u (0 = file missing: the level before is drawn)",
               body_lod_[0].index_count / 3, body_lod_[1].index_count / 3, body_lod_[2].index_count / 3,
               head_lod_[0].index_count / 3, head_lod_[1].index_count / 3, head_lod_[2].index_count / 3);
    if (nb > kSkinBones) log::warnf("[body] %u bones: more than the palette holds (%u)", nb, kSkinBones);
    body_R_.assign(nb, glm::mat3(1.0f));
    body_P_.assign(nb, glm::vec3(0.0f));

    // Animation: the cooked asset (tools/anim/cook_main.cpp -> vibe_animcook). Its skeleton must
    // be this mesh's, joint for joint, or the skin would follow the wrong bones.
    body_animator_.reset();
    std::string why;
    bool loaded = false;
    // VIBE_ANIM_ASSET=<path.qanim>: this cooked set instead of soldier.qanim (a test cook with extra clips beside the game's own)
    static const char* kAsset = std::getenv("VIBE_ANIM_ASSET");
    // (2026-12-11) LaFAN1 cooked on this machine (player/lafan_prep.h: the first start fetches and cooks it, the loading
    // screen says "Preparing animations"); "" = the shipped database. A cooked file that does not load: the shipped one.
    const std::string lafan = kAsset ? std::string() : lafan_prep::asset_for_start();
    for (const char* p : { kAsset ? kAsset : lafan.empty() ? "assets/character/soldier.qanim" : lafan.c_str(), "assets/character/soldier.qanim", "../assets/character/soldier.qanim" }) {
        std::ifstream t(p, std::ios::binary);
        if (!t.good()) continue;
        loaded = anim_set_.load(p, &why);
        if (loaded) { if (p == lafan.c_str()) log::infof("[body] animation: LaFAN1 cooked on this machine (%s)", p); break; }
        log::warnf("[body] %s: %s", p, why.c_str());
    }
    if (loaded) {
        const anim::SkeletonDef& s = anim_set_.runtime->skeleton();
        bool same = size_t(s.size()) == body_bones_.size();
        for (size_t i = 0; same && i < body_bones_.size(); ++i)
            same = s.names[i] == body_bones_[i].name && s.parents[i] == body_bones_[i].parent &&
                   glm::length(s.rest_pos[i] - body_bones_[i].head) < 2e-3f;
        if (!same) { loaded = false; why = "its skeleton is not the character mesh's (cook the asset again)"; }
    }
    if (!loaded) {
        log::warnf("[body] no animation: assets/character/soldier.qanim %s - the body is not drawn",
                   why.empty() ? "is missing (run vibe_animcook)" : why.c_str());
        anim_set_ = anim::AnimationSet{};
        return;
    }
    body_animator_ = std::make_unique<anim::CharacterAnimator>(anim_set_);
    apply_anim_tuning(body_animator_->tuning);
    anim_debug_ = std::getenv("VIBE_ANIM_DEBUG") != nullptr;
    log::infof("[body] animation: %s, %d clips (%.1f MB compressed), motion database %u frames (%.1f MB), %zu jumps",
               anim_set_.runtime->name(), anim_set_.runtime->num_clips(), double(anim_set_.runtime->clip_bytes()) / 1048576.0,
               anim_set_.db.frames(), double(anim_set_.db.memory_bytes()) / 1048576.0, anim_set_.db.jumps().size());
}

// The animation's style, without a rebuild: VIBE_ANIM_TUNE="name=value,name=value". Names:
//   halflife (s, inertial blend)   run_speed (m/s the game's run is matched to in the capture)
//   max_rate  max_stride  max_warp (rad)  lean (0 = none)  foot_ik  foot_lock  stride_warp  orient_warp
//   hand_ik (0/1)   air (airborne pose strength)   air_sway   land_dip   reach_time (s)
//   search (s between searches)   lock_speed (m/s above which feet are not held)
void VulkanEngine::apply_anim_tuning(anim::AnimTuning& t) const {
    const char* s = std::getenv("VIBE_ANIM_TUNE");
    if (!s) return;
    std::string spec(s);
    size_t at = 0;
    while (at < spec.size()) {
        const size_t end = std::min(spec.find(',', at), spec.size());
        const std::string kv = spec.substr(at, end - at);
        at = end + 1;
        const size_t eq = kv.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = kv.substr(0, eq);
        const float v = float(std::atof(kv.c_str() + eq + 1));
        if (k == "halflife") t.inertial_halflife = v;
        else if (k == "run_speed") t.matcher.run_speed = v;
        else if (k == "max_rate") t.max_rate = v;
        else if (k == "max_stride") t.max_stride = v;
        else if (k == "max_warp") t.max_orient_warp = v;
        else if (k == "lean") t.lean_strength = v;
        else if (k == "foot_ik") t.foot_ik = v != 0.0f;
        else if (k == "foot_lock") t.foot_lock = v != 0.0f;
        else if (k == "stride_warp") t.stride_warp = v != 0.0f;
        else if (k == "orient_warp") t.orient_warp = v != 0.0f;
        else if (k == "hand_ik") t.hand_ik = v != 0.0f;
        else if (k == "air") t.airborne_pose_strength = v;
        else if (k == "air_sway") t.air_sway = v;
        else if (k == "land_dip") t.land_dip = v;
        else if (k == "reach_time") t.air.reach_time = v;
        else if (k == "search") t.matcher.search_interval = v;
        else if (k == "face") t.face = v;
        else if (k == "blink") t.blink_hold = v;
        else if (k == "jaw") t.jaw_hold = v;
        else if (k == "eyes") t.eyes_hold = v;
        else if (k == "idle_look") t.idle_look = v;
        else if (k == "lock_speed") t.foot_lock_max_speed = v;
        else if (k == "turn_in_place") t.turn_in_place = v != 0.0f;     // (2026-12-01: hips lag, then follow; feet step)
        else if (k == "fp_motion") t.fp_motion = v;                     // (the own weapon's sway / bob / sprint; 0 = none)
        else if (k == "cam_bob") t.fp_camera_bob = v;                  // (the first-person camera bob from the foot plants; 0 = none)
        else if (k == "posture") t.posture_tp = v != 0.0f;              // (2026-12-02, seen from outside: lean of the pace, steady head, rifle with the chest - anim/posture.h)
        else if (k == "head_steady") t.head_steady = v;
        else if (k == "twist_damp") t.carry_twist_damp = v;
        else if (k == "rifle_follow") t.rifle_follow = v;
        else if (k == "strafe_run") t.strafe_run_speed = v;             // (m/s sideways from which the legs run turned to the side)
        else if (k == "aim_data") t.aim_data = v;                         // (2026-12-11: the captured aim's upper body, 0 = the built pose only)
        else if (k == "aim_blade") t.aim_blade = v;                       // (2026-12-11: the share of the captured aim's blade kept)
        else if (k == "aim_grid") t.aim_grid = v;                         // (2026-12-12: the aim pose grid, anim/aim_grid.h; 0 = the procedural spread alone)
        else log::warnf("[body] VIBE_ANIM_TUNE: unknown name '%s'", k.c_str());
    }
}

void VulkanEngine::destroy_player_body() {
    tps_destroy();                          // (tps.cpp)
    destroy_body_rt();
    destroy_people();
    destroy_skin_blur();
    for (SkinMesh* set : { body_lod_, head_lod_ })
        for (int i = 0; i < kBodyLods; ++i) {
            destroy_mesh(allocator_, set[i].rest);
            destroy_mesh(allocator_, set[i].skin);
            set[i] = SkinMesh{};
        }
    body_animator_.reset();
    body_bones_.clear();
}

// What a foot at world (x, z) stands on, for a character whose feet are at feet_y: the terrain,
// or the top of a level box (floor, stair, bridge) under that point that the character could be
// standing on. Level boxes are known near the local player only (the collision broadphase).
float VulkanEngine::anim_ground_height(float x, float z, float feet_y) const {
    float g = sample_terrain_height(x, z);
    if (const float sp = sloped_pad_top(drive_pads_, x, z); sp > g && sp < feet_y + 0.6f) g = sp;      // (a paved ramp: internal.h)
    if (float wh = 0.0f; road_walk_floor().at(x, z, wh) && wh > g && wh < feet_y + 0.6f) g = wh;       // (a road's pavement: road_walk.h Floor)
    for (const collision::AABB& a : near_static_) {
        if (x < a.min.x || x > a.max.x || z < a.min.z || z > a.max.z) continue;
        if (a.max.y > feet_y + 0.6f) continue;               // above the knees: a wall, not a floor
        g = std::max(g, a.max.y);
    }
    // (a boulder's round top: the walker stands on the stone, not on its box - tri_collision.h)
    for (const collision::AABB& a : near_round_) {
        if (x < a.min.x || x > a.max.x || z < a.min.z || z > a.max.z) continue;
        const std::vector<tricol::Round> one{ tricol::round_in_box(a.min, a.max) };
        float y = 0.0f; glm::vec3 n;
        if (tricol::floor_below_rounds(one, x, z, feet_y + 0.6f, g, 0.5f, y, n)) g = std::max(g, y);
    }
    return g;
}

// One character, one frame: the animator is told what the controller (or the network) says,
// and its pose goes into the bone palette (`palette` gets its first row; nullptr: pose only).
// Leaves the pose in body_R_ / body_P_ (model space) for whoever needs it next (a ragdoll
// taking over).
void VulkanEngine::pose_character(anim::CharacterAnimator& a, anim::CharacterAnimationInput& in, int* palette, std::vector<glm::vec4>* keep, float scale) {
    PoseJob job{ &a, &in, scale };
    pose_update_all(&job, 1);
    pose_finish(a, in, palette, keep);
}

void VulkanEngine::pose_update_all(PoseJob* jobs, int count) {
    if (count <= 0) return;
    static const auto ground_cb = [](void* user, float x, float z) -> float {
        const GroundProbe* p = static_cast<const GroundProbe*>(user);
        if (p->scale == 1.0f) return p->engine->anim_ground_height(x, z, p->feet_y);
        return p->engine->anim_ground_height(x * p->scale, z * p->scale, p->feet_y) / p->scale;
    };
    GroundProbe probes[1 + net::kMaxPlayers];
    count = std::min(count, int(std::size(probes)));
    for (int i = 0; i < count; ++i) {
        anim::CharacterAnimationInput& in = *jobs[i].in;
        const float s = jobs[i].scale > 0.0f ? jobs[i].scale : 1.0f;
        probes[i] = GroundProbe{ this, in.position.y, s };
        // (level floors are known within the broadphase's reach of the local player; further out a
        // character's feet stay level rather than follow terrain that may lie under a floor)
        const glm::vec2 dc(in.position.x - near_static_center_.x, in.position.z - near_static_center_.y);
        if (glm::dot(dc, dc) < 20.0f * 20.0f) { in.ground_height = ground_cb; in.ground_user = &probes[i]; }
        in.gravity = game_.gravity;
        // A body drawn at `s` of the model's size (a player's soldier: net_anim.h player_body_frame):
        // the animator's world is the real one divided by s, so a stride, a fall, a held foot and the
        // ground under it are in the model's own units (what was model space is the caller's: eye_local, ...)
        if (s != 1.0f) {
            in.position /= s; in.velocity /= s; in.desired_velocity /= s; in.ground_velocity /= s;
            in.gravity /= s;
        }
        in.stand_eye_height = game::Player::kBodyEyeHeight;
        ++anim_lod_count_[glm::clamp(in.lod, 0, 3)];
        // VIBE_TEST_SHOULDER=<frame>,<frame>..: the collarbones turned straight to a held hand (no floor: as before 2026-12-10)
        // until the first frame, with their floor (anim/shoulder_girdle.h) until the next, ... (before / after pictures in one run)
        static const std::vector<int> kShoulderAt = [] { std::vector<int> f; if (const char* e = std::getenv("VIBE_TEST_SHOULDER")) { std::stringstream ss(e); std::string t; while (std::getline(ss, t, ',')) f.push_back(std::atoi(t.c_str())); } return f; }();      // VIBE_TEST_SHOULDER=<frame>,<frame>..: the collarbones without their floor (as before 2026-12-10) until the first frame, with it until the next, and so on (before / after pictures in one run)
        if (!kShoulderAt.empty()) {
            size_t n = 0; while (n < kShoulderAt.size() && int(frame_number_) >= kShoulderAt[n]) ++n;
            jobs[i].animator->tuning.clav_drop_max = (n & 1u) ? anim::girdle::kMaxDrop : -1.0f;
        }
    }
    const double t0 = now_ms();
    static const bool kSerial = std::getenv("VIBE_ANIM_SERIAL") != nullptr;       // A/B: one after the other
    if (count == 1 || kSerial) {
        for (int i = 0; i < count; ++i) jobs[i].animator->update(*jobs[i].in);
    } else {
        jobs::parallel_for(count, 1, [&](int begin, int end) {
            for (int i = begin; i < end; ++i) jobs[i].animator->update(*jobs[i].in);
        });
    }
    for (int i = 0; i < count; ++i) {          // (the input back in the world's units: the caller goes on with it - a ragdoll's speed, a second pose)
        const float s = jobs[i].scale > 0.0f ? jobs[i].scale : 1.0f;
        if (s == 1.0f) continue;
        anim::CharacterAnimationInput& in = *jobs[i].in;
        in.position *= s; in.velocity *= s; in.desired_velocity *= s; in.ground_velocity *= s; in.gravity *= s;
    }
    anim_ms_ += float(now_ms() - t0);          // (wall time: what the frame waits for)
}

void VulkanEngine::pose_finish(anim::CharacterAnimator& a, const anim::CharacterAnimationInput& in, int* palette, std::vector<glm::vec4>* keep, int build,
                               const anim::limb::World* world) {
    if (in.lod >= 3) return;
    const double t1 = now_ms();
    const std::span<const glm::mat4> m = a.model();
    const size_t nb = std::min(body_bones_.size(), m.size());
    for (size_t i = 0; i < nb; ++i) {
        body_R_[i] = glm::mat3(m[i]);
        body_P_[i] = glm::vec3(m[i][3]);
    }
    if (palette) {
        limb_guard_pending_ = world;            // (the limb guard, for this pose only: body_push_pose)
        if (limb_guard_) limb_guard_->key = &a;      // (whose pose: its correction is eased from its own last one - people/limb_guard.cpp)
        // (ON A SEAT - build_fit.h seat_shift: the seat pose, a seated loop, or as far as sitting down / getting up / a car's
        //  door clip has carried the hips to the seat - the animator's own weight of that warp)
        float seat = in.seated || (in.action_warp && in.action_warp_full && in.action_clip >= 0) ? 1.0f : 0.0f;
        if (seat == 0.0f && in.action_warp && in.action_clip >= 0) {
            const float dur = anim_set_.runtime->clip(in.action_clip).duration;
            const float u = dur > 0.05f ? glm::clamp(in.action_time / dur, 0.0f, 1.0f) : 1.0f;
            seat = u * u * (3.0f - 2.0f * u);
            if (in.action_warp_from_start) seat = 1.0f - seat;
        }
        static const bool kNoSeat = std::getenv("VIBE_NO_SEAT_RULE") != nullptr;      // VIBE_NO_SEAT_RULE=1: a seated build keeps its own hip height and the drawn scale about the model's origin (as before 2026-12-08, to compare)
        if (kNoSeat) seat = 0.0f;
        BuildFitIn fit{ { a.hand_pin(0), a.hand_pin(1) }, seat, world ? world->drawn : 1.0f, build_fit::Wrap{ a.support_wrap(), a.weapon.wrap_share, a.support_wrap_weight() } };
        // (the collarbones never under the pose's own less kMaxDrop - anim/shoulder_girdle.h; the animator's floor, so build_fit adds no drop of its own)
        for (int s = 0; s < 2; ++s) fit.clav_e0[s] = a.debug().clav_e0[s];
        fit.clav_drop = a.tuning.clav_drop_max;
        // (the elbows where the forearms line up with a rifle's hands, on this body's own arms - build_fit.h inline_elbow)
        for (int s = 0; s < 2; ++s) { fit.inl[s] = a.arm_inline(s); fit.inl_top[s] = a.arm_inline_top(s); }
        t_build_fit = &fit;
        *palette = body_push_pose(keep, build);
        limb_guard_pending_ = nullptr;
        if (limb_guard_) limb_guard_->key = nullptr;
        t_build_fit = nullptr;
        skin_ms_ += float(now_ms() - t1);
    }
}

// The local player's body for this frame. Called once the frame's camera is known (the body
// rides on the interpolated camera, like the flashlight).
void VulkanEngine::update_player_body(float dt) {
    body_drawn_ = false;
    anim_ms_ = skin_ms_ = 0.0f;
    body_palette_used_ = 0;                // (first of the frame's three: this, mp_pose_avatars, corpses_update)
    body_palette_prev_ = body_palette_;
    body_palette_ = -1;
    body_cam_bob_ = glm::vec4(0.0f);                  // (the first-person camera bob: set below when the body is posed on foot)
    for (int& c : anim_lod_count_) c = 0;
    // The cosmetic reload runs out by itself; firing ends it at once (combat.cpp).
    if (body_reload_left_ > 0.0f) body_reload_left_ = std::max(0.0f, body_reload_left_ - glm::clamp(dt, 0.0f, 0.1f));
    if (!gun_in_hand()) body_reload_left_ = 0.0f;
    // (the MetaHumans: who the NPC world shows as one, and the player's own body - settings people_mh, player_mh;
    //  VIBE_MH=<0|1|2> and VIBE_PLAYER_MH=<0|1|2> for test pictures)
    {
        static const int kMh = std::getenv("VIBE_MH") ? std::atoi(std::getenv("VIBE_MH")) : -1;            // VIBE_MH=<0 none, 1 most, 2 all but uniforms>: MetaHuman people (settings people_mh)
        static const int kPmh = std::getenv("VIBE_PLAYER_MH") ? std::atoi(std::getenv("VIBE_PLAYER_MH")) : -1;   // VIBE_PLAYER_MH=<0 the soldier, 1 the MetaHuman man, 2 the woman>: the player's body (settings player_mh)
        g_mh_mode = kMh >= 0 ? kMh : game_.people_mh;
        player_build_ = player_mh_build(kPmh >= 0 ? kPmh : game_.player_mh);
    }
    // A STORY SCENE'S SEAT (story/story.cpp, actor kind `player`: Ritler in the bus): his own body seated where the scene
    // puts it - not where the camera is (the player is carried with the scene's camera) - and drawn from outside.
    PlayerSeat story_seat;
    const bool story_sit = story_player_seat(story_seat);
    if (body_bones_.empty() || !body_animator_ || (!game_.player_body && !tps_active() && !story_sit)) return;
    CPU_SCOPE("player body");
    dt = glm::clamp(dt, 0.0f, 0.05f);

    // ---- where the body stands ----
    float yaw = player_.yaw, pitch = player_.pitch;
    float tps_aim_yaw = 0.0f;                          // (third person: the aim's yaw from the hips - the chest twists to it)
    const bool tps = tps_body_frame(yaw, pitch, tps_aim_yaw);       // third person: the body faces and aims its own way (tps.cpp)
    if (story_sit) { yaw = story_seat.seat_yaw; pitch = 0.0f; tps_aim_yaw = 0.0f; }
    // IN A TALK THE BODY LOOKS AT WHO IT TALKS TO (2026-12-09, the owner: "our player's posture when talking to an NPC ...
    // He looks a bit down now"). The cause: seen from outside the body aims where the CAMERA's crosshair lies
    // (tps_body_frame: aim_smooth - the third-person camera's ray), and in a talk the camera is the film's: over a
    // shoulder, on her hands, on the counter. The trunk bent forward and the head went down after whatever the shot
    // framed. In a talk the aim is the player's own view instead - talk.cpp turns that to her head - eased in and out
    // with the talk; `talk_w` is also how tall he stands (anim/posture.h upright_turns, below).
    // VIBE_NO_TALK_PRESENCE=1: as before (to compare).
    static float talk_w = 0.0f;
    {
        static const bool kNoTall = std::getenv("VIBE_NO_TALK_PRESENCE") != nullptr;      // VIBE_NO_TALK_PRESENCE=1: in a talk the player's body aims after the film camera and stands as the idle take has him (as before 2026-12-09, to compare)
        talk_w += ((talk_active() && !kNoTall ? 1.0f : 0.0f) - talk_w) * (1.0f - std::exp(-glm::clamp(dt, 0.0f, 0.05f) / 0.35f));
        if (talk_w < 1e-3f) talk_w = 0.0f;
        if (tps && talk_w > 0.0f) {
            pitch = glm::mix(pitch, glm::clamp(player_.pitch, -0.35f, 0.35f), talk_w);
            tps_aim_yaw = glm::mix(tps_aim_yaw, glm::clamp(float(std::remainder(player_.yaw - yaw, 6.2831853f)), -1.0f, 1.0f), talk_w);
        }
    }
    const glm::vec3 fwd(std::sin(yaw), 0.0f, -std::cos(yaw)), right(std::cos(yaw), 0.0f, std::sin(yaw));
    // (the keys move the player along the VIEW, whichever way the body faces)
    const glm::vec3 view_fwd(std::sin(player_.yaw), 0.0f, -std::cos(player_.yaw)), view_right(std::cos(player_.yaw), 0.0f, std::sin(player_.yaw));
    const float eye_h = game::Player::kHalfExtents.y + player_.eye_offset_y();
    const float crouch = glm::clamp(player_.crouch_factor, 0.0f, 1.0f);
    const float look_down = glm::smoothstep(0.15f, 1.25f, -pitch);
    // The eye sits in front of the neck; further when looking down, so the view is never inside the chest.
    static const float kBack0 = env_float("VIBE_BODY_BACK", 0.11f);
    // (looking down, the bottom of the view looks back past straight down: the body stays behind that)
    static const float kBackDown = env_float("VIBE_BODY_BACK_DOWN", 0.30f);
    // FIRST PERSON, THE SHOULDERS CLOSER UNDER THE EYE (2026-12-10, agent "grip4"; the owner: "fix the grip and sleeve" - the
    // support forearm came up from just under the camera, its sleeve's end filling the lower left and hiding the hand).
    // 11 cm put the shoulders so far behind the eye that the support arm, reaching the fore-end 50 cm out, was nearly
    // straight and ran from behind the camera to the hand, seen end-on. 4 cm (looking level; back to 11 as the look goes
    // down, where the chest would come into view) bends it: the elbow drops below the picture and the forearm rises into it
    // from the lower edge at an angle (the [fpview] test). The body's own eyes are not where the camera is anyway - it
    // has no head in its own view. VIBE_BODY_BACK_FP=<m>: another (0.11: as before).
    static const float kBackFp = env_float("VIBE_BODY_BACK_FP", 0.04f);      // VIBE_BODY_BACK_FP=<m>: in first person, looking level, the eye this far in front of the body (0.04; 0.11 as before 2026-12-10)
    const float back = (tps ? kBack0 : glm::mix(kBackFp, kBack0, look_down)) + kBackDown * look_down + 0.25f * crouch;
    const glm::vec3 eye = player_eye_drawn_;              // (the camera's eye in first person; in third person the camera is behind)
    // (seated in a story scene: the root where game/seat_choice.h seated_root has it - 0.30 m before the seat, on the floor under it)
    glm::vec3 feet = story_sit ? glm::vec3(story_seat.seat_pos.x, story_seat.seat_pos.y - 0.44f, story_seat.seat_pos.z) + fwd * 0.30f
                               : eye - glm::vec3(0.0f, eye_h, 0.0f) - fwd * back;
    // THE HUMAN PACE AND SOFT SYNC (2026-12-12, agent "gait2"; anim/pace_sync.h, docs/animation/lafan.md "Motion"): third
    // person on foot the drawn body starts, stops and turns at a person's pace and its root follows the capsule within
    // 15 cm, instead of being pinned to a capsule that reaches 4 m/s in a tenth of a second. Settings tps_pace* - OFF by
    // default: measured worse on the LaFAN1 database (more slide and pops in strafes, aimed walks, turns about).
    static anim::PaceSync pace;
    static float view_rate = 0.0f, last_view = 0.0f;
    view_rate += (glm::clamp(float(std::remainder(player_.yaw - last_view, 6.2831853f)) / std::max(dt, 1e-4f), -12.0f, 12.0f) - view_rate) * (1.0f - std::exp(-dt * 10.0f));
    last_view = player_.yaw;
    glm::vec3 pace_wish(0.0f);
    {
        glm::vec3 w(0.0f);
        if (last_pin_.fwd) w += view_fwd;
        if (last_pin_.back) w -= view_fwd;
        if (last_pin_.right) w += view_right;
        if (last_pin_.left) w -= view_right;
        if (last_pin_.ax != 0.0f || last_pin_.ay != 0.0f) w = view_fwd * last_pin_.ay + view_right * last_pin_.ax;
        if (glm::dot(w, w) > 1e-6f && state_ == State::Playing && !fly_mode_)
            pace_wish = glm::normalize(w) * game::kPlayerMove.max_walk_speed * game::pace_mult(last_pin_.sprint, last_pin_.crawl, last_pin_.aiming)
                      * std::min(glm::length(w), 1.0f) * (1.0f - 0.55f * glm::clamp(last_pin_.wade, 0.0f, 1.0f));
    }
    const bool pace_on = tps && game_.tps_pace && !story_sit && player_.on_ground && !player_swimming_ && !fly_mode_ && !player_.vault.active &&
                         !player_seat().active && jeep_ride_ < 0 && !jeep_driving() && !sleep_busy() && std::getenv("VIBE_BODY_WALK") == nullptr;
    {
        anim::PaceParams pp;
        pp.start_time = game_.tps_pace_start; pp.stop_time = game_.tps_pace_stop; pp.turn_rate = game_.tps_pace_turn;
        const glm::vec2 drawn = pace.update(glm::vec2(feet.x, feet.z), glm::vec2(player_.velocity.x, player_.velocity.z), glm::vec2(pace_wish.x, pace_wish.z), pp, dt, pace_on);
        if (!story_sit) { feet.x = drawn.x; feet.z = drawn.y; }
    }
    // Model space: +X right, +Y up, -Z forward, in the model's units: the player's soldier is drawn
    // kBodyScale of the model's size (its eyes at the camera's height - net_anim.h player_body_frame),
    // so the eye is at (0, eye_h, -back) / S there.
    const float S = game::Player::kBodyScale;
    body_model_ = net::player_body_frame(glm::mat4(glm::vec4(right, 0.0f), glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(-fwd, 0.0f), glm::vec4(feet, 1.0f)));
    auto to_model = [&](glm::vec3 world) {
        const glm::vec3 d = world - feet;
        return glm::vec3(glm::dot(d, right), d.y, -glm::dot(d, fwd)) / S;
    };
    auto dir_to_model = [&](glm::vec3 d) { return glm::vec3(glm::dot(d, right), d.y, -glm::dot(d, fwd)); };

    // ---- what the controller says ----
    // Test hooks: VIBE_BODY_WALK=<m/s> moves the body as if walking forward at that speed,
    // VIBE_BODY_STRAFE=<m/s> adds a sideways speed (to the right), VIBE_BODY_AIR=<m/s> holds it
    // in the air rising at that speed, VIBE_BODY_FIRE=<shots/s> fires, VIBE_BODY_RELOAD=1 reloads
    // in a loop.
    // (VIBE_BODY_WALKBACK=<m/s>: backward at that speed)
    static const float kWalkBack = env_float("VIBE_BODY_WALKBACK", 0.0f);
    static const float kWalk = kWalkBack > 0.0f ? 0.0f : env_float("VIBE_BODY_WALK", -1.0f), kStrafe = env_float("VIBE_BODY_STRAFE", 0.0f);
    static const float kAir = env_float("VIBE_BODY_AIR", 1e9f), kFire = env_float("VIBE_BODY_FIRE", 0.0f);
    static const bool kReload = std::getenv("VIBE_BODY_RELOAD") != nullptr;
    const bool hooked = kWalk >= 0.0f || kAir < 1e8f;
    anim::CharacterAnimationInput in;
    in.dt = dt;
    in.position = feet;
    in.velocity = player_.velocity;
    in.facing_yaw = yaw;
    in.aim_pitch = pitch;
    in.aim_yaw = tps_aim_yaw;
    if (glm::vec3 ap; tps && tps_aim_target(ap)) { in.has_aim_point = true; in.aim_point = to_model(ap); }   // (the rifle's line through what the crosshair is on)
    else if (!tps) {
        // (first person, 2026-12-10: the bore converges on what the crosshair is on - the view ray's first hit, at least 4 m out:
        //  CharacterAnimator::arms "ON THE AIM POINT"; VIBE_NO_FP_CONVERGE=1: parallel to the view, as before)
        static const bool kNoConverge = std::getenv("VIBE_NO_FP_CONVERGE") != nullptr;      // VIBE_NO_FP_CONVERGE=1: the weapon in the player's own view is held parallel to the view (as before 2026-12-10), its bore not through the crosshair's point
        if (!kNoConverge) {
            const float cp = std::cos(pitch);
            const glm::vec3 look(std::sin(yaw) * cp, std::sin(pitch), -std::cos(yaw) * cp);
            const glm::vec3 p = view_aim_point(eye, look);
            in.has_aim_point = true;
            in.aim_point = to_model(eye + look * std::max(glm::dot(p - eye, look), 4.0f));
        }
    }
    in.aim_point_always = false;            // (third person at the low ready: the rifle points at the crosshair only when fired from the hip - the animator's `level`)
    in.sight_aim = tps;                     // (aiming: the shouldered pose - butt in the shoulder, the eye behind the sight)
    in.grounded = player_.on_ground && !player_swimming_;
    in.swimming = player_swimming_;
    in.wants_jump = last_pin_.jump;
    in.crouch = crouch;
    in.eye_local = glm::vec3(0.0f, eye_h, -back) / S;
    in.first_person = std::getenv("VIBE_BODY_FRONT") == nullptr && !tps && !story_sit;      // (looked at from outside by the test hook or in third person: as others see it)
    if (story_sit) { in.velocity = glm::vec3(0.0f); in.grounded = true; in.swimming = false; in.has_aim_point = false; }
    // (a story scene's `gaze`: his head held turned - out of the bus's window - by the animator's held look, 2026-12-11 "uniform")
    if (float gy = 0.0f, gp = 0.0f, gw = 0.0f; story_sit && story_player_look(gy, gp, gw)) {
        in.head_look_w = gw; in.head_look_yaw = glm::radians(gy); in.head_look_pitch = glm::radians(gp);
    }
    {
        glm::vec3 wish(0.0f);
        if (last_pin_.fwd) wish += view_fwd;
        if (last_pin_.back) wish -= view_fwd;
        if (last_pin_.right) wish += view_right;
        if (last_pin_.left) wish -= view_right;
        if (glm::dot(wish, wish) > 1e-6f && state_ == State::Playing && !fly_mode_) {
            const float mult = game::pace_mult(last_pin_.sprint, last_pin_.crawl, last_pin_.aiming) * (1.0f - 0.55f * glm::clamp(last_pin_.wade, 0.0f, 1.0f));
            in.desired_velocity = glm::normalize(wish) * game::kPlayerMove.max_walk_speed * mult;
        }
    }
    if (pace_on) {      // (the drawn root's own velocity and the human pace: anim/pace_sync.h, above)
        in.velocity = glm::vec3(pace.drawn_vel.x, player_.velocity.y, pace.drawn_vel.y);
        in.pace = true;
        in.pace_vel = glm::vec3(pace.vel.x, 0.0f, pace.vel.y);
        in.pace_acc = glm::vec3(pace.acc.x, 0.0f, pace.acc.y);
        in.pace_start_time = game_.tps_pace_start; in.pace_stop_time = game_.tps_pace_stop; in.pace_turn_rate = game_.tps_pace_turn;
    }
    // (third person, not aiming: the body turns to its travel - tps.cpp; the prediction turns it so, and the wish with the view)
    in.face_travel = tps && !tps_faces_view();
    in.view_yaw_rate = view_rate;
    if (hooked) {
        in.velocity = (kWalk >= 0.0f ? fwd * (kWalk - kWalkBack) + right * kStrafe : glm::vec3(0.0f)) + glm::vec3(0.0f, kAir < 1e8f ? kAir : 0.0f, 0.0f);
        in.desired_velocity = glm::vec3(in.velocity.x, 0.0f, in.velocity.z);
        in.grounded = kAir > 1e8f;
        in.swimming = false;
    }
    if (kFire > 0.0f) body_shot_seq_ = uint32_t(glfwGetTime() * double(kFire));
    if (kReload && body_reload_left_ <= 0.0f && std::fmod(glfwGetTime(), 3.0) < 0.1) { ++body_reload_seq_; body_reload_left_ = body_animator_->weapon.reload_time; }
    in.held = flashlight_on_ ? anim::HeldItem::Torch : holstered_ ? anim::HeldItem::None : (weapon_ == 1 ? anim::HeldItem::Tablet : anim::HeldItem::Rifle);
    if (flashlight_on_) {
        in.torch_pos = to_model(flash_pos_);
        in.torch_fwd = dir_to_model(flash_fwd_);
        in.torch_right = dir_to_model(flash_right_);
    }
    in.shot_seq = body_shot_seq_;
    in.reload_seq = body_reload_seq_;
    in.aiming = body_aim_;
    // VIBE_BODY_CARRY=1 (with VIBE_BODY_FRONT): the rifle carried low, as somebody else running with it is seen (net_anim.h)
    if (static const bool kCarry = std::getenv("VIBE_BODY_CARRY") != nullptr; kCarry) { in.carry = 1.0f; in.aiming = false; }
    {   // (VIBE_TEST_RAGDOLL: the 23 frames before it the body buckles, as a killed player's does)
        static const int kRagAt = int(env_float("VIBE_TEST_RAGDOLL", -1.0f));
        const int to_go = kRagAt - int(frame_number_);
        if (kRagAt >= 0 && to_go >= 0 && to_go < 23) { in.dying = 1.0f - float(to_go) / 23.0f; in.hit_dir = dir_to_model(fwd); in.first_person = false; }
    }
    in.hit_seq = body_hit_seq_;
    in.hit_dir = dir_to_model(body_hit_dir_);
    in.reloading = body_reload_left_ > 0.0f;
    in.presence = talk_w;      // (standing tall in a talk: anim/posture.h upright_turns - the back straight, the chest open, the chin level)
    // (and his eyes on who he talks to: the head goes to the view's line - talk.cpp keeps that on her head - and stays
    //  there, instead of the idle's looking about, at the ground now and then: CharacterAnimator look_layer, weight 4)
    if (talk_w > 0.5f && tps) {
        in.has_look_at = true;
        in.look_at = to_model(player_.eye_position() + player_.forward() * 1.6f);
        in.look_weight = 4.0f; in.look_id = 4243u;
    }
    // HE SPEAKS (2026-12-10, agent "brows"; the owner: the player says his lines now and his body stood still while his
    // voice was heard): calm speaking body language while his line plays - anim/speak_body.h: a nod with each stressed
    // syllable, a slight tilt of the head for the line, and one move a line: the talking hand, low and slow (the calm
    // talk's own pace, in and out: engine/talk_calm.h), or a shift of the weight. From the talk's two numbers
    // (talk_player_speaking: is he speaking, his stress now). Every body: the soldier and the MetaHumans are posed by the
    // same animator. The soldier in kit has no face shapes, so his JAW goes with the same stress (the animator's jaw
    // joint; a MetaHuman's mouth is its face shapes' - people/talk.cpp). VIBE_NO_SPEAK_BODY=1: none of it.
    {
        static const bool kNoSpeak = std::getenv("VIBE_NO_SPEAK_BODY") != nullptr;      // VIBE_NO_SPEAK_BODY=1: the player's body does not move with his line in a talk (no nods, tilt, talking hand, soldier's jaw - as before 2026-12-10)
        static anim::speak::State speak;
        float energy = 0.0f;
        const bool speaking = !kNoSpeak && tps && talk_player_speaking(&energy);
        const anim::speak::Out so = anim::speak::update(speak, dt, speaking, energy, talkcalm::kLineGestureAt, talkcalm::kMinGap);
        in.head_nod = so.nod; in.head_tilt = so.tilt;
        if (so.move != anim::speak::kNone && !kNoSpeak) {
            const talkcalm::GestureStyle gs = talkcalm::line_gesture(talkcalm::kTalk);
            in.gesture = so.move == anim::speak::kHand ? anim::Gesture::Talk : anim::Gesture::Shift;
            in.gesture_seq = 0x5EA0000u + so.seq;
            in.gesture_amp = 1.2f * gs.amp;      // (0.54 of the way: the hand in front of the stomach - at 0.36 it stayed under a counter's edge in the talk's shot) in.gesture_rate = gs.rate; in.gesture_blend = gs.blend;
        }
        if (speaking && player_build_ < kBuildMh) in.face_jaw = std::max(in.face_jaw, 0.03f + 0.30f * energy);      // (0.33 rad at full stress: a MakeHuman talker's 0.38 x jawOpen, npc_world.cpp)
        if (static const bool kLog = std::getenv("VIBE_LOG_SPEAK_BODY") != nullptr; kLog && speaking && frame_number_ % 6u == 0u)      // VIBE_LOG_SPEAK_BODY=1: while the player says a line in a talk, every 6 frames his stress, the nod and tilt (degrees), the move asked for and the animator's gesture
            log::infof("[speak] energy %.2f nod %.1f tilt %.1f deg, move %d seq %u; gesture %d (w %.2f), jaw %.2f", double(energy), double(glm::degrees(so.nod)), double(glm::degrees(so.tilt)), so.move, so.seq,
                       int(body_animator_->gesture()), double(body_animator_->gesture_weight()), double(body_animator_->jaw()));
        if (static const char* kShots = std::getenv("VIBE_TEST_SPEAK_SHOTS"); kShots && speaking && pending_screenshot_path_.empty() && frame_number_ % 9u == 0u) {      // VIBE_TEST_SPEAK_SHOTS=<tag>: while the player says a line in a talk, a picture every 9 frames - build/trshot/<tag>_speak_NN.png (60 at most)
            static int shot_n = 0;
            if (shot_n < 60) { char b[200]; std::snprintf(b, sizeof(b), "build/trshot/%s_speak_%02d.png", kShots, ++shot_n); pending_screenshot_path_ = b; pending_shot_ui_ = true; }
        }
    }
    // A respawn or a jump to another place: nothing remembered in world space survives it.
    static glm::vec3 last_feet(1e9f);
    in.teleported = glm::length(feet - last_feet) > 6.0f + 2.0f * glm::length(player_.velocity) * dt;
    last_feet = feet;

    // Aiming brings the held gun's sight onto the crosshair: each model's sight sits elsewhere.
    // (VIBE_ADS="x,y,z": where the aimed weapon goes in the player's own view, metres from its usual place)
    // The support hand goes under THIS gun's fore-end, the bore and the sight are this gun's (measured from the model:
    // props.cpp); third person: the low ready, hip fire and recoil seen from outside - one place for every body (tps.cpp held_weapon_def).
    held_weapon_def(body_animator_->weapon, weapon_ == 2, tps);
    if (static const char* e = std::getenv("VIBE_ADS"); e) {
        glm::vec3 v = body_animator_->weapon.ads_shift_fp;
        if (std::sscanf(e, "%f,%f,%f", &v.x, &v.y, &v.z) == 3) body_animator_->weapon.ads_shift_fp = v;
    }
    // (VIBE_READY="x,y,z": where the weapon is held when NOT aiming, in the player's own view - right, up, towards the eye)
    if (static const char* e = std::getenv("VIBE_READY"); e) {
        glm::vec3 v = body_animator_->weapon.ready_shift_fp;
        if (std::sscanf(e, "%f,%f,%f", &v.x, &v.y, &v.z) == 3) body_animator_->weapon.ready_shift_fp = v;
    }
    // At the wheel: the body sits in the car's seat, its hands on the steering wheel (jeep.cpp).
    body_seated_ = false;
    // Getting into or out of a car: the body as the plan has it (car_entry.cpp); the eye is in its head
    const bool entering = car_entry_pose(0, in, body_model_);
    if (entering) body_seated_ = in.seated;
    anim::CharacterAnimationInput::SeatExtras seat_more;
    // (beside another player's driver: in that seat, leaning out of the window while aiming - car_entry.cpp ride_seat_pose)
    if (glm::mat4 hip; !entering && (jeep_driver(hip, in.seat_hand_l, in.seat_hand_r, in.seat_legs, &seat_more) ||
                                     (jeep_ride_ >= 0 && ride_seat_pose(jeep_ride_, ride_lean_, ride_aim_yaw_, ride_aim_pitch_, hip, in.seat_hand_l, in.seat_hand_r, in.seat_legs, &seat_more)))) {
        const anim::IAnimationRuntime& art = *anim_set_.runtime;
        const int hj = art.rig()[anim::Role::Hips];
        const glm::vec3 rest = hj >= 0 ? art.skeleton().rest_pos[size_t(hj)] : glm::vec3(0.0f, 0.95f, 0.0f);
        body_model_ = net::player_body_frame(hip) * glm::translate(glm::mat4(1.0f), -rest);      // (the hips on the seat, the smaller body about them)
        const glm::mat4 inv = glm::inverse(body_model_);
        in.take_seat(seat_more, inv);                    // (the wheel's frame, the feet's places, the backrest: this car's own)
        in.seat_hand_l = glm::vec3(inv * glm::vec4(in.seat_hand_l, 1.0f));
        in.seat_hand_r = glm::vec3(inv * glm::vec4(in.seat_hand_r, 1.0f));
        in.seated = true;
        in.first_person = false;
        in.teleported = false;
        in.dying = 0.0f;
        body_seated_ = true;
    }
    if (!entering && jeep_ride_ >= 0 && in.seated && !jeep_driving()) {      // (leaning out: the lean's clips over the upper body - car_entry.cpp)
        static float last = 0.0f;
        ride_lean_layer(jeep_ride_, ride_lean_, ride_lean_ >= last, in);
        last = ride_lean_;
    }
    // In a bed (player/sleep.cpp): standing still with empty hands, the body laid on the mattress after the pose.
    const bool lying = !entering && !body_seated_ && sleep_busy();
    if (lying) { in.velocity = in.desired_velocity = glm::vec3(0.0f); in.held = anim::HeldItem::None; in.aiming = false; in.grounded = true; in.first_person = false; }
    // ON A SEAT (state/player_seat.h, player/seat_body.h): sitting down, seated, lying, getting up - the NPC world's seated
    // paths, with or without MotionBricks (which then has the approach and the sitting down: mbricks_player::drives_seat)
    const PlayerSeat& pseat = story_sit ? story_seat : player_seat();
    static seat_body::Loop seat_loop;
    seat_body::Result seat_r;
    if (pseat.active && !entering && !body_seated_ && !lying) {
        const anim::IAnimationRuntime& srt = *anim_set_.runtime;
        const int shj = srt.rig()[anim::Role::Hips];
        const glm::vec3 hips_rest = shj >= 0 ? srt.skeleton().rest_pos[size_t(shj)] : glm::vec3(0.0f, 0.95f, 0.0f);
        seat_r = seat_body::apply(pseat, srt, hips_rest, seat_loop, dt, mbricks_player::drives_seat(pseat, player_build_ >= kBuildMh), body_model_, in);
        if (seat_r.posed) { in.held = anim::HeldItem::None; in.aiming = false; in.first_person = false; in.teleported = false; }
    }
    {
        // THE LIMB GUARD (people/limb_guard.cpp) on the body seen from outside - third person, at a wheel or beside the
        // driver - not on the own arms in first person (they are the view's): the car's seat, door and wheel around it
        anim::limb::World lw;
        lw.weight = in.first_person ? 0.0f : limb_guard_ ? 1.0f : 0.0f;
        if (in.held != anim::HeldItem::None && !in.seated) lw.skip_arms = 3;      // (the hands on the rifle, the tablet, the torch)
        if (lw.weight > 0.0f && body_seated_ && !entering) {
            lw.free_feet = true;
            glm::mat4 hip; glm::vec3 hl, hr; float legs = 0.0f;
            anim::SeatExtras more;
            const JeepState* car = jeep_ride_ >= 0 ? (size_t(jeep_ride_) < jeep_all_.size() ? jeep_all_[size_t(jeep_ride_)] : nullptr) : jeep_;
            const bool seat = jeep_ride_ >= 0 ? jeep_passenger_seat(jeep_ride_, hip, hl, hr, legs, &more) : jeep_driver(hip, hl, hr, legs, &more);
            if (car && seat) {
                const float side = glm::dot(glm::vec3(hip[3]) - glm::vec3(car->st.body[3]), glm::vec3(hip[0])) >= 0.0f ? 1.0f : -1.0f;
                limbworld::car_seat(lw, limbworld::Into{ glm::inverse(body_model_) }, hip, side, &more);
            }
            if (jeep_ride_ >= 0 && ride_lean_ > 0.01f) lw.skip_arms = 3;      // (leaning out of the window: the arms on the gun)
        }
        if (lw.weight > 0.0f) seat_body::guard(seat_r, pseat, body_model_, lw);      // (lying on a sunbed or a towel: the bed under him)
        in.body_rest = people_ ? people_->rest_of(player_build_) : std::span<const glm::vec3>();      // (the gun is held by THIS body's arms: character_animator.cpp arms)
        in.stow = weapon_lowered_ || talk_active();      // (the weapon down at the side: vk_engine.h set_weapon_lowered; in a talk by itself)
        // MOTIONBRICKS (player/mbricks_player.h): the player's MetaHuman body on foot gets the model's pose under every
        // layer (motion matching keeps running under it and has the body whenever the model has nothing ready)
        {
            mbricks_player::Want mw;
            mw.body_ok = player_build_ >= kBuildMh;
            mw.mode = game_.player_mbricks;      // (settings player_mbricks: anim/mbricks_policy.h)
            mw.on_foot = in.grounded && !in.swimming && !in.seated && in.action_clip < 0 && !entering && !lying && in.dying <= 0.0f && !fly_mode_ && !hooked;
            if (pseat.active) { mw.seat.active = true; mw.seat.kind = pseat.kind; mw.seat.pos = pseat.seat_pos; mw.seat.yaw = pseat.seat_yaw; mw.seat.leaving = pseat.leaving; }
            else if (!mbricks_player::test_seat(mw.seat, feet, yaw, frame_number_)) mw.seat = {};      // (the VIBE_TEST_MBRICKS script's own seat)
            // a vault (game/vault.h; its path is the body's centre - the drawn feet stand where the path put them less its lift)
            const game::VaultPlan& vp = player_.vault;
            mw.vaulting = vp.active && !in.swimming && !in.seated && !entering && !lying && in.dying <= 0.0f && !fly_mode_ && !hooked;
            if (mw.vaulting) {
                const glm::vec3 moved = game::vault_center(vp, vp.t) - vp.from;
                mw.vault = anim::mbricks::VaultIn{ true, vp.seq, feet - moved, vp.dir, vp.near_d, vp.far_d, vp.top, vp.speed, vp.t };
            }
            // in the air (a jump, a fall): where and how fast it will land (the ground there, by the controller's gravity)
            if (!in.grounded && !in.swimming && !vp.active && !in.seated && !entering && !fly_mode_ && !hooked) {
                const float g = std::max(1.0f, game_.gravity), vy = player_.velocity.y;
                float tc = anim::time_to_contact(feet.y - anim_ground_height(feet.x, feet.z, feet.y), vy, g);
                if (tc < 5.0f) {
                    glm::vec3 at = feet + glm::vec3(player_.velocity.x, 0.0f, player_.velocity.z) * tc;
                    const float ga = anim_ground_height(at.x, at.z, feet.y);
                    tc = anim::time_to_contact(feet.y - ga, vy, g);          // (once more, with the ground where it lands)
                    if (tc < 5.0f) {
                        at = feet + glm::vec3(player_.velocity.x, 0.0f, player_.velocity.z) * tc;
                        at.y = ga;
                        mw.air = anim::mbricks::Air{ true, tc, at, glm::vec3(player_.velocity.x, vy - g * tc, player_.velocity.z) };
                    }
                }
            }
            // the ground under a target (stairs, slopes): what a foot there stands on, up to reach_up over the feet
            struct GroundAt { const VulkanEngine* e; float feet_y; };
            static GroundAt ga_user;
            ga_user = GroundAt{ this, feet.y };
            mw.ground = [](void* u, float x, float z, float reach_up) {
                const GroundAt* p = static_cast<const GroundAt*>(u);
                return p->e->anim_ground_height(x, z, p->feet_y + reach_up - 0.6f);      // (it takes a box up to 0.6 m over feet_y as a floor)
            };
            mw.ground_user = &ga_user;
            in.base_override = mbricks_player::tick(anim_set_, in, *body_animator_, body_model_, mw, frame_number_);
        }
        PoseJob job{ body_animator_.get(), &in, S };
        pose_update_all(&job, 1);
        // (SWAY - people/sway_people.cpp: the player's own loose cloth and long hair, on a MetaHuman body that has any)
        SwayCtx sway_c;
        if (sway_ctx(0xFFFFFFF0u, player_build_, 0, 0, body_model_, in.dt, true, sway_c)) sway_pending_ = &sway_c;
        t_own_view = in.first_person && !in.seated;
        t_player_body = true;
        pose_finish(*body_animator_, in, &body_palette_, nullptr, player_build_, &lw);
        mbricks_player::after_pose(anim_set_, *body_animator_, body_model_, in.desired_velocity, frame_number_);      // (VIBE_LOG_MBRICKS_HIPS)
        t_player_body = false;
        t_own_view = false;
        sway_pending_ = nullptr;
    }
    if (seat_r.posed) {      // (the seated eye follows the posed head: seat.cpp - first person draws the body then)
        const anim::IAnimationRuntime& srt = *anim_set_.runtime;
        const int le = srt.skeleton().find("LeftEye"), re = srt.skeleton().find("RightEye"), hd = srt.rig()[anim::Role::Head];
        const auto m = body_animator_->model();
        const glm::vec3 pm = le >= 0 && re >= 0 ? 0.5f * (glm::vec3(m[size_t(le)][3]) + glm::vec3(m[size_t(re)][3])) : hd >= 0 ? glm::vec3(m[size_t(hd)][3]) + glm::vec3(0.0f, 0.08f, -0.08f) : glm::vec3(0.0f, 1.6f, 0.0f);
        seat_pose_eye(glm::vec3(body_model_ * glm::vec4(pm, 1.0f)));
    }
    if (entering) car_entry_after_pose(*body_animator_, body_model_);
    if (lying) sleep_body(body_model_);
    // (the animator's are in the model's units: in metres for the smaller body)
    body_weapon_offset_ = net::held_offset_scaled(body_animator_->weapon_offset());
    // The first-person camera bob from the feet's plants (CharacterAnimator::fp_camera_bob; world_render.cpp)
    if (in.first_person && !in.seated && !entering && !in.swimming) {
        const glm::vec4 b = body_animator_->fp_camera_bob();
        body_cam_bob_ = glm::vec4(glm::vec3(b) * S, b.w);
    }

    body_fire_offset_ = net::held_offset_scaled(body_animator_->weapon_fire_offset());
    tps_after_pose(eye, yaw + tps_aim_yaw, pitch);        // (third person: the body is drawn whole, as another player's; its view frame turned with the aim - tps.cpp)
    animlab_after_pose();                                // (the animation lab's gait numbers: player/animlab.cpp)
    if (static const bool kLogGrip = std::getenv("VIBE_LOG_GRIP") != nullptr; kLogGrip && frame_number_ % 250 == 0) grip_log();      // VIBE_LOG_GRIP=1: the held hands' fingers (as the animator made them and as drawn) and the held weapon's bore against the crosshair's point, every 250 frames

    // Test hooks: VIBE_BODY_FRONT=<m> stands the body that far in front of the camera (turned
    // by VIBE_BODY_TURN degrees) to look at the pose from outside; VIBE_BODY_REST=1 shows the
    // rest pose; VIBE_BODY_DEBUG=1 logs what the animator is doing once a second.
    static const float kFront = env_float("VIBE_BODY_FRONT", 0.0f), kTurn = glm::radians(env_float("VIBE_BODY_TURN", 180.0f));
    static const bool kRest = std::getenv("VIBE_BODY_REST") != nullptr, kDebug = std::getenv("VIBE_BODY_DEBUG") != nullptr;
    body_front_ = kFront > 0.0f;
    if (kFront > 0.0f) {
        const glm::mat4 T = glm::translate(glm::mat4(1.0f), glm::vec3(eye.x, eye.y - eye_h, eye.z) + fwd * kFront);
        body_model_ = T * glm::rotate(glm::mat4(1.0f), kTurn - yaw, glm::vec3(0, 1, 0));
    }
    if (kRest) {
        for (size_t i = 0; i < body_bones_.size(); ++i) { body_R_[i] = glm::mat3(1.0f); body_P_[i] = body_bones_[i].head; }
        body_palette_ = body_push_pose(nullptr, player_build_);
    }
    // VIBE_BODY_CLIP="<clip>,<clip>,..." (with VIBE_BODY_FRONT): picture strips of action clips as cooked - each clip sampled straight
    // (no blending, no feet fitted, no life layers) at VIBE_BODY_CLIP_POSES=<n> (6) even moments from its first frame to its last, each
    // held VIBE_BODY_CLIP_HOLD=<frames> (30) from frame VIBE_BODY_CLIP_FROM=<frame> (0); the clip's travel over the ground is taken
    // out (it stays on the spot, turned as the clip turns). With VIBE_SHOT_SEQ=<hold>,<clips*poses-1> and from = the --screenshot
    // frame - hold * (clips*poses-1), picture _s<k> (and the last, the --screenshot one) shows pose k (tools/anim/strips.sh).
    if (static const char* kClips = std::getenv("VIBE_BODY_CLIP"); kClips && kFront > 0.0f) {      // VIBE_BODY_CLIP="<clip>,...": the body in front shows each action clip as cooked, POSES moments each (picture strips)
        static const int kPoses = std::max(2, int(env_float("VIBE_BODY_CLIP_POSES", 6.0f)));      // VIBE_BODY_CLIP_POSES=<n>: moments shown per clip (6)
        static const int kHold = std::max(1, int(env_float("VIBE_BODY_CLIP_HOLD", 30.0f))), kFrom = int(env_float("VIBE_BODY_CLIP_FROM", 0.0f));      // VIBE_BODY_CLIP_HOLD=<frames> each moment is held (30), VIBE_BODY_CLIP_FROM=<frame> the first begins
        static std::vector<anim::ClipId> ids;
        static std::unique_ptr<anim::EvalContext> ctx;
        static int shown = -1;
        const anim::IAnimationRuntime& art = *anim_set_.runtime;
        if (!ctx) {
            ctx = art.create_context(1);
            for (const char* q = kClips; q && *q;) {
                const char* e = std::strchr(q, ',');
                const std::string n(q, e ? size_t(e - q) : std::strlen(q));
                const anim::ClipId id = art.find_clip(n);
                if (id < 0) log::warnf("[body] VIBE_BODY_CLIP: no clip '%s'", n.c_str());
                else ids.push_back(id);
                q = e ? e + 1 : nullptr;
            }
        }
        if (!ids.empty()) {
            const int k = std::clamp((int(frame_number_) - kFrom + kHold / 2) / kHold, 0, int(ids.size()) * kPoses - 1);
            const anim::ClipId id = ids[size_t(k / kPoses)];
            const float t = art.clip(id).duration * float(k % kPoses) / float(kPoses - 1);
            const size_t nj = size_t(art.skeleton().size());
            std::vector<anim::Transform> local(nj);
            std::vector<glm::mat4> model(nj);
            art.sample(*ctx, 0, id, t, local);
            local[0].t.x = local[0].t.z = 0.0f;
            art.local_to_model(*ctx, local, model);
            for (size_t i = 0; i < std::min(nj, body_bones_.size()); ++i) { body_R_[i] = glm::mat3(model[i]); body_P_[i] = glm::vec3(model[i][3]); }
            // (as the game shows it: the feet fitted - engine/build_fit.h, the hands free, no grip here - and the limb guard on, nothing around)
            static const BuildFitIn kFeet{};
            static const anim::limb::World kNothing{};
            t_build_fit = &kFeet;
            limb_guard_pending_ = std::getenv("VIBE_NO_LIMB_GUARD") ? nullptr : &kNothing;
            body_palette_ = body_push_pose(nullptr, player_build_);
            limb_guard_pending_ = nullptr;
            t_build_fit = nullptr;
            body_model_[3].y = anim_ground_height(body_model_[3].x, body_model_[3].z, body_model_[3].y);      // (on the ground where it stands, not at the camera's feet)
            if (k != shown) { shown = k; log::infof("[body] clip strip: %s pose %d/%d at %.2f s (frame %llu)", art.clip(id).name.c_str(), k % kPoses + 1, kPoses, t, (unsigned long long)frame_number_); }
        }
    }
    if (kDebug && frame_number_ % 60 == 0) {
        const anim::AnimDebug& d = body_animator_->debug();
        log::infof("[body] %s clip %s t %.2f%s  speed %.2f (anim %.2f) rate %.2f stride %.2f warp %.2f  air %s ttc %.2f  contact %d%d lock %d%d  "
                   "cost %.2f (cur %.2f)%s  searches %u switches %u  invalid %u  %.3f ms (search %.3f)",
                   d.mode, d.clip >= 0 ? anim_set_.runtime->clip(d.clip).name.c_str() : "-", d.clip_time, d.mirrored ? " mirrored" : "",
                   d.speed, d.anim_speed, d.rate, d.stride, d.warp, anim::air_phase_name(d.air_phase), std::min(d.time_to_contact, 99.0f),
                   int(d.contact[0]), int(d.contact[1]), int(d.locked[0]), int(d.locked[1]), d.match.cost, d.current_cost,
                   d.fallback ? " fallback" : "", d.searches, d.switches, d.invalid_poses, d.update_ms, d.search_ms);
    }
    {
        static uint32_t reported = 0;
        const uint32_t bad = body_animator_->debug().invalid_poses;
        if (bad != reported) { log::warnf("[body] the animator produced %u pose(s) that were not finite; the last good pose was shown", bad); reported = bad; }
    }
    // Test hook: VIBE_TEST_RAGDOLL=<frame>: at that frame the body as posed here is shot (from
    // the camera, at chest height unless VIBE_TEST_RAGDOLL_Y=<m above the feet>) and falls.
    {
        static const int kRag = int(env_float("VIBE_TEST_RAGDOLL", -1.0f));
        if (kRag >= 0 && int(frame_number_) == kRag) {
            glm::mat4 bm = body_model_;
            bm[3].y = people_ground(bm[3].x, bm[3].z);          // (standing on the ground there: what feet stand on - a car park's or a pad's paving too, not the terrain under it; 2026-12-09: on the beach car park the body began 0.46 m into the paving and lay with its legs in it)
            const glm::vec3 base = glm::vec3(bm[3]);
            const glm::vec3 hp = base + glm::vec3(0.0f, env_float("VIBE_TEST_RAGDOLL_Y", 1.25f), 0.0f);
            const glm::mat4 vi = bm * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, eye_h, -back) / S) * glm::scale(glm::mat4(1.0f), glm::vec3(1.0f / S));
            // VIBE_TEST_RAGDOLL_N=<n> (at most 6): that many bodies in a row across the view, 2.6 m apart (a fallen body must not land on its neighbour), each shot from another side (60 degrees on) - how a body falls must not hang on one lucky direction
            const int rn = std::clamp(int(env_float("VIBE_TEST_RAGDOLL_N", 1.0f)), 1, 6);
            const glm::vec3 shot = glm::normalize(hp - eye), across = glm::normalize(glm::cross(glm::vec3(shot.x, 0.0f, shot.z), glm::vec3(0.0f, 1.0f, 0.0f)));
            for (int k = 0; k < rn; ++k) {
                const glm::vec3 off = across * (2.6f * (float(k) - 0.5f * float(rn - 1)));
                glm::mat4 bk = bm, vk = vi;
                bk[3] += glm::vec4(off, 0.0f); vk[3] += glm::vec4(off, 0.0f);
                bk[3].y = people_ground(bk[3].x, bk[3].z); vk[3].y += bk[3].y - bm[3].y;
                const glm::vec3 dk = glm::vec3(glm::rotate(glm::mat4(1.0f), glm::radians(60.0f * float(k)), glm::vec3(0.0f, 1.0f, 0.0f)) * glm::vec4(shot, 0.0f));
                corpse_spawn(bk, vk, in.velocity, hp + off, dk, env_float("VIBE_TEST_RAGDOLL_POWER", 1.0f));
            }
        }
    }
    body_drawn_ = body_palette_ >= 0 && !(lying && !tps);      // (in a bed, first person: the eye is in the head - nothing of the body is drawn)
    // VIBE_SHOT_NO_BODY=1 (with VIBE_SHOT_NO_HUD): clean pictures taken on foot - the player's own
    // arms and weapon are not drawn, nor their shadow (tools/splash/capture.sh). At a car's wheel
    // the driver stays: there the hands belong to the picture.
    if (static const bool kNoBody = std::getenv("VIBE_SHOT_NO_BODY") != nullptr; kNoBody && !body_seated_) body_drawn_ = false;
    if (story_active()) {           // (a story scene: the player is carried with its camera, unseen - story/story.cpp; seated in it, he is drawn there)
        body_drawn_ = false;
        if (story_sit && body_palette_ >= 0) story_body_after_pose(yaw);
    }
}

// What the animation is doing, drawn over the game: the chosen clip and frame, the match's cost
// by feature group, the predicted path, foot contacts and locks, IK targets, phases and timings
// for the local player; levels of detail and cost for everybody. (VIBE_ANIM_DEBUG=1, or the menu.)
void VulkanEngine::anim_debug_overlay() {
    if (!anim_debug_ || !body_animator_) return;
    const anim::AnimDebug& d = body_animator_->debug();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    char line[256];
    float y = disp.y * 0.30f;
    auto text = [&](ImU32 col) {
        dl->AddText(ImVec2(19.0f, y + 1.0f), IM_COL32(0, 0, 0, 220), line);
        dl->AddText(ImVec2(18.0f, y), col, line);
        y += ImGui::GetTextLineHeight() + 2.0f;
    };
    const ImU32 white = IM_COL32(235, 235, 235, 255), dim = IM_COL32(170, 200, 255, 255), warn = IM_COL32(255, 170, 90, 255);
    std::snprintf(line, sizeof(line), "ANIM  %s  |  %s  t %.2f s%s", d.mode, d.clip >= 0 ? anim_set_.runtime->clip(d.clip).name.c_str() : "-",
                  d.clip_time, d.mirrored ? "  (mirrored)" : "");
    text(white);
    std::snprintf(line, sizeof(line), "speed %.2f m/s  root velocity of the clip %.2f  ->  rate x%.2f  stride x%.2f  leg turn %.0f deg  lean %.1f / %.1f deg",
                  d.speed, d.anim_speed, d.rate, d.stride, glm::degrees(d.warp), glm::degrees(d.lean_roll), glm::degrees(d.lean_pitch));
    text(dim);
    std::snprintf(line, sizeof(line), "match cost %.2f (staying: %.2f)%s   feet %.2f  foot vel %.2f  hips %.2f  path %.2f  facing %.2f",
                  d.match.cost, d.current_cost, d.fallback ? "  FALLBACK: path only" : "", d.match.group_cost[0], d.match.group_cost[1],
                  d.match.group_cost[2], d.match.group_cost[3], d.match.group_cost[4]);
    text(d.fallback ? warn : dim);
    std::snprintf(line, sizeof(line), "searches %u  switches %u  inertial offset %.2f   air: %s  contact in %.2f s  impact %.1f m/s  flights %u",
                  d.searches, d.switches, d.inertial_energy, anim::air_phase_name(d.air_phase), std::min(d.time_to_contact, 99.0f), d.impact, d.flights);
    text(dim);
    std::snprintf(line, sizeof(line), "feet: contact L%d R%d  locked L%d R%d  pelvis %.3f m   weapon: recoil %.2f  reload %.2f  equip %.2f",
                  int(d.contact[0]), int(d.contact[1]), int(d.locked[0]), int(d.locked[1]), d.pelvis_offset, d.recoil, d.reload, d.equip);
    text(dim);
    std::snprintf(line, sizeof(line), "this frame: animation %.3f ms (local %.3f, search %.3f)  skinning %.3f ms   characters by level 0/1/2/3: %d / %d / %d / %d",
                  anim_ms_, d.update_ms, d.search_ms, skin_ms_, anim_lod_count_[0], anim_lod_count_[1], anim_lod_count_[2], anim_lod_count_[3]);
    text(white);
    if (d.invalid_poses) { std::snprintf(line, sizeof(line), "INVALID POSES: %u", d.invalid_poses); text(warn); }
    if (net_) {
        const net::Session::Stats& ns = net_->stats();
        std::snprintf(line, sizeof(line), "net: sent %.1f kB  received %.1f kB  duplicate events dropped %u  states dropped %u",
                      double(ns.tx_bytes) / 1024.0, double(ns.rx_bytes) / 1024.0, ns.duplicate_events, ns.dropped_states);
        text(dim);
    }

    // In the world: the predicted path, foot targets (green = planted and held), hand targets, the muzzle line.
    const glm::mat4 vp = current_frame_view_.vp;
    auto project = [&](glm::vec3 w, ImVec2& out) {
        const glm::vec4 c = vp * glm::vec4(w, 1.0f);
        if (c.w < 0.05f) return false;
        out = ImVec2((c.x / c.w * 0.5f + 0.5f) * disp.x, (c.y / c.w * 0.5f + 0.5f) * disp.y);
        return true;
    };
    auto model_pt = [&](glm::vec3 m) { return glm::vec3(body_model_ * glm::vec4(m, 1.0f)); };
    ImVec2 a, b;
    glm::vec3 prev(0.0f, 0.02f, 0.0f);
    for (int h = 0; h < anim::MotionSchema::kHorizons; ++h) {
        const glm::vec3 p(d.traj.pos[h].x, 0.02f, d.traj.pos[h].y);
        if (project(model_pt(prev), a) && project(model_pt(p), b)) {
            dl->AddLine(a, b, IM_COL32(90, 200, 255, 255), 2.0f);
            dl->AddCircleFilled(b, 4.0f, IM_COL32(90, 200, 255, 255));
            ImVec2 e;
            if (project(model_pt(p + glm::vec3(d.traj.dir[h].x, 0.0f, d.traj.dir[h].y) * 0.25f), e)) dl->AddLine(b, e, IM_COL32(255, 230, 90, 255), 1.5f);
        }
        prev = p;
    }
    for (int s = 0; s < 2; ++s) {
        if (project(model_pt(d.foot_target[s]), a))
            dl->AddCircle(a, 7.0f, d.locked[s] ? IM_COL32(80, 255, 120, 255) : (d.contact[s] ? IM_COL32(255, 220, 80, 255) : IM_COL32(255, 90, 90, 255)), 12, 2.0f);
        if (project(model_pt(d.hand_target[s]), a)) dl->AddRect(ImVec2(a.x - 4.0f, a.y - 4.0f), ImVec2(a.x + 4.0f, a.y + 4.0f), IM_COL32(255, 140, 255, 255));
    }
    const glm::vec3 mz = body_animator_->muzzle_position();
    if (project(model_pt(mz), a) && project(model_pt(mz + body_animator_->muzzle_direction() * 1.5f), b)) dl->AddLine(a, b, IM_COL32(255, 80, 60, 200), 1.5f);
    // Other players: their level of detail and clip over their heads.
    for (const auto& av : mp_->avatars) {
        if (!av.id || !av.animator || !av.drawn) continue;
        const anim::AnimDebug& ad = av.animator->debug();
        if (!project(av.eye + glm::vec3(0.0f, 0.55f, 0.0f), a)) continue;
        std::snprintf(line, sizeof(line), "L%d %s %s %.2f ms", av.lod, ad.mode, ad.clip >= 0 ? anim_set_.runtime->clip(ad.clip).name.c_str() : "-", ad.update_ms);
        dl->AddText(ImVec2(a.x - ImGui::CalcTextSize(line).x * 0.5f, a.y), IM_COL32(170, 255, 200, 255), line);
    }
}

// The pose in body_R_ / body_P_ as this frame's next palette entry: per bone the 3x4 matrix that
// takes a rest-pose vertex to its posed place (model space). Returns its first row for
// pc.grass_params.y, or -1 when the palette is full (the character is then not drawn).
//
// ON A BUILD (people.h, make_people.py BUILDS; 2026-11-30): the pose is the soldier's - every
// bone turned as the animation turns it - put on the build's own joints. Each joint is carried
// by its parent as the soldier's is (the parent's turn applied to the build's own bone), plus
// whatever the pose moves it by beyond that (the hips' bob and sway over the root, a ragdoll's
// parts pulling apart a little): the same pose, the limbs their own length, the shoulders and
// hips their own width. On the soldier's joints this gives back the soldier's pose exactly.
//
// on_build: body_P_ are the build's own joints already (a ragdoll made on them: people/ragdoll.cpp) - nothing to carry.
int VulkanEngine::body_push_pose(std::vector<glm::vec4>* keep, int build, bool on_build) {
    const size_t nb = std::min<size_t>(body_bones_.size(), kSkinBones);
    // (VIBE_LOG_LYING: the elbows, wrists, hips and chest after each step, in the bed's frame - right, up, toward the feet)
    auto lylog = [&](const char* stage, const std::vector<glm::vec3>& J) {
        if (!t_lying_log) return;
        static const int kJ[6] = { body_bone("LeftForeArm"), body_bone("LeftHand"), body_bone("RightForeArm"), body_bone("RightHand"), body_bone("Hips"), body_bone("Spine2") };
        glm::vec3 q[6]{};
        for (int i = 0; i < 6; ++i) if (kJ[i] >= 0 && size_t(kJ[i]) < J.size()) q[i] = glm::vec3(*t_lying_log * glm::vec4(J[size_t(kJ[i])], 1.0f));
        log::infof("[lying]   %-9s elbowL (%.2f %.2f %.2f) wristL (%.2f %.2f %.2f) elbowR (%.2f %.2f %.2f) wristR (%.2f %.2f %.2f) hips (%.2f %.2f %.2f) chest (%.2f %.2f %.2f)", stage,
                   q[0].x, q[0].y, q[0].z, q[1].x, q[1].y, q[1].z, q[2].x, q[2].y, q[2].z, q[3].x, q[3].y, q[3].z, q[4].x, q[4].y, q[4].z, q[5].x, q[5].y, q[5].z);
        // (2026-12-10, guns3: and the legs - a seat's knees and ankles in the same frame)
        static const int kL[4] = { body_bone("LeftLeg"), body_bone("LeftFoot"), body_bone("RightLeg"), body_bone("RightFoot") };
        glm::vec3 l[4]{};
        for (int i = 0; i < 4; ++i) if (kL[i] >= 0 && size_t(kL[i]) < J.size()) l[i] = glm::vec3(*t_lying_log * glm::vec4(J[size_t(kL[i])], 1.0f));
        log::infof("[lying]   %-9s kneeL (%.2f %.2f %.2f) ankleL (%.2f %.2f %.2f) kneeR (%.2f %.2f %.2f) ankleR (%.2f %.2f %.2f)", stage,
                   l[0].x, l[0].y, l[0].z, l[1].x, l[1].y, l[1].z, l[2].x, l[2].y, l[2].z, l[3].x, l[3].y, l[3].z);
    };
    lylog("animator", body_P_);
    const std::vector<glm::vec3>* g = build > 0 && build < kPeopleBuilds && people_ && people_->build_joints[build].size() >= nb ? &people_->build_joints[build] : nullptr;
    body_Pb_.resize(nb);
    if (g && !on_build) {
        for (size_t i = 0; i < nb; ++i) {
            const int p = body_bones_[i].parent;
            const glm::vec3& h = body_bones_[i].head;
            if (p < 0 || size_t(p) >= i) { body_Pb_[i] = body_P_[i] + body_R_[i] * ((*g)[i] - h); continue; }
            const glm::mat3& Rp = body_R_[size_t(p)];
            const glm::vec3 beyond = body_P_[i] - body_P_[size_t(p)] - Rp * (h - body_bones_[size_t(p)].head);
            body_Pb_[i] = body_Pb_[size_t(p)] + Rp * ((*g)[i] - (*g)[size_t(p)]) + beyond;
        }
    } else for (size_t i = 0; i < nb; ++i) body_Pb_[i] = body_P_[i];
    // THE COLLARBONES' FLOOR ON THIS BODY (anim/shoulder_girdle.h; 2026-12-10, agent "shoulder"): this build's collarbone as the
    // pose has it before any reach - now, plus what the animator's reach turned the canonical one (clav_e0 - now) - less
    // clav_drop. build_fit's reaches turn it forward and up, never below that. `clav_ref`: that elevation (the grip log's drop).
    static const int kClav[2] = { body_bone("LeftShoulder"), body_bone("RightShoulder") }, kUpArm[2] = { body_bone("LeftArm"), body_bone("RightArm") };
    float clav_floor[2] = { anim::girdle::kNoFloor, anim::girdle::kNoFloor }, clav_ref[2] = { 0.0f, 0.0f };
    for (int s = 0; s < 2; ++s) {
        if (!t_build_fit || kClav[s] < 0 || kUpArm[s] < 0 || size_t(std::max(kClav[s], kUpArm[s])) >= nb) continue;
        const float e_clip = anim::girdle::elevation(body_P_[size_t(kUpArm[s])] - body_P_[size_t(kClav[s])]);
        clav_ref[s] = anim::girdle::elevation(body_Pb_[size_t(kUpArm[s])] - body_Pb_[size_t(kClav[s])]) + (t_build_fit->clav_e0[s] - e_clip);
        if (t_build_fit->clav_drop >= 0.0f) clav_floor[s] = clav_ref[s] - t_build_fit->clav_drop;
    }
    // ITS OWN LIMBS TO WHAT THE CLIP TOUCHES (engine/build_fit.h; 2026-12-08): the feet on the floor as the clip has them, a
    // hand held to a grip, a carried thing or a counter where the clip's is - for a pose of the animator (pose_finish)
    // ON A SEAT (build_fit.h seat_shift; 2026-12-08, the skeleton audit): a seat holds the buttocks, not the feet - the whole
    // body is moved so that its DRAWN hips are where the pose's are (a build's own hip height and a small person's drawn
    // scale took them 2 - 25 cm under the seat); the legs are then bent to the floor below
    const float seat = t_build_fit ? t_build_fit->seat : 0.0f, drawn = t_build_fit ? t_build_fit->drawn : 1.0f;
    static const int kHips = body_bone("Hips");
    const bool seated = seat > 0.0f && kHips >= 0 && size_t(kHips) < nb && (g || std::abs(drawn - 1.0f) > 1e-3f);
    if (seated) {
        const glm::vec3 d = build_fit::seat_shift(body_P_[size_t(kHips)], body_Pb_[size_t(kHips)], drawn, seat);
        for (size_t i = 0; i < nb; ++i) body_Pb_[i] += d;
    }
    lylog("seat", body_Pb_);
    // (VIBE_LOG_GRIP, the player's free arms: each wrist's place after every step of this chain - who moves them off the clip's)
    static const bool kLogArms = std::getenv("VIBE_LOG_GRIP") != nullptr;
    const bool log_arms = kLogArms && t_player_body && t_build_fit && frame_number_ % 250 == 0 && t_build_fit->hand[0] <= 0.0f && t_build_fit->hand[1] <= 0.0f;
    glm::vec3 arm_mark[4][4]{};
    auto mark_arms = [&](int k) {
        static const int kJ[4] = { body_bone("LeftForeArm"), body_bone("LeftHand"), body_bone("RightForeArm"), body_bone("RightHand") };
        if (log_arms) for (int i = 0; i < 4; ++i) if (kJ[i] >= 0 && size_t(kJ[i]) < nb) arm_mark[k][i] = body_Pb_[size_t(kJ[i])];
    };
    mark_arms(0);
    struct Fit { build_fit::Limbs L; std::vector<int> below[4], below_clav[2]; };
    static const Fit F = [&] {          // (once; the skeleton is the canonical one for every build)
            Fit f;
            f.L.legs[0] = { body_bone("LeftUpLeg"), body_bone("LeftLeg"), body_bone("LeftFoot") };
            f.L.legs[1] = { body_bone("RightUpLeg"), body_bone("RightLeg"), body_bone("RightFoot") };
            f.L.arms[0] = { body_bone("LeftArm"), body_bone("LeftForeArm"), body_bone("LeftHand") };
            f.L.arms[1] = { body_bone("RightArm"), body_bone("RightForeArm"), body_bone("RightHand") };
            for (size_t j = 0; j < body_bones_.size(); ++j)
                for (int k = 0; k < 4; ++k) {
                    const int e = k < 2 ? f.L.legs[k].end : f.L.arms[k - 2].end;
                    for (int x = body_bones_[j].parent; x >= 0; x = body_bones_[size_t(x)].parent) if (x == e) { f.below[k].push_back(int(j)); break; }
                }
            // (the collarbones: a held hand beyond this body's arm is reached with them - build_fit.h Limbs::clav)
            f.L.clav[0] = body_bone("LeftShoulder"); f.L.clav[1] = body_bone("RightShoulder");
            for (int s = 0; s < 2; ++s)
                if (f.L.clav[s] >= 0)
                    for (size_t j = 0; j < body_bones_.size(); ++j)
                        for (int x = body_bones_[j].parent; x >= 0; x = body_bones_[size_t(x)].parent) if (x == f.L.clav[s]) { f.below_clav[s].push_back(int(j)); break; }
            return f;
        }();
    if ((g || seated) && t_build_fit) {
        build_fit::Limbs L = F.L;
        for (int k = 0; k < 4; ++k) L.below[k] = F.below[k];
        for (int s = 0; s < 2; ++s) L.below_clav[s] = F.below_clav[s];
        for (int s = 0; s < 2; ++s) L.clav_floor[s] = clav_floor[s];
        // (a free arm round this body's own trunk, not the soldier's: build_fit.h Trunk - VIBE_NO_ARM_CLEAR=1: without, to compare)
        static const bool kArmClear = !std::getenv("VIBE_NO_ARM_CLEAR");
        static const int kSpine = body_bone("Spine"), kChest = body_bone("Spine2");
        if (kArmClear && g && limb_guard_ && build > 0 && build < kPeopleBuilds) {
            L.spine = kSpine; L.chest = kChest;
            L.trunk_clip = &limb_guard_->trunk[0]; L.trunk_own = &limb_guard_->trunk[build];
        }
        thread_local std::vector<glm::vec3> rest;
        rest.resize(nb);
        for (size_t i = 0; i < nb; ++i) rest[i] = body_bones_[i].head;
        build_fit::fit_pose(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, std::span<const glm::vec3>(body_P_.data(), nb), rest,
                            g ? std::span<const glm::vec3>(g->data(), nb) : std::span<const glm::vec3>(rest), L, t_build_fit->hand, drawn, seat);
    }
    // NO LIMB INSIDE A BODY OR WHAT IT TOUCHES (people/limb_guard.cpp): the pose's turns and joints corrected in place
    lylog("fit", body_Pb_);
    mark_arms(1);
    if (limb_guard_pending_) limb_guard_apply(body_Pb_, build, limb_guard_pending_);
    mark_arms(2);
    lylog("guard", body_Pb_);
    // AN ARM THAT HANGS, HANGS BY THE SIDE (2026-12-10, agent "guns2"; the owner's tour: with empty hands the hero "stands in a stiff
    // A-pose"). Measured (VIBE_LOG_GRIP "free arms", the hero standing): the clip leaves his wrists 12.9 / 13.4 cm outside the hip
    // joints - at his sides; the fit's "arms round the trunk" took the left one to 17.0 and the limb guard to 22.2: 9 cm out, the
    // hand a hand's width off the thigh. Both test a SLEEVE against a SWEATER - shapes measured on thick clothes (his forearm's
    // capsule 4 cm, the trunk's slabs as wide as the cloth's widest) - where cloth just lies on cloth. A free arm whose wrist
    // hangs below the hips, the body standing, is brought back in: no further out than the clip had it plus 2 cm, or than the
    // pelvis' slab plus a hand (3.5 cm) - whichever is further out, so a broad body's hand is still not in its hip.
    if (t_build_fit && limb_guard_ && seat <= 0.0f && build >= 0 && build < kPeopleBuilds && limb_guard_->trunk[build].ok && kHips >= 0 && size_t(kHips) < nb) {
        static const bool kNoHang = std::getenv("VIBE_NO_ARM_HANG") != nullptr;      // VIBE_NO_ARM_HANG=1: a free hanging arm stays where the arm clearance and the limb guard pushed it (as before 2026-12-10, to compare)
        static const int kHand0[2] = { body_bone("LeftHand"), body_bone("RightHand") };
        const glm::vec3 rx = glm::normalize(body_R_[size_t(kHips)] * glm::vec3(1.0f, 0.0f, 0.0f)), hp = body_Pb_[size_t(kHips)];
        for (int s = 0; s < 2 && !kNoHang; ++s) {
            const int hj = F.L.arms[s].end;
            if (hj < 0 || size_t(hj) >= nb || hj != kHand0[s] || t_build_fit->hand[s] > 0.0f) continue;
            const float sg = s == 0 ? -1.0f : 1.0f;
            const glm::vec3 clip_w = body_P_[size_t(hj)] + (body_Pb_[size_t(kHips)] - body_P_[size_t(kHips)]);      // (the clip's wrist, carried with this body's hips)
            const float d = sg * glm::dot(body_Pb_[size_t(hj)] - hp, rx), d_clip = sg * glm::dot(clip_w - hp, rx);
            const float lim = std::max(d_clip + 0.02f, limb_guard_->trunk[build].a[0] + 0.035f);
            const float low = glm::smoothstep(0.02f, 0.12f, hp.y + 0.05f - body_Pb_[size_t(hj)].y);      // (hanging: the wrist under the hips)
            if (d > lim && low > 0.0f)
                build_fit::reach(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, F.L.arms[s], body_Pb_[size_t(hj)] - rx * (sg * (d - lim)), low, F.below[2 + s]);
        }
    }
    // HUMAN JOINT RANGES (anim/joint_limits.h; 2026-12-08): the very last step on the pose that is drawn - after the look,
    // the aim, the IKs, build_fit and the limb guard - so no layer leaves a knee bent backward, an elbow sideways or a head
    // turned past the shoulder. Soft (nothing changes inside the ranges), the ankles and wrists kept where they are.
    static const bool kLimits = !std::getenv("VIBE_NO_JOINT_LIMITS");      // VIBE_NO_JOINT_LIMITS=1: the drawn pose is not clamped into the human joint ranges (to compare)
    // A HELD HAND IS THE LAST WORD (build_fit.h hold; 2026-12-09, the owner: "the hand is not holding the gun properly
    // anymore"): the limits below are the last step on the pose, and a wrist past its range, an elbow turned into its
    // plane or a chest brought back took the hand off the grip it was fitted to (measured on the soldier in his own
    // view: the trigger hand 3 cm off standing level, turned 40 degrees looking down; the support hand 13 - 22 degrees
    // walking with a look up). What is held does not move for the hand: the wrist and the hand's turn as they were
    // before the limits are put back after them (the arm bent to it, the forearm keeps the roll the limits gave it).
    static const bool kHandHold = !std::getenv("VIBE_NO_HAND_HOLD");      // VIBE_NO_HAND_HOLD=1: the joint limits may take a held hand off its grip (as 2026-12-08, to compare)
    glm::vec3 held_p[2]{}; glm::mat3 held_r[2]{}; float held_w[2] = { 0.0f, 0.0f };
    static const int kGripFrom = std::getenv("VIBE_TEST_GRIP") ? std::atoi(std::getenv("VIBE_TEST_GRIP")) : 0;      // VIBE_TEST_GRIP=<frame>: held hands are kept on their grips only from that frame on (before / after pictures in one run, with VIBE_SHOT_SEQ)
    if (kLimits && kHandHold && t_build_fit && int(frame_number_) >= kGripFrom)
        for (int s = 0; s < 2; ++s) {
            const int hj = F.L.arms[s].end;
            if (hj < 0 || size_t(hj) >= nb || t_build_fit->hand[s] <= 0.0f) continue;
            held_w[s] = std::min(t_build_fit->hand[s], 1.0f); held_p[s] = body_Pb_[size_t(hj)]; held_r[s] = body_R_[size_t(hj)];
        }
    if (kLimits) {
        static const anim::limits::Joints J = [&] {
            anim::limits::Joints j;
            j.hips = body_bone("Hips"); j.spine[0] = body_bone("Spine"); j.spine[1] = body_bone("Spine1"); j.spine[2] = body_bone("Spine2");
            j.neck = body_bone("Neck"); j.head = body_bone("Head");
            const char* side[2] = { "Left", "Right" };
            for (int k = 0; k < 2; ++k) {
                const std::string s = side[k];
                j.shoulder[k] = body_bone((s + "Shoulder").c_str()); j.arm[k] = body_bone((s + "Arm").c_str());
                j.fore[k] = body_bone((s + "ForeArm").c_str()); j.hand[k] = body_bone((s + "Hand").c_str());
                j.up[k] = body_bone((s + "UpLeg").c_str()); j.leg[k] = body_bone((s + "Leg").c_str()); j.foot[k] = body_bone((s + "Foot").c_str());
            }
            for (int* x : { &j.hips, &j.spine[0], &j.spine[1], &j.spine[2], &j.neck, &j.head }) if (*x >= int(nb)) *x = -1;
            return j;
        }();
        static const anim::limits::Table T = anim::limits::runtime_table();
        thread_local std::vector<glm::quat> q;
        thread_local std::vector<int> par;
        thread_local anim::limits::Scratch scratch;
        q.resize(nb);
        par.resize(nb);
        for (size_t i = 0; i < nb; ++i) { q[i] = glm::normalize(glm::quat_cast(body_R_[i])); par[i] = body_bones_[i].parent; }
        if (anim::limits::clamp_pose(q, std::span<glm::vec3>(body_Pb_.data(), nb), par, J, T, scratch))
            for (size_t i = 0; i < nb; ++i) body_R_[i] = glm::mat3_cast(q[i]);
        build_fit::Limbs Lh = F.L;              // (a collarbone the limits turned back helps again: build_fit.h Limbs::clav)
        for (int s = 0; s < 2; ++s) Lh.below_clav[s] = F.below_clav[s];
        for (int s = 0; s < 2; ++s) Lh.clav_floor[s] = clav_floor[s];
        for (int s = 0; s < 2; ++s)
            if (held_w[s] > 0.0f) build_fit::clav_reach(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, Lh, s, glm::mix(body_Pb_[size_t(F.L.arms[s].end)], held_p[s], held_w[s]));
        for (int s = 0; s < 2; ++s)
            if (held_w[s] > 0.0f) build_fit::hold(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, F.L.arms[s], held_p[s], held_r[s], held_w[s], F.below[2 + s]);
    }
    lylog("limits", body_Pb_);
    // THE ELBOWS WHERE THE FOREARMS LINE UP WITH A RIFLE'S HANDS (build_fit.h inline_elbow; 2026-12-10, agent "guns2"; the
    // owner: "The wrist for the machine gun is still wrong. Too much bent"): the hand is where the hold put it; this body's own
    // arm - other lengths from another shoulder than the canonical one the animator bent - is turned about its
    // shoulder-wrist line to the animator's rule. After the limits and the hold: the last word on the elbow.
    if (t_build_fit && (t_build_fit->inl[0] > 0.0f || t_build_fit->inl[1] > 0.0f))
        for (int s = 0; s < 2; ++s) {
            const int hj = F.L.arms[s].end;
            if (hj < 0 || size_t(hj) >= nb || t_build_fit->inl[s] <= 0.0f || t_build_fit->hand[s] <= 0.0f || !anim_set_.hand[s].ok) continue;
            // (an arm a person has: the forearm's pronation and the upper arm's twist inside their ranges, then the two bones
            //  turned about themselves as that arm has them - build_fit.h ArmFrame, settle_arm)
            static const int kChest = body_bone("Spine2");
            if (kChest < 0 || size_t(kChest) >= nb) continue;
            const build_fit::Limb& arm = F.L.arms[s];
            auto rest_of = [&](int j) { return g ? (*g)[size_t(j)] : body_bones_[size_t(j)].head; };
            const build_fit::ArmFrame fr{ body_R_[size_t(hj)] * anim_set_.hand[s].a0, body_R_[size_t(hj)] * anim_set_.hand[s].n0, s == 0 ? -1.0f : 1.0f, body_R_[size_t(kChest)],
                                          t_own_view ? glm::vec3(0.0f) : rest_of(arm.mid) - rest_of(arm.root) };      // (the own view: the shoulder joint is the view's)
            const float k = t_build_fit->inl[s] * std::min(t_build_fit->hand[s], 1.0f);
            build_fit::inline_elbow(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, arm, fr, t_build_fit->inl_top[s], k);
            build_fit::settle_arm(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, arm, rest_of(arm.mid) - rest_of(arm.root), rest_of(arm.end) - rest_of(arm.mid), k);
        }
    if (log_arms) {
        mark_arms(3);
        static const int kHipL = body_bone("LeftUpLeg"), kHipR = body_bone("RightUpLeg"), kHj = body_bone("Hips"), kNk = body_bone("Neck");
        if (kHipL >= 0 && kHipR >= 0 && kHj >= 0 && kNk >= 0) {
            static const char* const kStep[4] = { "the clip on this body", "after the fit (arms round the trunk)", "after the limb guard", "after the joint limits" };
            const glm::vec3 up = body_Pb_[size_t(kNk)] - body_Pb_[size_t(kHj)];
            log::infof("[grip] free arms frame %llu build %d: trunk leans %.1f deg back; elbows / wrists outside the hip joints (cm, left elbow, left wrist, right elbow, right wrist):",
                       static_cast<unsigned long long>(frame_number_), build, double(glm::degrees(std::atan2(up.z, up.y))));
            for (int k = 0; k < 4; ++k)
                log::infof("[grip]   %-38s %.1f %.1f %.1f %.1f", kStep[k], 100.0 * double(body_Pb_[size_t(kHipL)].x - arm_mark[k][0].x), 100.0 * double(body_Pb_[size_t(kHipL)].x - arm_mark[k][1].x),
                           100.0 * double(arm_mark[k][2].x - body_Pb_[size_t(kHipR)].x), 100.0 * double(arm_mark[k][3].x - body_Pb_[size_t(kHipR)].x));
        }
    }
    // THE SHOULDERS' DROP (VIBE_LOG_GRIP, every 250 frames, each body with a held hand): how far each collarbone sank under
    // the pose's own before any reach - the animator's (canonical skeleton) and as drawn on this body (after build_fit and the
    // joint limits). Degrees, + lower; the floor allows anim/shoulder_girdle.h kMaxDrop (about 3).
    if (static const bool kLogGrip = std::getenv("VIBE_LOG_GRIP") != nullptr; kLogGrip && frame_number_ % 250 == 0 && t_build_fit &&
        (t_build_fit->hand[0] > 0.0f || t_build_fit->hand[1] > 0.0f) && kClav[0] >= 0 && kClav[1] >= 0 && kUpArm[0] >= 0 && kUpArm[1] >= 0) {
        float da[2], dd[2];
        for (int s = 0; s < 2; ++s) {
            da[s] = glm::degrees(t_build_fit->clav_e0[s] - anim::girdle::elevation(body_P_[size_t(kUpArm[s])] - body_P_[size_t(kClav[s])]));
            dd[s] = glm::degrees(clav_ref[s] - anim::girdle::elevation(body_Pb_[size_t(kUpArm[s])] - body_Pb_[size_t(kClav[s])]));
        }
        log::infof("[grip] shoulders frame %llu build %d (hands held %.2f / %.2f, floor %s): collarbone drop left %.1f deg (animator %.1f), right %.1f deg (animator %.1f)",
                   static_cast<unsigned long long>(frame_number_), build, double(t_build_fit->hand[0]), double(t_build_fit->hand[1]),
                   t_build_fit->clav_drop >= 0.0f ? "on" : "OFF", double(dd[0]), double(da[0]), double(dd[1]), double(da[1]));
    }
    // THE SUPPORT FINGERS CLOSED ON THE FORE-END WITH THIS BODY'S OWN FINGERS (build_fit.h wrap_fingers; 2026-12-10, agent
    // "grip4": the hero's fingertips ended up to 2 cm inside the gun - the animator closes them on the canonical skeleton's
    // shorter fingers). The last step on the hand: after the fit, the limits and the hold. VIBE_NO_FINGER_WRAP=1: without.
    static const bool kNoWrap = std::getenv("VIBE_NO_FINGER_WRAP") != nullptr;      // VIBE_NO_FINGER_WRAP=1: the support fingers as the animator closed them on the canonical skeleton, not again on the body's own fingers (as before 2026-12-10, to compare)
    if (!kNoWrap && t_build_fit && t_build_fit->wrap.w > 0.0f && anim_set_.hand[0].ok) {
        const anim::AnimationSet::Hand& H = anim_set_.hand[0];
        thread_local std::vector<glm::vec3> at_rest;
        thread_local std::vector<int> par;
        par.resize(nb);
        for (size_t i = 0; i < nb; ++i) par[i] = body_bones_[i].parent;
        if (!g) { at_rest.resize(nb); for (size_t i = 0; i < nb; ++i) at_rest[i] = body_bones_[i].head; }
        const std::span<const glm::vec3> gs = g ? std::span<const glm::vec3>(g->data(), nb) : std::span<const glm::vec3>(at_rest.data(), nb);
        int fj[4][3];
        glm::vec3 tip[4];
        for (int f = 0; f < 4; ++f) {
            for (int j = 0; j < 3; ++j) fj[f][j] = H.finger[f][j] < int(nb) ? H.finger[f][j] : -1;
            // (the last bone's tip on this build: the canonical one, as long as its middle bone is to the soldier's)
            const int a = fj[f][1], b = fj[f][2];
            const float lc = a >= 0 && b >= 0 ? glm::distance(body_bones_[size_t(a)].head, body_bones_[size_t(b)].head) : 0.0f;
            tip[f] = H.tip[f] * (lc > 1e-4f ? glm::distance(gs[size_t(a)], gs[size_t(b)]) / lc : 1.0f);
        }
        build_fit::wrap_fingers(std::span<glm::mat3>(body_R_.data(), nb), body_Pb_, gs, par, fj, tip, H.b0, t_build_fit->wrap);
    }
    body_rows_.resize(nb * 3);
    for (size_t i = 0; i < nb; ++i) {
        const glm::mat3& R = body_R_[i];
        const glm::vec3 T = body_Pb_[i] - R * (g ? (*g)[i] : body_bones_[i].head);
        body_rows_[i * 3 + 0] = glm::vec4(R[0][0], R[1][0], R[2][0], T.x);
        body_rows_[i * 3 + 1] = glm::vec4(R[0][1], R[1][1], R[2][1], T.y);
        body_rows_[i * 3 + 2] = glm::vec4(R[0][2], R[1][2], R[2][2], T.z);
    }
    // A METAHUMAN (engine/mh_people.h): its own joints beyond the canonical ones - the spine's and the neck's between
    // them, the twist joints, the metacarpals - from this pose, in the rows after the look block and the wounds
    if (const int mh = mh_of_build(build); mh >= 0 && g && people_->mh_ok[mh]) {
        const mhp::Rig& rig = people_->mh_rig[mh];
        size_t rows = nb;
        for (const mhp::Extra& e : rig.extras) rows = std::max(rows, size_t(e.row) + 1);
        rows = std::min<size_t>(rows, kSkinBones);
        body_rows_.resize(rows * 3, glm::vec4(0.0f));        // (rows 62..65: the look block and wounds, written when drawn)
        thread_local std::vector<int> parents;
        parents.resize(nb);
        for (size_t i = 0; i < nb; ++i) parents[i] = body_bones_[i].parent;
        mhp::extra_rows(rig, std::span<const glm::mat3>(body_R_.data(), nb), std::span<const glm::vec3>(body_Pb_.data(), nb),
                        std::span<const glm::vec3>(g->data(), nb), parents, body_rows_);
        // SWAY (people/sway_people.cpp): the chain bones of its loose cloth and long hair, in the rows after those
        sway_rows(build, body_rows_);
    }
    // THE SLEEVE IN THE PLAYER'S OWN VIEW (build_fit.h cuff_radius / thin_row; 2026-12-10, agent "grip4"; the owner: "fix the
    // grip and sleeve"). Seen from 30 - 40 cm, a sleeve's cuff hid the support hand and filled the lower left of the picture.
    // In first person only, each forearm's rows (with a MetaHuman's twist joints on it) are made thinner about the forearm's
    // line so that the body's forearm near the wrist (measured on its mesh at start: limb_guard.cpp) is kFpCuff thick: the
    // hero's sweater sleeve comes down to a forearm's size, a bare forearm is left alone; the hands keep theirs.
    // VIBE_FP_CUFF=<m>: the radius it is brought to (0: no trim).
    // (2026-12-10, agent "guns3"; the owner, playing: "the underarm is very thin and not really having a strong grip on the
    //  weapon". With the own-eyes body - its cuffs end 2.5 cm short of the wrists, commit 0c21e9f2 - the trim made the forearm
    //  a stick. OFF by default now: the forearm at its own thickness, the shortened cuff alone shows the wrist. VIBE_FP_CUFF=0.028: as before.)
    if (t_own_view && limb_guard_ && build >= 0 && build < kPeopleBuilds && limb_guard_->cuff[build] > 0.0f) {
        static const float kFpCuff = env_float("VIBE_FP_CUFF", 0.0f);      // VIBE_FP_CUFF=<m>: in first person the own forearms are made no thicker than this near the wrist (0: as made - the default since 2026-12-10; 0.028 as before)
        const float k = kFpCuff > 0.0f ? std::clamp(kFpCuff / limb_guard_->cuff[build], 0.6f, 1.0f) : 1.0f;
        const int mh = mh_of_build(build);
        for (const char* s : { "Left", "Right" }) {
            if (k > 0.999f) break;
            const int fa = body_bone((std::string(s) + "ForeArm").c_str()), hd = body_bone((std::string(s) + "Hand").c_str());
            if (fa < 0 || hd < 0 || size_t(std::max(fa, hd)) >= nb) continue;
            const glm::vec3 c = body_Pb_[size_t(fa)], d = body_Pb_[size_t(hd)] - c;
            build_fit::thin_row(&body_rows_[size_t(fa) * 3], c, d, k);
            if (mh >= 0 && g && people_->mh_ok[mh])
                for (const mhp::Extra& e : people_->mh_rig[mh].extras)
                    if (e.a == fa && e.kind != mhp::Kind::Slerp && size_t(e.row) * 3 + 2 < body_rows_.size()) build_fit::thin_row(&body_rows_[size_t(e.row) * 3], c, d, k);
        }
    }
    if (keep) *keep = body_rows_;
    return body_push_rows(body_rows_);
}

int VulkanEngine::body_push_rows(const std::vector<glm::vec4>& rows) {
    if (!body_palette_map_ || rows.empty() || body_palette_used_ >= kSkinCharacters) return -1;
    const uint32_t slot = frame_number_ % kPaletteSlots;
    const uint32_t first = (slot * kSkinCharacters + body_palette_used_++) * kSkinBones * 3;
    std::memcpy(body_palette_map_ + first, rows.data(), std::min<size_t>(rows.size(), kSkinBones * 3) * sizeof(glm::vec4));
    return int(first);
}

// Which of the soldier's meshes a character at `pos` (its eye) is drawn with: by its height on
// screen, with a margin against flipping back and forth at a boundary.
int VulkanEngine::body_mesh_lod(glm::vec3 pos, int previous) const {
    const float tan_half = current_frame_view_.proj[1][1] != 0.0f ? 1.0f / std::abs(current_frame_view_.proj[1][1]) : 0.7f;
    const float dist = std::max(glm::length(pos - current_frame_view_.eye_pos), 0.1f);
    const float px = 1.8f / (dist * tan_half) * 0.5f * float(swapchain_extent_.height);
    // full above 300 px, the middle one above 100
    const float up = 1.12f, down = 0.89f;
    int lod = px > 300.0f ? 0 : px > 100.0f ? 1 : 2;
    if (lod < previous && px < (previous == 1 ? 300.0f : 100.0f) * up) lod = previous;       // not yet clearly bigger
    if (lod > previous && px > (previous == 0 ? 300.0f : 100.0f) * down) lod = previous;     // not yet clearly smaller
    return lod;
}

// THE SELF-CHECK OF WHO IS DRAWN (2026-12-10, agent "castfix"; docs/ARCHITECTURE.md "The dress rules"). A review tour found
// people drawn wrongly that no log told of. In a test run (VIBE_TEST_VIEWS, VIBE_NPC_CAM, VIBE_NPC_CAM_AT, VIBE_TEST_HOLD) or with
// VIBE_LOG_CAST=1, every person drawn is looked at once: a line `[castcheck] person ...` for each fault -
//   - the old MakeHuman body although the MetaHumans are on (nobody of the cast for him);
//   - a MetaHuman's colours on another build's body (the pose was put on a build whose files are missing: black skin);
//   - an outfit or a head that has no mesh;
//   - an (identity, outfit) pair the dress rules do not list for where he is seen (a forced identity or outfit, a gap in wear.txt)
// and every 600 frames a count. One set lookup a person a frame while it is on; nothing when it is off.
static void people_check(uint32_t person, uint8_t dress, const PersonLook& L, int pbuild) {
    static const bool on = std::getenv("VIBE_LOG_CAST") ? std::atoi(std::getenv("VIBE_LOG_CAST")) != 0      // VIBE_LOG_CAST=<0|1>: the self-check of who is drawn, off / on (on by itself in a test run)
                         : std::getenv("VIBE_TEST_VIEWS") || std::getenv("VIBE_NPC_CAM") || std::getenv("VIBE_NPC_CAM_AT") || std::getenv("VIBE_TEST_HOLD");
    if (!on) return;
    static std::unordered_set<uint32_t> seen;
    static int n_fault = 0, n_drawn = 0, n_said = 0;
    static const char* kDress[8] = { "soldier", "garrison", "civilian", "technician", "office", "medic", "worker", "beach" };
    if (seen.insert(person).second) {
        ++n_drawn;
        const char* dn = kDress[dress & 7];
        const char* cn = mhp::ctx_name(L.ctx);
        std::string why;
        if (g_mh_mode > 0 && L.mh < 0 && std::any_of(std::begin(g_mh_live), std::end(g_mh_live), [](bool b) { return b; })) why = "the old MakeHuman body: the cast has nobody for him";
        else if (L.mh >= 0 && pbuild != kBuildMh + L.mh) why = "a MetaHuman's look (identity " + std::to_string(L.mh) + " " + g_mh_names[L.mh] + ") on build " + std::to_string(pbuild) + ": the outfit's body files are missing";
        else if (L.mh >= 0 && L.off_rule) {
            const mhp::Outfits& o = g_mh_cast[L.mh].outfits;
            why = g_mh_names[L.mh] + " in '" + (L.mh_fit > 0 && size_t(L.mh_fit) <= o.more.size() ? o.more[size_t(L.mh_fit) - 1].name : std::string("own")) + "' is not in the dress rules for '" + cn + "' (assets/people_mh/wear.txt)";
        }
        if (!why.empty()) {
            ++n_fault;
            if (n_said++ < 200) log::warnf("[castcheck] person %u (%s, seen at: %s): %s", person, dn, cn, why.c_str());
        } else if (static const bool all = std::getenv("VIBE_LOG_CAST") && std::atoi(std::getenv("VIBE_LOG_CAST")) > 1; all && L.mh >= 0) {      // VIBE_LOG_CAST=2: also a line for everybody drawn rightly (who wears what where)
            const mhp::Outfits& o = g_mh_cast[L.mh].outfits;
            log::infof("[castcheck] person %u (%s, seen at: %s): %s in '%s'", person, dn, cn, g_mh_names[L.mh].c_str(), L.mh_fit > 0 && size_t(L.mh_fit) <= o.more.size() ? o.more[size_t(L.mh_fit) - 1].name.c_str() : "own");
        }
    }
    static uint32_t calls = 0;
    static int last_said = -1;
    if ((++calls & 0xFFFu) == 0 && n_drawn != last_said) { last_said = n_drawn; log::infof("[castcheck] %d people drawn so far, %d with a fault", n_drawn, n_fault); }
}

void VulkanEngine::draw_player_body(
VkCommandBuffer cmd, const glm::mat4& vp, const glm::vec3& cam) {
    if (!mp_->draw && !body_drawn_) return;
    const int palette = mp_->draw ? mp_->draw->palette : body_palette_;
    const int palette_prev = mp_->draw ? mp_->draw->palette_prev : body_palette_prev_;
    if (palette < 0 || !skin_pipeline()) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skin_pipeline());
    // Which mesh: the player's own body is always the full one; others by their size on screen.
    static const int kForceMesh = std::getenv("VIBE_MESH_LOD") ? std::atoi(std::getenv("VIBE_MESH_LOD")) : -1;
    int lod = kForceMesh >= 0 ? kForceMesh : (mp_->draw ? mp_->draw->mesh_lod : 0);
    lod = glm::clamp(lod, 0, kBodyLods - 1);
    auto level = [&](const SkinMesh* set) -> const SkinMesh* {
        for (int i = lod; i >= 0; --i) if (set[i].index_count) return &set[i];
        return nullptr;
    };
    const SkinMesh* body = level(body_lod_);
    // The head: on everybody but the player himself (who looks out of it).
    static const bool t_entry_cam = std::getenv("VIBE_TEST_ENTRY_CAM") != nullptr, t_ride_cam = std::getenv("VIBE_TEST_RIDE_CAM") != nullptr;   // (read once: this runs every frame)
    const SkinMesh* head = (mp_->draw || body_front_ || (car_entry_busy() ? t_entry_cam : (body_seated_ && !jeep_cockpit() && (jeep_ride_ < 0 || t_ride_cam)))) ? level(head_lod_) : nullptr;      // (and on the driver, seen from behind the car - not from his own seat)
    // PEOPLE (below): somebody of the NPC world is somebody - an outfit, a face, hair, headgear.
    const bool person = mp_->draw && mp_->draw->person != 0 && people_ && people_->ok;
    PersonLook look = person ? people_look(mp_->draw->person, mp_->draw->dress) : people_soldier_look();
    const SkinMesh* extra[2] = { nullptr, nullptr };
    // A METAHUMAN (engine/mh_people.h): by the build it was posed on - somebody of the NPC world, a player who chose one,
    // the local player's own body (player_mh). Its body in its outfit, its head and its hair; the colours of its look.
    const int pbuild = mp_->draw ? int(mp_->draw->build) : player_build_;
    const int mh = people_ ? mh_of_build(pbuild) : -1;
    if (mh >= 0 && people_->mh_ok[mh]) {
        if (!person) look = people_mh_player_look(mh, mp_->draw ? int(mp_->draw->outfit) : player_outfit_now());      // (a player: drawn at the soldier's size - the eyes at the camera; in the outfit he chose)
        if (const SkinMesh* b = level(people_->bodies[pbuild][kOutfitTee])) body = b;
        if (look.mh == mh && look.outfit != kOutfitTee)      // (another of its outfits: people_look, mh_outfit_slot)
            if (const SkinMesh* b = level(people_->bodies[pbuild][look.outfit])) body = b;
        const bool own_view = head == nullptr;      // (the player's own eyes: no head, no hair)
        head = own_view ? nullptr : level(people_->mh_head[mh]);
        extra[0] = own_view ? nullptr : level(people_->mh_hair[mh]);
        // (an outfit with a hat: the hair that is left under it - none where the hat covers it all)
        if (const int oi = look.mh == mh ? mh_outfit_of_slot(look.outfit) : 0; !own_view && oi >= 1 && size_t(oi - 1) < people_->mh_rig[mh].outfits.more.size() &&
                                                                                 people_->mh_rig[mh].outfits.more[size_t(oi - 1)].hat)
            extra[0] = level(people_->mh_hat_hair[mh][oi - 1]);
        // (his own eyes, his first outfit: the body whose sleeves end short of the wrists. VIBE_NO_FP_BODY=1: the body everybody sees)
        static const bool kNoFpBody = std::getenv("VIBE_NO_FP_BODY") != nullptr;      // VIBE_NO_FP_BODY=1: the player's own view draws the body everybody sees, not the one with the sleeves' ends pulled back (mh_<who>_body_fp_lod0)
        if (fpbody::use_own_eyes_body(own_view, mp_->draw != nullptr, people_->mh_body_fp[mh].index_count != 0, look.mh == mh && look.outfit != kOutfitTee, kNoFpBody)) body = &people_->mh_body_fp[mh];      // (engine/fp_body.h: one rule, tested)
    } else if (person) {
        // (the build its pose was put on: the same choice, made when it was posed)
        const int build = mp_->draw->build;
        if (build > 0 || look.outfit > 0) if (const SkinMesh* b = level(people_->bodies[build][look.outfit])) body = b;
        if (const SkinMesh* h = level(people_->heads[look.head])) head = h;
        if (look.hair) extra[0] = level(people_->hair[look.head]);
        if (look.gear == 1) extra[1] = level(people_->helmet);
        else if (look.gear == 2) extra[1] = level(people_->cap[look.head]);
    }
    if (!body) return;
    if (person) people_check(mp_->draw->person, mp_->draw->dress, look, pbuild);
    // the look block: six rows after the bones in this character's region (shaders/people.glsl)
    if (body_palette_map_) std::memcpy(body_palette_map_ + size_t(palette) + kLookRow, look.row, sizeof(look.row));
    // its wounds (avatar_wound): where each is now - its bone's row of this pose - and how old
    static_assert(kWoundRow + 6 <= kSkinBones * 3, "the palette region holds the wounds");
    if (body_palette_map_) {
        glm::vec4 w[6];
        for (glm::vec4& x : w) x = glm::vec4(0.0f, 0.0f, 0.0f, -1.0f);
        if (mp_->draw) {
            const double now = now_ms() * 0.001;
            for (size_t k = 0; k < mp_->draw->wounds.size(); ++k) {
                const MpAvatar::Wound& wd = mp_->draw->wounds[k];
                if (wd.bone < 0 || size_t(wd.bone) >= body_bones_.size()) continue;
                const glm::vec4* r = body_palette_map_ + size_t(palette) + size_t(wd.bone) * 3;
                const glm::vec3 c(glm::dot(glm::vec3(r[0]), wd.c) + r[0].w, glm::dot(glm::vec3(r[1]), wd.c) + r[1].w, glm::dot(glm::vec3(r[2]), wd.c) + r[2].w);
                const glm::vec3 n(glm::dot(glm::vec3(r[0]), wd.n), glm::dot(glm::vec3(r[1]), wd.n), glm::dot(glm::vec3(r[2]), wd.n));
                w[k * 2] = glm::vec4(c, float(std::max(now - wd.born, 0.0)));
                w[k * 2 + 1] = glm::vec4(n, wd.size);
            }
        }
        std::memcpy(body_palette_map_ + size_t(palette) + kWoundRow, w, sizeof(w));
    }
    // (k: which of the body's meshes - another body's draw is indirect when the people's occlusion
    //  test has a slot for it this frame: chr_occl.cpp, 0 instances when hidden)
    auto draw_mesh = [&](const SkinMesh& m, uint32_t k = 4u) {
        const VkBuffer streams[2] = { m.rest.vertex_buffer, m.skin.vertex_buffer };
        const VkDeviceSize offs[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, streams, offs);
        vkCmdBindIndexBuffer(cmd, m.rest.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        if (!chr_occl_draw(cmd, mp_->draw, k, m.index_count))
            vkCmdDrawIndexed(cmd, m.index_count, 1, 0, 0, 0);
    };
    PushConstants pc{};
    // (somebody taller or broader than the soldier: the whole body, from the feet)
    // (a body that fell has the build in its pose already: corpse_spawn)
    const bool built_in = mp_->draw && mp_->draw->corpse;
    const glm::mat4 build = built_in ? glm::mat4(1.0f) : glm::scale(glm::mat4(1.0f), glm::vec3(look.width, look.height, look.width));
    const glm::mat4 bm = (mp_->draw ? mp_->draw->model : body_model_) * build;
    // `vp` is relative to `cam` (draw_viewmodel): so is the matrix it multiplies; the lighting keeps the world one.
    glm::mat4 bm_rel = bm;
    bm_rel[3] = glm::vec4(glm::vec3(bm[3]) - cam, 1.0f);
    pc.mvp = vp * bm_rel;
    pc.model = bm;
    pc.prev_mvp = pc.mvp;                  // rides on the camera: no motion vectors
    if (mp_->draw) {
        // Another player: a real object in the world, with real motion.
        if (prev_view_proj_valid_) {
            pc.prev_mvp = prev_view_proj_ * mp_->draw->prev_model * build;
            // (2026-12-12: where it WAS on the screen, made as it was drawn then - relative to last frame's eye, state/rel_view.h.
            //  The line above lets the eye's and the body's kilometres cancel in floats: up to a pixel off, another way every
            //  frame - seen from a metre in the moving bus the upscaler never settled, the skin and the cloth stayed grainy)
            const RelView& rv = rel_view(uint64_t(frame_number_), current_frame_view_.proj, current_frame_view_.view, current_frame_view_.inv_view, current_frame_view_.eye_pos, story_active());
            if (rv.prev_ok && vp == rv.vp && cam == rv.cam) {
                glm::mat4 pm = mp_->draw->prev_model * build;
                pm[3] = glm::vec4(glm::vec3(pm[3]) - rv.prev_cam, 1.0f);
                pc.prev_mvp = rv.prev_vp * pm;
            }
        }
    } else if (rt_.fsr2_enabled) {
        glm::mat4 J(1.0f);
        const glm::vec2 dj = current_frame_view_.jitter - prev_jitter_;
        J[3][0] = dj.x;
        J[3][1] = dj.y;
        pc.prev_mvp = J * pc.mvp;
    }
    pc.color = glm::vec4(1.0f);
    pc.emissive = glm::vec4(0.0f);
    // albedo = the soldier atlas, sampled with the mesh UVs (marker -8, cube.frag)
    // (.z: this character's first palette row - the fragment finds its look block there)
    pc.tex_params = glm::vec4(float(kTexSoldier), -8.0f, float(palette), 0.0f);
    // .y: first palette row; .z: 1 + last frame's (cube_skin.vert: the limbs' own motion)
    // (.x: the face's expression, packed and NEGATIVE - cube_skin.vert shapes the mouth, the cheeks and the brows by it; 0 = none)
    pc.grass_params = glm::vec4(mp_->draw && mh < 0 ? -mp_->draw->face_pack : 0.0f,      // (a MetaHuman: no hand-made pushes - other landmarks; its jaw and lids are joints)
                                 float(palette), palette_prev >= 0 ? float(palette_prev + 1) : 0.0f, 0.0f);
    vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
    draw_mesh(*body, 0u);
    // (a full-detail head among the nearest faces: its face shapes - .w = 1 + its first vec4 in the shapes' output; face_morph.cpp)
    // (the player's own head, seen in a talk: it speaks - its slot goes by kOwnFaceId, people/face_morph.cpp)
    const uint32_t face_id = mp_->draw ? (mp_->draw->own ? kOwnFaceId : (person ? mp_->draw->id : 0u)) : 0u;
    const float fm_w = (face_id && head) ? face_morph_gp_w(face_id, head) : 0.0f;      // (an old head's level 0; a MetaHuman's level 0 or 1)
    if (fm_w > 0.0f) { pc.grass_params.w = fm_w; vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc); }
    if (head) draw_mesh(*head, 1u);
    if (fm_w > 0.0f) { pc.grass_params.w = 0.0f; vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc); }
    // (a shaped MetaHuman's facial hair follows its face: the hair draw reads the head's deltas at the skin its cards grow from)
    const float hair_w = (fm_w > 0.0f && mh >= 0 && extra[0]) ? face_morph_gp_w(face_id, extra[0]) : 0.0f;
    for (uint32_t xi = 0; xi < 2; ++xi) {
        if (!extra[xi]) continue;
        if (xi == 0 && hair_w > 0.0f) { pc.grass_params.w = hair_w; vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc); }
        draw_mesh(*extra[xi], 2u + xi);
        if (xi == 0 && hair_w > 0.0f) { pc.grass_params.w = 0.0f; vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc); }
    }
    // Test hook: VIBE_BODY_CROWD=<n> draws the local body n more times in a block ahead
    // (the same pose): what n skinned characters cost the GPU (gpu-passes: w_viewmodel).
    static const int kCrowd = std::getenv("VIBE_BODY_CROWD") ? std::atoi(std::getenv("VIBE_BODY_CROWD")) : 0;
    if (kCrowd > 0 && !mp_->draw) {
        const int side = int(std::ceil(std::sqrt(float(kCrowd))));
        for (int i = 0; i < kCrowd; ++i) {
            const glm::vec3 off = glm::vec3(bm * glm::vec4(float(i % side - side / 2) * 1.2f, 0.0f, -2.0f - float(i / side) * 1.2f, 0.0f));
            glm::mat4 m = bm, mr = bm_rel;
            m[3] += glm::vec4(off, 0.0f);
            mr[3] += glm::vec4(off, 0.0f);
            pc.mvp = vp * mr;
            pc.prev_mvp = pc.mvp;
            pc.model = m;
            vkCmdPushConstants(cmd, pipeline_layout_, kPushConstantStages, 0, sizeof(PushConstants), &pc);
            draw_mesh(*body);
            if (head) draw_mesh(*head);
        }
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());      // (the caller goes on with rigid parts)
}

// =====================================================================================
// PEOPLE. Everybody the NPC engine shows is somebody: an outfit, a face, a skin, hair, a beard,
// eyes, colours - all from the person's number (the same on every machine) and how the NPC
// engine has them dressed (npc::Dress). The meshes share the soldier's skeleton and atlas
// (tools/character/make_people.py); the colours are a block of six rows after the bones in the
// character's region of the bone palette (shaders/people.glsl). docs/ARCHITECTURE.md
// "People who look like people".
// =====================================================================================
namespace {

struct Rnd {
    uint64_t s;
    explicit Rnd(uint32_t seed) : s(uint64_t(seed) * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull) {}
    uint32_t next() { s += 0x9E3779B97F4A7C15ull; uint64_t z = s; z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull; z = (z ^ (z >> 27)) * 0x94D049BB133111EBull; return uint32_t((z ^ (z >> 31)) >> 32); }
    float uni() { return float(next() >> 8) * (1.0f / 16777216.0f); }
    float range(float a, float b) { return a + (b - a) * uni(); }
    int   pick(int n) { return int(next() % uint32_t(n)); }
    bool  chance(float p) { return uni() < p; }
};

// The faces (make_people.py FACES; 0 is the soldier's own) and how much melanin their origin has
// as a range: the skin is chosen in it, the hair and the eyes follow from it.
struct FaceDef { float m0, m1; bool old_skin; bool cards; float age; };
constexpr FaceDef kFaces[kPeopleHeads] = {
    { 0.00f, 0.20f, false, false, 0.3f },    // 0 the soldier (fair, young)
    { 0.70f, 0.98f, false, false, 0.3f },    // 1 of African origin
    { 0.02f, 0.25f, false, true,  0.6f },    // 2 forties, heavier
    { 0.18f, 0.38f, false, true,  0.25f },   // 3 of East Asian origin
    { 0.00f, 0.22f, true,  false, 1.0f },    // 4 near sixty
    { 0.35f, 0.65f, false, true,  0.45f },   // 5 of mixed origin
    { 0.00f, 0.18f, false, false, 0.1f },    // 6 very young
    { 0.30f, 0.62f, false, true,  0.55f },   // 7 South Asian / Middle Eastern
    { 0.00f, 0.22f, false, true,  0.30f },   // 8 a young woman, fair
    { 0.68f, 0.96f, false, true,  0.45f },   // 9 a woman of African origin
    { 0.16f, 0.36f, false, true,  0.25f },   // 10 a woman of East Asian origin
    { 0.00f, 0.20f, false, true,  0.25f },   // 11 a young woman, fair, long hair
    { 0.25f, 0.55f, false, true,  0.35f },   // 12 a woman of mixed origin, a braid
};

glm::vec3 skin_tone(float m, Rnd& r) {
    // linear albedo along the range of real skin, from very fair to very dark, a little warmer
    // or cooler from one person to the next.
    // (2026-11-27: the hue of real skin is 15 - 20 degrees in sRGB at every depth of tone - green
    //  and blue lie close together, well under red (a colour checker's light skin 194 150 130,
    //  dark skin 115 82 68: 18-19 degrees). The tones were 0.80 0.60 0.49 / 0.45 0.28 0.17 /
    //  0.12 0.065 0.042: 23, 28 and 22 degrees - too much green against blue, which is orange.
    //  The same brightness, the hue of real skin; the warmth range no longer leans warm.)
    const glm::vec3 fair(0.78f, 0.52f, 0.42f), mid(0.47f, 0.245f, 0.17f), dark(0.12f, 0.062f, 0.045f);
    glm::vec3 c = m < 0.5f ? glm::mix(fair, mid, m * 2.0f) : glm::mix(mid, dark, (m - 0.5f) * 2.0f);
    const float warm = r.range(-0.045f, 0.045f);
    c *= glm::vec3(1.0f + warm, 1.0f, 1.0f - warm * 1.5f);
    return c;
}

}  // namespace

PersonLook people_soldier_look() {
    PersonLook L;
    // (the young skin texture's own mean was used here, 0.877 0.661 0.538 (make_people.py log): 23
    //  degrees, orange - now a fair skin at the hue of real skin, see skin_tone)
    L.row[0] = glm::vec4(0.80f, 0.55f, 0.45f, 0.0f);
    L.row[1] = glm::vec4(0.035f, 0.022f, 0.014f, 0.5f);        // dark brown, cropped
    L.row[2] = glm::vec4(1.0f, 1.0f, 1.0f, 0.0f);
    L.row[3] = glm::vec4(0.11f, 0.12f, 0.06f, 0.0f);
    L.row[4] = glm::vec4(0.06f, 0.06f, 0.05f, 0.25f);
    L.row[5] = glm::vec4(0.10f, 0.16f, 0.26f, 0.0f);
    return L;
}

PersonLook people_mh_player_look(int mh, int outfit) {
    PersonLook L = people_soldier_look();
    L.mh = mh;
    L.build = kBuildMh + mh;
    L.outfit = kOutfitTee;
    // VIBE_PLAYER_MH_OUTFIT=<k>: the player's MetaHuman body wears outfit k of its identity (pictures of an outfit on a body one can steer; its colours stay the player's)
    static const int kFit = std::getenv("VIBE_PLAYER_MH_OUTFIT") ? std::atoi(std::getenv("VIBE_PLAYER_MH_OUTFIT")) : 0;
    const int fit = outfit > 0 ? outfit : kFit;      // (a chosen outfit - player_outfit_set, a story's `outfit`, the wire's - before the test hook's)
    bool belt = false;
    if (fit > 0 && mh >= 0 && mh < kMhIds && g_mh_live[mh] && size_t(fit) <= g_mh_cast[mh].outfits.more.size() && g_mh_cast[mh].outfits.more[size_t(fit) - 1].weight > 0.0f) {
        L.outfit = mh_outfit_slot(fit);
        belt = g_mh_cast[mh].outfits.more[size_t(fit) - 1].belt;
    }
    L.hair = true;
    L.female = mh >= 0 && mh < kMhIds && g_mh_live[mh] ? g_mh_cast[mh].female : mh == 1;
    L.row[0] = glm::vec4(0.0f, 0.0f, 0.0f, float(mh >= 0 && mh < kMhIds ? g_mh_tile[mh] : mh));          // (the identity: people.glsl people_mh_surface)
    L.row[1] = mh >= 0 && mh < kMhIds && g_mh_live[mh] ? glm::vec4(g_mh_cast[mh].hair, 1.0f) : glm::vec4(0.035f, 0.022f, 0.014f, 1.0f);
    L.row[2] = glm::vec4(0.20f, 0.20f, 0.21f, 0.0f);
    L.row[3] = mh == 1 ? glm::vec4(0.78f, 0.78f, 0.75f, 0.0f) : glm::vec4(0.12f, 0.13f, 0.07f, 0.0f);      // (her T-shirt white, his olive)
    L.row[4] = mh == 1 ? glm::vec4(0.04f, 0.06f, 0.16f, 0.0f) : glm::vec4(0.30f, 0.26f, 0.17f, 0.0f);      // (her shorts navy, his khaki)
    if (belt) L.row[3].w = -4.0f;      // (the outfit's "belt 1": a web belt round the waist - people.glsl people_mh_surface, 2026-12-11 "uniform")
    return L;
}

PersonLook people_look(uint32_t person, uint8_t dress) {
    Rnd r(person * 2654435761u ^ 0x5bd1e995u);
    PersonLook L;
    // ---- the face, the skin
    // (WOMEN, 2026-11-29: chosen by a hash of their own - the draws below are what they were, so
    //  every man is who he was. 2026-11-30: more of them where people work at desks and in the
    //  station and the diner - half and more - and fewer under arms.)
    const npc::Dress d = npc::Dress(dress & 7u);
    // (a beach DAY guest - not the staff (bit 7), not the bar's (bit 3) - on his way home: the street's clothes; engine/beach_dress.h)
    const bool homeward = (dress & kDressStreet) && d == npc::Dress::Beach && (((person - 1u) & 0x88u) == 0u);
    const uint32_t women_pc = d == npc::Dress::Office ? 58u : d == npc::Dress::Civilian ? 48u : d == npc::Dress::Soldier ? 18u : d == npc::Dress::Beach ? 50u : 28u;
    L.female = ((person * 2246822519u) >> 13) % 100u < women_pc;
    // (the beach bar's bartender is a woman: she has lines - assets/world/tideline.dialog, people/talk.cpp. Bits 7 + 3 of the look byte)
    if (d == npc::Dress::Beach && (((person - 1u) & 0x88u) == 0x88u)) L.female = true;
    L.head = r.pick(kPeopleFirstWoman);
    if (L.female) L.head = kPeopleFirstWoman + int(((person * 3266489917u) >> 11) % uint32_t(kPeopleHeads - kPeopleFirstWoman));
    // VIBE_PEOPLE_HEAD=<n>: every woman (n from the first woman's face on) or every man has face n -
    // captures of one face's hair (e.g. 11: long hair, 12: a braid)
    if (static const int kHead = std::getenv("VIBE_PEOPLE_HEAD") ? std::atoi(std::getenv("VIBE_PEOPLE_HEAD")) : -1;
        kHead >= 0 && kHead < kPeopleHeads && L.female == (kHead >= kPeopleFirstWoman)) L.head = kHead;
    const FaceDef& f = kFaces[L.head];
    const float m = r.range(f.m0, f.m1);
    const glm::vec3 skin = skin_tone(m, r);
    const bool old = f.old_skin || (f.age > 0.5f && r.chance(0.4f));
    L.row[0] = glm::vec4(skin, old ? 1.0f : 0.0f);
    // ---- the hair: dark where the skin is dark; any natural colour on the fair; grey with age
    static const glm::vec3 kHair[6] = { { 0.012f, 0.010f, 0.009f }, { 0.035f, 0.022f, 0.014f }, { 0.09f, 0.055f, 0.03f },
                                        { 0.30f, 0.21f, 0.11f }, { 0.20f, 0.065f, 0.028f }, { 0.24f, 0.235f, 0.225f } };
    glm::vec3 hair = m > 0.45f ? kHair[r.chance(0.8f) ? 0 : 1] : kHair[r.pick(100) < 25 ? 1 : r.pick(100) < 40 ? 2 : r.pick(100) < 55 ? 0 : r.chance(0.7f) ? 3 : 4];
    if (f.age > 0.9f || (f.age > 0.5f && r.chance(0.3f))) hair = glm::mix(hair, kHair[5], f.age > 0.9f ? 0.85f : 0.45f);
    const bool military = d == npc::Dress::Soldier || d == npc::Dress::Garrison || (d == npc::Dress::Technician && r.chance(0.3f));
    // scalp: soldiers shaved, buzzed or cropped; civilians fuller (or cards, below)
    float scalp = military ? (r.chance(0.25f) ? 0.0f : r.chance(0.5f) ? 0.5f : 0.85f) : r.range(0.85f, 1.0f);
    if (f.age > 0.9f && r.chance(0.5f)) scalp = 0.0f;            // (the older man is bald or close to it)
    L.row[1] = glm::vec4(hair, scalp);
    // ---- the beard: soldiers at most stubble; others now and then a beard or a moustache
    float beard = 0.0f, mous = 0.0f, stubble = r.range(0.0f, 0.7f);
    if (!military) {
        const int b = r.pick(100);
        if (b < 22) beard = 1.0f; else if (b < 34) mous = 1.0f;
    }
    // ---- the outfit and the colours
    static const glm::vec3 kTops[10] = { { 0.70f, 0.70f, 0.68f }, { 0.25f, 0.25f, 0.25f }, { 0.03f, 0.05f, 0.12f }, { 0.35f, 0.04f, 0.04f },
                                         { 0.08f, 0.15f, 0.06f }, { 0.02f, 0.02f, 0.02f }, { 0.30f, 0.45f, 0.60f }, { 0.45f, 0.37f, 0.25f },
                                         { 0.45f, 0.30f, 0.05f }, { 0.12f, 0.20f, 0.30f } };
    static const glm::vec3 kJeans[5] = { { 0.06f, 0.09f, 0.18f }, { 0.12f, 0.17f, 0.28f }, { 0.03f, 0.04f, 0.07f }, { 0.02f, 0.02f, 0.02f }, { 0.30f, 0.25f, 0.15f } };
    static const glm::vec3 kMil[3] = { { 0.11f, 0.12f, 0.06f }, { 0.25f, 0.19f, 0.12f }, { 0.03f, 0.03f, 0.03f } };
    static const glm::vec3 kWork[4] = { { 0.05f, 0.10f, 0.25f }, { 0.60f, 0.20f, 0.02f }, { 0.12f, 0.13f, 0.07f }, { 0.20f, 0.20f, 0.21f } };
    static const glm::vec3 kJacket[5] = { { 0.03f, 0.04f, 0.09f }, { 0.18f, 0.18f, 0.18f }, { 0.40f, 0.33f, 0.22f }, { 0.12f, 0.13f, 0.07f }, { 0.02f, 0.02f, 0.02f } };
    static const glm::vec3 kTrousers[4] = { { 0.18f, 0.18f, 0.19f }, { 0.30f, 0.26f, 0.17f }, { 0.04f, 0.05f, 0.10f }, { 0.02f, 0.02f, 0.02f } };
    glm::vec3 top = kTops[r.pick(10)], bottom = kJeans[r.pick(5)];
    switch (d) {
    case npc::Dress::Soldier: L.outfit = 0; L.gear = 1; break;
    case npc::Dress::Garrison: L.outfit = r.chance(0.55f) ? 1 : 2; L.gear = r.chance(0.45f) ? 2 : 0; top = kMil[r.pick(3)]; break;
    case npc::Dress::Technician: L.outfit = r.chance(0.7f) ? 4 : 1; L.gear = r.chance(0.3f) ? 2 : 0; bottom = kWork[r.pick(4)]; break;
    case npc::Dress::Office: { const int o = r.pick(4); L.outfit = o < 2 ? 5 : o == 2 ? 3 : 2; if (L.outfit == 2) top = kMil[r.pick(3)]; break; }
    case npc::Dress::Medic: L.outfit = kOutfitCivil; L.gear = 0; break;      // (the colours and the bands: below)
    case npc::Dress::Worker: L.outfit = kOutfitCivil; L.gear = 1; break;     // (the quarry's: the helmet coloured as a hard hat, the colours and the bands: below)
    case npc::Dress::Beach: {        // (the beach, make_people.py "THE BEACH": swim shorts, bare-chested or with a T-shirt - see BEACH below for the staff)
        static const glm::vec3 kSummer[8] = { { 0.82f, 0.80f, 0.74f }, { 0.80f, 0.52f, 0.10f }, { 0.12f, 0.50f, 0.62f }, { 0.74f, 0.20f, 0.16f },
                                              { 0.70f, 0.66f, 0.30f }, { 0.20f, 0.42f, 0.24f }, { 0.78f, 0.44f, 0.50f }, { 0.30f, 0.40f, 0.70f } };
        static const glm::vec3 kTrunks[8] = { { 0.04f, 0.10f, 0.32f }, { 0.60f, 0.05f, 0.04f }, { 0.03f, 0.30f, 0.34f }, { 0.75f, 0.36f, 0.03f },
                                              { 0.03f, 0.03f, 0.035f }, { 0.10f, 0.34f, 0.12f }, { 0.55f, 0.50f, 0.36f }, { 0.36f, 0.08f, 0.30f } };
        if (homeward) { L.outfit = r.chance(0.6f) ? 3 : 5; break; }      // (on the way home: as a civilian)
        L.outfit = r.chance(0.62f) ? kOutfitSwim : kOutfitSwimTee; top = kSummer[r.pick(8)]; bottom = kTrunks[r.pick(8)];
        break; }
    default: L.outfit = r.chance(0.6f) ? 3 : 5; break;
    }
    if (L.outfit == 5) { top = kJacket[r.pick(5)]; bottom = kTrousers[r.pick(4)]; }
    // the unit's shade: woodland as painted, a little faded or darker from one issue to the next
    const float fade = r.range(-0.08f, 0.12f);
    L.row[2] = glm::vec4(glm::vec3(1.0f + fade, 1.0f + fade * 0.9f, 1.0f + fade * 0.6f), beard);
    L.row[3] = glm::vec4(top * r.range(0.85f, 1.15f), mous);
    L.row[4] = glm::vec4(bottom * r.range(0.85f, 1.15f), stubble);
    // ---- the eyes: brown where the skin is dark; blue, green, grey, hazel or brown on the fair
    static const glm::vec3 kEyes[5] = { { 0.10f, 0.05f, 0.025f }, { 0.10f, 0.17f, 0.32f }, { 0.10f, 0.16f, 0.07f }, { 0.18f, 0.20f, 0.22f }, { 0.16f, 0.11f, 0.04f } };
    const glm::vec3 eye = (m > 0.35f || r.chance(0.35f)) ? kEyes[0] : kEyes[r.pick(5)];
    L.row[5] = glm::vec4(eye, r.uni());
    // hair cards only where there is no headgear and the hair is not cropped
    // VIBE_PEOPLE_GEAR=<0 none, 1 helmet, 2 cap>: everybody wears that (test captures of the headgear's fit).
    static const int kGear = std::getenv("VIBE_PEOPLE_GEAR") ? std::atoi(std::getenv("VIBE_PEOPLE_GEAR")) : -1;
    if (kGear >= 0) L.gear = uint8_t(kGear);
    L.hair = f.cards && L.gear == 0 && !military;
    L.height = r.range(0.965f, 1.035f);
    L.width = L.height * r.range(0.97f, 1.05f);
    // ---- the build (2026-11-30; make_people.py BUILDS): the men's by a hash of their own (the
    //  draws above stay what they were). Mostly the average man (6): the soldier's own body is a
    //  bodybuilder's (muscle 0.78) - a third of those under arms, a few of the rest.
    const uint32_t hb = ((person * 0x9E3779B1u) ^ 0x7f4a7c15u) >> 7;
    if (!L.female) {
        const uint32_t b = hb % 100u;
        L.build = military ? (b < 12u ? 1 : b < 20u ? 2 : b < 67u ? 6 : 0) : (b < 22u ? 1 : b < 48u ? 2 : b < 94u ? 6 : 0);
        if (L.build == 2) L.width = L.height * r.range(0.99f, 1.04f);         // (the build is broad already)
        if (d == npc::Dress::Beach && L.build == 0) L.build = 6;              // (the beach outfits are made for the builds 1, 2 and 6)
    }
    if (L.female) {
        // no beard, a full head of hair - and her hair shows whatever she wears, unless it is a
        // helmet (no cap: it would stand in the hair); a woman's build, smaller than the men
        Rnd w(person * 0x85EBCA77u ^ 0xC2B2AE3Du);
        if (L.gear == 2) L.gear = 0;
        L.row[0].a = 2.0f;                       // her skin's texture (people.glsl)
        L.row[1].w = 1.0f; L.row[2].w = 0.0f; L.row[3].w = 0.0f; L.row[4].w = 0.0f;
        L.hair = L.gear == 0;
        const uint32_t b = hb % 100u;
        L.build = kBuildWoman + (b < 40u ? 0 : b < 75u ? 1 : 2);
        L.height *= w.range(0.915f, 0.945f);
        L.width = L.height * w.range(0.98f, 1.02f);
        // what she wears: the soldier's kit, the camouflage trousers and a T-shirt, the overalls;
        // in the offices mostly a blouse and a skirt; elsewhere jeans, shorts or a blouse
        static const glm::vec3 kBlouse[8] = { { 0.80f, 0.80f, 0.78f }, { 0.78f, 0.70f, 0.58f }, { 0.42f, 0.55f, 0.75f }, { 0.70f, 0.38f, 0.45f },
                                              { 0.03f, 0.03f, 0.035f }, { 0.30f, 0.04f, 0.07f }, { 0.04f, 0.06f, 0.16f }, { 0.20f, 0.36f, 0.30f } };
        static const glm::vec3 kSkirt[5] = { { 0.02f, 0.02f, 0.02f }, { 0.16f, 0.16f, 0.17f }, { 0.03f, 0.04f, 0.10f }, { 0.40f, 0.32f, 0.22f }, { 0.22f, 0.04f, 0.05f } };
        switch (d) {
        case npc::Dress::Soldier: L.outfit = kOutfitKit; break;
        case npc::Dress::Garrison: L.outfit = w.chance(0.3f) ? kOutfitKit : kOutfitTee; break;
        case npc::Dress::Technician: L.outfit = w.chance(0.7f) ? kOutfitWork : kOutfitTee; break;
        case npc::Dress::Office: L.outfit = w.chance(0.68f) ? kOutfitBlouse : kOutfitJeans; break;
        case npc::Dress::Medic: L.outfit = kOutfitJeans; break;
        case npc::Dress::Worker: L.outfit = kOutfitJeans; break;
        case npc::Dress::Beach: { const float o = w.uni();
            if (homeward) { L.outfit = o < 0.45f ? kOutfitJeans : o < 0.72f ? kOutfitBlouse : kOutfitShorts; break; }      // (on the way home: as a civilian)
            L.outfit = o < 0.46f ? kOutfitBikini : o < 0.76f ? kOutfitSwimsuit : o < 0.90f ? kOutfitShorts : kOutfitBlouse; break; }      // (the beach: a bikini, a swimsuit, shorts and a T-shirt, a summer dress)
        default:{ const float o = w.uni(); L.outfit = o < 0.45f ? kOutfitJeans : o < 0.72f ? kOutfitBlouse : kOutfitShorts; break; }
        }
        if (L.outfit == kOutfitBlouse) { L.row[3] = glm::vec4(kBlouse[w.pick(8)] * w.range(0.9f, 1.1f), 0.0f); L.row[4] = glm::vec4(kSkirt[w.pick(5)] * w.range(0.9f, 1.1f), 0.0f); }
        else if (L.outfit == kOutfitJeans || L.outfit == kOutfitShorts) {
            L.row[3] = glm::vec4(kTops[w.pick(10)] * w.range(0.85f, 1.15f), 0.0f);
            L.row[4] = glm::vec4(kJeans[w.pick(4)] * w.range(0.85f, 1.15f), 0.0f);
        }
        if (L.outfit == kOutfitBlouse) L.row[5].a = w.chance(0.8f) ? 0.0f : 1.0f;          // (black shoes, now and then brown)
        if (L.outfit == kOutfitBikini || L.outfit == kOutfitSwimsuit) {         // (swimwear: one bright colour, now and then briefs of another)
            static const glm::vec3 kSwim[10] = { { 0.70f, 0.04f, 0.05f }, { 0.03f, 0.03f, 0.035f }, { 0.04f, 0.12f, 0.40f }, { 0.02f, 0.38f, 0.40f }, { 0.80f, 0.42f, 0.04f },
                                                 { 0.75f, 0.74f, 0.70f }, { 0.60f, 0.10f, 0.32f }, { 0.12f, 0.40f, 0.14f }, { 0.78f, 0.62f, 0.08f }, { 0.34f, 0.12f, 0.46f } };
            const glm::vec3 c = kSwim[w.pick(10)] * w.range(0.9f, 1.1f);
            L.row[3] = glm::vec4(c, 0.0f); L.row[4] = glm::vec4(w.chance(0.75f) ? c : kSwim[w.pick(10)], 0.0f);
        }
    }
    // BEACH: THE STAFF (npc.cpp populate sets the bits of the look byte, which is the person's low byte: bit 7 = staff,
    // then bit 3 clear = the lifeguard - a yellow top over red shorts, a red swimsuit - and bit 3 set = the bartender -
    // a white shirt, dark trousers and a black apron; a white blouse and a black skirt).
    if (const uint8_t lk = uint8_t((person - 1u) & 0xFFu); d == npc::Dress::Beach && (lk & 0x80u)) {
        const bool bar = (lk & 0x08u) != 0;
        L.outfit = bar ? (L.female ? kOutfitBlouse : kOutfitBar) : (L.female ? kOutfitSwimsuit : kOutfitSwimTee);
        L.row[3] = glm::vec4(bar ? glm::vec3(0.78f, 0.78f, 0.75f) : L.female ? glm::vec3(0.66f, 0.03f, 0.03f) : glm::vec3(0.85f, 0.60f, 0.03f), L.row[3].w);
        L.row[4] = glm::vec4(bar ? glm::vec3(0.025f, 0.025f, 0.03f) : glm::vec3(0.66f, 0.03f, 0.03f), L.row[4].w);
        L.row[5].a = 0.0f;
    }
    // A PARAMEDIC (npc/medic.h): a high-vis yellow-green jacket, dark green trousers, black boots, no beard
    // over the collar; row 3's a = -1 tells shaders/people.glsl to lay reflective bands round the jacket
    // and the trousers (people_medic_bands).
    if (d == npc::Dress::Medic) {
        L.row[3] = glm::vec4(glm::vec3(0.50f, 0.66f, 0.03f) * r.range(0.95f, 1.05f), -1.0f);
        L.row[4] = glm::vec4(glm::vec3(0.035f, 0.11f, 0.05f) * r.range(0.9f, 1.1f), L.female ? 0.0f : L.row[4].w);
        L.row[5].a = 0.0f;
    }
    // A QUARRY WORKER (npc/quarry.h, the site's "dress worker"): a high-vis orange jacket with the bands, dark work
    // trousers, black boots; row 3's a = -2: the bands AND the helmet (region 8) as a white or yellow hard hat
    // (shaders/people.glsl people_medic_bands); row 2 says which.
    if (d == npc::Dress::Worker) {
        L.row[3] = glm::vec4(glm::vec3(0.88f, 0.30f, 0.02f) * r.range(0.95f, 1.05f), -2.0f);
        L.row[4] = glm::vec4(glm::vec3(0.03f, 0.04f, 0.07f) * r.range(0.9f, 1.1f), L.female ? 0.0f : L.row[4].w);
        L.row[2] = glm::vec4(r.chance(0.5f) ? glm::vec3(0.80f, 0.80f, 0.78f) : glm::vec3(0.82f, 0.62f, 0.04f), L.row[2].w);
        L.row[5].a = 0.0f;
    }
    // VIBE_PEOPLE_SCALP=<0..1>: every man's scalp hair that much (0 shaved), no hair cards (captures of a shaved head)
    if (static const char* sc = std::getenv("VIBE_PEOPLE_SCALP"); sc && !L.female) { L.row[1].w = float(std::atof(sc)); L.hair = false; }
    // VIBE_PEOPLE_OUTFIT=<n>[,<w>]: everybody who has outfit n (state/people.h kOutfit*: men 1-5, 9-11; women 0, 2, 4, 6-8, 12, 13) wears it - the women w if given (poke-through checks)
    static const int fo_m = std::getenv("VIBE_PEOPLE_OUTFIT") ? std::atoi(std::getenv("VIBE_PEOPLE_OUTFIT")) : -1;
    static const int fo_w = [] { const char* e = std::getenv("VIBE_PEOPLE_OUTFIT"); const char* c = e ? std::strchr(e, ',') : nullptr; return c ? std::atoi(c + 1) : (e ? std::atoi(e) : -1); }();
    if (const int fo = L.female ? fo_w : fo_m; fo >= 0 && fo < kPeopleOutfits) {
        const bool man_has = (fo >= kOutfitFatigues && fo <= kOutfitJacket) || (fo >= kOutfitSwim && fo <= kOutfitBar);
        const bool woman_has = fo == kOutfitKit || fo == kOutfitTee || fo == kOutfitWork || (fo >= kOutfitBlouse && fo <= kOutfitShorts) || fo >= kOutfitBikini;
        if (L.female ? woman_has : man_has) L.outfit = uint8_t(fo);
        if (!L.female && fo >= kOutfitSwim && L.build == 0) L.build = 6;          // (the beach outfits are made for the builds 1, 2 and 6)
    }
    // METAHUMANS (2026-12-08; engine/mh_people.h - stage 3: the cast). Who is one is chosen by a hash of their own, as every
    // draw above (the same on every machine that has the files and the setting); which of the cast they are by another, among
    // the identities made for the place (assets/people_mh/cast.txt, each a rig's "places": the beach's guests and staff,
    // the street and the bar, the offices, the airfield) and of their sex. people_mh 1 (the default): everybody at the beach
    // and half the civilians, office people and technicians elsewhere; 2 all but uniforms; 0 nobody. Each wears the outfit
    // its identity was made in, the tinted garments in the colours drawn above; its own hair and its colour; drawn as tall
    // as it was made. Medics and quarry workers keep their uniforms (MakeHuman); soldiers: THE SOLDIERS, below. The bartender, whom the player
    // talks to, is her own identity (nadia, place "bartender") and nobody else's.
    // (2026-12-09, agent cast2 - the owner: "make all people have the new human models": with people_mh above 0 EVERYBODY is a
    //  MetaHuman when the cast has somebody for them - mode 1 no longer half the civilians, office people and technicians; the
    //  paramedics, the workers and the police in UNIFORMS of the cast (engine/mh_people.h pick_uniform). The MakeHuman body stays
    //  the fallback: people_mh 0, no files, or nobody in the cast for a job.)
    if (const int mode = g_mh_mode; mode > 0) {
        const uint32_t lk = (person - 1u) & 0xFFu;
        const bool staff = d == npc::Dress::Beach && (lk & 0x80u) != 0, talker = staff && (lk & 0x08u) != 0;
        const uint32_t place = d == npc::Dress::Beach ? (staff ? mhp::kBeachStaff : mhp::kBeach)
                             : d == npc::Dress::Office ? mhp::kOffice
                             : (d == npc::Dress::Technician || d == npc::Dress::Garrison) ? mhp::kTech : mhp::kCivil;
        // The bartender is the MetaHuman made for her (the identity with "places bartender", nadia) - the default since
        // 2026-12-08 (agent "nadia": her lip sync on the MetaHuman face).
        static const bool kMhBar = !std::getenv("VIBE_MH_BARTENDER") || std::atoi(std::getenv("VIBE_MH_BARTENDER")) != 0;      // VIBE_MH_BARTENDER=0: the bartender stays MakeHuman (by default she is her MetaHuman, nadia)
        const bool pick = talker ? kMhBar : true;
        const uint32_t hi = ((person * 0x27d4eb2fu) ^ 0x165667b1u) >> 11;
        int k = pick ? mhp::pick_identity(g_mh_cast, g_mh_live, talker ? mhp::kBartender : place, L.female, hi) : -1;
        if (k < 0 && pick && !talker && place == mhp::kBeachStaff) k = mhp::pick_identity(g_mh_cast, g_mh_live, mhp::kBeach, L.female, hi);
        if (k < 0 && pick && place != mhp::kCivil && place != mhp::kBeach && place != mhp::kBeachStaff)
            k = mhp::pick_identity(g_mh_cast, g_mh_live, mhp::kCivil, L.female, hi);      // (nobody made for the offices / the airfield: a civilian)
        // THE DRESS RULES (2026-12-10, agent "castfix"; engine/mh_people.h Ctx, assets/people_mh/wear.txt): where somebody is seen - the
        // beach by day, its bar at night, the street, an office, a technician's work, a shop's till - and with it who of the cast he
        // is AND which of that identity's outfits he wears: one row of the table by a hash of the person. A context the table has
        // no rows for is as before (the place's identities above, the outfits' weights below).
        const uint32_t ctx = d == npc::Dress::Beach ? (staff ? 0u : (lk & 0x08u) ? mhp::kCtxBar : mhp::kCtxBeach)
                           : d == npc::Dress::Office ? (npc::is_shop_staff(uint8_t(lk)) ? mhp::kCtxShop : mhp::kCtxOffice)
                           : d == npc::Dress::Technician ? mhp::kCtxTech : d == npc::Dress::Civilian ? mhp::kCtxStreet : 0u;
        int wear = -1;
        if (ctx && pick) {
            uint32_t hw = person * 0x27d4eb2fu; hw ^= hw >> 15; hw *= 0x85EBCA6Bu; hw ^= hw >> 13; hw *= 0xC2B2AE35u; hw ^= hw >> 16;
            wear = mhp::pick_wear(g_mh_wear, g_mh_cast, ctx, L.female, hw);
            if (wear >= 0) { k = g_mh_wear.rows[size_t(wear)].id; L.female = g_mh_cast[k].female; }
            // (DRESSED FOR THE WAY HOME, engine/beach_dress.h: who she was on the sand, in her street row - or her bar row, or, with
            //  neither, somebody of the street; the change is made only out of sight)
            if (homeward && k >= 0) {
                if (const int hm = mhp::pick_home_wear(g_mh_wear, g_mh_cast, k, L.female, hw); hm >= 0) {
                    wear = hm; k = g_mh_wear.rows[size_t(hm)].id; L.female = g_mh_cast[k].female;
                }
            }
        }
        L.ctx = uint8_t(wear >= 0 ? g_mh_wear.rows[size_t(wear)].ctx : ctx);
        // THE SOLDIERS (2026-12-08; docs/ARCHITECTURE.md "MetaHuman soldiers"): a soldier is one of the identities made for the
        // place "army" (fatigues, vest and helmet in the body file), the garrison - and with it most of the service station's
        // guests, npc_impl.h dressed() - the same people off duty ("offduty"). Always, whatever the mode above 0. Without
        // those identities a soldier stays the MakeHuman one in his kit and the garrison is drawn as before.
        if (d == npc::Dress::Soldier || d == npc::Dress::Garrison) {
            const int ka = mhp::pick_identity(g_mh_cast, g_mh_live, d == npc::Dress::Soldier ? mhp::kArmy : mhp::kOffDuty, L.female, hi);
            k = ka >= 0 ? ka : d == npc::Dress::Soldier ? -1 : k;
        }
        // UNIFORMS (2026-12-09): a paramedic, a worker (the quarry, the road works, the race's pit), a police officer (npc.h is_police)
        // is one of the cast in the outfit made for that job, whatever the place's pick above; nobody for the job: a medic and a
        // worker stay the MakeHuman ones in their uniforms, an officer the garrison's.
        uint32_t job = d == npc::Dress::Medic ? mhp::kMedic : d == npc::Dress::Worker ? mhp::kWorker
                     : (d == npc::Dress::Garrison && npc::is_police(uint8_t(lk))) ? mhp::kPolice      // (the dress too: a car's driver carries the CAR's look byte - 8 of its 252 values read as police)
                     : (d == npc::Dress::Garrison && npc::is_pilot(uint8_t(lk))) ? mhp::kPilot : 0u;      // (2026-12-10, agent kit: the airfield's pilots - a white shirt with shoulder boards)
        // VIBE_MH_JOB=1: every civilian, office person, technician and garrison person wears a uniform - by turns a paramedic's, a
        // worker's, a police officer's (pictures of the uniforms without staging a call)
        if (static const bool kJobs = std::getenv("VIBE_MH_JOB") != nullptr; kJobs && !job &&
            (d == npc::Dress::Civilian || d == npc::Dress::Office || d == npc::Dress::Technician || d == npc::Dress::Garrison)) {
            static const uint32_t kJob[4] = { mhp::kMedic, mhp::kWorker, mhp::kPolice, mhp::kPilot };
            job = kJob[(person >> 8) % 4u];
        }
        int job_outfit = -1;
        if (job) {
            const mhp::UniformPick u = mhp::pick_uniform(g_mh_cast, g_mh_live, job, L.female, hi);
            wear = -1;      // (a uniform is the job's, whatever the place)
            if (u.id >= 0) { k = u.id; job_outfit = u.outfit; L.female = g_mh_cast[k].female; }
            else if (job == mhp::kPilot) {}      // (no pilot's outfit in the cast: the garrison off duty, as before)
            else if (job != mhp::kPolice) k = -1;
            // (2026-12-10, agent "cops"; the owner: "police men dressed as civilians and carrying guns") NO police uniform in the cast
            // (its files missing): an officer never keeps the garrison's off-duty pick above - civilian clothes with a rifle - but
            // is one of the soldiers in uniform; without those, the MakeHuman garrison body in fatigues (below).
            else {
                const int ka = mhp::pick_identity(g_mh_cast, g_mh_live, mhp::kArmy, L.female, hi);
                k = ka;
                if (ka >= 0) L.female = g_mh_cast[ka].female;
                else { L.outfit = L.female ? kOutfitKit : kOutfitFatigues; L.gear = 0; }
            }
        }
        // VIBE_MH_ID=<identity>: every MetaHuman person is that one of the cast (the cast sheet's pictures)
        static const int kOnly = std::getenv("VIBE_MH_ID") ? std::atoi(std::getenv("VIBE_MH_ID")) : -1;
        if (k >= 0 && kOnly >= 0 && kOnly < kMhIds && g_mh_live[kOnly]) { k = kOnly; L.female = g_mh_cast[k].female; if (wear >= 0 && g_mh_wear.rows[size_t(wear)].id != k) wear = -1; }
        if (k >= 0 && g_mh_eye[k] > 0.0f) {
            Rnd v(person * 0x9E3779B1u ^ 0x68E31DA4u);
            L.mh = k;
            L.build = kBuildMh + k;
            // WHICH OF ITS OUTFITS (2026-12-09; engine/mh_people.h Outfits): by the outfits' weights and a hash of the person and the
            // identity. VIBE_MH_OUTFIT=<k>: everybody wears their identity's outfit k (0 its first) when it has one (pictures).
            static const int kFit = std::getenv("VIBE_MH_OUTFIT") ? std::atoi(std::getenv("VIBE_MH_OUTFIT")) : -1;      // VIBE_MH_OUTFIT=<k>: every MetaHuman wears outfit k of its identity (0 = the one it was made in) when it has that many
            const mhp::Outfits& fits = g_mh_cast[k].outfits;
            // (SCENES, 2026-12-09: the beach's guests by day - swimwear - and the bar's at night - a summer dress -: bit 3 of a guest's
            //  look byte, npc.cpp THE BEACH)
            const uint32_t scene = d == npc::Dress::Beach && !staff && !homeward ? ((lk & 0x08u) ? mhp::kAtBar : mhp::kAtDay) : 0u;
            int oi = mhp::pick_outfit(fits, ((person * 0x85EBCA6Bu) ^ (uint32_t(k) * 0xC2B2AE35u)) >> 9, scene);
            if (wear >= 0) oi = g_mh_wear.rows[size_t(wear)].outfit;      // (THE DRESS RULES: the row's)
            if (job_outfit > 0) oi = job_outfit;
            if (kFit >= 0 && kFit <= int(fits.more.size()) && (kFit == 0 || fits.more[size_t(kFit) - 1].weight > 0.0f)) oi = kFit;
            if (wear >= 0 && oi != g_mh_wear.rows[size_t(wear)].outfit) wear = -1;      // (VIBE_MH_OUTFIT took another)
            L.outfit = mh_outfit_slot(oi);
            L.mh_fit = int8_t(oi);
            // (for the self-check, people_check: a context the table rules, drawn as a pair the table has not got - a forced identity or
            //  outfit, a job's uniform is no fault of the table's)
            L.off_rule = L.ctx && !job && !mhp::wear_allows(g_mh_wear, L.ctx, k, oi);
            L.gear = 0;
            L.hair = true;
            // (on the player's ruler, an adult: engine/mh_people.h drawn_scale - was eye / 1.73, 7.5 % bigger than the player)
            static const bool kOldSize = std::getenv("VIBE_MH_OLD_SIZE") != nullptr;      // VIBE_MH_OLD_SIZE=1: MetaHumans drawn at eye / 1.73 of the soldier, as before 2026-12-09 (to compare)
            L.height = L.width = kOldSize ? g_mh_eye[k] / 1.73f : mhp::drawn_scale(g_mh_eye[k], g_mh_player_eye, game::Player::kBodyScale, game::Player::kBodyEyeHeight);
            L.row[0] = glm::vec4(0.0f, 0.0f, 0.0f, float(g_mh_tile[k]));   // (the identity: its tile of the skin atlas - people.glsl people_mh_surface)
            L.row[1] = glm::vec4(g_mh_cast[k].hair * v.range(0.9f, 1.1f), 1.0f);
            L.row[2] = glm::vec4(kTops[v.pick(10)] * v.range(0.85f, 1.15f), 0.0f);      // (a third colour: a jacket, an over-shirt)
            // (the reflective bands - people.glsl people_mh_surface, as the MakeHuman uniforms: -1 a paramedic, -2 a worker)
            L.row[3].w = job_outfit > 0 && job == mhp::kMedic ? -1.0f : job_outfit > 0 && job == mhp::kWorker ? -2.0f
                       : job_outfit > 0 && job == mhp::kPolice ? -3.0f : 0.0f;      // (-3: the police marks - people.glsl people_mh_surface, 2026-12-10 "cops")
            L.row[4].w = 0.0f;
            // (2026-12-08, mh4c: the tinted garments in colours made for them - cargo trousers khaki, olive, grey; a hoodie grey,
            //  navy, burgundy ... - the rig's "tint" lines, one each by a hash of the person and the identity: the same
            //  person drawn as another identity wears other colours. The beach's staff keep their uniform's colours.)
            // (a further outfit brings its own colours - the bar's white shirt and black apron are the outfit's, staff or not)
            if (!staff || oi > 0) {
                const uint32_t ht = (person * 0x2C1B3C6Du) ^ (uint32_t(k) * 0x297A2D39u) ^ (uint32_t(oi) * 0x9E3779B1u);
                for (int s = 0; s < 3; ++s) {
                    glm::vec4& row = L.row[s == 0 ? 3 : s == 1 ? 4 : 2];
                    const std::vector<glm::vec3>& cols = oi > 0 ? fits.more[size_t(oi) - 1].tint[s] : g_mh_cast[k].tint[s];
                    const glm::vec3 c = mhp::pick_tint(std::span<const glm::vec3>(cols), (ht >> (7 + 5 * s)) ^ (ht * uint32_t(s + 1)), glm::vec3(-1.0f));
                    if (c.x >= 0.0f) row = glm::vec4(c * v.range(0.9f, 1.1f), row.w);
                }
            }
            // (THE DRESS RULES: a row's own colours - the shops' staff shirt, a technician's overall blue - and its reflective bands)
            if (wear >= 0) {
                const mhp::Wear& wr = g_mh_wear.rows[size_t(wear)];
                for (int s = 0; s < 3; ++s) if (wr.has_tint[s]) { glm::vec4& row = L.row[s == 0 ? 3 : s == 1 ? 4 : 2]; row = glm::vec4(wr.tint[s] * v.range(0.95f, 1.05f), row.w); }
                if (wr.bands) L.row[3].w = wr.bands == 1 ? -1.0f : -2.0f;
            }
        }
    }
    return L;
}

// A BULLET HOLE (2026-11-30). Where the bullet's path passes nearest a bone of the pose last
// drawn (the hit itself is on a box round the person, not on the body), that bone keeps the
// place and the way the bullet went, in its own rest space: the hole goes where the bone goes -
// as they fall, in the ragdoll, on the ground. Shown by people.glsl along the bullet's line, so it
// lands on whatever surface the body has there; on the far side, where it came out, a larger one.
void VulkanEngine::avatar_wound(MpAvatar& a, glm::vec3 hit, glm::vec3 dir) {
    const size_t nb = std::min<size_t>(body_bones_.size(), kSkinBones);
    if (a.pose_rows.size() < nb * 3 || glm::dot(dir, dir) < 1e-8f) return;
    glm::mat4 bm = a.model;
    if (!a.corpse && a.person) { const PersonLook L = people_look(a.person, a.dress); bm = bm * glm::scale(glm::mat4(1.0f), glm::vec3(L.width, L.height, L.width)); }
    const glm::mat4 inv = glm::inverse(bm);
    const glm::vec3 q(inv * glm::vec4(hit, 1.0f)), d = glm::normalize(glm::mat3(inv) * dir);
    const std::vector<glm::vec3>* g = a.build > 0 && a.build < kPeopleBuilds && people_ && people_->build_joints[a.build].size() >= nb ? &people_->build_joints[a.build] : nullptr;
    auto R_of = [&](size_t i) { const glm::vec4* r = &a.pose_rows[i * 3]; return glm::mat3(glm::vec3(r[0].x, r[1].x, r[2].x), glm::vec3(r[0].y, r[1].y, r[2].y), glm::vec3(r[0].z, r[1].z, r[2].z)); };
    auto T_of = [&](size_t i) { const glm::vec4* r = &a.pose_rows[i * 3]; return glm::vec3(r[0].w, r[1].w, r[2].w); };
    auto joint = [&](size_t i) { return R_of(i) * (g ? (*g)[i] : body_bones_[i].head) + T_of(i); };
    int best = -1; float bd = 0.35f; glm::vec3 at(0.0f);
    for (size_t c = 0; c < nb; ++c) {
        const int p = body_bones_[c].parent;
        if (p < 0) continue;
        const glm::vec3 s0 = joint(size_t(p)), s = joint(c) - s0;
        const float l2 = glm::dot(s, s);
        if (l2 < 0.03f * 0.03f) continue;
        // (the nearest points of the bullet's line and the bone's span)
        const glm::vec3 w0 = s0 - q;
        const float b = glm::dot(s, d), e = glm::dot(d, w0), den = l2 - b * b;
        float t = den > 1e-8f ? (b * e - glm::dot(s, w0)) / den : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const glm::vec3 x = s0 + s * t;
        const glm::vec3 on = q + d * glm::dot(x - q, d);
        const float dd = glm::distance(x, on);
        if (dd < bd) { bd = dd; best = p; at = on; }      // (on the bullet's own line: the hole is shown along it)
    }
    if (best < 0) return;
    const glm::mat3 Rt = glm::transpose(R_of(size_t(best)));
    MpAvatar::Wound& w = a.wounds[a.wound_next++ % a.wounds.size()];
    w.bone = best;
    w.c = Rt * (at - T_of(size_t(best)));
    w.n = Rt * -d;
    w.born = now_ms() * 0.001;
    w.size = 1.0f;
}

bool VulkanEngine::metahumans_available() const {
    return people_ && (people_->mh_ok[0] || people_->mh_ok[1]);
}

int VulkanEngine::player_mh_build(int choice) const {
    // (2026-12-09: choice 1 is the identity made for the player - "places player", the soldier out of uniform - when the cast
    //  has one; else the cast's first man as before. 2 the woman. The wire carries the choice, not the identity.)
    if (choice == 1 && people_)
        for (int i = 0; i < kMhIds; ++i)
            if (people_->mh_ok[i] && (people_->mh_rig[i].places & mhp::kPlayer)) return kBuildMh + i;
    const int k = choice - 1;
    return k >= 0 && k < kMhIds && people_ && people_->mh_ok[k] ? kBuildMh + k : 0;
}

// THE PLAYER'S OUTFIT (2026-12-11, agent "uniform"; docs/ARCHITECTURE.md "The player's uniform"). A player's look is CHOSEN, not
// a hash: by the outfit's NAME (the .outfits file's: "uniform" - Ritler's field uniform - on the player's identity), resolved
// against the body he has now, so a change of body (player_mh) keeps the choice where that body has the outfit too. A story
// scene's player actor with `outfit <name>` wins while it plays (story_player_outfit). Sent as PlayerState::outfit (protocol 54).
bool VulkanEngine::player_outfit_set(std::string_view name) {
    player_outfit_name_ = std::string(name);
    const int mh = people_ ? mh_of_build(player_build_) : -1;
    return mh >= 0 && people_->mh_ok[mh] && mhp::find_outfit(people_->mh_rig[mh].outfits, name) >= 0;
}
int VulkanEngine::player_outfit_now() const {
    const int mh = people_ ? mh_of_build(player_build_) : -1;
    if (mh < 0 || !people_->mh_ok[mh]) return 0;
    std::string_view name = player_outfit_name_;
    if (std::string_view s; story_player_outfit(s)) name = s;
    return std::max(mhp::find_outfit(people_->mh_rig[mh].outfits, name), 0);
}

// The build somebody is posed and drawn on: theirs, when its body in their outfit is there
// (else the soldier's - the files of the builds are missing).
int VulkanEngine::people_body_build(uint32_t person, uint8_t dress) const {
    if (!person || !people_ || !people_->ok) return 0;
    const PersonLook L = people_look(person, dress);
    if (L.build <= 0 || L.build >= kPeopleBuilds) return 0;
    return people_->build_joints[L.build].empty() || !people_->bodies[L.build][L.outfit][0].index_count ? 0 : L.build;
}

void VulkanEngine::init_people() {
    destroy_people();
    people_ = new PeopleState();
    PeopleState& P = *people_;
    static const char* kOutfit[kPeopleOutfits] = { "kit", "fatigues", "tee", "civil", "work", "jacket", "blouse", "jeans", "shorts", "swim", "swimtee", "bar", "bikini", "swimsuit" };
    static const char* kLod[kBodyLods] = { "", "_lod1", "_lod2" };
    int files = 0;
    size_t bytes = 0;
    auto load = [&](const std::string& name, SkinMesh& m, std::vector<glm::vec3>* joints = nullptr) {
        if (!load_skin_mesh((name + ".qchar").c_str(), m, false, false, joints)) return false;
        ++files; bytes += size_t(m.vertex_count) * 2 * sizeof(Vertex) + size_t(m.index_count) * 4;
        return true;
    };
    // the soldier's body: people_body_<outfit> (the kit is the player's own, body_lod_); a build's:
    // people_body_<outfit>_b<build>, only the outfits it has. Its joints come with its files.
    for (int b = 0; b < kPeopleBuilds; ++b)
        for (int o = b == 0 ? 1 : 0; o < kPeopleOutfits; ++o)
            for (int l = 0; l < kBodyLods; ++l) {
                const std::string name = std::string("people_body_") + kOutfit[o] + (b ? "_b" + std::to_string(b) : std::string()) + kLod[l];
                load(name, P.bodies[b][o][l], b && P.build_joints[b].empty() ? &P.build_joints[b] : nullptr);
            }
    // (a build's pose is worked out parent before child: the skeleton's order must allow it)
    for (size_t i = 0; i < body_bones_.size(); ++i)
        if (body_bones_[i].parent >= int(i)) { for (auto& j : P.build_joints) j.clear(); log::warn("[people] the skeleton has a child before its parent: no builds"); break; }
    for (int h = 0; h < kPeopleHeads; ++h)
        for (int l = 0; l < kBodyLods; ++l) {
            load("people_head_" + std::to_string(h) + kLod[l], P.heads[h][l]);
            if (l < 2) load("people_hair_" + std::to_string(h) + kLod[l], P.hair[h][l]);
        }
    for (int l = 0; l < 2; ++l) load(std::string("people_helmet") + kLod[l], P.helmet[l]);
    for (int h = 0; h < kPeopleHeads; ++h) load("people_cap_" + std::to_string(h), P.cap[h][0]);
    P.ok = P.heads[0][0].index_count > 0;
    // THE METAHUMANS (2026-12-08; engine/mh_people.h, tools/character/make_mh_people.py): assets/people_mh is git-ignored
    // (the MetaHuman licence) - without it nobody is one. Each identity: the body in its outfit, the head, the hair, three
    // levels each, and its rig (the extra joints). The build's joints are the files' first 62; the extras' rest places
    // the rows after them.
    // THE CAST (stage 3): assets/people_mh/cast.txt - "mh <identity> <name> [<tile>]" a line; the tile is the person's place in
    // the skin atlas (world_textures.cpp, people.glsl people_mh_surface) - the identity's own number when the line has none. Without the list (stage 1's folder): the man and the woman.
    for (int k = 0; k < kMhIds; ++k) { P.mh_name[k].clear(); g_mh_tile[k] = k; }
    {
        std::vector<uint8_t> text;
        if (segpack::read_file_or_packed("assets/people_mh/cast.txt", text)) {
            std::istringstream in(std::string(reinterpret_cast<const char*>(text.data()), text.size()));
            std::string line;
            while (std::getline(in, line)) {
                std::istringstream l(line);
                std::string w, name; int id = -1;
                if (l >> w >> id >> name && w == "mh" && id >= 0 && id < kMhIds) { P.mh_name[id] = name; P.mh_count = std::max(P.mh_count, id + 1); int tile = -1; if (l >> tile && tile >= 0) g_mh_tile[id] = tile; }
            }
        } else { P.mh_name[0] = "man"; P.mh_name[1] = "woman"; P.mh_count = 2; }
    }
    for (int k = 0; k < kMhIds; ++k) {
        g_mh_eye[k] = 0.0f;
        g_mh_live[k] = false;
        if (P.mh_name[k].empty()) continue;
        const std::string who = "mh_" + P.mh_name[k];
        std::vector<glm::vec3> joints;
        const int b = kBuildMh + k;
        bool all = load(who + "_body_lod0", P.bodies[b][kOutfitTee][0], &joints);
        for (int l = 1; l < kBodyLods && all; ++l) load(who + "_body" + kLod[l], P.bodies[b][kOutfitTee][l]);
        for (int l = 0; l < kBodyLods && all; ++l) {
            all = all && load(who + "_head" + (l ? kLod[l] : "_lod0"), P.mh_head[k][l]);
            load(who + "_hair" + (l ? kLod[l] : "_lod0"), P.mh_hair[k][l]);
        }
        std::vector<uint8_t> text;
        std::string why;
        if (all && (!segpack::read_file_or_packed("assets/people_mh/" + who + ".rig", text) ||
                    !mhp::parse_rig(std::string_view(reinterpret_cast<const char*>(text.data()), text.size()), P.mh_rig[k], &why))) {
            log::warnf("[people] %s.rig: %s - not a MetaHuman", who.c_str(), why.empty() ? "missing" : why.c_str());
            all = false;
        }
        for (mhp::Extra& e : P.mh_rig[k].extras)
            if (size_t(e.row) < joints.size()) e.rest = joints[size_t(e.row)];
            else all = false;
        if (!all || joints.size() < body_bones_.size()) { P.build_joints[b].clear(); continue; }
        joints.resize(body_bones_.size());
        P.build_joints[b] = std::move(joints);
        // ITS FURTHER OUTFITS (engine/mh_people.h Outfits; the cook's --outfit): mh_<who>.outfits and each one's body files. An
        // outfit whose files are missing keeps its place in the list with weight 0 (the hash picks the same on every machine
        // that has the same folder).
        if (std::vector<uint8_t> ot; segpack::read_file_or_packed("assets/people_mh/" + who + ".outfits", ot) &&
                                     mhp::parse_outfits(std::string_view(reinterpret_cast<const char*>(ot.data()), ot.size()), P.mh_rig[k].outfits)) {
            for (size_t i = 0; i < P.mh_rig[k].outfits.more.size(); ++i) {
                mhp::Outfit& o = P.mh_rig[k].outfits.more[i];
                const int slot = mh_outfit_slot(int(i) + 1);
                bool got = load(who + "_body_" + o.name + "_lod0", P.bodies[b][slot][0]);
                for (int l = 1; l < kBodyLods && got; ++l) load(who + "_body_" + o.name + kLod[l], P.bodies[b][slot][l]);
                if (!got) o.weight = 0.0f;
                if (got && o.hat)
                    for (int l = 0; l < kBodyLods; ++l)
                        if (const std::string hn = who + "_hair_" + o.name + (l ? kLod[l] : "_lod0"); segpack::file_or_packed_exists("assets/people_mh/" + hn + ".qchar")) load(hn, P.mh_hat_hair[k][i][l]);
                log::infof("[people] MetaHuman %d %s: outfit %zu '%s' weight %.2f%s, %u / %u / %u triangles", k, who.c_str() + 3, i + 1, o.name.c_str(), double(o.weight),
                           got ? "" : " (files missing)", P.bodies[b][slot][0].index_count / 3, P.bodies[b][slot][1].index_count / 3, P.bodies[b][slot][2].index_count / 3);
            }
        }
        if (segpack::file_or_packed_exists("assets/people_mh/" + who + "_body_fp_lod0.qchar")) load(who + "_body_fp_lod0", P.mh_body_fp[k]);
        P.mh_ok[k] = true;
        g_mh_eye[k] = P.mh_rig[k].eye_m;
        static_assert(kMhIds <= people_caps::kMhGirths, "people_caps.h g_mh_girth holds one number an identity");
        people_caps::g_mh_girth[k] = P.mh_rig[k].girth;
        g_mh_cast[k] = P.mh_rig[k];
        g_mh_live[k] = true;
        g_mh_names[k] = P.mh_name[k];
        if ((P.mh_rig[k].places & mhp::kPlayer) && g_mh_eye[k] > 0.0f) g_mh_player_eye = g_mh_eye[k];
        log::infof("[people] MetaHuman %d %s: body %u / %u / %u triangles, head %u, hair %u, %zu extra joints, eyes at %.2f m", k, who.c_str() + 3,
                   P.bodies[b][kOutfitTee][0].index_count / 3, P.bodies[b][kOutfitTee][1].index_count / 3, P.bodies[b][kOutfitTee][2].index_count / 3,
                   P.mh_head[k][0].index_count / 3, P.mh_hair[k][0].index_count / 3, P.mh_rig[k].extras.size(), double(g_mh_eye[k]));
    }
    // THE DRESS RULES (2026-12-10, agent "castfix"; engine/mh_people.h Ctx): assets/people_mh/wear.txt - who is seen where in what.
    // And THE CAST'S AUDIT, once: what of an identity's files is missing, a skin tile past the atlas, a line of the table that
    // names nobody. `[castcheck]` in the log; a person drawn wrongly is people_check's line (draw_player_body).
    {
        g_mh_wear = mhp::Wardrobe{};
        std::vector<uint8_t> wt;
        const bool any = P.mh_count > 0 && std::any_of(std::begin(P.mh_ok), std::end(P.mh_ok), [](bool b) { return b; });
        if (segpack::read_file_or_packed("assets/people_mh/wear.txt", wt))
            mhp::parse_wear(std::string_view(reinterpret_cast<const char*>(wt.data()), wt.size()), g_mh_names, g_mh_cast, g_mh_live, g_mh_wear);
        else if (any) log::warnf("[castcheck] assets/people_mh/wear.txt missing - no dress rules: everybody wears his identity's first outfit anywhere");
        for (const std::string& f : g_mh_wear.faults) log::warnf("[castcheck] wear.txt %s", f.c_str());
        int faults = int(g_mh_wear.faults.size());
        // (the skin atlas' tiles: 2048 x 1024 each - its PNG header, when the file is loose)
        int tiles = 0;
        if (std::ifstream png("assets/people_mh/mh_skin_c.png", std::ios::binary); png) {
            unsigned char hd[24] = {};
            if (png.read(reinterpret_cast<char*>(hd), 24)) {
                const uint32_t w = (uint32_t(hd[16]) << 24) | (uint32_t(hd[17]) << 16) | (uint32_t(hd[18]) << 8) | hd[19], h = (uint32_t(hd[20]) << 24) | (uint32_t(hd[21]) << 16) | (uint32_t(hd[22]) << 8) | hd[23];
                tiles = int(w / 2048u) * int(h / 1024u);
            }
        }
        for (int k = 0; k < kMhIds; ++k) {
            if (P.mh_name[k].empty()) continue;
            const char* who = P.mh_name[k].c_str();
            if (!P.mh_ok[k]) { log::warnf("[castcheck] identity %d %s: its body, head or rig files are missing - nobody is drawn as %s", k, who, who); ++faults; continue; }
            const int b = kBuildMh + k;
            for (int l = 1; l < kBodyLods; ++l) {
                if (!P.bodies[b][kOutfitTee][l].index_count) { log::warnf("[castcheck] identity %d %s: body level %d missing (the level above is drawn)", k, who, l); ++faults; }
                if (!P.mh_head[k][l].index_count) { log::warnf("[castcheck] identity %d %s: head level %d missing", k, who, l); ++faults; }
                if (P.mh_hair[k][0].index_count && !P.mh_hair[k][l].index_count) { log::warnf("[castcheck] identity %d %s: hair level %d missing (bald from a distance)", k, who, l); ++faults; }
            }
            if (!P.mh_hair[k][0].index_count) log::infof("[castcheck] identity %d %s: no hair cards (a cut painted on the scalp - or its hair files are missing)", k, who);
            if (tiles > 0 && g_mh_tile[k] >= tiles) { log::warnf("[castcheck] identity %d %s: skin tile %d is past the skin atlas' %d tiles - somebody else's skin or none", k, who, g_mh_tile[k], tiles); ++faults; }
            for (size_t i = 0; i < P.mh_rig[k].outfits.more.size(); ++i) {
                const mhp::Outfit& o = P.mh_rig[k].outfits.more[i];
                const int slot = mh_outfit_slot(int(i) + 1);
                if (o.weight <= 0.0f && !P.bodies[b][slot][0].index_count) { log::warnf("[castcheck] identity %d %s: outfit '%s' has no files - never worn", k, who, o.name.c_str()); ++faults; }
                else for (int l = 1; l < kBodyLods; ++l) if (!P.bodies[b][slot][l].index_count) { log::warnf("[castcheck] identity %d %s: outfit '%s' level %d missing", k, who, o.name.c_str(), l); ++faults; }
            }
        }
        if (any) {
            int rows[6] = {};
            for (const mhp::Wear& r : g_mh_wear.rows) for (int c = 0; c < 6; ++c) if (r.ctx == (1u << c)) ++rows[c];
            log::infof("[castcheck] the cast: %d fault(s); dress rules: beach %d, bar %d, street %d, office %d, tech %d, shop %d rows; skin atlas %d tiles", faults, rows[0], rows[1], rows[2], rows[3], rows[4], rows[5], tiles);
        }
    }
    // THE RAY-TRACED COPIES, one kind for each build (state/body_rt_kinds.h; body_rt.cpp): the build at its barest - what
    // every outfit of it lies on or outside of - and a head, level of detail 2. Read once more into the ray tracer's lists.
    {
        std::vector<RtBodyKind>& kinds = rt_body_kinds();
        kinds.resize(1);
        static const bool kOld = std::getenv("VIBE_BODY_RT_ONE") != nullptr;      // VIBE_BODY_RT_ONE=1: everybody's ray-traced copy is the soldier in his kit, as before 2026-12-06 (to compare)
        for (int b = 0; b < kPeopleBuilds && P.ok && !kOld && !body_rt_idx_.empty(); ++b) {
            const bool woman = b >= kBuildWoman && b < kBuildWoman + 3;
            const int mh = mh_of_build(b);       // (a MetaHuman: its body in its one outfit, its own head)
            const std::string body = mh >= 0 ? "mh_" + P.mh_name[mh] + "_body_lod2.qchar"
                                   : b == 0 ? std::string("people_body_tee_lod2.qchar")
                                            : std::string("people_body_") + (woman ? "bikini" : "swim") + "_b" + std::to_string(b) + "_lod2.qchar";
            const std::string head = mh >= 0 ? "mh_" + P.mh_name[mh] + "_head_lod2.qchar" : woman ? "people_head_8_lod2.qchar" : "soldier_head_lod2.qchar";
            if (mh >= 0 && !P.mh_ok[mh]) { kinds.push_back(RtBodyKind{}); continue; }      // (an identity the cast has not got: an empty kind, the build count stays)
            RtBodyKind k{ uint32_t(body_rt_rest_.size()), 0u, uint32_t(body_rt_idx_.size()), 0u };
            SkinMesh tmp{};
            auto kill = [&](SkinMesh& m) { destroy_mesh(allocator_, m.rest); destroy_mesh(allocator_, m.skin); m = SkinMesh{}; };
            if (load_skin_mesh(body.c_str(), tmp, false, true)) {
                kill(tmp);
                if (load_skin_mesh(head.c_str(), tmp, false, true)) kill(tmp);
                k.vcount = uint32_t(body_rt_rest_.size()) - k.vfirst;
                k.icount = uint32_t(body_rt_idx_.size()) - k.ifirst;
                for (uint32_t i = k.ifirst; i < k.ifirst + k.icount; ++i) body_rt_idx_[i] -= k.vfirst;      // (from the kind's first vertex)
            }
            kinds.push_back(k);
        }
        // (2026-12-09: a MetaHuman's further outfits, after the builds' kinds - mh_outfit_rt_kind. A fitted shirt lies INSIDE
        //  the loose T-shirt of the identity's first outfit: with that as its copy the shirt was in its own shadow in patches.)
        if (kinds.size() == size_t(1 + kPeopleBuilds))
            for (int m = 0; m < kMhIds; ++m)
                for (int o = 1; o <= mhp::kMaxOutfits; ++o) {
                    RtBodyKind k{ uint32_t(body_rt_rest_.size()), 0u, uint32_t(body_rt_idx_.size()), 0u };
                    SkinMesh tmp{};
                    auto kill = [&](SkinMesh& x) { destroy_mesh(allocator_, x.rest); destroy_mesh(allocator_, x.skin); x = SkinMesh{}; };
                    const std::vector<mhp::Outfit>& more = P.mh_rig[m].outfits.more;
                    if (P.mh_ok[m] && size_t(o) <= more.size() && more[size_t(o) - 1].weight > 0.0f &&
                        load_skin_mesh(("mh_" + P.mh_name[m] + "_body_" + more[size_t(o) - 1].name + "_lod2.qchar").c_str(), tmp, false, true)) {
                        kill(tmp);
                        if (load_skin_mesh(("mh_" + P.mh_name[m] + "_head_lod2.qchar").c_str(), tmp, false, true)) kill(tmp);
                        k.vcount = uint32_t(body_rt_rest_.size()) - k.vfirst;
                        k.icount = uint32_t(body_rt_idx_.size()) - k.ifirst;
                        for (uint32_t i = k.ifirst; i < k.ifirst + k.icount; ++i) body_rt_idx_[i] -= k.vfirst;
                    }
                    kinds.push_back(k);
                }
        log::infof("[body] ray-traced copies: %zu kinds, %zu vertices, %zu triangles in all", kinds.size(), body_rt_rest_.size(), body_rt_idx_.size() / 3);
    }
    if (body_bones_.size() > size_t(kLookRow / 3)) { log::warnf("[people] %zu bones: no room for the look block - everybody is the soldier", body_bones_.size()); P.ok = false; }
    log::infof("[people] %d meshes (%.1f MB on the GPU)%s", files, double(bytes) / 1048576.0,
               P.ok ? "" : " - not all there: everybody is the soldier (blender -b soldier.blend --python tools/character/make_people.py)");
    init_face_morph();          // (the full-detail heads' face shapes: people/face_morph.cpp)
    init_limb_guard();          // (each build's shapes for "no limb inside a body": people/limb_guard.cpp)
}

void VulkanEngine::destroy_people() {
    destroy_face_morph();
    destroy_limb_guard();
    if (!people_) return;
    PeopleState& P = *people_;
    auto kill = [&](SkinMesh& m) { destroy_mesh(allocator_, m.rest); destroy_mesh(allocator_, m.skin); m = SkinMesh{}; };
    for (auto& b : P.bodies) for (auto& o : b) for (SkinMesh& m : o) kill(m);
    for (auto& o : P.heads) for (SkinMesh& m : o) kill(m);
    for (auto& o : P.hair) for (SkinMesh& m : o) kill(m);
    for (SkinMesh& m : P.helmet) kill(m);
    for (auto& o : P.cap) for (SkinMesh& m : o) kill(m);
    for (auto& o : P.mh_head) for (SkinMesh& m : o) kill(m);      // (the MetaHumans' heads and hair were left at shutdown before 2026-12-08)
    for (auto& o : P.mh_hair) for (SkinMesh& m : o) kill(m);
    for (auto& o : P.mh_hat_hair) for (auto& h : o) for (SkinMesh& m : h) kill(m);
    for (SkinMesh& m : P.mh_body_fp) kill(m);
    sway_shutdown();
    delete people_;
    people_ = nullptr;
}

}  // namespace vibe
