#include "engine/garden.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace vibe::garden {

namespace {

constexpr float kPi = 3.14159265f;

// A number 0..1 from a place and a salt (the same plant at the same place every time).
float hash01(float x, float z, uint32_t salt) {
    uint32_t h = uint32_t(int32_t(std::floor(x * 37.0f))) * 73856093u ^ uint32_t(int32_t(std::floor(z * 37.0f))) * 19349663u ^ salt * 83492791u;
    h ^= h >> 13; h *= 1274126177u; h ^= h >> 16;
    return float(h & 0xFFFFFFu) / 16777216.0f;
}

Spot make(int kind, float x, float y, float z, float h, bool indoor, uint32_t salt) {
    Spot s;
    s.kind = kind;
    s.variant = hash01(x, z, salt + 11u) < 0.5f ? 0 : 1;
    s.pos = glm::vec3(x, y, z);
    s.height = h;
    s.yaw = hash01(x, z, salt + 29u) * 2.0f * kPi;
    s.indoor = indoor;
    return s;
}

}  // namespace

const char* kind_name(int k) {
    static const char* n[kKinds] = { "boxwood", "boxball", "grass", "tree", "ficus", "fiddle", "monstera", "snake", "palm" };
    return (k >= 0 && k < kKinds) ? n[k] : "?";
}
int kind_from_name(const char* s) {
    for (int k = 0; k < kKinds; ++k) if (std::strcmp(s, kind_name(k)) == 0) return k;
    return -1;
}
bool indoor_kind(int k) { return k >= Ficus; }

EzTreeOptions options(int kind, int variant, float& height) {
    EzTreeOptions o;
    const bool v = variant != 0;
    o.seed = 0x6A7Du + uint32_t(kind) * 131u + uint32_t(variant) * 7u;
    o.leaf_size_variance = 0.25f;
    switch (kind) {
        case BoxBlock:
        case BoxBall: {
            // Boxwood: a twiggy shrub (the generator's bush), clipped. Small leaves (the birch spray).
            o = ez_preset_bush();
            o.seed = 0xB0C5u + uint32_t(kind) * 17u + uint32_t(variant) * 5u;
            o.children[0] = v ? 12 : 10; o.children[1] = 5;
            o.angle[1] = 55.0f;
            o.leaf_count = 3; o.leaf_kind = 2.0f; o.leaf_size = 2.0f;
            o.clip = kind == BoxBlock ? 1 : 2;
            o.clip_shape = kind == BoxBlock ? (v ? glm::vec3(1.35f, 1.0f, 1.35f) : glm::vec3(1.15f, 1.0f, 1.15f))
                                            : glm::vec3(v ? 1.0f : 1.08f, 1.0f, v ? 1.0f : 1.08f);
            o.clip_leaf = 0.15f;
            height = kind == BoxBlock ? (v ? 0.5f : 0.55f) : (v ? 0.75f : 0.6f);
            break;
        }
        case Grass:
            // A fountain of arching straps from one clump.
            o.habit.kind = 5;
            o.clump.stalks = v ? 34 : 42; o.clump.tilt0 = 0.04f; o.clump.tilt1 = v ? 0.62f : 0.5f;
            o.clump.foot = v ? 0.08f : 0.11f; o.clump.stalk = 0.0f; o.clump.blade_tilt = 0.0f;
            o.leaf_blade = 5; o.blade_aspect = 0.05f; o.blade_droop = v ? 1.25f : 1.0f; o.blade_cup = 0.3f;
            o.leaf_size = v ? 0.75f : 0.85f;
            height = v ? 0.75f : 0.9f;
            break;
        case Tree:
            // A young birch or a young maple: one stem to the top (habit growth, eztree.h).
            o.habit.kind = v ? 1 : 2;
            o.habit.age = v ? 0.1f : 0.08f;
            o.habit.crown_w = v ? 1.05f : 0.9f;
            o.habit.density = 0.95f;
            o.habit.asym = 0.12f; o.habit.asym_az = 1.3f;
            o.leaf_kind = v ? 4.0f : 2.0f;
            o.leaf_double = true;
            o.leaf_count = 6;
            o.leaf_size = v ? 0.30f : 0.33f;
            o.leaf_size_variance = 0.35f;
            o.roots = 0.15f;
            height = v ? 3.6f : 4.2f;
            break;
        case Ficus:
            // Weeping fig: a slim stem, thin hanging twigs, small leaves.
            o.habit.kind = 2;
            o.habit.age = 0.05f;
            o.habit.crown_w = v ? 1.15f : 1.0f;
            o.habit.density = 0.75f;
            o.leaf_kind = 2.0f; o.leaf_double = true; o.leaf_count = 6;
            o.leaf_size = 0.17f; o.leaf_size_variance = 0.3f;
            height = v ? 1.5f : 1.8f;
            break;
        case Fiddle:
            // Fiddle-leaf fig: one or two upright stems with big leaves, widest toward their tip.
            o.habit.kind = 6;
            o.clump.stalks = v ? 2 : 1; o.clump.tilt0 = 0.0f; o.clump.tilt1 = 0.14f; o.clump.foot = 0.06f;
            o.clump.stalk_r = 0.016f; o.clump.leafy_from = 0.4f; o.clump.sag = 0.25f;
            o.leaf_blade = 1; o.blade_aspect = 0.68f; o.blade_widest = 0.68f; o.blade_droop = 0.3f; o.blade_cup = 0.18f;
            o.leaf_count = v ? 14 : 20; o.leaf_size = 0.40f;
            height = v ? 1.4f : 1.7f;
            break;
        case Monstera:
            o.habit.kind = 5;
            o.clump.stalks = v ? 7 : 9; o.clump.tilt0 = 0.12f; o.clump.tilt1 = 0.7f; o.clump.foot = 0.08f;
            o.clump.stalk = v ? 0.45f : 0.55f; o.clump.stalk_r = 0.009f; o.clump.sag = 0.25f; o.clump.lift = 0.15f;
            o.clump.blade_tilt = 1.0f;
            o.leaf_blade = 2; o.blade_aspect = 0.85f; o.blade_widest = 0.45f; o.blade_droop = 0.35f; o.blade_cup = 0.08f;
            o.leaf_size = 0.36f;
            height = v ? 0.8f : 0.95f;
            break;
        case Snake:
            o.habit.kind = 5;
            o.clump.stalks = v ? 7 : 9; o.clump.tilt0 = 0.02f; o.clump.tilt1 = 0.32f; o.clump.foot = 0.09f;
            o.clump.stalk = 0.0f; o.clump.blade_tilt = 0.0f;
            o.leaf_blade = 3; o.blade_aspect = 0.11f; o.blade_droop = 0.08f; o.blade_cup = 0.3f;
            o.leaf_size = 0.75f;
            height = v ? 0.65f : 0.8f;
            break;
        case Palm:
        default:
            // A house palm: a short stem, fronds on stalks arching out from its top.
            o.habit.kind = 5;
            o.clump.stalks = v ? 8 : 9; o.clump.stem = v ? 0.15f : 0.25f; o.clump.stem_r = 0.03f;
            o.clump.tilt0 = 0.12f; o.clump.tilt1 = 0.55f; o.clump.foot = 0.05f;
            o.clump.stalk = 0.5f; o.clump.stalk_r = 0.008f; o.clump.sag = 0.2f; o.clump.lift = 0.15f; o.clump.blade_tilt = 0.1f;
            o.leaf_blade = 4; o.blade_droop = 0.8f;
            o.leaf_size = 0.75f;
            height = v ? 1.5f : 1.7f;
            break;
    }
    return o;
}

void fill_pot(int kind, glm::vec3 p, float r, bool indoor, std::vector<Spot>& out) {
    const float u = hash01(p.x, p.z, 3u), u2 = hash01(p.x, p.z, 5u);
    if (kind < 0) {
        if (indoor) {
            static const int big[4] = { Ficus, Fiddle, Palm, Monstera };
            static const int mid[4] = { Fiddle, Monstera, Snake, Palm };
            static const int small[2] = { Snake, Monstera };
            kind = r >= 0.36f ? big[int(u * 3.999f)] : r >= 0.21f ? mid[int(u * 3.999f)] : small[int(u * 1.999f)];
        } else kind = u < 0.6f ? BoxBall : Grass;
    }
    float h = 1.0f;
    switch (kind) {
        case Ficus:    h = 1.55f + 0.45f * u2; break;
        case Fiddle:   h = 1.25f + 0.5f * u2; break;
        case Palm:     h = 1.35f + 0.5f * u2; break;
        case Monstera: h = (0.7f + 0.25f * u2) * glm::clamp(r / 0.3f, 0.8f, 1.2f); break;
        case Snake:    h = (0.55f + 0.3f * u2) * glm::clamp(r / 0.25f, 0.8f, 1.2f); break;
        case Grass:    h = 0.6f + 0.3f * u2; break;
        case Tree:     h = 3.2f + 1.0f * u2; break;
        default:       h = std::max(0.4f, 1.9f * r * (0.9f + 0.2f * u2)); break;      // a clipped ball as wide as the pot and a bit
    }
    Spot s = make(kind, p.x, p.y, p.z, h, indoor, 41u);
    if (kind == BoxBall || kind == BoxBlock) s.width = std::max(0.35f, 2.0f * r * 1.05f);
    out.push_back(s);
}

void fill_planter(float x0, float z0, float x1, float z1, float y, bool indoor, int style, std::vector<Spot>& out) {
    if (x1 < x0) std::swap(x0, x1);
    if (z1 < z0) std::swap(z0, z1);
    const bool along_x = (x1 - x0) >= (z1 - z0);
    const float L = along_x ? x1 - x0 : z1 - z0, S = along_x ? z1 - z0 : x1 - x0;
    const float cx = 0.5f * (x0 + x1), cz = 0.5f * (z0 + z1);
    // A point of the bed: `a` along it (0..L from its start), `b` across (-S/2..S/2 from its middle).
    auto at = [&](float a, float b) {
        return along_x ? glm::vec2(x0 + a, cz + b) : glm::vec2(cx + b, z0 + a);
    };
    auto put = [&](int kind, float a, float b, float h, float w, uint32_t salt) {
        const glm::vec2 p = at(a, b);
        Spot s = make(kind, p.x, y, p.y, h, indoor, salt);
        s.width = w;
        out.push_back(s);
    };
    const float in = std::min(0.2f, 0.25f * S);
    if (indoor) {
        // Indoors: a row of snake plants, a monstera at each end of a wider bed.
        const int n = std::max(1, int(std::lround((L - 2.0f * in) / 0.55f)));
        for (int k = 0; k < n; ++k) {
            const float a = in + (L - 2.0f * in) * (float(k) + 0.5f) / float(n);
            const bool end = n >= 3 && (k == 0 || k == n - 1) && S >= 0.5f;
            const float u = hash01(at(a, 0).x, at(a, 0).y, 7u);
            put(end ? Monstera : Snake, a, (u - 0.5f) * 0.3f * std::max(S - 2.0f * in, 0.0f),
                end ? 0.75f + 0.2f * u : 0.6f + 0.25f * u, 0.0f, 13u);
        }
        return;
    }
    if (style == 1) {                     // a hedge: clipped blocks side by side
        const float w = std::clamp(S - 0.1f, 0.4f, 1.0f);
        const float h = std::clamp(S * 1.1f, 0.6f, 1.2f);
        const int n = std::max(1, int(std::ceil(L / (w * 0.92f))));
        for (int k = 0; k < n; ++k) put(BoxBlock, L * (float(k) + 0.5f) / float(n), 0.0f, h * (0.96f + 0.08f * hash01(float(k), L, 3u)), w, 17u);
        return;
    }
    if (L < 1.5f && S < 1.5f) {           // a small planter: one clipped ball, or a grass
        const float u = hash01(cx, cz, 19u);
        const float w = std::max(0.35f, std::min(L, S) - 0.15f);
        if (style == 2 || u < 0.35f) put(Grass, 0.5f * L, 0.0f, 0.55f + 0.3f * w, 0.0f, 23u);
        else put(BoxBall, 0.5f * L, 0.0f, w * 0.95f, w, 23u);
        return;
    }
    if (S >= 3.0f) {                      // a large bed: shrubs and grasses in drifts
        const float step = 1.5f;
        const int nx = std::max(1, int((x1 - x0 - 1.0f) / step)), nz = std::max(1, int((z1 - z0 - 1.0f) / step));
        for (int i = 0; i < nx; ++i)
            for (int j = 0; j < nz; ++j) {
                float x = x0 + 0.5f + step * (float(i) + 0.5f), z = z0 + 0.5f + step * (float(j) + 0.5f);
                x += (hash01(x, z, 31u) - 0.5f) * 0.8f; z += (hash01(x, z, 37u) - 0.5f) * 0.8f;
                if (hash01(x, z, 41u) < 0.18f) continue;            // (gaps: mulch shows)
                // drifts: the kind follows a slow pattern over the bed
                const float d = std::sin(x * 0.45f + 1.3f) * std::cos(z * 0.38f) + (hash01(x, z, 43u) - 0.5f) * 0.6f;
                const int kind = d > 0.25f ? Grass : (d < -0.35f ? BoxBlock : BoxBall);
                const float u = hash01(x, z, 47u);
                Spot s = make(kind, x, y, z, kind == Grass ? 0.7f + 0.35f * u : 0.55f + 0.3f * u, false, 53u);
                if (kind != Grass) s.width = 0.65f + 0.3f * u;
                out.push_back(s);
            }
        return;
    }
    // A box planter on a walk or a plaza.
    std::vector<float> trees;
    if (style == 0 && S >= 1.6f && L >= 2.4f) {
        const int nt = std::max(1, int(L / 6.5f));
        for (int k = 0; k < nt; ++k) {
            const float a = L * (float(k) + 0.5f) / float(nt);
            trees.push_back(a);
            put(Tree, a, 0.0f, 3.3f + 1.1f * hash01(at(a, 0).x, at(a, 0).y, 59u), 0.0f, 61u);
        }
    }
    auto clear_of_trees = [&](float a) {
        for (float t : trees) if (std::abs(a - t) < 0.95f) return false;
        return true;
    };
    if (S >= 1.1f) {
        // Two rows: clipped blocks at the front (the -b side), grasses behind them.
        const float bw = std::clamp(0.5f * S - 0.15f, 0.45f, 0.8f);
        const int nb = std::max(1, int(std::floor((L - 2.0f * in) / (bw * 1.05f))));
        for (int k = 0; k < nb; ++k) {
            const float a = in + (L - 2.0f * in) * (float(k) + 0.5f) / float(nb);
            if (!clear_of_trees(a)) continue;
            put(style == 2 ? Grass : BoxBlock, a, -0.25f * S, bw * 0.85f, bw, 67u);
        }
        const int ng = std::max(1, int(std::floor((L - 2.0f * in) / 0.85f)));
        for (int k = 0; k < ng; ++k) {
            const float a = in + (L - 2.0f * in) * (float(k) + 0.5f) / float(ng);
            if (!clear_of_trees(a)) continue;
            const glm::vec2 p = at(a, 0.0f);
            put(Grass, a, 0.22f * S, 0.7f + 0.3f * hash01(p.x, p.y, 71u), 0.0f, 73u);
        }
        return;
    }
    // A narrow planter: one row - clipped block, grass, clipped block ...
    const float bw = std::clamp(S - 0.18f, 0.35f, 0.7f);
    const int n = std::max(1, int(std::floor((L - 2.0f * in) / (bw * 1.1f))));
    for (int k = 0; k < n; ++k) {
        const float a = in + (L - 2.0f * in) * (float(k) + 0.5f) / float(n);
        if (!clear_of_trees(a)) continue;
        const bool grass = style == 2 || (k % 2 == 1);
        const glm::vec2 p = at(a, 0.0f);
        const float u = hash01(p.x, p.y, 79u);
        if (grass) put(Grass, a, 0.0f, 0.55f + 0.3f * u, 0.0f, 83u);
        else put(BoxBlock, a, 0.0f, bw * (0.8f + 0.15f * u), bw, 89u);
    }
}

bool parse_line(const char* line, glm::vec3 base, std::vector<Spot>& out) {
    char a[32] = {}, b[32] = {};
    float x0, z0, x1, z1, y, r;
    if (std::strncmp(line, "planter ", 8) == 0) {
        const int n = std::sscanf(line + 8, "%f %f %f %f %f %31s %31s", &x0, &z0, &x1, &z1, &y, a, b);
        if (n < 6) return false;
        const int style = (n >= 7 && std::strcmp(b, "hedge") == 0) ? 1 : (n >= 7 && std::strcmp(b, "grass") == 0) ? 2 : 0;
        fill_planter(base.x + x0, base.z + z0, base.x + x1, base.z + z1, base.y + y, std::strcmp(a, "in") == 0, style, out);
        return true;
    }
    if (std::strncmp(line, "pot ", 4) == 0) {
        if (std::sscanf(line + 4, "%31s %f %f %f %f %31s", a, &x0, &y, &z0, &r, b) != 6) return false;
        fill_pot(kind_from_name(a), base + glm::vec3(x0, y, z0), r, std::strcmp(b, "in") == 0, out);
        return true;
    }
    if (std::strncmp(line, "plant ", 6) == 0) {
        float h;
        if (std::sscanf(line + 6, "%31s %f %f %f %f %31s", a, &x0, &y, &z0, &h, b) != 6) return false;
        const int k = kind_from_name(a);
        if (k < 0) return false;
        out.push_back(make(k, base.x + x0, base.y + y, base.z + z0, h, std::strcmp(b, "in") == 0, 97u));
        return true;
    }
    return false;
}

}  // namespace vibe::garden
