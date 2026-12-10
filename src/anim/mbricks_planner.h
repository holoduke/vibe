#pragma once
// THE MOTIONBRICKS PLANNER (2026-12-10, agent "mbricks"; docs/animation/motionbricks.md "In the game").
// Drives one character (the player's own body) with NVIDIA's MotionBricks model. The model is an in-between: from the
// last 4 poses and 1..4 target poses it writes 0.6 - 1.9 s of motion. The planner keeps a buffer of that motion ahead
// of the clock and asks again when the buffer runs low or the player's wish changes; the frame thread only SAMPLES the
// buffer (microseconds). The calls run on the planner's own worker thread at normal priority (the frame thread, the
// job workers and the physics run above it), with GGML's own few threads under it. Nothing ever waits on the model:
// when the buffer has nothing for "now" (start, a slow call, the model missing or failed), the weight goes to 0 and
// the motion matcher (which keeps running under it) has the body; every switch either way is a blend.
//   Targets: the repo's own way (its "styles": poses from clips placed ahead): windows of 4 frames cut from OUR cooked
//   clips (the motion database's locomotion and crouch, the seated clips), the one whose pace and direction is nearest
//   the wish, placed where the player will be ~0.8 s on, facing the way the body faces. A seat (PlayerSeat) is a
//   seated window placed on it. Nothing of NVIDIA's sample clips is used.
// The model is loaded on first need (not at start-up), on the worker, followed by one warm-up call; until then the
// matcher has the body.

#include "anim/mbricks_hook.h"
#include "anim/mbricks_table.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace vibe::anim { struct AnimationSet; }

namespace vibe::anim::mbricks {

struct Seat {                    // the player's seat as a target (the engine's PlayerSeat; kind 0 chair, 1 bar stool, 2 sunbed, 3 towel)
    bool active = false, leaving = false;
    int kind = 0;
    glm::vec3 pos{0.0f};         // world: the seat's point
    float yaw = 0.0f;            // the way the sitter faces (game yaw)
};

struct PlannerInput {
    float dt = 0.0f;
    glm::mat4 world_from_model{1.0f};    // the body's frame (rigid + uniform scale), as the animator's model is drawn
    glm::vec3 feet{0.0f};                // world: the model's origin on the ground
    float facing_yaw = 0.0f;             // game yaw: forward = (sin, 0, -cos)
    glm::vec3 velocity{0.0f}, desired_velocity{0.0f};
    float crouch = 0.0f;
    bool allowed = false;                // on foot, on the ground, the model's body (else: the matcher)
    bool teleported = false;
    Seat seat;
};

struct PlannerStats {
    enum State { Off, Loading, Ready, Failed };
    State state = Off;
    std::string why;                     // (Failed: what)
    float weight = 0.0f;                 // the override's weight this frame
    float margin = 0.0f;                 // seconds of motion buffered past "now" (< 0: dry)
    int   calls = 0, late = 0;           // generations done; times the buffer ran dry while wanted
    int   handovers = 0;                 // sharp changes of the wish handed to the matcher for a moment
    float last_ms = 0.0f, mean_ms = 0.0f, max_ms = 0.0f;   // worker: time of a call
    float load_ms = 0.0f, warm_ms = 0.0f;
    float tick_us = 0.0f;                // frame thread: this tick
    size_t windows = 0, windows_crouch = 0;   // target windows cut from the clips (of them crouched)
};

class Planner {
public:
    using GenerateFn = std::function<bool(std::span<const Transform> ctx, std::span<const Transform> tgt, uint32_t token_mask,
                                          std::vector<Transform>& out, std::vector<glm::vec4>& contacts)>;
    // The game: the model from `model_dir` on the worker, `threads` for GGML.
    Planner(const AnimationSet& set, std::string model_dir, unsigned threads);
    // Tests: a stand-in generator; synchronous = no worker (the call is made inside tick()).
    Planner(const AnimationSet& set, GenerateFn gen, bool synchronous);
    ~Planner();
    Planner(const Planner&) = delete;
    Planner& operator=(const Planner&) = delete;

    // Every frame. `shown_model`: the animator's model matrices of the last frame (the pose a cold start begins from).
    // Returns the override for this frame's animator input (nullptr: the matcher alone).
    const BaseOverride* tick(const PlannerInput& in, std::span<const glm::mat4> shown_model);
    const PlannerStats& stats() const { return stats_; }

    static unsigned default_threads();   // min(4, cores / 4), at least 1; VIBE_MBRICKS_THREADS=<n>

private:
    struct Frame { std::array<Transform, kJoints> l; glm::vec4 c{0.0f}; };
    struct Window { std::array<std::array<Transform, kJoints>, 4> f; glm::vec2 v{0.0f}; float yaw = 0.0f; bool crouch = false, idle = false; int seat = -1; };
    struct Job { std::vector<Transform> ctx, tgt; double t_start = 0.0; int seq = 0; uint32_t tokens = 0x7FFu; };   // (tokens: the lengths allowed, bit k = 6 + k tokens of 4 frames)
    struct Result { std::vector<Transform> out; std::vector<glm::vec4> con; double t_start = 0.0; bool ok = false; float ms = 0.0f; int seq = 0; };

    bool prepare(std::string* why);                 // (worker) table, windows
    void worker_main();
    bool run_job(const Job& j, Result& r);
    void start();
    void splice(const Result& r);
    bool sample(double t, std::array<Transform, kJoints>& out, glm::vec4& con) const;
    const Window* pick(glm::vec2 v_local, bool crouch, int seat) const;
    void place(const Window& w, glm::vec3 at, float yaw, float ground, std::vector<Transform>& tgt) const;
    void request(const PlannerInput& in, std::span<const glm::mat4> shown_model);

    const AnimationSet& set_;
    std::string dir_;
    unsigned threads_ = 1;
    GenerateFn gen_;
    bool sync_ = false;

    Table table_;
    std::vector<Window> windows_;
    std::vector<int> canon_parents_;

    // worker
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool quit_ = false, have_job_ = false, have_result_ = false;
    Job job_;
    Result result_;
    std::atomic<int> state_{0};                     // PlannerStats::State
    std::string why_;
    float load_ms_ = 0.0f, warm_ms_ = 0.0f;

    // frame thread
    bool started_ = false, in_flight_ = false;
    int seq_ = 0;
    double now_ = 0.0, t0_ = 0.0;                   // the clock; time of buffer frame 0
    std::vector<Frame> buf_;
    glm::vec3 origin_{0.0f};                        // planner world = world - origin_
    bool have_origin_ = false;
    double last_req_ = -1e9;
    glm::vec2 last_v_{0.0f};
    float last_yaw_ = 0.0f;
    bool last_crouch_ = false, last_seat_ = false, last_leave_ = false;
    float w_ = 0.0f;
    bool hold_ = false;                             // a sharp change: the matcher has the body until ...
    int hold_seq_ = 0;                              // ... a call made after it ...
    double hold_from_ = -1e9;                       // ... starts (its first frame's time)
    std::vector<Transform> out_local_;
    std::vector<uint8_t> out_mapped_;
    BaseOverride out_;
    PlannerStats stats_;
    double sum_ms_ = 0.0;
    float slow_ms_ = 0.0f;                          // the calls lately, the slow ones weighed most (ms)
    // how far ahead of now a call continues the buffer: 1.5 x the calls lately + a frame, 0.12 - 0.6 s
    double lead() const { return std::clamp(1.5 * double(slow_ms_) / 1000.0 + 1.0 / 30.0, 0.12, 0.6); }
};

}  // namespace vibe::anim::mbricks
