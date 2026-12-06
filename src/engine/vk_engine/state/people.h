#pragma once
// The people the NPC engine shows (player_body.cpp "PEOPLE"): their meshes and what decides how
// each looks. Private to player_body.cpp and npc_world.cpp - vk_engine.h only holds a pointer.
//
// Everything is in the soldier's texture atlas and animated on the soldier's skeleton
// (tools/character/make_people.py): one bone palette, one set of animations, one texture. A
// BUILD (2026-11-30) is another body - a slim or a heavy man, three builds of woman - with its
// joints where that body has them; the soldier's pose is put on them as the palette is written
// (player_body.cpp body_push_pose).

#include "engine/vk_engine.h"

#include <glm/glm.hpp>
#include <cstdint>

namespace vibe {

// How one person looks: which meshes, and the six rows of the look block (shaders/people.glsl).
struct PersonLook {
    int   outfit = 0;          // kPeopleOutfits: 0 the soldier's kit (on build 0 the player's own body mesh)
    int   build = 0;           // kPeopleBuilds: 0 the soldier's body
    int   head = 0;            // kPeopleHeads
    bool  hair = false;        // the head's hair cards (only heads that have them)
    int   gear = 0;            // 0 nothing on the head, 1 the helmet, 2 a cap
    float height = 1.0f, width = 1.0f;   // the body drawn this much taller / broader
    bool  female = false;      // a woman: her head (kPeopleFirstWoman ..), her build (kBuildWoman ..), her skin (row 0's a = 2)
    glm::vec4 row[6]{};
};

// The default look: the player's soldier as the atlas has him (shaders/people.glsl rows).
PersonLook people_soldier_look();
// Who somebody is, from a number that is the same on every machine (the NPC agent and its look
// byte) and how they are dressed (npc::Dress).
PersonLook people_look(uint32_t person, uint8_t dress);

// outfits: the soldier's kit, fatigues, tee, civil, work, jacket; the women's blouse (and skirt), jeans, shorts
// the beach's (2026-12-06, make_people.py "THE BEACH"): men's swim shorts bare-chested, the same with a T-shirt, the bartender's shirt and apron;
// women's bikini and one-piece swimsuit - all barefoot but the bartender
constexpr int kPeopleOutfits = 14;
enum : int { kOutfitKit = 0, kOutfitFatigues, kOutfitTee, kOutfitCivil, kOutfitWork, kOutfitJacket, kOutfitBlouse, kOutfitJeans, kOutfitShorts,
             kOutfitSwim, kOutfitSwimTee, kOutfitBar, kOutfitBikini, kOutfitSwimsuit };
// builds (make_people.py BUILDS): 0 the soldier, 1 slim, 2 heavy; 3 a woman, 4 slender, 5 curvy
constexpr int kPeopleBuilds = 7;          // 0 the soldier's, 1 slim, 2 heavy, 3..5 women, 6 an average man
constexpr int kBuildWoman = 3;
constexpr int kPeopleHeads = 13;        // (8 .. 12: the women's - make_people.py FACES)
constexpr int kPeopleFirstWoman = 8;
constexpr uint32_t kLookRow = 62 * 3;    // the look block's first row in a character's palette region
constexpr uint32_t kWoundRow = 64 * 3;   // then its wounds: two rows each (shaders/people.glsl people_wounds)

struct VulkanEngine::PeopleState {
    SkinMesh bodies[kPeopleBuilds][kPeopleOutfits][kBodyLods];      // [0][0] unused: the soldier is body_lod_; a build has only some outfits
    std::vector<glm::vec3> build_joints[kPeopleBuilds];             // each build's joints in the rest pose (its files' bone table; [0] empty: the soldier's)
    SkinMesh heads[kPeopleHeads][kBodyLods];
    SkinMesh hair[kPeopleHeads][kBodyLods];
    SkinMesh helmet[kBodyLods];
    SkinMesh cap[kPeopleHeads][kBodyLods];           // a cap for every head: each is fitted to that skull (make_people.py make_cap)
    bool     ok = false;
};

} // namespace vibe
