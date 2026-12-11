#pragma once
// METAHUMAN PEOPLE (2026-12-08, stage 1; docs/ARCHITECTURE.md "MetaHuman people"). A MetaHuman identity is a BUILD
// of the canonical skeleton (state/people.h): its files (tools/character/make_mh_people.py, assets/people_mh/ -
// git-ignored, the MetaHuman licence) carry the soldier's 62 joints at the person's own places, the mesh already
// turned into the soldier's rest pose (A-pose, forearms forward: the cook's "rest-frame turns"), so the pose goes on
// them as on any build (player_body.cpp body_push_pose). What a build has not got are the MetaHuman joints with no
// canonical twin - two more spine joints, the second neck joint, the twist joints of the arms and legs, the
// metacarpals. Their palette rows (from row 66, after the look block and the wounds) are worked out here from the
// canonical pose: no clip is cooked again.
//   slerp     between joint A and joint B by t (spine_01 between the hips and Spine, neck_02 half way up the neck)
//   twist_up  on bone A, with 0.25 + 0.75 t of A's twist about its own axis (upper arm, thigh; A's own row 0.25)
//   twist_lo  on bone A, taking t of B's twist about A's axis (forearm from the hand, calf from the foot; A's own
//             roll against its parent moved into that - A's row has none: an elbow is a hinge)
//   rigid     with A (the metacarpals, with the hand)
// No Vulkan, no engine: tests/test_mh_people.cpp.

#include <algorithm>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vibe::mhp {

// AN ATLAS FILE THAT IS NOT A PICTURE (2026-12-11, agent cast3fix): assets/people_mh's four atlases are git-lfs files. A copy of
// the tree that has only their POINTERS (a ~130 byte text "version https://git-lfs.github.com/spec/v1 ...": a clone or a sync
// without `git lfs pull`) used to fail to decode without a word - every MetaHuman drawn with the grey placeholder: no white in
// the eyes, flat grey-brown skin (the owner's report). world_textures.cpp load_foliage_textures says it loudly now.
// `head`: the file's first bytes (any number). Pure: tests/test_mh_people.cpp [mhpeople][lfs].
inline bool is_lfs_pointer(std::string_view head) { return head.rfind("version https://git-lfs", 0) == 0; }

constexpr int kMaxIds = 64;   // identities the engine holds (builds kBuildMh .. kBuildMh + 63; state/people.h). 32 until the soldiers (2026-12-08): six of them in two outfits each; 40 until the beach's new women (2026-12-09, agent cast2); 48 until thirteen new faces (2026-12-10, agent cast3: 54 identities). NOT on the wire: an NPC's identity is picked on each machine from its look byte and the cast (people_look); the player's choice goes as PlayerState::body

// THE CAST (2026-12-08, stage 3): where an identity belongs - a bit each. Its outfit is made for that place (the
// beach's swimwear, the bar's and the street's casual clothes, the offices', the airfield's work clothes).
// kBartender (2026-12-08): the beach bar's bartender alone - "places bartender" keeps her face from everybody else.
// kArmy / kOffDuty (2026-12-08, the soldiers): a soldier in uniform - fatigues, vest, helmet - and the same people out of it
// (a T-shirt, cargo trousers, boots): the garrison off duty, the service station's guests. Their faces are nobody else's.
enum Place : uint32_t { kBeach = 1u, kBeachStaff = 2u, kCivil = 4u, kOffice = 8u, kTech = 16u, kBartender = 32u, kArmy = 64u, kOffDuty = 128u,
                        kPlayer = 256u,     // ("places player": the player's own body out of uniform - settings player_mh 1; nobody of the NPC world is given it)
                        // UNIFORMS (2026-12-09, agent cast2): never an identity's place - an OUTFIT's ("outfit <name> <weight> for medic"): a
                        // paramedic, a quarry / road worker, a police officer is one of the cast in that uniform (pick_uniform)
                        kMedic = 512u, kWorker = 1024u, kPolice = 2048u,
                        kPilot = 4096u };   // (2026-12-10, agent kit: "for pilot" - the airfield's pilots, npc.h is_pilot)
uint32_t place_bits(std::string_view words);       // "beach,civil" -> kBeach | kCivil (unknown words ignored)

enum class Kind : uint8_t { Slerp, TwistUp, TwistLo, Rigid };

struct Extra {
    int   row = 0;            // the palette row (the joint's index in the file's bone table)
    Kind  kind = Kind::Rigid;
    int   a = 0, b = 0;       // canonical joints
    float t = 0.0f;
    glm::vec3 rest{ 0.0f };   // where it is in the rest pose (the file's bone table; model units after the engine's scale)
    std::string name;
};

// OUTFITS AS THEIR OWN AXIS (2026-12-09, agent cloth2; docs/ARCHITECTURE.md "Outfits as their own axis"). An identity is a
// body, a head and hair; what it wears is a set of body files. Its first outfit is the one it was made in (mh_<who>_body_lod*);
// further ones (the cook's --outfit=<name>: mh_<who>_body_<name>_lod*, garments of our own fitted to this body) are listed in
// mh_<who>.outfits with how often each is worn and its own garment colours. Who wears which is a hash of the person, as
// everything of a look: the same on every machine. No file: the identity has its one outfit, as before.
constexpr int kMaxOutfits = 4;                    // further outfits an identity can have (state/people.h mh_outfit_slot)
struct Outfit {
    std::string name;                             // the files: mh_<who>_body_<name>_lod{0,1,2}.qchar
    float weight = 1.0f;                          // how often it is worn against the others (0: never; set to 0 when its files are missing)
    uint32_t places = 0;                          // a UNIFORM ("for medic"): worn only by who has that job (pick_uniform), never by the weights
    uint32_t at = 0;                              // SCENES ("at day" / "at bar", Scene bits): worn only there - the beach by day, the beach bar at night
    std::vector<glm::vec3> tint[3];               // its tinted garments' colours (top, bottom, third), as the rig's
    bool hat = false;                             // "hat 1" (2026-12-10, agent kit): a hat is part of it - its hair is mh_<who>_hair_<name>_lod*, the identity's hair less what the hat covers (no such file: no hair shows)
    bool belt = false;                            // "belt 1" (2026-12-11, agent uniform): a web belt round the waist, drawn by the game (people.glsl, look row 3 a -4) - the player's field uniform
};
struct Outfits {
    float own = 1.0f;                             // the first outfit's weight ("own 0": never worn - a made uniform took its place)
    std::vector<Outfit> more;                     // at most kMaxOutfits
};
// The cook's .outfits text: "mhoutfits 1", "own <weight>", "outfit <name> <weight> [for <job>] [at <scene>] [hat 1] [belt 1]"
// followed by that outfit's "tint" lines.
bool parse_outfits(std::string_view text, Outfits& out);
// AN OUTFIT BY ITS NAME (2026-12-11, agent uniform: a player's outfit is CHOSEN - a story scene's `outfit uniform`,
// VulkanEngine::player_outfit_set): 0 for "", "own" or "first" (the identity's first outfit), k (1 ..) for more[k - 1] of that
// name whose files are there (weight > 0), -1 for none of that name.
int find_outfit(const Outfits& o, std::string_view name);
// Which outfit a person wears: 0 the identity's first, k (1 ..) = more[k - 1] - by the weights and the hash h.
// SCENES (2026-12-09, agent cast2): where somebody is seen, for outfits made for one place of an identity's - the beach by day
// (swimwear), the beach bar at night (a summer dress). 0: anywhere else - no outfit with an "at" is worn there.
enum Scene : uint32_t { kAtDay = 1u, kAtBar = 2u };
uint32_t scene_bits(std::string_view words);       // "day,bar" -> kAtDay | kAtBar
// (a uniform - an outfit with places - is never picked here; an outfit "at" a scene only in it)
int pick_outfit(const Outfits& o, uint32_t h, uint32_t scene = 0);
// A UNIFORM (2026-12-09): who of the cast does a job (place kMedic / kWorker / kPolice) - an identity with an outfit for it, of the
// sex asked when the cast has one (else of the other: the cast decides), by the hash h. id -1: nobody (the old body stays).
struct Rig;
struct UniformPick { int id = -1, outfit = 0; };
UniformPick pick_uniform(std::span<const Rig> rigs, std::span<const bool> ok, uint32_t place, bool female, uint32_t h);
// One of a list of colours by the hash h; `fallback` when the list is empty.
glm::vec3 pick_tint(std::span<const glm::vec3> colours, uint32_t h, glm::vec3 fallback);

struct Rig {
    Outfits outfits;          // (not the rig file's: mh_<who>.outfits, read beside it)
    std::vector<Extra> extras;
    float eye_m = 0.0f;       // the person's eye height as made, metres (NPCs are drawn this tall: people_look)
    bool  female = false;     // "sex f"
    uint32_t places = 0;      // Place bits ("places beach,civil"); 0 = nowhere by itself (the player's bodies)
    glm::vec3 hair{ 0.035f, 0.022f, 0.014f };   // the hair's colour, linear (from the groom's melanin: the cook)
    float girth = 0.97f;      // how much stouter than the soldier's the trunk and limbs are (people_caps.h girth)
    std::vector<glm::vec3> tint[3];   // "tint top|bottom|third r g b ...": the colours its tinted garments come in (the cook, by garment), linear
    bool  ok = false;
};

// HOW TALL A METAHUMAN IS DRAWN (2026-12-09; the owner: "some very small people near the beach - we should only have adults"
// and "I find some people relative to us big. Is our head position good?"). A MetaHuman's files are at the soldier's size
// (its eyes at the model's eye, kBodyEyeHeight); the scale it is drawn at is that of its eye height as made against the
// player's own identity's (`player_eye_m`, the hero's 1.79 m), times the player's body scale (`player_scale`,
// game::Player::kBodyScale): one ruler for the player and everybody else - an NPC made as tall as the player's body is
// drawn exactly as tall. Kept to an adult's height: the eye `model_eye` x scale within kAdultEyeLo .. kAdultEyeHi metres
// (a person about 1.55 - 1.95 m tall). Was eye_m / 1.73 against the soldier's 1.66 m eye: everybody 7.5 % bigger than
// the player, and a cook whose body came out short (etta: eyes at 1.46 m) a 1.50 m woman.
constexpr float kAdultEyeLo = 1.45f, kAdultEyeHi = 1.83f;
constexpr float kPlayerEyeMade = 1.7927f;      // the player's identity's (mh_hero.rig eye_m): used when that rig is not loaded
inline float drawn_scale(float eye_m, float player_eye_m, float player_scale, float model_eye) {
    if (eye_m <= 0.0f || player_eye_m <= 0.0f || model_eye <= 0.0f) return 1.0f;
    const float s = eye_m / player_eye_m * player_scale;
    return std::clamp(s, kAdultEyeLo / model_eye, kAdultEyeHi / model_eye);
}

// WHO IS SEEN WHERE IN WHAT (2026-12-10, agent "castfix"; docs/ARCHITECTURE.md "The dress rules"). A review tour found a woman on a
// sunbed in long sleeves and trainers, shoppers and an airbase technician in beachwear, the bar's evening guests in swim shorts,
// clerks without staff clothes: an identity's "places" say where its FACE belongs, not whether what it wears fits there, and
// its first outfit was worn everywhere. So a hand-written table, assets/people_mh/wear.txt (not the cook's: it is about the
// game's places, not about a body), lists for each CONTEXT - a place and time of the NPC world - the (identity, outfit) pairs
// seen there: "wear <context> <who> <outfit|own> [<weight>] [top r g b] [bottom r g b] [third r g b] [bands worker|medic]".
// A context with rows is ruled by them alone (pick_wear); one without rows is as before (places, weights, scenes).
enum Ctx : uint32_t { kCtxBeach = 1u,      // the beach by day: swimwear, bare feet or flip-flops
                      kCtxBar = 2u,        // the beach bar's evening guests
                      kCtxStreet = 4u,     // civilians anywhere else: the station, the shopping centre, Shoreside, visitors
                      kCtxOffice = 8u,     // office people
                      kCtxTech = 16u,      // technicians: the launch pad's and the airfield's crews - work clothes
                      kCtxShop = 32u };    // the shops' staff (npc.h is_shop_staff): one staff outfit
uint32_t ctx_bit(std::string_view word);           // "beach" -> kCtxBeach; 0 unknown
const char* ctx_name(uint32_t ctx);
struct Wear {
    uint32_t ctx = 0;
    int   id = -1, outfit = 0;                     // the identity (the cast's number) and its outfit (0 its first, k = more[k - 1])
    float weight = 1.0f;
    bool  has_tint[3] = { false, false, false };   // top, bottom, third: this colour instead of the outfit's own lists
    glm::vec3 tint[3]{};
    int   bands = 0;                               // 0 none, 1 a paramedic's reflective bands, 2 a worker's (and the hard hat)
};
struct Wardrobe {
    std::vector<Wear> rows;
    std::vector<std::string> faults;               // lines that name nobody of the cast, an outfit the identity has not got, an unknown context
    uint32_t ruled = 0;                            // the contexts that have rows
};
// names[k]: identity k's name ("" none); rigs: the cast with its outfits read. A row whose outfit has weight 0 (files
// missing) or whose identity is not loaded (ok false) is kept out and named in faults.
void parse_wear(std::string_view text, std::span<const std::string> names, std::span<const Rig> rigs, std::span<const bool> ok, Wardrobe& out);
// Who somebody of a context is and what he wears: a row's index by the weights and the hash h, among the rows of the sex
// asked - of the other when the context has none of it (a woman technician: the cast has no woman in work clothes). -1: the
// context has no rows.
int pick_wear(const Wardrobe& w, std::span<const Rig> rigs, uint32_t ctx, bool female, uint32_t h);
// A BEACH GUEST ON HIS WAY HOME (engine/beach_dress.h): who was identity `id` on the sand, in the street's clothes - one of
// `id`'s own street rows (by the weights and h); none: one of its bar rows (no swimwear there either); none: any street row
// of the sex (pick_wear - another face; the change is made only out of sight). -1: no street rows at all.
int pick_home_wear(const Wardrobe& w, std::span<const Rig> rigs, int id, bool female, uint32_t h);
// Does the table let identity `id` be seen in context `ctx` in outfit `outfit`? (true for a context without rows)
bool wear_allows(const Wardrobe& w, uint32_t ctx, int id, int outfit);

// The cook's .rig text: "mhrig 1", "eye_m <m>", "extra <row> <kind> <a> <b> <t> <name>", and the cast's "sex m|f",
// "places <words>", "hair <r> <g> <b>", "girth <g>", "tint <top|bottom|third> <r g b>..." (other lines ignored).
bool parse_rig(std::string_view text, Rig& out, std::string* why = nullptr);

// Which identity somebody is: among those for place `place` and of the sex asked, by the hash h (the same on every
// machine). -1 when the cast has nobody for it. `rigs`/`ok`: the cast (ok false = not loaded).
int pick_identity(std::span<const Rig> rigs, std::span<const bool> ok, uint32_t place, bool female, uint32_t h);

// The colour of an identity's tinted garments (slot 0 top, 1 bottom, 2 third) for a person: one of the rig's "tint" colours by
// the hash h; `fallback` (the colour drawn as for everybody) when the rig has none for the slot.
glm::vec3 pick_tint(const Rig& rig, int slot, uint32_t h, glm::vec3 fallback);

// The part of q (a rotation) about the unit axis: q = swing * twist.
glm::quat twist_about(const glm::quat& q, glm::vec3 axis);

// The extras' palette rows (3 vec4 each, at rows[row * 3]) for a pose: R, P = each canonical joint's turn from rest
// and its posed place (model space; the build's joints, P after body_push_pose's build path), g = the build's
// canonical joints at rest, parent = the canonical parents. rows must hold every extra's row. The rows of the joints
// the twist chains grow from (upper arm, thigh, forearm, shin) are written again with their share of their own
// twist (mh_people.cpp "THE TWIST SHARES", 2026-12-08).
void extra_rows(const Rig& rig, std::span<const glm::mat3> R, std::span<const glm::vec3> P, std::span<const glm::vec3> g,
                std::span<const int> parent, std::span<glm::vec4> rows);

}  // namespace vibe::mhp
