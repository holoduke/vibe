// MetaHuman people (engine/mh_people.h): the cook's rig file, and the extra joints' rows worked out from the canonical pose.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/mh_people.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace vibe;
using Catch::Matchers::WithinAbs;

namespace {
// A small chain: 0 root, 1 the upper arm (from 0), 2 the forearm, 3 the hand - along -x at rest (as a left arm).
struct Chain {
    std::vector<glm::vec3> g{ { 0.0f, 1.4f, 0.0f }, { -0.2f, 1.4f, 0.0f }, { -0.5f, 1.4f, 0.0f }, { -0.75f, 1.4f, 0.0f } };
    std::vector<int> parent{ -1, 0, 1, 2 };
    std::vector<glm::mat3> R = std::vector<glm::mat3>(4, glm::mat3(1.0f));
    std::vector<glm::vec3> P = g;
};
glm::vec3 row_apply(const std::vector<glm::vec4>& rows, int row, glm::vec3 v) {
    const glm::vec4* r = &rows[size_t(row) * 3];
    return { glm::dot(glm::vec3(r[0]), v) + r[0].w, glm::dot(glm::vec3(r[1]), v) + r[1].w, glm::dot(glm::vec3(r[2]), v) + r[2].w };
}
glm::mat3 row_rot(const std::vector<glm::vec4>& rows, int row) {
    const glm::vec4* r = &rows[size_t(row) * 3];
    return glm::mat3(glm::vec3(r[0].x, r[1].x, r[2].x), glm::vec3(r[0].y, r[1].y, r[2].y), glm::vec3(r[0].z, r[1].z, r[2].z));
}
float angle_about_x(const glm::mat3& m) { return std::atan2(m[1][2], m[1][1]); }      // (a turn about x: where y goes)
}  // namespace

TEST_CASE("mh people: the rig file", "[mhpeople]") {
    mhp::Rig rig;
    std::string why;
    REQUIRE(mhp::parse_rig("mhrig 1\neye_m 1.7305\nturn 6 0 0 0 1\nextra 66 slerp 1 2 0.36 spine_01\nextra 69 twist_up 6 7 0.33 upperarm_twist_01_l\n"
                           "extra 77 rigid 8 8 0 index_metacarpal_l\n", rig, &why));
    REQUIRE(rig.extras.size() == 3);
    CHECK_THAT(rig.eye_m, WithinAbs(1.7305, 1e-4));
    CHECK(rig.extras[1].kind == mhp::Kind::TwistUp);
    CHECK(rig.extras[1].row == 69);
    CHECK(rig.extras[2].name == "index_metacarpal_l");
    CHECK_FALSE(mhp::parse_rig("extra 66 slerp 1 2 0.5 x\n", rig, &why));            // (no header)
    CHECK_FALSE(mhp::parse_rig("mhrig 1\nextra 66 bend 1 2 0.5 x\n", rig, &why));     // (an unknown kind)
}

TEST_CASE("mh people: at rest every extra row is no move at all", "[mhpeople]") {
    Chain c;
    mhp::Rig rig;
    rig.extras = { { 4, mhp::Kind::Slerp, 1, 2, 0.5f, { -0.35f, 1.4f, 0.0f }, "a" }, { 5, mhp::Kind::TwistUp, 1, 2, 0.3f, { -0.29f, 1.4f, 0.0f }, "b" },
                   { 6, mhp::Kind::TwistLo, 2, 3, 0.7f, { -0.67f, 1.4f, 0.0f }, "c" }, { 7, mhp::Kind::Rigid, 3, 3, 0.0f, { -0.8f, 1.35f, 0.02f }, "d" } };
    std::vector<glm::vec4> rows(8 * 3, glm::vec4(0.0f));
    mhp::extra_rows(rig, c.R, c.P, c.g, c.parent, rows);
    for (int r = 4; r < 8; ++r) {
        const glm::vec3 v(0.1f * float(r), 1.2f, -0.3f);
        const glm::vec3 w = row_apply(rows, r, v);
        CHECK_THAT(glm::distance(v, w), WithinAbs(0.0, 1e-5));
    }
}

TEST_CASE("mh people: the forearm's twist joints share the hand's turn about the forearm", "[mhpeople]") {
    Chain c;
    // the hand turned 90 degrees about the forearm's own axis (x); the forearm itself not at all
    c.R[3] = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    mhp::Rig rig;
    rig.extras = { { 4, mhp::Kind::TwistLo, 2, 3, 0.25f, { -0.5625f, 1.4f, 0.0f }, "lo1" }, { 5, mhp::Kind::TwistLo, 2, 3, 0.75f, { -0.6875f, 1.4f, 0.0f }, "lo2" } };
    std::vector<glm::vec4> rows(6 * 3, glm::vec4(0.0f));
    mhp::extra_rows(rig, c.R, c.P, c.g, c.parent, rows);
    // (about the bone's axis: the axis is -x here, so the sign flips)
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 4))), WithinAbs(glm::radians(22.5f), 1e-3));
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 5))), WithinAbs(glm::radians(67.5f), 1e-3));
    // the joint stays on the forearm's line where it was
    CHECK_THAT(glm::distance(row_apply(rows, 4, rig.extras[0].rest), rig.extras[0].rest), WithinAbs(0.0, 1e-5));
}

TEST_CASE("mh people: the upper arm's twist joints undo its twist toward the shoulder; a bend is no twist", "[mhpeople]") {
    Chain c;
    const glm::mat3 twist = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(60.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    c.R[1] = twist;
    c.R[2] = twist; c.R[3] = twist;
    mhp::Rig rig;
    rig.extras = { { 4, mhp::Kind::TwistUp, 1, 2, 0.0f, { -0.2f, 1.4f, 0.0f }, "up0" }, { 5, mhp::Kind::TwistUp, 1, 2, 0.5f, { -0.35f, 1.4f, 0.0f }, "up1" } };
    std::vector<glm::vec4> rows(6 * 3, glm::vec4(0.0f));
    mhp::extra_rows(rig, c.R, c.P, c.g, c.parent, rows);
    // (2026-12-08, the twist shares: a quarter at the shoulder - the upper arm's own row too - then up to all at the elbow)
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 1))), WithinAbs(glm::radians(15.0f), 1e-3));   // (the bone's own row: a quarter)
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 4))), WithinAbs(glm::radians(15.0f), 1e-3));   // (t 0: a quarter)
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 5))), WithinAbs(glm::radians(37.5f), 1e-3));   // (t 0.5: 0.25 + 0.75 x 0.5)
    CHECK_THAT(glm::distance(row_apply(rows, 1, c.g[2]), c.P[2]), WithinAbs(0.0, 1e-5));          // (the row still takes the elbow where it is)
    // a pure bend of the upper arm (about z: across the bone) has no twist - the twist joints follow the bone whole
    Chain b;
    b.R[1] = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(40.0f), glm::vec3(0.0f, 0.0f, 1.0f)));
    mhp::extra_rows(rig, b.R, b.P, b.g, b.parent, rows);
    const glm::mat3 d = glm::transpose(b.R[1]) * row_rot(rows, 4);
    CHECK_THAT(glm::length(d[0] - glm::vec3(1, 0, 0)) + glm::length(d[1] - glm::vec3(0, 1, 0)), WithinAbs(0.0, 1e-4));
}

TEST_CASE("mh people: a spine joint between two turns half of the way", "[mhpeople]") {
    Chain c;
    c.R[2] = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(40.0f), glm::vec3(0.0f, 0.0f, 1.0f)));
    mhp::Rig rig;
    rig.extras = { { 4, mhp::Kind::Slerp, 1, 2, 0.5f, { -0.35f, 1.4f, 0.0f }, "s" } };
    std::vector<glm::vec4> rows(5 * 3, glm::vec4(0.0f));
    mhp::extra_rows(rig, c.R, c.P, c.g, c.parent, rows);
    const glm::mat3 m = row_rot(rows, 4);
    CHECK_THAT(std::atan2(m[0][1], m[0][0]), WithinAbs(glm::radians(20.0f), 1e-3));
}

TEST_CASE("mh people: the forearm's own roll goes along it, none at the elbow", "[mhpeople]") {
    Chain c;
    // the forearm rolled 60 degrees about its own axis against the upper arm (what the clips keep there), the hand with it
    const glm::mat3 roll = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(60.0f), glm::vec3(1.0f, 0.0f, 0.0f)));
    c.R[2] = roll; c.R[3] = roll;
    mhp::Rig rig;
    rig.extras = { { 4, mhp::Kind::TwistLo, 2, 3, 0.5f, { -0.625f, 1.4f, 0.0f }, "lo" } };
    std::vector<glm::vec4> rows(5 * 3, glm::vec4(0.0f));
    mhp::extra_rows(rig, c.R, c.P, c.g, c.parent, rows);
    CHECK_THAT(angle_about_x(row_rot(rows, 2)), WithinAbs(0.0, 1e-3));                              // (the elbow: no roll)
    CHECK_THAT(std::abs(angle_about_x(row_rot(rows, 4))), WithinAbs(glm::radians(30.0f), 1e-3));    // (half way: half)
    CHECK_THAT(glm::distance(row_apply(rows, 2, c.g[2]), c.P[2]), WithinAbs(0.0, 1e-5));
}

TEST_CASE("mh people: the cast's lines in the rig - sex, places, hair, girth", "[mhpeople]") {
    mhp::Rig r;
    REQUIRE(mhp::parse_rig("mhrig 1\neye_m 1.62\nsex f\nplaces beachstaff,beach,nowhere\nhair 0.10 0.05 0.01\ngirth 0.93\n", r));
    CHECK(r.female);
    CHECK(r.places == (mhp::kBeachStaff | mhp::kBeach));
    CHECK_THAT(r.hair.r, WithinAbs(0.10, 1e-6));
    CHECK_THAT(r.girth, WithinAbs(0.93, 1e-6));
    mhp::Rig s;                                                  // (stage 1's files: none of it - nowhere, a man, the default hair)
    REQUIRE(mhp::parse_rig("mhrig 1\neye_m 1.73\n", s));
    CHECK_FALSE(s.female);
    CHECK(s.places == 0u);
}

TEST_CASE("mh people: who somebody is - only identities made for the place and of the sex, by the hash", "[mhpeople]") {
    std::vector<mhp::Rig> cast(4);
    for (mhp::Rig& r : cast) r.ok = true;
    cast[0].places = mhp::kCivil;                       // a man in town
    cast[1].places = mhp::kBeach; cast[1].female = true;
    cast[2].places = mhp::kBeach | mhp::kCivil;         // a man at the beach and in town
    cast[3].places = mhp::kBeach; cast[3].female = true;
    bool ok[4] = { true, true, true, false };           // (the last one's files are missing)
    for (uint32_t h = 0; h < 16; ++h) {
        CHECK(mhp::pick_identity(cast, ok, mhp::kBeach, true, h) == 1);
        CHECK(mhp::pick_identity(cast, ok, mhp::kBeach, false, h) == 2);
        const int c = mhp::pick_identity(cast, ok, mhp::kCivil, false, h);
        CHECK((c == 0 || c == 2));
    }
    CHECK(mhp::pick_identity(cast, ok, mhp::kCivil, false, 0) != mhp::pick_identity(cast, ok, mhp::kCivil, false, 1));
    CHECK(mhp::pick_identity(cast, ok, mhp::kOffice, true, 7) == -1);
    // (the bartender's own place: nobody else gets her face, she gets nobody else's)
    cast[3].places = mhp::place_bits("bartender"); ok[3] = true;
    CHECK(cast[3].places == mhp::kBartender);
    for (uint32_t h = 0; h < 16; ++h) {
        CHECK(mhp::pick_identity(cast, ok, mhp::kBeach, true, h) == 1);
        CHECK(mhp::pick_identity(cast, ok, mhp::kBeachStaff | mhp::kCivil | mhp::kOffice | mhp::kTech, true, h) == -1);
        CHECK(mhp::pick_identity(cast, ok, mhp::kBartender, true, h) == 3);
    }
    // (the soldiers: in uniform and off duty are places of their own - nobody else wears their faces)
    CHECK(mhp::place_bits("army") == mhp::kArmy);
    CHECK(mhp::place_bits("player") == mhp::kPlayer);      // (the player's own body: no place of the NPC world)
    CHECK(mhp::place_bits("offduty,army") == (mhp::kOffDuty | mhp::kArmy));
    cast[0].places = mhp::kArmy; cast[2].places = mhp::kOffDuty;
    for (uint32_t h = 0; h < 16; ++h) {
        CHECK(mhp::pick_identity(cast, ok, mhp::kArmy, false, h) == 0);
        CHECK(mhp::pick_identity(cast, ok, mhp::kOffDuty, false, h) == 2);
        CHECK(mhp::pick_identity(cast, ok, mhp::kCivil | mhp::kTech | mhp::kBeach, false, h) == -1);
        CHECK(mhp::pick_identity(cast, ok, mhp::kArmy, true, h) == -1);
    }
}

TEST_CASE("mh people: the garments' colours from the rig's tint lines, one per person", "[mhpeople]") {
    mhp::Rig r;
    REQUIRE(mhp::parse_rig("mhrig 1\ntint top 0.1 0.2 0.3 0.4 0.5 0.6   # tee\ntint bottom 0.30 0.25 0.15\ntint sideways 1 1 1\n", r));
    REQUIRE(r.tint[0].size() == 2);
    REQUIRE(r.tint[1].size() == 1);
    CHECK(r.tint[2].empty());                                   // (an unknown slot is ignored; no third colour)
    CHECK_THAT(r.tint[0][1].g, WithinAbs(0.5, 1e-6));
    const glm::vec3 fb(0.7f, 0.7f, 0.7f);
    CHECK_THAT(mhp::pick_tint(r, 0, 0, fb).r, WithinAbs(0.1, 1e-6));
    CHECK_THAT(mhp::pick_tint(r, 0, 1, fb).r, WithinAbs(0.4, 1e-6));
    CHECK_THAT(mhp::pick_tint(r, 1, 12345, fb).g, WithinAbs(0.25, 1e-6));
    CHECK_THAT(mhp::pick_tint(r, 2, 3, fb).r, WithinAbs(0.7, 1e-6));    // (none for the slot: the colour drawn as for everybody)
}

TEST_CASE("mh people: an identity's further outfits - the list, the weights, the same choice for the same hash", "[mhpeople]") {
    mhp::Outfits o;
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit shirt 3\ntint top 0.1 0.2 0.3 0.4 0.5 0.6\ntint third 0.9 0.9 0.9\noutfit bar 0\n", o));
    REQUIRE(o.more.size() == 2);
    CHECK(o.more[0].name == "shirt");
    CHECK(o.more[0].tint[0].size() == 2);
    CHECK(o.more[0].tint[2].size() == 1);
    CHECK(o.more[1].tint[0].empty());
    int n[3] = {};
    for (uint32_t h = 0; h < 4096; ++h) {
        const int k = mhp::pick_outfit(o, h);
        REQUIRE((k >= 0 && k <= 2));
        ++n[k];
        CHECK(k == mhp::pick_outfit(o, h));
    }
    CHECK(n[0] == 1024);                                        // (own 1 of 4)
    CHECK(n[1] == 3072);
    CHECK(n[2] == 0);                                           // (weight 0: never)
    // "own 0": the first outfit is never worn; no list, or not a list: always the first
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 0\noutfit bar 1\n", o));
    for (uint32_t h = 0; h < 64; ++h) CHECK(mhp::pick_outfit(o, h * 977u) == 1);
    CHECK(mhp::pick_outfit(mhp::Outfits{}, 5) == 0);
    CHECK_FALSE(mhp::parse_outfits("outfit shirt 1\n", o));
    CHECK(o.more.empty());
    // more than the engine holds: the first kMaxOutfits
    std::string many = "mhoutfits 1\n";
    for (int i = 0; i < mhp::kMaxOutfits + 3; ++i) many += "outfit o" + std::to_string(i) + " 1\n";
    REQUIRE(mhp::parse_outfits(many, o));
    CHECK(int(o.more.size()) == mhp::kMaxOutfits);
    // a list of colours by the hash
    const std::vector<glm::vec3> cols{ { 0.1f, 0.0f, 0.0f }, { 0.2f, 0.0f, 0.0f } };
    CHECK_THAT(mhp::pick_tint(std::span<const glm::vec3>(cols), 3, glm::vec3(1.0f)).r, WithinAbs(0.2, 1e-6));
    CHECK_THAT(mhp::pick_tint(std::span<const glm::vec3>(), 3, glm::vec3(1.0f)).r, WithinAbs(1.0, 1e-6));
}

TEST_CASE("mh people: drawn on the player's ruler, every one an adult", "[mhpeople]") {
    const float model_eye = 1.66f, pscale = 1.012f;
    // somebody made as tall as the player's own identity is drawn exactly as the player
    CHECK_THAT(mhp::drawn_scale(mhp::kPlayerEyeMade, mhp::kPlayerEyeMade, pscale, model_eye), WithinAbs(pscale, 1e-6));
    // taller and shorter in proportion, within the adult range
    CHECK_THAT(mhp::drawn_scale(1.7305f, 1.7927f, pscale, model_eye), WithinAbs(1.7305f / 1.7927f * pscale, 1e-6));
    CHECK(mhp::drawn_scale(1.59f, 1.7927f, pscale, model_eye) < mhp::drawn_scale(1.73f, 1.7927f, pscale, model_eye));
    // a cook whose body came out short (eyes at 1.46 m) or a wrong file: never under or over an adult's eye height
    for (float e : { 0.9f, 1.2f, 1.4638f, 1.56f, 1.7f, 1.82f, 2.1f, 3.0f }) {
        const float eye = mhp::drawn_scale(e, 1.7927f, pscale, model_eye) * model_eye;
        CHECK(eye >= mhp::kAdultEyeLo - 1e-4f); CHECK(eye <= mhp::kAdultEyeHi + 1e-4f);
    }
    CHECK(mhp::drawn_scale(0.0f, 1.7927f, pscale, model_eye) == 1.0f);      // (no eye height in the rig: the model's size)
}

TEST_CASE("mh people: uniforms and scenes - outfits for a job, outfits for a place of the day", "[mhpeople]") {
    // (2026-12-09, agent cast2: "outfit <name> <weight> for <job>" is worn only by who has that job - pick_uniform - and never by
    //  the weights; "at <scene>" only there)
    mhp::Outfits o;
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit medic 1 for medic\ntint top 0.5 0.66 0.03\noutfit bikini 2 at day\noutfit sundress 1 at bar\n", o));
    REQUIRE(o.more.size() == 3);
    CHECK(o.more[0].places == mhp::kMedic);
    CHECK(o.more[0].tint[0].size() == 1);
    CHECK(o.more[1].at == mhp::kAtDay);
    CHECK(o.more[2].at == mhp::kAtBar);
    CHECK(mhp::place_bits("worker,police") == (mhp::kWorker | mhp::kPolice));
    int seen[4] = {};
    for (uint32_t h = 0; h < 4096; h += 7) {
        const int none = mhp::pick_outfit(o, h), day = mhp::pick_outfit(o, h, mhp::kAtDay), bar = mhp::pick_outfit(o, h, mhp::kAtBar);
        CHECK(none == 0);                                  // (elsewhere: neither the uniform nor a scene's outfit)
        CHECK((day == 0 || day == 2));
        CHECK((bar == 0 || bar == 3));
        ++seen[day]; ++seen[bar];
    }
    CHECK(seen[2] > seen[0] / 2);                          // (by day the bikini twice as often as the own outfit)
    CHECK(seen[3] > 0);
    CHECK(seen[1] == 0);                                   // (the uniform never)
    // who of the cast does the job: an identity with an outfit for it, of the sex asked, else of the other
    std::vector<mhp::Rig> cast(3);
    for (mhp::Rig& r : cast) r.ok = true;
    cast[1].female = true;
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit shirt 1\noutfit medic 1 for medic\n", cast[0].outfits));
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit police 1 for police\n", cast[1].outfits));
    bool ok[3] = { true, true, true };
    for (uint32_t h = 0; h < 16; ++h) {
        const mhp::UniformPick m = mhp::pick_uniform(cast, ok, mhp::kMedic, false, h);
        CHECK(m.id == 0); CHECK(m.outfit == 2);
        const mhp::UniformPick f = mhp::pick_uniform(cast, ok, mhp::kMedic, true, h);      // (no woman for it: the man)
        CHECK(f.id == 0);
        const mhp::UniformPick p = mhp::pick_uniform(cast, ok, mhp::kPolice, false, h);
        CHECK(p.id == 1); CHECK(p.outfit == 1);
        CHECK(mhp::pick_uniform(cast, ok, mhp::kWorker, false, h).id == -1);
    }
    ok[0] = false;
    CHECK(mhp::pick_uniform(cast, ok, mhp::kMedic, false, 3).id == -1);
}

TEST_CASE("mh people: the dress rules - who is seen where in what", "[mhpeople]") {
    // (2026-12-10, agent castfix: assets/people_mh/wear.txt - a context's rows alone decide who is seen there and in which outfit)
    std::vector<mhp::Rig> cast(4);
    for (mhp::Rig& r : cast) r.ok = true;
    cast[1].female = true; cast[3].female = true;
    const std::string names[4] = { "mateo", "mila", "orlando", "sanne" };
    bool ok[4] = { true, true, true, true };
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit shirt 1\n", cast[0].outfits));
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit bikini 2 at day\noutfit sundress 1 at bar\noutfit gone 1\n", cast[1].outfits));
    cast[1].outfits.more[2].weight = 0.0f;            // (its files are missing: init_people)
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit worker 1 for worker\n", cast[2].outfits));
    mhp::Wardrobe w;
    mhp::parse_wear("# the rules\n"
                    "wear beach mila bikini 2\n"
                    "wear beach mateo own\n"
                    "wear bar mila sundress\n"
                    "wear bar mateo shirt 3   # a comment\n"
                    "wear tech orlando worker 1 top 0.1 0.2 0.3 third 0.8 0.8 0.7 bands worker\n"
                    "wear beach nobody own\n"            // (names nobody)
                    "wear beach mila gone\n"             // (an outfit without files)
                    "wear moon mila own\n"               // (no such context)
                    "wear beach sanne own 0\n",          // (weight 0: never - no fault)
                    names, cast, ok, w);
    CHECK(w.rows.size() == 5);
    CHECK(w.faults.size() == 3);
    CHECK(w.ruled == (mhp::kCtxBeach | mhp::kCtxBar | mhp::kCtxTech));
    for (uint32_t h = 0; h < 4096; h += 5) {
        // the beach by day: she in the bikini, he as he was made - never her long sleeves (sanne is not in the rows)
        const int f = mhp::pick_wear(w, cast, mhp::kCtxBeach, true, h), m = mhp::pick_wear(w, cast, mhp::kCtxBeach, false, h);
        REQUIRE(f >= 0); REQUIRE(m >= 0);
        CHECK(w.rows[size_t(f)].id == 1); CHECK(w.rows[size_t(f)].outfit == 1);
        CHECK(w.rows[size_t(m)].id == 0); CHECK(w.rows[size_t(m)].outfit == 0);
        // the bar at night: the dress, the shirt
        const int bf = mhp::pick_wear(w, cast, mhp::kCtxBar, true, h), bm = mhp::pick_wear(w, cast, mhp::kCtxBar, false, h);
        CHECK(w.rows[size_t(bf)].outfit == 2);
        CHECK(w.rows[size_t(bm)].outfit == 1);
        // a woman technician: the cast has no woman in work clothes - the man
        const int t = mhp::pick_wear(w, cast, mhp::kCtxTech, true, h);
        REQUIRE(t >= 0);
        CHECK(w.rows[size_t(t)].id == 2);
        CHECK(w.rows[size_t(t)].bands == 2);
        CHECK(w.rows[size_t(t)].has_tint[0]); CHECK_FALSE(w.rows[size_t(t)].has_tint[1]); CHECK(w.rows[size_t(t)].has_tint[2]);
        CHECK(mhp::pick_wear(w, cast, mhp::kCtxStreet, true, h) == -1);      // (no rows: as before)
        CHECK(mhp::pick_wear(w, cast, mhp::kCtxBeach, true, h) == f);        // (the same for the same hash)
    }
    CHECK(mhp::wear_allows(w, mhp::kCtxBeach, 1, 1));
    CHECK_FALSE(mhp::wear_allows(w, mhp::kCtxBeach, 1, 0));               // (her own top and shorts: not on the beach's list)
    CHECK_FALSE(mhp::wear_allows(w, mhp::kCtxBeach, 3, 0));
    CHECK(mhp::wear_allows(w, mhp::kCtxStreet, 3, 0));                    // (a context without rows allows what the places allow)
    CHECK(mhp::ctx_bit("shop") == mhp::kCtxShop);
    CHECK(std::string(mhp::ctx_name(mhp::kCtxBar)) == "bar");
}

TEST_CASE("mh people: a beach guest on the way home - her own street row, else her bar row, else somebody of the street", "[mhpeople][dress]") {
    // (2026-12-11, agent "dress": engine/beach_dress.h - a day guest off the sand or after dusk is never in swimwear)
    std::vector<mhp::Rig> cast(5);
    for (mhp::Rig& r : cast) r.ok = true;
    cast[1].female = true; cast[3].female = true; cast[4].female = true;
    const std::string names[5] = { "mateo", "mila", "trey", "tessa", "grace" };
    bool ok[5] = { true, true, true, true, true };
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit shirt 1\n", cast[0].outfits));
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit bikini 2 at day\noutfit sundress 1 at bar\n", cast[1].outfits));
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit bikini 2 at day\n", cast[3].outfits));
    mhp::Wardrobe w;
    mhp::parse_wear("wear beach mila bikini\nwear beach mateo own\nwear beach trey own\nwear beach tessa bikini\n"
                    "wear bar mila sundress\nwear bar mateo shirt\n"
                    "wear street mateo shirt 2\nwear street grace own\n", names, cast, ok, w);
    REQUIRE(w.faults.empty());
    for (uint32_t h = 0; h < 4096; h += 7) {
        const int m = mhp::pick_home_wear(w, cast, 0, false, h);            // mateo: his street row (the shirt), not the bar's
        REQUIRE(m >= 0); CHECK(w.rows[size_t(m)].ctx == mhp::kCtxStreet); CHECK(w.rows[size_t(m)].id == 0); CHECK(w.rows[size_t(m)].outfit == 1);
        const int f = mhp::pick_home_wear(w, cast, 1, true, h);             // mila: no street row - her summer dress
        REQUIRE(f >= 0); CHECK(w.rows[size_t(f)].ctx == mhp::kCtxBar); CHECK(w.rows[size_t(f)].id == 1);
        const int t = mhp::pick_home_wear(w, cast, 3, true, h);             // tessa: neither - a woman of the street (grace)
        REQUIRE(t >= 0); CHECK(w.rows[size_t(t)].ctx == mhp::kCtxStreet); CHECK(w.rows[size_t(t)].id == 4);
        const int b = mhp::pick_home_wear(w, cast, 2, false, h);            // trey (bare-chested in swim shorts, nothing else): a man of the street
        REQUIRE(b >= 0); CHECK(w.rows[size_t(b)].ctx == mhp::kCtxStreet); CHECK(w.rows[size_t(b)].id == 0);
        CHECK(mhp::pick_home_wear(w, cast, 1, true, h) == f);               // (the same for the same hash)
    }
}

TEST_CASE("mh people: the repo's dress rules name only the cast and its outfits", "[mhpeople]") {
    // (assets/people_mh/wear.txt against cast.txt and each mh_<who>.outfits: a row that names nobody or an outfit nobody has
    //  is a typing fault found here, not in a picture)
    auto slurp = [](const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); };
    std::string dir = "assets/people_mh/";
    if (slurp(dir + "cast.txt").empty()) dir = "../assets/people_mh/";
    const std::string cast_txt = slurp(dir + "cast.txt"), wear_txt = slurp(dir + "wear.txt");
    if (cast_txt.empty() || wear_txt.empty()) { WARN("assets/people_mh not found from the tests' folder - skipped"); return; }
    const size_t n_ids = size_t(mhp::kMaxIds);
    std::vector<std::string> names(n_ids);
    std::vector<mhp::Rig> cast(n_ids);
    bool ok[mhp::kMaxIds] = {};
    std::istringstream in(cast_txt);
    for (std::string line; std::getline(in, line);) {
        std::istringstream l(line);
        std::string w, name; int id = -1;
        if (!(l >> w >> id >> name) || w != "mh" || id < 0 || id >= mhp::kMaxIds) continue;
        const std::string rig = slurp(dir + "mh_" + name + ".rig");
        if (rig.empty() || !mhp::parse_rig(rig, cast[size_t(id)])) continue;
        names[size_t(id)] = name; ok[size_t(id)] = true;
        const std::string fits = slurp(dir + "mh_" + name + ".outfits");
        if (!fits.empty()) mhp::parse_outfits(fits, cast[size_t(id)].outfits);
    }
    mhp::Wardrobe w;
    mhp::parse_wear(wear_txt, names, cast, ok, w);
    for (const std::string& f : w.faults) FAIL_CHECK("wear.txt " << f);
    CHECK(w.ruled == (mhp::kCtxBeach | mhp::kCtxBar | mhp::kCtxStreet | mhp::kCtxOffice | mhp::kCtxTech | mhp::kCtxShop));
    // every context has somebody of both sexes
    for (uint32_t c : { mhp::kCtxBeach, mhp::kCtxBar, mhp::kCtxStreet, mhp::kCtxOffice, mhp::kCtxTech, mhp::kCtxShop }) {
        int n[2] = {};
        for (const mhp::Wear& r : w.rows) if (r.ctx == c) ++n[cast[size_t(r.id)].female ? 1 : 0];
        INFO(mhp::ctx_name(c));
        CHECK(n[0] >= 2); CHECK(n[1] >= 2);
    }
    for (const mhp::Wear& r : w.rows) {
        if (r.outfit <= 0) continue;
        const mhp::Outfit& o = cast[size_t(r.id)].outfits.more[size_t(r.outfit) - 1];
        INFO(names[size_t(r.id)] << " " << o.name);
        if (o.at == mhp::kAtDay) CHECK(r.ctx == mhp::kCtxBeach);          // (a bikini only on the beach by day)
        if (o.at == mhp::kAtBar) CHECK(r.ctx == mhp::kCtxBar);            // (a summer dress only at the bar)
        if (o.places) CHECK(r.ctx == mhp::kCtxTech);                      // (a job's uniform: only the worker's, as a technician's work clothes)
    }
    // (engine/beach_dress.h) every beach guest on his way home: out of the beach's rows, never in an outfit made for the day's sand
    for (const mhp::Wear& r : w.rows) {
        if (r.ctx != mhp::kCtxBeach) continue;
        for (uint32_t h = 0; h < 2048; h += 13) {
            const int k = mhp::pick_home_wear(w, cast, r.id, cast[size_t(r.id)].female, h);
            INFO(names[size_t(r.id)]);
            REQUIRE(k >= 0);
            const mhp::Wear& o = w.rows[size_t(k)];
            CHECK(o.ctx != mhp::kCtxBeach);
            CHECK(cast[size_t(o.id)].female == cast[size_t(r.id)].female);
            if (o.outfit > 0) CHECK(cast[size_t(o.id)].outfits.more[size_t(o.outfit) - 1].at != mhp::kAtDay);
        }
    }
}

TEST_CASE("mh people: a chosen outfit by its name; the belt flag (the player's field uniform)", "[mhpeople]") {
    mhp::Outfits o;
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit uniform 1.000 belt 1\noutfit shirt 1\noutfit gone 0\n", o));
    REQUIRE(o.more.size() == 3);
    CHECK(o.more[0].belt);
    CHECK_FALSE(o.more[1].belt);
    CHECK(mhp::find_outfit(o, "uniform") == 1);
    CHECK(mhp::find_outfit(o, "shirt") == 2);
    CHECK(mhp::find_outfit(o, "") == 0);
    CHECK(mhp::find_outfit(o, "own") == 0);
    CHECK(mhp::find_outfit(o, "first") == 0);
    CHECK(mhp::find_outfit(o, "gone") == -1);                  // (weight 0: its files are missing - not worn)
    CHECK(mhp::find_outfit(o, "tuxedo") == -1);
    CHECK(mhp::find_outfit(mhp::Outfits{}, "uniform") == -1);
    // ("belt 0" and an outfit line with other keys before it)
    REQUIRE(mhp::parse_outfits("mhoutfits 1\nown 1\noutfit police 1 for police hat 1 belt 0\n", o));
    CHECK(o.more[0].hat);
    CHECK_FALSE(o.more[0].belt);
    CHECK(o.more[0].places == mhp::kPolice);
}

// (2026-12-11, agent cast3fix) The four atlases of assets/people_mh are git-lfs files; a tree with their POINTERS in place of the
// pictures drew every MetaHuman with the grey placeholder and said nothing. The loader now tells a pointer from a picture.
TEST_CASE("a git-lfs pointer is told from a picture", "[mhpeople][lfs]") {
    CHECK(mhp::is_lfs_pointer("version https://git-lfs.github.com/spec/v1\noid sha256:0123\nsize 165350005\n"));
    CHECK_FALSE(mhp::is_lfs_pointer(std::string_view("\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)));
    CHECK_FALSE(mhp::is_lfs_pointer(""));
    CHECK_FALSE(mhp::is_lfs_pointer("version"));
}

// (2026-12-11, agent cast3fix) The repo's cast against what the engine holds: an id at or past kMaxIds is dropped by the loader
// without a word (player_body.cpp init_people), a skin tile past the atlas is somebody else's skin or none, and each identity is
// drawn as an adult. The atlas' size from its PNG header (skipped where the file is a git-lfs pointer: `git lfs pull`).
TEST_CASE("mh people: the repo's cast fits the engine's tables and the skin atlas", "[mhpeople][lfs]") {
    auto slurp = [](const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); };
    std::string dir = "assets/people_mh/";
    if (slurp(dir + "cast.txt").empty()) dir = "../assets/people_mh/";
    const std::string cast_txt = slurp(dir + "cast.txt");
    if (cast_txt.empty()) { WARN("assets/people_mh not found from the tests' folder - skipped"); return; }
    int tiles = -1;
    if (const std::string png = slurp(dir + "mh_skin_c.png"); mhp::is_lfs_pointer(png)) WARN("mh_skin_c.png is a git-lfs pointer - run `git lfs pull`; tiles not checked");
    else if (png.size() >= 24 && png.compare(1, 3, "PNG") == 0) {
        auto be32 = [&](size_t at) { return (uint32_t(uint8_t(png[at])) << 24) | (uint32_t(uint8_t(png[at + 1])) << 16) | (uint32_t(uint8_t(png[at + 2])) << 8) | uint32_t(uint8_t(png[at + 3])); };
        tiles = int(be32(16) / 2048u) * int(be32(20) / 1024u);      // (a tile of 2048 x 1024 each, four to a row)
    }
    std::istringstream in(cast_txt);
    int n = 0;
    for (std::string line; std::getline(in, line);) {
        std::istringstream l(line);
        std::string w, name; int id = -1;
        if (!(l >> w >> id >> name) || w != "mh") continue;
        INFO(line);
        ++n;
        CHECK(id >= 0); CHECK(id < mhp::kMaxIds);
        int tile = id; l >> tile;
        if (tiles > 0) CHECK(tile < tiles);
        mhp::Rig rig;
        REQUIRE(mhp::parse_rig(slurp(dir + "mh_" + name + ".rig"), rig));
        CHECK(rig.eye_m > 1.3f); CHECK(rig.eye_m < 2.0f);
        const float eye = mhp::drawn_scale(rig.eye_m, mhp::kPlayerEyeMade, 1.012f, 1.66f) * 1.66f;
        CHECK(eye >= mhp::kAdultEyeLo - 1e-4f); CHECK(eye <= mhp::kAdultEyeHi + 1e-4f);
    }
    CHECK(n > 0);
    CHECK(n <= mhp::kMaxIds);
}
