#pragma once
// LOOPS FROM GENERATED TAKES (2026-12-07; the beach bar's dancers and its talking groups - offline only).
//
// A text-to-motion take is ten seconds of somebody dancing (or talking) that begins from standing and
// never comes back to where it began. make_loop cuts the stretch of it that comes back to itself best and
// closes what is left of the seam:
//
//   THE LOOP    the stretch of 1.6 .. 6.5 s (a dance) that comes back to itself best - the pose and its
//               velocities at the start and the end, the root's drift and turn - a longer one preferred a
//               little; the take's first `skip_s` (getting going) is never used.
//   THE BEAT    (dances) how many beats that loop holds: 2, 4, 8 or 16 - the count whose tempo lies in
//               min_bpm .. max_bpm and at whose beat the hips' bob and the limbs' speed repeat best (a prior
//               round 115 beats a minute breaks a tie). The generated dances repeat only weakly beat by beat
//               (correlations 0.1 .. 0.4); cutting whole beats of a tempo found first left seams of 20 - 45 cm.
//   THE TEMPO   the loop is resampled so that one beat is 60 / ref_bpm seconds (0.5 s at 120): the game
//               plays every dance clip at clip time = beats x 0.5 (mod its length), whatever the track's
//               tempo, so a step lands on the track's beat (engine/beach_party.h).
//   THE SEAM    what is left between the last frame and the first is spread linearly over the loop (each
//               joint's turn, the hips' place, the root's drift and turn), so the last frame IS the first.
//   THE BEAT'S PLACE  the loop is turned round so that its frame 0 is where the hips are lowest on the beat
//               (the knees give on the beat).
//   THE FLOOR   the feet are put on the floor (the lower foot's 5th-percentile height at the ankle's rest
//               height), stances are pinned and the legs solved (clean_foot_skate), the facing is the loop's
//               mean (a spin's: its first frame's), and the root starts at the origin.
//
// Without a beat (`beat` false: the talkers) the loop is 3 .. 7 s of the take at its own pace.
// Everything measured is in the report (the cook prints it): docs/animation/actions.md "Dancing".
#include "anim/offline/raw_clip.h"

#include <string>
#include <vector>

namespace vibe::anim::offline {

struct LoopParams {
    bool  beat = true;
    float min_bpm = 70.0f, max_bpm = 150.0f;
    float prior_bpm = 115.0f;      // (the tempo prior's middle; half an octave either side costs little)
    float skip_s = 0.8f;
    float ref_bpm = 120.0f;
    float beat_min_s = 1.6f, beat_max_s = 6.5f;      // (a dance: the loop's length)
    float min_s = 3.0f, max_s = 7.0f;      // (no beat: the loop's length)
    bool  clean_feet = true;
};

struct LoopReport {
    float bpm = 0.0f;              // the take's own tempo (beat: the loop plays at ref_bpm)
    float beat_strength = 0.0f;    // the autocorrelation's peak, 0 .. 1
    int   beats = 0;
    float first_s = 0.0f, length_s = 0.0f;     // where in the take, how long (the take's seconds)
    float seam_cm = 0.0f;          // the largest joint jump at the seam before it was closed (body frame, cm)
    float lean_deg = 0.0f;         // the trunk's mean lean forward (hips -> neck against the vertical, + forward)
    float bob_cm = 0.0f;           // the hips' bob on the beat (peak to peak of the beat's fundamental)
    float slide_cms = 0.0f;        // a planted ankle's mean horizontal speed after the cleanup, cm/s
    float wander_cm = 0.0f;        // how far the root goes from its middle
    float floor_cm = 0.0f;         // how far the feet were moved to the floor
    int   pinned = 0;
};

// The trunk's mean lean forward over a clip, degrees (+ forward, the body's own frame).
float trunk_lean_deg(const SkeletonDef& s, const RawClip& c);

bool make_loop(const SkeletonDef& s, const RawClip& in, const LoopParams& p, RawClip& out, LoopReport& rep, std::string* why = nullptr);

}  // namespace vibe::anim::offline
