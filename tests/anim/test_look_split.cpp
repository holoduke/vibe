// The held look (anim/look_split.h, CharacterAnimator::hold_look): how a turn of the head that a scene asks for is
// shared out over the eyes, the neck, the head and the trunk. The pure rule first; then the real asset on a seat,
// skipped when it is not there.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "anim/character_animator.h"
#include "anim/look_split.h"

#include <algorithm>
#include <cmath>
#include <string>

using namespace vibe;
using namespace vibe::anim;
using Catch::Matchers::WithinAbs;

TEST_CASE("look split: the parts add up to the turn asked, none past its limit, none jumps or shrinks", "[anim][look]") {
    using namespace look;
    LookSplit last;
    const float step = 0.002f;
    for (float y = 0.0f; y <= kYawMax + 1e-4f; y += step) {
        const LookSplit s = look_split(y, 0.0f);
        INFO("yaw " << glm::degrees(y));
        CHECK_THAT(s.eyes + s.body(), WithinAbs(y, 1e-4));                          // all of it, shared out
        CHECK(s.eyes <= kEyeMax + 1e-5f);
        CHECK(s.chest() <= kChestMax + 1e-5f);
        CHECK(glm::degrees(s.chest()) < 20.5f);
        CHECK(s.neck + s.head <= kHeadNeckMax + 1e-5f);
        CHECK(s.neck <= kNeckShare * kHeadNeckMax + 1e-5f);
        for (float LookSplit::* m : { &LookSplit::eyes, &LookSplit::spine, &LookSplit::spine1, &LookSplit::spine2, &LookSplit::neck, &LookSplit::head }) {
            CHECK(s.*m >= last.*m - 1e-6f);                                         // a wider look never takes a joint back
            CHECK(s.*m - last.*m <= step + 1e-5f);                                  // ... and no part jumps
        }
        CHECK(s.spine <= s.spine1 + 1e-6f);                                         // the trunk winds up from the waist
        CHECK(s.spine1 <= s.spine2 + 1e-6f);
        last = s;
    }
    // (asked for more than a seated person turns: what kYawMax gives)
    CHECK_THAT(look_split(2.5f, 0.0f).body(), WithinAbs(look_split(kYawMax, 0.0f).body(), 1e-6));
}

TEST_CASE("look split: a small look is what it was, a wide one is eyes first and the trunk with it - no owl's neck", "[anim][look]") {
    using namespace look;
    // up to 20 degrees: the first version's shares (eyes 0.12; of the rest the chest 0.12 on Spine1 / Spine2, neck 0.40, head 0.60)
    for (float y : { 0.05f, 0.15f, 0.25f, 0.35f }) {
        const LookSplit s = look_split(y, 0.0f);
        const float b = 0.88f * y, c = 0.12f * b;
        CHECK_THAT(s.eyes, WithinAbs(0.12f * y, 1e-5));
        CHECK_THAT(s.spine, WithinAbs(0.0f, 1e-6));
        CHECK_THAT(s.spine1, WithinAbs(0.35f * c, 1e-5));
        CHECK_THAT(s.spine2, WithinAbs(0.65f * c, 1e-5));
        CHECK_THAT(s.neck, WithinAbs(0.40f * (b - c), 1e-5));
        CHECK_THAT(s.head, WithinAbs(0.60f * (b - c), 1e-5));
    }
    // 60 degrees (Ritler at the bus's window): the eyes 15 - 20, neck and head together under 35, the trunk over 10
    const LookSplit w = look_split(glm::radians(60.0f), glm::radians(-10.0f));
    CHECK(glm::degrees(w.eyes) > 15.0f);
    CHECK(glm::degrees(w.eyes) < 20.0f);
    CHECK(glm::degrees(w.neck + w.head) < 35.0f);
    CHECK(glm::degrees(w.chest()) > 10.0f);
    CHECK(glm::degrees(w.neck) < 15.0f);
    // to the left as to the right
    const LookSplit l = look_split(glm::radians(-60.0f), glm::radians(-10.0f));
    CHECK_THAT(l.eyes, WithinAbs(-w.eyes, 1e-6));
    CHECK_THAT(l.body(), WithinAbs(-w.body(), 1e-6));
    CHECK_THAT(l.body_p(), WithinAbs(w.body_p(), 1e-6));
    // up and down: all of it shared out, within what may be asked
    CHECK_THAT(w.eyes_p + w.body_p(), WithinAbs(glm::radians(-10.0f), 1e-5));
    CHECK_THAT(look_split(0.0f, -2.0f).eyes_p + look_split(0.0f, -2.0f).body_p(), WithinAbs(-kPitchDown, 1e-5));
    CHECK_THAT(look_split(0.0f, 2.0f).eyes_p + look_split(0.0f, 2.0f).body_p(), WithinAbs(kPitchUp, 1e-5));
}

namespace {
float flat_yaw(const CharacterAnimator& a, int joint) {      // which way a joint faces, flat: 0 ahead (-Z), + to the right
    const glm::vec3 f = glm::mat3(a.model()[size_t(joint)]) * glm::vec3(0.0f, 0.0f, -1.0f);
    return std::atan2(f.x, -f.z);
}
}  // namespace

TEST_CASE("real asset: seated, a held look of 60 degrees turns the trunk and the shoulders too, the neck within its reach, the head level", "[anim][animator][asset][look]") {
    AnimationSet set;
    std::string why;
    if (!set.load((std::string(VIBE_SOURCE_DIR) + "/assets/character/soldier.qanim").c_str(), &why)) { WARN("assets/character/soldier.qanim not loaded (" << why << "): skipped"); return; }
    const ClipId sit = set.runtime->find_clip("sit_idle");
    if (sit < 0) { WARN("no sit_idle clip: skipped"); return; }
    const Rig& rig = set.runtime->rig();
    const int hips = rig[Role::Hips], s2 = rig[Role::Spine2], neck = rig[Role::Neck], head = rig[Role::Head];
    const int shl = rig[Role::LeftArm], shr = rig[Role::RightArm];
    const float dt = 1.0f / 60.0f;
    const glm::vec3 seat_hips = set.runtime->skeleton().rest_pos[size_t(hips)] + glm::vec3(0.0f, -0.45f, 0.0f);
    auto seated = [&](float yaw_deg, float pitch_deg, CharacterAnimator& a, float* fastest = nullptr) {
        float prev = 0.0f;
        for (int i = 0; i < 360; ++i) {
            CharacterAnimationInput in;
            in.dt = dt; in.held = HeldItem::None; in.aiming = false; in.variation = 3u * 7919u; in.individuality = 0.0f;
            in.action_clip = sit; in.action_time = 0.5f;                      // (one moment of the clip: what moves is the look)
            in.action_warp = true; in.action_warp_full = true; in.action_hips = seat_hips;
            if (i >= 60 && yaw_deg != 0.0f) { in.head_look_w = 1.0f; in.head_look_yaw = glm::radians(yaw_deg); in.head_look_pitch = glm::radians(pitch_deg); }
            a.update(in);
            const float hy = flat_yaw(a, head);
            if (fastest && i > 0) *fastest = std::max(*fastest, std::abs(wrap_angle(hy - prev)) / dt);
            prev = hy;
        }
    };
    CharacterAnimator base(set), turned(set), small(set);
    float fastest = 0.0f;
    seated(0.0f, 0.0f, base);
    seated(60.0f, -10.0f, turned, &fastest);
    seated(15.0f, 0.0f, small);
    auto d = [&](const CharacterAnimator& a, int j) { return glm::degrees(wrap_angle(flat_yaw(a, j) - flat_yaw(base, j))); };
    const float chest = d(turned, s2), nk = d(turned, neck), hd = d(turned, head), eyes = glm::degrees(turned.eyes().x);
    // the line through the shoulders, seen from above
    auto girdle = [&](const CharacterAnimator& a) { const glm::vec3 v = glm::vec3(a.model()[size_t(shr)][3]) - glm::vec3(a.model()[size_t(shl)][3]); return std::atan2(-v.z, v.x); };
    const float shoulders = glm::degrees(wrap_angle(girdle(base) - girdle(turned)));
    // the head's roll: how far its side-to-side axis is off the level, against the same without the look
    auto roll = [&](const CharacterAnimator& a) { return glm::degrees(std::asin(std::clamp((glm::mat3(a.model()[size_t(head)]) * glm::vec3(1.0f, 0.0f, 0.0f)).y, -1.0f, 1.0f))); };
    INFO("60 degrees: chest " << chest << ", neck " << nk << ", head " << hd << " (head on chest " << hd - chest << "), eyes " << eyes
         << ", shoulders " << shoulders << ", head roll " << roll(turned) - roll(base) << ", fastest " << fastest << " rad/s");
    CHECK(chest > 10.0f);                     // the trunk comes round ...
    CHECK(chest < 21.0f);
    CHECK(shoulders > 8.0f);                  // ... and the shoulders with it
    CHECK(hd - chest < 36.0f);                // neck and head together: within a neck's comfortable reach
    CHECK(nk - chest < 15.0f);
    CHECK(eyes > 12.0f);                      // the eyes do their part
    // and the look is where it was asked, from the body's forward (the clip's own turn of the head is not added to it)
    CHECK_THAT(glm::degrees(flat_yaw(turned, head)) + eyes, WithinAbs(60.0f, 2.0f));
    CHECK(std::abs(roll(turned) - roll(base)) < 2.0f);   // looking down a little turned to a side is not a tilt of the head
    CHECK(fastest < 4.0f);                    // at a head's pace
    // the neck's lean to a side (the seat's clip has one under a level head): upright under the wide look, left alone under a small one
    auto lean = [&](const CharacterAnimator& a) { return glm::degrees(std::asin(std::clamp((glm::mat3(a.model()[size_t(neck)]) * glm::vec3(0.0f, 1.0f, 0.0f)).x, -1.0f, 1.0f))); };
    INFO("the neck's lean to a side: " << lean(base) << " without a look, " << lean(turned) << " at 60 degrees, " << lean(small) << " at 15");
    CHECK(std::abs(lean(turned)) < 2.0f);
    CHECK_THAT(lean(small), WithinAbs(lean(base), 0.5f));
    // a small look: as it was (eyes 0.12; the chest hardly)
    INFO("15 degrees: chest " << d(small, s2) << ", head " << d(small, head) << ", eyes " << glm::degrees(small.eyes().x));
    CHECK_THAT(glm::degrees(flat_yaw(small, head)), WithinAbs(15.0f * 0.88f, 1.0f));
    CHECK_THAT(d(small, s2), WithinAbs(15.0f * 0.88f * 0.12f, 0.6f));
}
