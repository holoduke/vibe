// What a late joiner is told beyond the craters (engine/net/join_state.h, protocol 39): the roadside things that
// fell or went dark, the AA vehicles destroyed (by their place), the aircraft's damage.
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/net/join_state.h"

using namespace vibe;
using Catch::Approx;

TEST_CASE("join state: what fell, the AA destroyed and the aircraft's damage come through whole", "[net][join]") {
    join_state::Extra x;
    x.aa_down = { glm::vec3(1520.25f, 31.5f, -820.0f), glm::vec3(-12000.0f, 5.0f, 8000.5f) };
    x.planes = { { 1, 37.0f }, { 3, 0.0f } };
    join_state::Prop lying; lying.id = (1u << 24) | 4711u; lying.fallen = true; lying.dark = true; lying.rest_known = true;
    lying.p = glm::vec3(1400.5f, 36.2f, 822.75f); lying.q = glm::normalize(glm::quat(0.7f, 0.1f, -0.7f, 0.05f));
    join_state::Prop lamp; lamp.id = (3u << 24) | 12u; lamp.dark = true;
    x.props = { lying, lamp };
    std::vector<uint8_t> b = { 'J', 2, 0, 0 };      // (the craters' part before it: the reader is handed what follows)
    REQUIRE(join_state::write(x, b, 8192) == 2);
    join_state::Extra y;
    REQUIRE(join_state::read(b.data() + 4, b.size() - 4, y));
    REQUIRE(y.aa_down.size() == 2);
    CHECK(y.aa_down[0].x == Approx(1520.25f).margin(0.01f));
    CHECK(y.aa_down[1].z == Approx(8000.5f).margin(0.01f));
    REQUIRE(y.planes.size() == 2);
    CHECK(y.planes[0].plane == 1); CHECK(y.planes[0].hp == Approx(37.0f));
    CHECK(y.planes[1].hp == Approx(0.0f));
    REQUIRE(y.props.size() == 2);
    CHECK(y.props[0].id == lying.id); CHECK(y.props[0].fallen); CHECK(y.props[0].dark); CHECK(y.props[0].rest_known);
    CHECK(glm::distance(y.props[0].p, lying.p) < 0.01f);
    CHECK(std::abs(glm::dot(y.props[0].q, lying.q)) > 0.9999f);
    CHECK(y.props[1].id == lamp.id); CHECK(!y.props[1].fallen); CHECK(y.props[1].dark); CHECK(!y.props[1].rest_known);
}

TEST_CASE("join state: cut to the block's room, and nothing but its own bytes read", "[net][join]") {
    join_state::Extra x;
    x.aa_down = { glm::vec3(0.0f) };
    for (uint32_t i = 0; i < 1000; ++i) { join_state::Prop p; p.id = (2u << 24) | i; p.fallen = true; p.rest_known = true; x.props.push_back(p); }
    std::vector<uint8_t> b;
    const size_t told = join_state::write(x, b, 5000);
    CHECK(b.size() <= 5000);
    CHECK(told > 200); CHECK(told < 1000);      // (22 bytes a fallen thing: as many as fit)
    join_state::Extra y;
    REQUIRE(join_state::read(b.data(), b.size(), y));
    CHECK(y.props.size() == told);
    CHECK(y.aa_down.size() == 1);
    // a byte short, a byte over, another block: not taken, and nothing half taken
    CHECK(!join_state::read(b.data(), b.size() - 1, y)); CHECK(y.props.empty());
    b.push_back(0);
    CHECK(!join_state::read(b.data(), b.size(), y));
    const uint8_t other[4] = { 'J', 1, 0, 0 };
    CHECK(!join_state::read(other, 4, y));
    // no room at all: nothing written
    std::vector<uint8_t> c;
    CHECK(join_state::write(x, c, 3) == 0); CHECK(c.empty());
}
