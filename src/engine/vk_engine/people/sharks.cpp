// SHARKS IN THE SEA (2026-12-03, the owner: "make sharks in the sea with realistic animations. high
// quality model in blender").
//
//   THE ANIMAL   npc/shark.h: where each one is, what it wants, how its body moves - plain numbers
//                and step(dt), nothing of the engine in it (tests/test_shark.cpp, [shark]).
//   THE MODEL    tools/shark/make_shark.py -> assets/shark/shark_lod0..2.qsk: one skinned mesh at
//                three levels - a spine of 13 bones, a jaw, the upper jaw's teeth, two pectoral fins.
//   THE POSE     here, from the animal's numbers - no animation system, no clips: the spine's joints
//                are laid along the travelling wave (shark::pose_spine: the body keeps its length),
//                the jaw swings by `jaw`, the upper teeth come down with it, the snout lifts for the
//                bite, the pectoral fins trim (up for a climb, against each other in a turn). The
//                matrices go into the people's bone palette (body_push_rows) and the GPU skins the
//                mesh with the people's vertex shader (cube_skin.vert) - so each vertex also has its
//                place in LAST frame's pose, and the picture's motion is the body's own (no smear).
//   DRAWN        with the skinned pipeline after the people (draw_sharks), and before that into the
//                depth pre-pass (draw_sharks_depth): the water shows what is in it by a cut-out that
//                looks for it there, as for the fish and the weed. The skin is a material of its own
//                (shaders/shark_skin.glsl, normal index -17). Under the water cube.frag tints it by
//                depth like every mesh.
//   THE PLAYER   in the water within a great white's senses: it comes, circles, attacks - a bite
//                takes health like any other hurt (and sends the player back where the session
//                began with none left). Bolts hit them (shark_bolt_hits, beside npc_bolt_hits): blood,
//                they bolt; out of health they roll belly-up and sink. A bolt in flight near one, or
//                a blast (spawn_explosion -> sharks_noise), frightens them off.
//   WHERE        the home world's open sea, streamed round the camera (shark::stream: five within
//                ~290 m, made 110 - 190 m off, freed beyond); nothing at start-up but the three files.
//
// VIBE_NO_SHARKS=1: none. VIBE_LOG_SHARKS=1: every two seconds each one's kind, mood, place, depth,
// speed and the step's cost. VIBE_TEST_SHARK="dist[,turn,phase,jaw,kind,up]": one HELD in front of the
// camera - dist metres ahead, heading turned by `turn` rad from the view (1.571: broadside, swimming to
// the right), the tail beat's phase held at `phase` rad (negative: it beats on the spot), jaw 0..1,
// kind 0 great white / 1 reef shark, `up` metres above the eye (-100: at the surface, its fin out). VIBE_TEST_SHARK_PREY=1: the camera is
// somebody in the water (also while flying). VIBE_TEST_SHARK_NEAR=<m>: they are made m .. 2 m metres
// off instead of 110 .. 190. VIBE_TEST_SHARK_MOOD=surface: all of them swim with the fin out.
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/server_world.h"
#include "engine/vk_engine/state/multiplayer.h"
#include "engine/audio.h"
#include "engine/globe.h"
#include "engine/log.h"
#include "engine/mesh.h"
#include "engine/seg_pack.h"
#include "engine/vk_pipelines.h"
#include "npc/shark.h"

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace vibe {

namespace {
namespace sk = npc::shark;

constexpr int kLods = 3;
struct Level { Mesh rest{}, skin{}; uint32_t index_count = 0; };
struct Bone { int parent = -1; glm::vec3 head{0.0f}, tail{0.0f}; };
struct Shown {                    // one shark as drawn this frame
    uint32_t id = 0;
    glm::mat4 model{1.0f}, prev_model{1.0f};
    int palette = -1, palette_prev = -1;
    int lod = 0;
    glm::vec3 tint{1.0f};
    uint64_t frame = 0;
    float wake_t = 0.0f;
};
struct Sharks {
    bool tried = false, ok = false;
    Level lod[kLods];
    std::vector<Bone> bones;
    int n_spine = 0, jaw = -1, ujaw = -1, pec_l = -1, pec_r = -1;
    sk::World& world = srv_world().sharks;      // (the server module's world: the host's sharks are everybody's - a client is told them, src/server)
    std::vector<Shown> shown;       // kept from frame to frame (the pose of the frame before)
    std::vector<const Shown*> draw; // this frame's
    VkPipeline depth_pipeline = VK_NULL_HANDLE;
    bool depth_failed = false;
    bool test_made = false;
    float test_phase = -1.0f;
    float log_t = 0.0f, ms_acc = 0.0f; int ms_n = 0;
    std::vector<glm::vec4> rows;
};
Sharks& SH() { static Sharks s; return s; }
bool sharks_off() { static const bool off = std::getenv("VIBE_NO_SHARKS") != nullptr; return off; }

const char* mood_name(sk::Mood m) {
    static const char* n[] = { "cruise", "circle", "surface", "stalk", "orbit", "attack", "leave", "flee", "dying", "dead", "held" };
    return n[int(m)];
}

glm::mat4 model_of(const sk::Shark& s) {
    const float sc = sk::scale_of(s);
    glm::mat4 M = glm::translate(glm::mat4(1.0f), s.pos);
    M = glm::rotate(M, -s.yaw, glm::vec3(0.0f, 1.0f, 0.0f));
    M = glm::rotate(M, s.pitch, glm::vec3(1.0f, 0.0f, 0.0f));
    M = glm::rotate(M, s.roll, glm::vec3(0.0f, 0.0f, 1.0f));
    // (the reef shark: the same animal, slimmer)
    return glm::scale(M, s.kind == 1 ? glm::vec3(sc * 0.86f, sc * 0.88f, sc) : glm::vec3(sc));
}

void put_rows(std::vector<glm::vec4>& rows, size_t bone, const glm::mat4& M) {
    rows[bone * 3 + 0] = glm::vec4(M[0][0], M[1][0], M[2][0], M[3][0]);
    rows[bone * 3 + 1] = glm::vec4(M[0][1], M[1][1], M[2][1], M[3][1]);
    rows[bone * 3 + 2] = glm::vec4(M[0][2], M[1][2], M[2][2], M[3][2]);
}

// The pose: every bone's matrix (model space, rest -> posed), three rows a bone.
void pose(const Sharks& S, const sk::Shark& s, std::vector<glm::vec4>& rows) {
    const size_t nb = S.bones.size();
    rows.assign(nb * 3, glm::vec4(0.0f));
    const int n = S.n_spine;
    float z[32]; glm::vec2 joint[32]; float heading[32];
    for (int k = 0; k < n; ++k) z[k] = S.bones[size_t(k)].head.z + sk::kOriginBack;
    const float z_end = S.bones[size_t(n - 1)].tail.z + sk::kOriginBack;
    const float sc = sk::scale_of(s);
    // (the bend along the path: the turn's curvature, in the model's metres)
    const float curve = s.yaw_rate / std::max(s.speed, 0.6f) * sc;
    sk::pose_spine(z, n, z_end, s.phase, s.beat, curve, joint, heading);
    const glm::mat4 I(1.0f);
    std::vector<glm::mat4> M(nb, I);
    // the snout lifts as the jaws open
    const float lift = 0.22f * s.jaw * s.jaw;
    for (int k = 0; k < n; ++k) {
        const glm::vec3 h = S.bones[size_t(k)].head;
        glm::vec3 pivot_rest = h, pivot(joint[k].x, h.y, joint[k].y - sk::kOriginBack);
        glm::mat4 R = glm::rotate(I, heading[k], glm::vec3(0.0f, 1.0f, 0.0f));
        if (k == 0 && n > 1) {
            // the head turns about the joint behind it (its own "head" is the snout's tip)
            pivot_rest = S.bones[1].head;
            pivot = glm::vec3(joint[1].x, pivot_rest.y, joint[1].y - sk::kOriginBack);
            R = glm::rotate(R, lift, glm::vec3(1.0f, 0.0f, 0.0f));
        }
        M[size_t(k)] = glm::translate(I, pivot) * R * glm::translate(I, -pivot_rest);
    }
    auto about = [&](int bone, int parent, glm::vec3 at, float angle, glm::vec3 axis) {
        if (bone < 0) return;
        M[size_t(bone)] = M[size_t(parent)] * glm::translate(I, at) * glm::rotate(I, angle, axis) * glm::translate(I, -at);
    };
    if (S.jaw >= 0) about(S.jaw, 0, S.bones[size_t(S.jaw)].head, -0.62f * s.jaw, glm::vec3(1.0f, 0.0f, 0.0f));
    if (S.ujaw >= 0) M[size_t(S.ujaw)] = M[0] * glm::translate(I, glm::vec3(0.0f, -0.052f, -0.018f) * glm::smoothstep(0.1f, 0.8f, s.jaw));
    // the pectoral fins: both tilt up for a climb and down for a dive, against each other in a turn,
    // and droop a little in a rush (they are the animal's planes)
    for (int side = 0; side < 2; ++side) {
        const int b = side == 0 ? S.pec_l : S.pec_r;
        if (b < 0) continue;
        const Bone& B = S.bones[size_t(b)];
        const glm::vec3 span = glm::normalize(B.tail - B.head);
        const float sgn = side == 0 ? -1.0f : 1.0f;          // (the left fin's span runs to -x)
        const float trim = glm::clamp(s.pitch * 0.5f, -0.2f, 0.2f) + sgn * glm::clamp(s.yaw_rate * 0.22f, -0.2f, 0.2f);
        // (turning about the span: for the right fin a positive angle lifts the leading edge)
        const float droop = 0.10f * glm::clamp(s.speed / 6.0f, 0.0f, 1.0f) + 0.04f * std::sin(s.phase * 0.5f + float(side));
        const int parent = glm::clamp(B.parent, 0, n - 1);
        M[size_t(b)] = M[size_t(parent)] * glm::translate(I, B.head) * glm::rotate(I, sgn * trim, span) * glm::rotate(I, -sgn * droop, glm::vec3(0.0f, 0.0f, 1.0f)) * glm::translate(I, -B.head);
    }
    for (size_t b = 0; b < nb; ++b) put_rows(rows, b, M[b]);
}

bool load_level(const char* file, Level& out, std::vector<Bone>* bones, std::vector<std::string>* names, VkDevice dev, VmaAllocator alloc, VkQueue q, uint32_t qf) {
    std::vector<uint8_t> bytes;
    if (!segpack::read_file_or_packed(file, bytes) || bytes.size() < 16) return false;
    size_t at = 0;
    auto rd = [&](void* to, size_t n) { if (at + n > bytes.size()) return false; std::memcpy(to, bytes.data() + at, n); at += n; return true; };
    char magic[4]{}; uint32_t nb = 0, nv = 0, ni = 0;
    rd(magic, 4); rd(&nb, 4); rd(&nv, 4); rd(&ni, 4);
    if (std::memcmp(magic, "QSK1", 4) != 0 || nb == 0 || nb > 60 || nv == 0 || nv > 500000 || ni < 3 || ni % 3 != 0 || ni > 3000000) return false;
    std::vector<Bone> bl(nb);
    for (uint32_t i = 0; i < nb; ++i) {
        char name[32]{}; int32_t parent = -1;
        if (!rd(name, 32) || !rd(&parent, 4) || !rd(&bl[i].head, 12) || !rd(&bl[i].tail, 12)) return false;
        name[31] = 0;
        bl[i].parent = parent;
        if (names) names->push_back(name);
    }
    struct FileVert { float p[3], n[3], uv[2]; uint8_t b[4], w[4]; };
    static_assert(sizeof(FileVert) == 40, "qsk vertex layout");
    std::vector<FileVert> fv(nv);
    std::vector<uint32_t> idx(ni);
    if (!rd(fv.data(), size_t(nv) * sizeof(FileVert)) || !rd(idx.data(), size_t(ni) * 4)) return false;
    for (uint32_t i : idx) if (i >= nv) return false;
    std::vector<Vertex> stream(nv);
    for (uint32_t i = 0; i < nv; ++i)
        stream[i] = { glm::vec3(fv[i].p[0], fv[i].p[1], fv[i].p[2]), glm::vec3(fv[i].n[0], fv[i].n[1], fv[i].n[2]), glm::vec2(fv[i].uv[0], fv[i].uv[1]) };
    out.rest = create_mesh_from_data(dev, alloc, q, qf, stream.data(), nv, idx.data(), ni);
    for (uint32_t i = 0; i < nv; ++i) {
        float b[4], w[4];
        for (int k = 0; k < 4; ++k) { b[k] = float(std::min<uint8_t>(fv[i].b[k], uint8_t(nb - 1))); w[k] = fv[i].w[k] / 255.0f; }
        stream[i] = { glm::vec3(b[0], b[1], b[2]), glm::vec3(b[3], w[0], w[1]), glm::vec2(w[2], w[3]) };
    }
    out.skin = create_mesh_from_data(dev, alloc, q, qf, stream.data(), nv, idx.data(), 3);
    out.index_count = ni;
    if (bones) *bones = std::move(bl);
    return true;
}
}  // namespace

void VulkanEngine::destroy_sharks() {
    Sharks& S = SH();
    for (Level& l : S.lod) {
        if (l.rest.vertex_buffer) destroy_mesh(allocator_, l.rest);
        if (l.skin.vertex_buffer) destroy_mesh(allocator_, l.skin);
        l = Level{};
    }
    if (S.depth_pipeline) vkDestroyPipeline(device_, S.depth_pipeline, nullptr);
    S.depth_pipeline = VK_NULL_HANDLE;
    S.ok = false;
    S.draw.clear();
}

// A loud noise (a blast: fx.cpp spawn_explosion): those within `reach` bolt.
void VulkanEngine::sharks_noise(glm::vec3 at, float reach) {
    if (sharks_off()) return;
    sk::scare(SH().world, at, reach);
}

// A bolt's step a -> b (combat.cpp, beside npc_bolt_hits): a hit bleeds and hurts; a bolt that
// passes near frightens.
bool VulkanEngine::shark_bolt_hits(glm::vec3 a, glm::vec3 b, glm::vec3& hit) {
    Sharks& S = SH();
    if (sharks_off() || S.world.s.empty()) return false;
    float t = 0.0f;
    const int i = sk::hit(S.world, a, b, t);
    if (i < 0) {
        // (in the water or just over it: the crack of it is heard below)
        if (std::min(a.y, b.y) < rt_.water_level + 3.0f) sk::scare(S.world, b, 9.0f);
        return false;
    }
    hit = a + (b - a) * t;
    const glm::vec3 dir = glm::normalize(b - a + glm::vec3(1e-6f, 0.0f, 0.0f));
    const float damage = 22.0f;
    const bool was_alive = sk::alive(S.world.s[size_t(i)]);
    // (a client's sharks are the host's, shown: the hit is the host's to apply - protocol 27)
    if (net_ && net_->role() == net::Role::Client) {
        net::Event e{}; e.kind = net::Event::SharkHit; e.from = net_->id(); e.to = S.world.s[size_t(i)].id;
        e.a[0] = a.x; e.a[1] = a.y; e.a[2] = a.z; e.v = damage;
        net_->send_event(e);
    }
    sk::hurt(S.world, i, damage, a);
    const sk::Shark& s = S.world.s[size_t(i)];
    spawn_blood(hit, dir, was_alive && s.hp <= 0.0f);
    if (mp_) mp_->hitmark = 0.25f;
    sk::scare(S.world, hit, 40.0f);
    log::infof("[sharks] %u (%s) shot at (%.1f, %.1f, %.1f): health %.0f%s", s.id, s.kind == 1 ? "reef" : "great white", hit.x, hit.y, hit.z, std::max(s.hp, 0.0f),
               was_alive && s.hp <= 0.0f ? " - dead" : "");
    return true;
}

void sharks_hit_told(uint32_t id, glm::vec3 from, float damage) {
    Sharks& S = SH();
    for (size_t i = 0; i < S.world.s.size(); ++i) {
        if (S.world.s[i].id != id) continue;
        sk::hurt(S.world, int(i), damage, from);
        sk::scare(S.world, S.world.s[i].pos, 40.0f);
        log::infof("[sharks] %u shot by a client: health %.0f", id, std::max(S.world.s[i].hp, 0.0f));
        return;
    }
}

// Once a frame (pose_characters_for_frame, after the people's poses): the animals' step, then
// each visible one's pose into the bone palette.
void VulkanEngine::sharks_tick(float dt) {
    Sharks& S = SH();
    S.draw.clear();
    if (sharks_off() || !globe::current().home) return;
    if (!S.tried) {
        S.tried = true;
        std::vector<std::string> names;
        static const char* files[kLods] = { "assets/shark/shark_lod0.qsk", "assets/shark/shark_lod1.qsk", "assets/shark/shark_lod2.qsk" };
        S.ok = load_level(files[0], S.lod[0], &S.bones, &names, device_, allocator_, graphics_queue_, graphics_queue_family_);
        for (int l = 1; l < kLods && S.ok; ++l) load_level(files[l], S.lod[l], nullptr, nullptr, device_, allocator_, graphics_queue_, graphics_queue_family_);
        if (S.ok) {
            for (size_t i = 0; i < names.size(); ++i) {
                if (names[i].rfind("spine", 0) == 0) S.n_spine = int(i) + 1;
                else if (names[i] == "jaw") S.jaw = int(i);
                else if (names[i] == "ujaw") S.ujaw = int(i);
                else if (names[i] == "pecL") S.pec_l = int(i);
                else if (names[i] == "pecR") S.pec_r = int(i);
            }
            S.ok = S.n_spine >= 2 && S.n_spine <= 32 && S.bones.size() <= kSkinBones;
        }
        if (!S.ok) log::warnf("[sharks] assets/shark/shark_lod0.qsk missing or bad (blender -b --python tools/shark/make_shark.py): no sharks");
        else log::infof("[sharks] the model: %u / %u / %u triangles, %zu bones (%d of the spine)", S.lod[0].index_count / 3, S.lod[1].index_count / 3, S.lod[2].index_count / 3, S.bones.size(), S.n_spine);
    }
    if (!S.ok) return;
    const auto t0 = std::chrono::steady_clock::now();
    static const bool lg = std::getenv("VIBE_LOG_SHARKS") != nullptr;
    static const bool t_prey = std::getenv("VIBE_TEST_SHARK_PREY") != nullptr;
    static const float t_near = std::getenv("VIBE_TEST_SHARK_NEAR") ? float(std::atof(std::getenv("VIBE_TEST_SHARK_NEAR"))) : 0.0f;
    static const bool t_surface = std::getenv("VIBE_TEST_SHARK_MOOD") && std::string(std::getenv("VIBE_TEST_SHARK_MOOD")) == "surface";
    const glm::vec3 eye = current_frame_view_.eye_pos;

    // THE SEA as the animals see it: the open sea's surface (the tide in it) over the ground
    sk::Sea sea;
    sea.user = this;
    sea.bed = [](void* u, float x, float z) { return static_cast<VulkanEngine*>(u)->sample_terrain_height(x, z); };
    sea.top = [](void* u, float x, float z) {
        const VulkanEngine* e = static_cast<VulkanEngine*>(u);
        return water_sea_weight(x, z) > 0.6f ? e->rt_.water_level + water_level_off(x, z) : -1e9f;
    };

    // the held one of the test hook
    if (const char* ts = std::getenv("VIBE_TEST_SHARK"); ts && !S.test_made && frame_number_ > 30) {
        S.test_made = true;
        float v[6] = { 8.0f, 1.571f, -1.0f, 0.0f, 0.0f, 0.0f };
        std::string str(ts); size_t p = 0;
        for (int i = 0; i < 6 && p < str.size(); ++i) { size_t e = str.find(',', p); if (e == std::string::npos) e = str.size(); if (e > p) v[i] = float(std::atof(str.substr(p, e - p).c_str())); p = e + 1; }
        const float yaw = player_.yaw, pt = player_.pitch;
        const glm::vec3 f(std::sin(yaw) * std::cos(pt), std::sin(pt), -std::cos(yaw) * std::cos(pt));
        sk::Shark s = sk::make(S.world, int(v[4]), eye + f * v[0] + glm::vec3(0.0f, v[5], 0.0f), yaw + v[1]);
        s.mood = sk::Mood::Held;
        if (v[5] <= -100.0f) {                      // (`up` -100: at the depth where the dorsal fin stands out of the water)
            const float top = sea.top(sea.user, s.pos.x, s.pos.z);
            if (top > -1e8f) s.pos.y = top - (sk::kFinTop - 0.35f) * sk::scale_of(s);
        }
        s.top = sea.top(sea.user, s.pos.x, s.pos.z);
        s.jaw = glm::clamp(v[3], 0.0f, 1.0f);
        s.beat = 0.6f;
        S.test_phase = v[2];
        if (v[2] >= 0.0f) s.phase = v[2];
        S.world.s.push_back(s);
        log::infof("[sharks] test: one held at (%.1f, %.1f, %.1f), yaw %.2f, phase %.2f, jaw %.2f, kind %d", s.pos.x, s.pos.y, s.pos.z, s.yaw, v[2], s.jaw, int(s.kind));
    }

    // who is in the water: this machine's player
    sk::Prey prey[1];
    {
        const glm::vec3 pp = player_.position;
        const float top = sea.top(sea.user, pp.x, pp.z);
        const bool on_foot = !fly_mode_ && jeep_ride_ < 0 && !jeep_driving();
        prey[0].pos = t_prey ? eye : pp;
        prey[0].vel = t_prey ? glm::vec3(0.0f) : player_.velocity;
        prey[0].in_water = t_prey ? top > -1e8f : (on_foot && top > -1e8f && (player_swimming_ || pp.y < top - 0.4f));
    }
    // (2026-12-03) THE HOST'S SHARKS ARE EVERYBODY'S: every player is somebody they are streamed round and may
    // hunt; a client steps none - its world is filled from what the host tells (server::show).
    const bool shown = net_ && net_->role() == net::Role::Client;
    std::vector<sk::Prey> preys(prey, prey + 1);
    std::vector<glm::vec3> eyes(1, eye);
    std::vector<uint32_t> prey_id(1, 0u);
    if (net_ && net_->role() == net::Role::Host && mp_)
        for (const MpAvatar& a : mp_->avatars) {
            if (!a.id || !a.present) continue;
            const glm::vec3 p(a.st.px, a.st.py, a.st.pz);
            const float top = sea.top(sea.user, p.x, p.z);
            sk::Prey q; q.pos = p; q.vel = glm::vec3(0.0f);
            q.in_water = !a.seated && a.ride == 0 && !a.corpse && top > -1e8f && p.y < top - 0.4f;
            eyes.push_back(p); preys.push_back(q); prey_id.push_back(a.id);
        }
    sk::StreamRule rule;
    if (t_near > 0.0f) { rule.r_in = t_near; rule.r_out = t_near * 2.0f; }
    if (!shown) sk::stream(S.world, sea, eyes.data(), int(eyes.size()), dt, rule);
    if (t_surface) for (sk::Shark& s : S.world.s) if (s.mood == sk::Mood::Cruise || s.mood == sk::Mood::Circle) { s.mood = sk::Mood::Surface; }
    sk::Events ev;
    if (!shown) sk::step(S.world, sea, preys.data(), int(preys.size()), dt, ev);
    for (sk::Shark& s : S.world.s) if (s.mood == sk::Mood::Held && S.test_phase < 0.0f) { s.phase += 6.2831853f * 0.55f * dt; if (s.phase > 6.2831853f) s.phase -= 6.2831853f; }

    // a bite: hurt like any other hurt; with no health left, back where the session began
    for (const sk::Bite& b : ev.bites) {
        // (another player was bitten: he is told, as a hit - his own machine hurts him)
        if (b.prey > 0 && size_t(b.prey) < prey_id.size() && net_) {
            net::Event h{}; h.kind = net::Event::Hit; h.from = prey_id[size_t(b.prey)]; h.to = h.from;
            h.a[0] = b.at.x; h.a[1] = b.at.y; h.a[2] = b.at.z; h.b[1] = 1.0f;
            h.v = glm::clamp(b.damage, 1.0f, net::kMaxHitDamage);
            net_->send_event(h);
            continue;
        }
        if (b.prey != 0 || !mp_) continue;
        const glm::vec3 dir = glm::normalize(player_.position - b.at + glm::vec3(1e-4f, 0.0f, 0.0f));
        spawn_blood(b.at, dir, false);
        if (!t_prey) {
            mp_->health -= b.damage;
            mp_->hurt = 1.0f;
            ++body_hit_seq_;
            body_hit_dir_ = dir;
            player_.velocity += dir * 2.5f;
        }
        if (audio_) audio_->play_local(ClipID::Impact, 1.0f);
        log::infof("[sharks] %u bit the player at (%.1f, %.1f, %.1f): hurt %.0f, health left %.0f", b.shark, b.at.x, b.at.y, b.at.z, b.damage, std::max(mp_->health, 0.0f));
        if (mp_->health > 0.0f) continue;
        if (net_) {
            net::Event d{}; d.kind = net::Event::Death; d.from = net_->id(); d.to = net_->id();
            net_->send_event(d);
            mp_feed(net_->name_of(net_->id()) + " was taken by a shark");
        }
        if (glm::dot(mp_->spawn, mp_->spawn) > 1.0f) {
            player_.position = mp_->spawn;
            player_.velocity = glm::vec3(0.0f);
            prev_player_position_ = player_.position;
            player_.on_ground = false;
        }
        mp_->health = 100.0f;
        wanted_died(net_ ? net_->id() : 0u);      // (WANTED: death clears the stars)
    }

    // THE POSES: each one near enough to be seen
    std::vector<Shown> now;
    now.reserve(S.world.s.size());
    for (const sk::Shark& s : S.world.s) {
        const float d = glm::distance(s.pos, eye);
        if (d > 520.0f) continue;
        Shown sh;
        sh.id = s.id;
        sh.model = sh.prev_model = model_of(s);
        sh.frame = uint64_t(frame_number_);
        for (const Shown& o : S.shown) if (o.id == s.id) { if (o.frame + 1 == sh.frame) { sh.prev_model = o.model; sh.palette_prev = o.palette; } sh.wake_t = o.wake_t; }
        const float sc = sk::scale_of(s);
        sh.lod = d < 26.0f * sc ? 0 : d < 85.0f * sc ? 1 : 2;
        while (sh.lod > 0 && !S.lod[sh.lod].index_count) --sh.lod;
        sh.tint = s.kind == 1 ? glm::vec3(1.12f, 1.02f, 0.86f) : glm::vec3(1.0f);
        pose(S, s, S.rows);
        sh.palette = body_push_rows(S.rows);
        // the fin through the surface: a ripple now and then where it cuts
        const float fin_y = s.pos.y + sk::kFinTop * sc * std::cos(s.roll);
        if (sk::alive(s) && fin_y > s.top + 0.03f) {
            sh.wake_t -= dt * (0.5f + s.speed);
            if (sh.wake_t <= 0.0f) {
                sh.wake_t = 1.1f;
                const glm::vec2 f = sk::fwd2(s.yaw);
                add_water_ripple(s.pos.x - f.x * 0.4f * sc, s.pos.z - f.y * 0.4f * sc, 0.016f);
            }
        }
        if (sh.palette >= 0) now.push_back(sh);
    }
    S.shown = std::move(now);
    for (const Shown& sh : S.shown) S.draw.push_back(&sh);

    const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    S.ms_acc += ms; ++S.ms_n;
    S.log_t -= dt;
    if (lg && S.log_t <= 0.0f) {
        S.log_t = 2.0f;
        log::infof("[sharks] %zu in the sea, %zu posed; the step and the poses %.3f ms a frame (mean of %d)", S.world.s.size(), S.shown.size(), S.ms_acc / float(std::max(S.ms_n, 1)), S.ms_n);
        S.ms_acc = 0.0f; S.ms_n = 0;
        for (const sk::Shark& s : S.world.s)
            log::infof("[sharks]   %u %s %s at (%.1f, %.1f, %.1f): %.1f m under the surface, %.1f m of water, %.1f m/s, beat %.2f, %.0f m off, health %.0f", s.id, s.kind == 1 ? "reef" : "great white",
                       mood_name(s.mood), s.pos.x, s.pos.y, s.pos.z, s.top - s.pos.y, s.top - s.bed, s.speed, s.beat, glm::distance(s.pos, eye), s.hp);
    }
}

namespace {
void draw_all(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages, const Sharks& S, const glm::mat4& vp, const glm::mat4& prev_vp, bool prev_ok) {
    for (const Shown* sh : S.draw) {
        const Level& L = S.lod[sh->lod];
        if (!L.index_count) continue;
        const VkBuffer streams[2] = { L.rest.vertex_buffer, L.skin.vertex_buffer };
        const VkDeviceSize offs[2] = { 0, 0 };
        vkCmdBindVertexBuffers(cmd, 0, 2, streams, offs);
        vkCmdBindIndexBuffer(cmd, L.rest.index_buffer, 0, VK_INDEX_TYPE_UINT32);
        PushConstants pc{};
        pc.mvp = vp * sh->model;
        pc.model = sh->model;
        pc.prev_mvp = prev_ok ? prev_vp * sh->prev_model : pc.mvp;
        pc.color = glm::vec4(sh->tint, 1.0f);
        pc.emissive = glm::vec4(0.0f);
        // (no texture; normal index -17: the shark's skin, shaders/shark_skin.glsl; w -1: nothing pasted on from the ground)
        pc.tex_params = glm::vec4(-1.0f, -17.0f, 1.0f, -1.0f);
        // (.y: its first row in the bone palette; .z: 1 + last frame's - cube_skin.vert)
        pc.grass_params = glm::vec4(0.0f, float(sh->palette), sh->palette_prev >= 0 ? float(sh->palette_prev + 1) : 0.0f, 0.0f);
        vkCmdPushConstants(cmd, layout, stages, 0, sizeof(PushConstants), &pc);
        vkCmdDrawIndexed(cmd, L.index_count, 1, 0, 0, 0);
    }
}
}  // namespace

// The world pass, after the people.
void VulkanEngine::draw_sharks(VkCommandBuffer cmd) {
    const Sharks& S = SH();
    if (S.draw.empty() || !skin_pipeline()) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skin_pipeline());
    draw_all(cmd, pipeline_layout_, kPushConstantStages, S, current_frame_view_.vp, prev_view_proj_, prev_view_proj_valid_);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, world_pipeline());
}

// The depth pre-pass: the same vertex shader and the same matrices as the colour pass (the same
// depth to the last bit), no colour. The water's cut-out finds them here (terrain_rm_main_water.glsl).
void VulkanEngine::draw_sharks_depth(VkCommandBuffer cmd) {
    Sharks& S = SH();
    if (S.draw.empty() || !skin_vert_module_ || !depth_frag_module_) return;
    if (!S.depth_pipeline) {
        if (S.depth_failed) return;
        S.depth_failed = true;
        vkpipe::GraphicsPipelineConfig cfg{};
        cfg.vert = skin_vert_module_;
        cfg.frag = depth_frag_module_;
        cfg.layout = pipeline_layout_;
        cfg.color_formats.clear();
        cfg.color_attachment_count = 0;
        cfg.depth_format = depth_format_;
        cfg.cull = VK_CULL_MODE_NONE;
        cfg.depth_test = true; cfg.depth_write = true;
        cfg.depth_compare = VK_COMPARE_OP_LESS;
        const VkVertexInputBindingDescription b0{ 0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX }, b1{ 1, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX };
        cfg.vbindings = { b0, b1 };
        cfg.vattrs = {
            { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, position)) },
            { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, normal)) },
            { 2, 0, VK_FORMAT_R32G32_SFLOAT,    uint32_t(offsetof(Vertex, uv)) },
            { 3, 1, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, position)) },
            { 4, 1, VK_FORMAT_R32G32B32_SFLOAT, uint32_t(offsetof(Vertex, normal)) },
            { 5, 1, VK_FORMAT_R32G32_SFLOAT,    uint32_t(offsetof(Vertex, uv)) },
        };
        S.depth_pipeline = vkpipe::build_graphics_pipeline(device_, cfg);
        if (!S.depth_pipeline) { log::warnf("[sharks] no depth pipeline: they are not seen through the water's surface"); return; }
        S.depth_failed = false;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, S.depth_pipeline);
    draw_all(cmd, pipeline_layout_, kPushConstantStages, S, current_frame_view_.vp, prev_view_proj_, prev_view_proj_valid_);
}


// (net_audit.cpp, VIBE_LOG_NET) how many, and the first one's place
std::string sharks_audit() {
    const Sharks& S = SH();
    std::string o = std::to_string(S.world.s.size());
    if (!S.world.s.empty()) { const sk::Shark& s = S.world.s[0]; char t[96]; std::snprintf(t, sizeof(t), ": #%u mood %d (%.1f, %.1f, %.1f)", s.id, int(s.mood), double(s.pos.x), double(s.pos.y), double(s.pos.z)); o += t; }
    return o;
}

}  // namespace vibe
