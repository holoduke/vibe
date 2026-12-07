// A PLACE'S FAR STAND-IN, MADE BY THE PIPELINE: far_model.h says what and why.
#include "engine/far_model.h"

#include "engine/mesh_lod.h"

#include <glm/glm.hpp>

#include <map>
#include <tuple>

namespace vibe::far_model {

std::vector<game::LevelMesh> build(const std::vector<game::LevelMesh>& parts, float max_error, float min_size, Stats* stats) {
    // (the material's identity: what make_mesh_part reads of a LevelMesh besides its arrays)
    using Key = std::tuple<int, int, float, float, float, float, float, float, float, float, float, bool, bool, bool, float>;
    std::map<Key, game::LevelMesh> merged;
    Stats st;
    for (const game::LevelMesh& m : parts) {
        if (m.verts.empty() || m.idx.size() < 3) continue;
        ++st.groups_in; st.tris_in += m.idx.size() / 3;
        if (m.show_m > 0.0f || m.sway || m.tex_albedo == -3 || m.card_index_start != 0xFFFFFFFFu) continue;
        const glm::vec3 d = m.bmax - m.bmin;
        if (glm::length(d) < min_size) continue;
        const MeshLods L = build_mesh_lods_cached(reinterpret_cast<const Vertex*>(m.verts.data()), m.verts.size(), m.idx.data(), m.idx.size());
        int lvl = -1;
        for (int k = 0; k < L.levels; ++k) if (L.count[k] >= 3 && L.error[k] <= max_error) lvl = k;
        const uint32_t* idx = lvl < 0 ? m.idx.data() : L.indices.data() + L.first[lvl];
        const size_t n = lvl < 0 ? m.idx.size() : size_t(L.count[lvl]);
        const Key key{ m.tex_albedo, m.tex_normal, m.tint.x, m.tint.y, m.tint.z, m.fallback.x, m.fallback.y, m.fallback.z,
                       m.emissive.x, m.emissive.y, m.emissive.z, m.full_emissive, m.lit_by_day, m.triplanar, m.uv_scale };
        auto it = merged.find(key);
        if (it == merged.end()) {
            game::LevelMesh shell = m;
            shell.verts.clear(); shell.idx.clear();
            shell.bmin = glm::vec3(1e9f); shell.bmax = glm::vec3(-1e9f);
            shell.relief = 0.0f; shell.ssdm = 0.0f; shell.show_m = 0.0f;
            it = merged.emplace(key, std::move(shell)).first;
        }
        game::LevelMesh& out = it->second;
        std::vector<uint32_t> remap(m.verts.size(), 0xFFFFFFFFu);
        for (size_t i = 0; i < n; ++i) {
            uint32_t& r = remap[idx[i]];
            if (r == 0xFFFFFFFFu) { r = uint32_t(out.verts.size()); out.verts.push_back(m.verts[idx[i]]); }
            out.idx.push_back(r);
        }
        out.bmin = (glm::min)(out.bmin, m.bmin); out.bmax = (glm::max)(out.bmax, m.bmax);
        ++st.groups_kept; st.tris_out += n / 3;
    }
    std::vector<game::LevelMesh> v;
    v.reserve(merged.size());
    for (auto& kv : merged) v.push_back(std::move(kv.second));
    if (stats) *stats = st;
    return v;
}

}  // namespace vibe::far_model
