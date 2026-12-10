// The MotionBricks model through motion-bricks.cpp's C API (anim/mbricks_model.h).
#include "anim/mbricks_model.h"

#include <motionbricks/inference.h>
#include <motionbricks/motionbricks.h>

#include <filesystem>

namespace vibe::anim::mbricks {

struct Model::Impl {
    mb_model* model = nullptr;
    mb_inference_request* req = nullptr;
    char err[1024] = {};
    std::vector<float> buf;
    ~Impl() {
        if (req) mb_inference_request_free(req);
        if (model) mb_model_free(model);
    }
    bool fail(std::string* why, const char* what) {
        if (why) *why = std::string(what) + ": " + err;
        return false;
    }
};

Model::Model() : impl_(std::make_unique<Impl>()) {}
Model::~Model() = default;
bool Model::loaded() const { return impl_->model && impl_->req; }

bool Model::files_present(const std::string& dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const char* f : { "pose.gguf", "root.gguf", "vq-decoder.gguf", "support.gguf" })
        if (!fs::is_regular_file(fs::path(dir) / f, ec)) return false;
    return true;
}

bool Model::load(const std::string& dir, unsigned threads, std::string* why) {
    Impl& m = *impl_;
    mb_runtime_options* o = nullptr;
    if (mb_runtime_options_create(&o, m.err, sizeof m.err) != MB_OK) return m.fail(why, "options");
    bool ok = mb_runtime_options_set_model_kind(o, MB_MODEL_SOMA, m.err, sizeof m.err) == MB_OK &&
              mb_runtime_options_set_device(o, MB_DEVICE_CPU, m.err, sizeof m.err) == MB_OK &&
              (threads == 0 || mb_runtime_options_set_threads(o, threads, m.err, sizeof m.err) == MB_OK) &&
              mb_model_load(dir.c_str(), o, &m.model, m.err, sizeof m.err) == MB_OK &&
              mb_inference_request_create(&m.req, m.err, sizeof m.err) == MB_OK;
    mb_runtime_options_free(o);
    return ok ? true : m.fail(why, "load");
}

static void put(std::vector<float>& b, const Transform& t) {
    b.insert(b.end(), { t.t.x, t.t.y, t.t.z, t.r.x, t.r.y, t.r.z, t.r.w });
}

bool Model::set_skeleton(const Table& t, std::string* why) {
    Impl& m = *impl_;
    int32_t parents[kJoints];
    uint32_t map[kJoints];
    std::vector<float> ref;
    for (int i = 0; i < kJoints; ++i) { parents[i] = kParents[i]; map[i] = uint32_t(i); put(ref, t.reference[size_t(i)]); }
    if (mb_inference_request_set_skeleton(m.req, kJoints, parents, ref.data(), ref.size(), map, kJoints,
                                          uint32_t(kRightLeg), uint32_t(kLeftLeg), m.err, sizeof m.err) != MB_OK)
        return m.fail(why, "skeleton");
    return true;
}

bool Model::generate(std::span<const Transform> ctx, std::span<const Transform> tgt, uint32_t token_mask,
                     std::vector<Transform>& out, std::vector<glm::vec4>& contacts, std::string* why) {
    Impl& m = *impl_;
    if (!loaded()) { if (why) *why = "not loaded"; return false; }
    m.buf.clear();
    for (const Transform& t : ctx) put(m.buf, t);
    if (mb_inference_request_set_boundary_transforms(m.req, 0, m.buf.data(), m.buf.size(), m.err, sizeof m.err) != MB_OK)
        return m.fail(why, "context");
    m.buf.clear();
    for (const Transform& t : tgt) put(m.buf, t);
    if (mb_inference_request_set_boundary_transforms(m.req, 1, m.buf.data(), m.buf.size(), m.err, sizeof m.err) != MB_OK)
        return m.fail(why, "target");
    uint32_t mask[11];
    for (int k = 0; k < 11; ++k) mask[k] = (token_mask >> k) & 1u;
    if ((token_mask & 0x7FFu) == 0u) for (uint32_t& v : mask) v = 1u;
    if (mb_inference_request_set_mask(m.req, MB_INFERENCE_DURATIONS, mask, 11, m.err, sizeof m.err) != MB_OK) return m.fail(why, "durations");
    mb_motion* mo = nullptr;
    if (mb_model_infer(m.model, m.req, &mo, m.err, sizeof m.err) != MB_OK) return m.fail(why, "infer");
    uint64_t n = 0;
    bool ok = mb_motion_copy_field(mo, MB_MOTION_LOCAL_TRANSFORMS, nullptr, 0, &n, m.err, sizeof m.err) == MB_OK;
    m.buf.resize(size_t(n));
    ok = ok && mb_motion_copy_field(mo, MB_MOTION_LOCAL_TRANSFORMS, m.buf.data(), n, &n, m.err, sizeof m.err) == MB_OK;
    const size_t frames = size_t(n) / (7 * kJoints);
    out.resize(frames * kJoints);
    for (size_t k = 0; k < frames * kJoints; ++k) {
        const float* p = &m.buf[k * 7];
        out[k] = Transform{ glm::vec3(p[0], p[1], p[2]), glm::normalize(glm::quat(p[6], p[3], p[4], p[5])) };
    }
    uint64_t nc = 0;
    ok = ok && mb_motion_copy_field(mo, MB_MOTION_CONTACTS, nullptr, 0, &nc, m.err, sizeof m.err) == MB_OK;
    std::vector<float> c(static_cast<size_t>(nc));
    ok = ok && mb_motion_copy_field(mo, MB_MOTION_CONTACTS, c.data(), nc, &nc, m.err, sizeof m.err) == MB_OK;
    contacts.assign(frames, glm::vec4(0.0f));
    for (size_t f = 0; f < frames && f * 4 + 3 < c.size(); ++f) contacts[f] = glm::vec4(c[f * 4], c[f * 4 + 1], c[f * 4 + 2], c[f * 4 + 3]);
    mb_motion_free(mo);
    return ok && frames >= 2 ? true : m.fail(why, "output");
}

}  // namespace vibe::anim::mbricks
