#pragma once
// THE MOTIONBRICKS MODEL (2026-12-10, agent "mbricks"): NVIDIA's released SOMA weights (assets/mbricks/, GGUF
// converted from the Hugging Face checkpoint - tools/anim/mbricks_weights.sh) run by motion-bricks.cpp's C API on the
// CPU. One call: 4 context poses + 1..4 target poses of the request skeleton (anim/mbricks_table.h) -> the motion
// between them, 30 frames a second (18..58 frames, endpoint-corrected: frame 0 is the last context pose, the last
// frame the first target), with the feet's contacts. Not thread-safe: one owner thread (the planner's worker).

#include "anim/mbricks_table.h"

#include <glm/glm.hpp>

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace vibe::anim::mbricks {

class Model {
public:
    Model();
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    // dir: the bundle (pose.gguf, root.gguf, vq-decoder.gguf, support.gguf, manifest.json). threads: GGML's.
    bool load(const std::string& dir, unsigned threads, std::string* why);
    bool set_skeleton(const Table& t, std::string* why);
    bool loaded() const;
    // ctx: 4 x kJoints locals; tgt: n x kJoints (n = 1..4). out: frames x kJoints locals; contacts: per frame
    // (left heel, left toe, right heel, right toe), 0..1.
    bool generate(std::span<const Transform> ctx, std::span<const Transform> tgt, uint32_t token_mask,
                  std::vector<Transform>& out, std::vector<glm::vec4>& contacts, std::string* why);

    static bool files_present(const std::string& dir);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace vibe::anim::mbricks
