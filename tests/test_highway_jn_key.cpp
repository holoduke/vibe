// The junction records' key for the baked ground (engine/highway_jn_key.h): a new road field -
// another reference for the metres along the road, a whole number of dash periods away - must
// not look like a change of the ground; a real change of a junction must.
#include <catch2/catch_test_macros.hpp>

#include "engine/highway_jn_key.h"

#include <cstring>

namespace {
struct Rec { glm::vec4 v[4]; };
// As highway.cpp bake() writes them, for a field whose reference is s_ref.
Rec lane(float s_ref) {
    Rec r;
    r.v[0] = glm::vec4(1612.0f, 530.0f, 0.6f, 0.8f);
    r.v[1] = glm::vec4(1.0f, 0.55f, 2330.4f - s_ref, 1.0f);
    r.v[2] = glm::vec4(41.0f, 41.2f, 41.5f, 41.9f);
    r.v[3] = glm::vec4(42.4f, 43.0f, 43.3f, 43.5f);
    return r;
}
Rec mouth(float kind, float s_ref) {
    Rec r;
    r.v[0] = glm::vec4(1850.0f, 1900.0f, -1.0f, 0.0f);
    r.v[1] = glm::vec4(kind, 1.0f, 0.0f, -1.0f);
    r.v[2] = glm::vec4(3711.25f - s_ref, 1.0f, 7.5f - s_ref, 0.0f);
    r.v[3] = glm::vec4(0.0f);
    return r;
}
bool same_key(const Rec& a, const Rec& b) {
    float ka[16], kb[16];
    highway::jn_bake_key(a.v, ka); highway::jn_bake_key(b.v, kb);
    return std::memcmp(ka, kb, sizeof(ka)) == 0;
}
}  // namespace

TEST_CASE("junction key: a new road field (another reference, whole dash periods away) is no change", "[highway_jn_key]") {
    for (float s_ref : { 12.0f, 600.0f, 1140.0f, 2328.0f, 2340.0f, 4800.0f, -240.0f }) {
        INFO("s_ref " << s_ref);
        REQUIRE(same_key(lane(0.0f), lane(s_ref)));
        REQUIRE(same_key(mouth(3.0f, 0.0f), mouth(3.0f, s_ref)));
        REQUIRE(same_key(mouth(5.0f, 0.0f), mouth(5.0f, s_ref)));
    }
}

TEST_CASE("junction key: what the ground does depend on still changes it", "[highway_jn_key]") {
    const Rec a = lane(600.0f);
    Rec b = a; b.v[0].x += 0.5f;                 // the junction moved
    REQUIRE_FALSE(same_key(a, b));
    b = a; b.v[2].y += 0.1f;                     // the lane's height
    REQUIRE_FALSE(same_key(a, b));
    b = a; b.v[1].z += 1.0f;                     // the lane's metres at J by a metre (not a dash period)
    REQUIRE_FALSE(same_key(a, b));
    b = a; b.v[1].x = 2.0f;                      // another kind
    REQUIRE_FALSE(same_key(a, b));
    const Rec m = mouth(3.0f, 600.0f);
    Rec n = m; n.v[2].x += 3.0f;                 // the highway's metres at J
    REQUIRE_FALSE(same_key(m, n));
    n = m; n.v[2].y = -1.0f;                     // which way they grow
    REQUIRE_FALSE(same_key(m, n));
    // a kind whose record holds no metres from the reference is hashed as it is
    Rec bay = mouth(4.0f, 0.0f), bay2 = mouth(4.0f, 12.0f);
    REQUIRE_FALSE(same_key(bay, bay2));
}

TEST_CASE("junction key: metres wrap into one dash period", "[highway_jn_key]") {
    REQUIRE(highway::jn_key_metres(0.0f) == 0.0f);
    REQUIRE(highway::jn_key_metres(12.0f) == 0.0f);
    REQUIRE(highway::jn_key_metres(-12.0f) == 0.0f);
    REQUIRE(highway::jn_key_metres(11.999f) == 0.0f);          // (rounds up to the period: the same place as 0)
    REQUIRE(highway::jn_key_metres(6.0f) == 192.0f);
    REQUIRE(highway::jn_key_metres(-6.0f) == 192.0f);
    REQUIRE(highway::jn_key_metres(30.25f) == 200.0f);
}
