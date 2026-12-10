// People's capsules for the light (engine/people_caps.h, shaders/people_caps.glsl): the closed-form shade of a
// capsule on a point, and the capsules of a standing pose.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "engine/people_caps.h"

using namespace vibe;
namespace pk = vibe::people_caps;

namespace {
// A person standing at the origin, facing -z, arms hanging (metres, y up).
std::array<glm::vec3, pk::kJoints> standing() {
    std::array<glm::vec3, pk::kJoints> j{};
    j[pk::Hips] = { 0.0f, 0.95f, 0.0f };   j[pk::Spine] = { 0.0f, 1.02f, 0.0f };  j[pk::Spine2] = { 0.0f, 1.25f, 0.0f };
    j[pk::Neck] = { 0.0f, 1.45f, 0.0f };   j[pk::Head] = { 0.0f, 1.55f, 0.0f };   j[pk::HeadTop] = { 0.0f, 1.75f, 0.0f };
    for (int s = 0; s < 2; ++s) {
        const float x = s == 0 ? 0.19f : -0.19f, hx = s == 0 ? 0.09f : -0.09f;
        j[s == 0 ? pk::LArm : pk::RArm] = { x, 1.40f, 0.0f };   j[s == 0 ? pk::LFore : pk::RFore] = { x, 1.12f, 0.0f };
        j[s == 0 ? pk::LHand : pk::RHand] = { x, 0.88f, 0.0f }; j[s == 0 ? pk::LFinger : pk::RFinger] = { x, 0.80f, 0.0f };
        j[s == 0 ? pk::LUpLeg : pk::RUpLeg] = { hx, 0.92f, 0.0f }; j[s == 0 ? pk::LLeg : pk::RLeg] = { hx, 0.50f, 0.0f };
        j[s == 0 ? pk::LFoot : pk::RFoot] = { hx, 0.08f, 0.0f };   j[s == 0 ? pk::LToe : pk::RToe] = { hx, 0.02f, -0.13f };
    }
    return j;
}
}

TEST_CASE("people caps: a capsule's shade by where it is", "[peoplecaps]") {
    const pk::Capsule arm{ { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.3f, 0.0f }, 0.04f };
    const glm::vec3 n(-1.0f, 0.0f, 0.0f);
    // a point on the chest, facing an arm 6 cm off its axis: much of its sky is the arm
    const float close = pk::occlusion({ 0.06f, 0.15f, 0.0f }, n, arm);
    // ... 40 cm off: little
    const float far = pk::occlusion({ 0.40f, 0.15f, 0.0f }, n, arm);
    REQUIRE(close > 0.25f);
    REQUIRE(far < 0.05f);
    REQUIRE(far < close);
    // facing away from it: nothing
    REQUIRE(pk::occlusion({ 0.06f, 0.15f, 0.0f }, -n, arm) < 0.01f);
    // the capsule's own surface, facing out: nothing (a body does not shade itself where it is round)
    REQUIRE(pk::occlusion({ 0.04f, 0.15f, 0.0f }, { 1.0f, 0.0f, 0.0f }, arm) < 0.01f);
    // inside it (radii are guesses): as on its surface, never more than all
    const float in = pk::occlusion({ 0.02f, 0.15f, 0.0f }, n, arm);
    REQUIRE(in >= 0.0f);
    REQUIRE(in <= 1.0f);
}

TEST_CASE("people caps: a standing body shades the armpit and the floor at its feet, not its own front", "[peoplecaps]") {
    const auto caps = pk::capsules(standing());
    // the side of the chest under the arm, facing the arm
    const float pit = pk::ambient_left({ 0.135f, 1.20f, 0.0f }, { 1.0f, 0.0f, 0.0f }, caps.data(), pk::kCaps);
    // the middle of the chest's front, facing ahead: nothing in front of it
    const float front = pk::ambient_left({ 0.0f, 1.25f, -0.12f }, { 0.0f, 0.0f, -1.0f }, caps.data(), pk::kCaps);
    // the floor beside a foot, and a metre away
    const float foot = pk::ambient_left({ 0.09f + 0.07f, 0.0f, -0.03f }, { 0.0f, 1.0f, 0.0f }, caps.data(), pk::kCaps);
    const float away = pk::ambient_left({ 1.2f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, caps.data(), pk::kCaps);
    REQUIRE(pit < 0.75f);
    REQUIRE(front > 0.9f);
    REQUIRE(foot < 0.85f);
    REQUIRE(away > 0.97f);
    // a stouter build shades more
    const auto big = pk::capsules(standing(), pk::girth(2));
    REQUIRE(pk::ambient_left({ 0.135f, 1.20f, 0.0f }, { 1.0f, 0.0f, 0.0f }, big.data(), pk::kCaps) < pit);
}

TEST_CASE("people caps: a lamp's shade - an arm between, a body beside, its own limb never", "[peoplecaps]") {
    const pk::Capsule arm{ { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.3f, 0.0f }, 0.04f };
    const glm::vec3 to_lamp(1.0f, 0.0f, 0.0f);
    const float cone = 0.10f;
    // a point 20 cm behind the arm, the lamp beyond it: mostly shaded
    REQUIRE(pk::cone_occlusion({ -0.20f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, cone) > 0.6f);
    // the lamp off to the side (90 degrees): nothing
    REQUIRE(pk::cone_occlusion({ -0.20f, 0.15f, 0.0f }, { 0.0f, 0.0f, 1.0f }, 3.0f, arm, cone) < 0.01f);
    // the arm behind the point, away from the lamp: nothing
    REQUIRE(pk::cone_occlusion({ 0.20f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, cone) < 0.01f);
    // a point on the arm's own skin, lit from its side: its own limb does not shade it
    REQUIRE(pk::cone_occlusion({ 0.045f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, cone) < 0.01f);
    REQUIRE(pk::cone_occlusion({ -0.045f, 0.15f, 0.0f }, -to_lamp, 3.0f, arm, cone) < 0.01f);
    // beyond the reach: nothing (contact shade, not a long shadow)
    REQUIRE(pk::cone_occlusion({ -3.5f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, cone) < 0.01f);
    // past the arm's end along its line: half in, then out
    REQUIRE(pk::cone_occlusion({ -0.20f, 0.60f, 0.0f }, to_lamp, 3.0f, arm, cone) < 0.01f);
    // a softer (wider) cone: the shade's middle is lighter
    REQUIRE(pk::cone_occlusion({ -0.20f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, 0.6f) < pk::cone_occlusion({ -0.20f, 0.15f, 0.0f }, to_lamp, 3.0f, arm, cone));
    // a whole standing body between the floor beside it and a lamp low on the far side
    const auto caps = pk::capsules(standing());
    const glm::vec3 lamp_dir = glm::normalize(glm::vec3(1.0f, 0.6f, 0.0f));
    REQUIRE(pk::light_left({ -0.45f, 0.0f, 0.0f }, lamp_dir, 4.0f, cone, caps.data(), pk::kCaps) < 0.5f);
    // ... and the floor on the lamp's side of it: lit
    REQUIRE(pk::light_left({ 0.45f, 0.0f, 0.0f }, lamp_dir, 4.0f, cone, caps.data(), pk::kCaps) > 0.95f);
}

// (review 2026-12-10) the table of the MetaHumans' girths holds every identity the engine holds: it was 32 long while
// mhp::kMaxIds went to 48 - the cast's identities from 32 on were written past it and read as "no girth".
#include "engine/mh_people.h"
TEST_CASE("people caps: a girth for every MetaHuman identity", "[people_caps]") {
    static_assert(vibe::people_caps::kMhGirths >= vibe::mhp::kMaxIds);
    const int last = vibe::mhp::kMaxIds - 1;
    const float was = vibe::people_caps::g_mh_girth[last];
    vibe::people_caps::g_mh_girth[last] = 1.31f;
    CHECK(vibe::people_caps::girth(7 + last) == 1.31f);
    vibe::people_caps::g_mh_girth[last] = was;
}
