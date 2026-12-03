#pragma once
// An uncompressed clip on the character's own skeleton (offline only): what the importers
// produce and what the cook step turns into runtime clips and motion-database frames.
#include "anim/skeleton_def.h"

namespace vibe::anim::offline {

struct RawClip {
    ClipInfo               info;
    int                    frames = 0;
    int                    joints = 0;
    std::vector<Transform> local;          // frames x joints; joint 0 (the root) carries the clip's travel
    std::vector<uint8_t>   contact;        // frames x 2: left, right foot on the ground (filled by label_contacts)

    Transform&       at(int f, int j) { return local[size_t(f) * size_t(joints) + size_t(j)]; }
    const Transform& at(int f, int j) const { return local[size_t(f) * size_t(joints) + size_t(j)]; }
    float            time_of(int f) const { return float(f) / info.sample_rate; }
};

// Model-space joint rotations and positions of one frame, the root's travel included
// ("clip space": where the performer was in the capture volume, re-based to start at the origin).
void clip_fk(const SkeletonDef& s, const RawClip& c, int frame, std::vector<glm::quat>& rot, std::vector<glm::vec3>& pos);

// Foot contacts from the motion itself: a foot is down while its ankle is near its rest
// height and nearly still. Short flickers are removed.
struct ContactParams {
    float max_speed = 0.32f;      // m/s
    float max_height = 0.065f;    // metres above the ankle's rest height
    float smooth_sigma = 1.2f;    // frames
};
void label_contacts(const SkeletonDef& s, RawClip& c, const ContactParams& p = {});

// FOOT CONTACTS, THE STRICT RULE (2026-12-01, every cooked clip): from the foot's own motion -
// the ankle's height above the clip's ground (that foot's 3rd-percentile height over the clip) and
// its horizontal speed. A foot becomes planted after `enter_frames` frames below `max_height` and
// `max_speed`, and stays planted until it rises above `exit_height` or moves faster than
// `exit_speed` for two frames (hysteresis); plants shorter than `enter_frames` are dropped.
// What the runtime locks and what the bench calls "planted" are then feet that really stand.
struct StrictContactParams {
    float max_height = 0.04f, max_speed = 0.45f;      // to plant (0.30 lost one foot of some CMU runs entirely: their stance ankles creep at 0.3 - 0.4) (metres over the clip's ground, m/s)
    float exit_height = 0.07f, exit_speed = 0.60f;    // to lift
    int   enter_frames = 3;
};
void relabel_contacts_strict(const SkeletonDef& s, RawClip& c, const StrictContactParams& p = {});

// FOOT-SKATE CLEANUP (2026-12-01; the generated takes): stances are found with a looser rule (low,
// and slow against the body's own pace: under max(min_speed, body_share x the root's speed)),
// each stance's foot is pinned to one place on the ground (where it was slowest; never under the
// clip's ground) with a two-frame blend in and out, and the leg is solved to it by a two-bone fit
// that keeps the knee's bend plane and the foot's orientation (bone lengths unchanged). Returns the
// number of stances pinned.
struct SkateCleanupParams {
    float max_height = 0.07f;      // metres over the clip's ground
    float min_speed = 0.6f;        // m/s: a stance's foot is slower than this ...
    float body_share = 0.35f;      // ... or than this share of the body's speed
    int   min_frames = 3;
    int   blend_frames = 2;
};
int clean_foot_skate(const SkeletonDef& s, RawClip& c, const SkateCleanupParams& p = {});

// STRIDE STRETCH (2026-12-03): a take made faster without playing it faster - the root's travel is scaled by
// `scale` about where the clip starts and each ankle's path is shifted with it from stance to stance (a
// planted foot stays planted, each step is `scale` times as long, the cadence is the take's), the hips are lowered so that a
// foot is within `max_reach` of the leg in `drop_share` of the frames (one height for the whole take, at most `max_drop`), and
// both legs are solved to the new paths (the two-bone fit of clean_foot_skate). For the aimed sidestep:
// no capture or generated take sidesteps at 1.6 - 2 m/s without a flight. Returns how far the hips went down at most, mm.
struct StrideStretchParams {
    float max_reach = 0.97f;
    float drop_share = 0.9f;
    float max_drop = 0.15f;        // metres
};
int stretch_stride(const SkeletonDef& s, RawClip& c, float scale, const StrideStretchParams& p = {});

// SIDEWAYS GALLOPS (2026-12-02). 100STYLE's sideways runs - and the sideways stretches of its transition
// takes - are a gallop: the feet brought together and both off the ground each stride, the hips 12 - 13 cm
// up and down. Nothing a soldier strafing with a rifle does; the motion matcher found them for an aimed
// strafe. gallop_free_spans: the parts of a clip to keep - every flight (both feet off the ground for
// `min_flight` frames or more, contacts as labelled) made while the root goes mostly sideways (its
// sideways speed in its own frame over `min_side_speed` and over its forward speed) is cut out with
// `margin` seconds round it; the pieces left shorter than `min_keep` seconds are dropped. One span
// [0, frames) = no gallop. sub_clip: frames [first, end) of a clip, its travel starting at the origin.
struct GallopParams {
    float min_side_speed = 0.6f;    // m/s
    int   min_flight = 2;           // frames
    float margin = 0.35f;           // seconds
    float min_keep = 1.0f;          // seconds
};
std::vector<std::pair<int, int>> gallop_free_spans(const SkeletonDef& s, const RawClip& c, const GallopParams& p = {});
RawClip sub_clip(const RawClip& c, int first, int end);

struct ClipReport {
    bool        ok = true;
    std::string errors;           // what makes the clip unusable
    std::string warnings;
    float       mean_speed = 0.0f, max_speed = 0.0f;       // of the root, m/s
    float       contact_left = 0.0f, contact_right = 0.0f; // share of frames
    float       max_limb_error = 0.0f;                     // metres a bone's length is off its rest length
    float       lowest_ankle = 0.0f;                       // metres relative to the ankle's rest height
};
// Checks a clip against the rig: joint count, finite unit quaternions, bone lengths, root
// speed within `max_root_speed`, feet not under the ground, frame rate, boundaries.
ClipReport validate_clip(const SkeletonDef& s, const RawClip& c, float max_root_speed = 14.0f);

}  // namespace vibe::anim::offline
