#pragma once
// THE RULE FOR ROCKS THAT STAND IN GROUPS (2026-12-03, the owner: "some rocks are really sticking out with
// many next to each other. can it be sticking out a little less").
//
// Every system that stands several rocks near each other asks here, so a group never reads as a row of
// teeth: few members, apart, unlike in size, each lying well into the ground, none tipped far.
//   - the boulder clusters of the home tile (world_props.cpp)
//   - the formations at a road's cuts, banks and sides (vk_engine/rock_formations.cpp, place_lanes)
// Pure functions of numbers (no world, no random sequence): tests/test_rock_rule.cpp holds them to the rule.
#include <algorithm>
#include <cmath>

namespace rockrule {

constexpr float kMaxTilt = 0.4538f;         // 26 degrees: no rock of a group is tipped further
constexpr int   kMaxMembers = 4;            // the main rock and at most three others
constexpr float kMinApart = 0.87f;          // a member's distance from the main rock, in the main rock's widths

// A number 0..1 from a place (k: which of the place's numbers).
inline float hash(float x, float z, float k) {
    const float v = std::sin(x * 12.9898f + z * 78.233f + k * 37.719f) * 43758.5453f;
    return v - std::floor(v);
}

// Is member k of a cluster stood? (k = 0 is the main rock: always. h: the member's own number 0..1.)
inline bool member_kept(int k, float h) { return k == 0 || (k < kMaxMembers && h >= 0.45f); }
// A member's size as a share of what the old rule gave it (h: its own number 0..1).
inline float member_size(float h) { return 0.42f + 0.58f * std::clamp(h, 0.0f, 1.0f); }
// A member's distance from the main rock: the old rule's (0.6 - 1.2 widths) spread out.
inline float member_apart(float d_old) { return d_old * 1.45f; }
// How much deeper a member of that size share lies than a main rock would.
inline float member_sink_k(float size_share) { return 1.0f + 0.35f * (1.0f - size_share); }
// The share of a rock's height that lies under the ground (h: its own number; sink_k from above).
inline float sink_share(float h, float sink_k) { return std::min(0.72f, (0.30f + 0.32f * std::clamp(h, 0.0f, 1.0f)) * sink_k); }
// A rock's tilt from the region's dip (radians; h: its own number).
inline float tilt(float dip, float h) { return std::min(dip * (0.15f + 0.55f * std::clamp(h, 0.0f, 1.0f)), kMaxTilt); }
// How much lower a member is squashed (a factor on its height).
inline float member_squash(float h) { return 0.72f + 0.2f * std::clamp(h, 0.0f, 1.0f); }

// ---- formations beside a road ----
// The clear run of road after a formation `width` m long at a cut, before the next may stand (u: 0..1).
// Was 0.85 of its width + 3 - 14 m: piece on piece, a wall of teeth along every cutting. Now at least
// its own width again stays bare, and the gaps differ.
inline float lane_gap(float width, float u) { return 1.9f * width + 12.0f + 26.0f * std::clamp(u, 0.0f, 1.0f); }
// How far a road-side formation `height` m tall is let into the ground, on top of what it had (m): a fifth
// to a third of it (u: its own number 0..1), so the tall ones lose the most.
inline float lane_bury(float height, float u) { return height * (0.20f + 0.13f * std::clamp(u, 0.0f, 1.0f)); }
// A formation's size beside a road, from what its kind had: the tall ones stand a little less tall.
inline float lane_size(float was) { return was * 0.85f; }
// A layered formation's tilt from the region's dip (was up to 45 degrees: slabs standing on edge).
inline float formation_tilt(float dip, float h) { return std::min(dip, kMaxTilt) * (0.85f + 0.15f * std::clamp(h, 0.0f, 1.0f)); }

}  // namespace rockrule
