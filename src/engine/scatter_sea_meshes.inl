// scatter_sea_meshes.inl - the sea's life, placed on the GPU every frame round the camera
// (species 30..34 = kinds 0..4; shaders/tuft_place.comp "THE SEA", docs/ARCHITECTURE.md "The sea's
// shore and life"). Included by scatter.cpp after the debris meshes (it uses their debris_quad /
// debris_box). Sizes at scale 1 (m), local y up, +x forward. `level`: 0 near (to 22 m), 1 (to 48 m),
// 2 beyond - each its own lighter build (the simplifier merges thin blades and small fish).
// Vertex marks (scatter.vert moves them, scatter.frag colours them):
//   0 sea grass  uv.x = 31 +- 0.4 across the blade, uv.y = 0..1 along it        (0.9 m clump)
//   1 kelp       uv.x = 32 +- 0.4 across, uv.y = 0..0.2 the stipe, 0.2..1 the fronds (1.6 m plant)
//   2 fish shoal uv.x = 33 + 0.4 x (along the body, head +), uv.y = the fish's number (0..15): every
//                fish is built at the origin - the vertex shader puts each in its place in the shoal
//   3 gull       uv.x = 34 + 0.4 x (along the body / the chord), uv.y = 0 body, else |z| / half span
//   4 kelp raft  uv.x = 35, uv.y = 0..0.7 fronds lying on the water, 0.95 a stick of driftwood
// The plant's height at scale 1 is what scatter.vert bends over (sea_life.glsl kSeaGrassH / kKelpH).

void sea_ribbon(std::vector<Vertex>& v, std::vector<uint32_t>& ix, glm::vec3 base, glm::vec3 dir, glm::vec3 side,
                float len, float w0, float w1, int segs, float part, float t0, float t1, float ruffle, float rph) {
    // a strap from base along dir (bending a little toward `dir`'s horizontal part as it rises), its width
    // across `side`, tapering w0 -> w1, the edge ruffled by `ruffle` (m) across its face
    const uint32_t b0 = uint32_t(v.size());
    glm::vec3 d = glm::normalize(dir);
    glm::vec3 s = glm::normalize(side - d * glm::dot(side, d));
    glm::vec3 n = glm::normalize(glm::cross(s, d));
    for (int i = 0; i <= segs; ++i) {
        float t = float(i) / float(segs);
        glm::vec3 c = base + d * (len * t);
        float w = glm::mix(w0, w1, t) * (i == segs ? 0.55f : 1.0f);
        float rf = ruffle * std::sin(t * 23.0f + rph) * t;
        glm::vec3 e0 = c - s * (0.5f * w) + n * rf, e1 = c + s * (0.5f * w) - n * rf;
        float tv = glm::mix(t0, t1, t);
        v.push_back({ e0, n, { part - 0.4f, tv } });
        v.push_back({ e1, n, { part + 0.4f, tv } });
    }
    for (int i = 0; i < segs; ++i) {
        uint32_t a = b0 + uint32_t(2 * i);
        ix.insert(ix.end(), { a, a + 1, a + 2, a + 1, a + 3, a + 2 });
    }
}

// a closed spindle along x through rings (x, half height, half width): a diamond cross-section
void sea_spindle(std::vector<Vertex>& v, std::vector<uint32_t>& ix, const glm::vec3* rings, int n, float part, float uvx_scale, float uvy) {
    const uint32_t b0 = uint32_t(v.size());
    for (int r = 0; r < n; ++r) {
        const glm::vec3 R = rings[r];
        const glm::vec3 off[4] = { { 0.0f, R.y, 0.0f }, { 0.0f, 0.0f, R.z }, { 0.0f, -R.y, 0.0f }, { 0.0f, 0.0f, -R.z } };
        for (int k = 0; k < 4; ++k) {
            glm::vec3 p(R.x, 0.0f, 0.0f);
            p += off[k];
            glm::vec3 nn = glm::length(off[k]) > 1e-6f ? glm::normalize(off[k]) : glm::vec3(r == 0 ? 1.0f : -1.0f, 0.0f, 0.0f);
            v.push_back({ p, nn, { part + glm::clamp(R.x * uvx_scale, -0.4f, 0.4f), uvy } });
        }
    }
    for (int r = 0; r + 1 < n; ++r)
        for (int k = 0; k < 4; ++k) {
            uint32_t a = b0 + uint32_t(r * 4 + k), b = b0 + uint32_t(r * 4 + (k + 1) % 4);
            ix.insert(ix.end(), { a, b, a + 4, b, b + 4, a + 4 });
        }
}

void build_sea_life(std::vector<Vertex>& v, std::vector<uint32_t>& ix, int kind, int level) {
    uint32_t seed = 0x5EA0u + uint32_t(kind) * 977u;
    auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return float((seed >> 8) & 0xFFFFu) / 65535.0f; };
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    if (kind == 0) {
        // SEA GRASS: a clump of long strap blades from a 0.15 m disc, leaning out a little (the
        // waves lay them over: scatter.vert)
        const int n = level == 0 ? 14 : (level == 1 ? 7 : 4);
        const int segs = level == 0 ? 6 : (level == 1 ? 4 : 2);
        const float wk = level == 0 ? 1.0f : (level == 1 ? 1.7f : 2.6f);
        for (int i = 0; i < 14; ++i) {
            float a = 6.2831853f * (float(i) + 0.5f * rnd()) / 14.0f, r = 0.15f * std::sqrt(rnd());
            glm::vec3 base(std::cos(a) * r, -0.03f, std::sin(a) * r);
            float len = 0.45f + 0.45f * rnd();
            glm::vec3 dir = glm::normalize(up + glm::vec3(std::cos(a), 0.0f, std::sin(a)) * (0.10f + 0.25f * rnd()));
            float tw = rnd() * 6.2831853f;
            glm::vec3 side(std::cos(tw), 0.0f, std::sin(tw));
            float w = (0.010f + 0.008f * rnd()) * wk;
            if (level == 1 && (i & 1)) continue;
            if (level == 2 && (i % 4) != 0) continue;
            (void)n;
            sea_ribbon(v, ix, base, dir, side, len, w, w * 0.8f, segs, 31.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        }
        return;
    }
    if (kind == 1) {
        // KELP (2026-12-01, second round: "flat bright yellow ribbons, no shape"): a stand of stipes
        // from one holdfast, each a thin stem rising the plant's whole height (it floats up toward the
        // surface; placement makes stands taller in deeper water), curving a little; along its upper
        // part BLADES sprout every ~13 cm - narrow (3.5 - 6 cm), 22 - 40 cm long, drooping out to the
        // side, curved and TWISTED along their length, edges ruffled - each with a small GAS BLADDER at
        // its base. uv.y: 0 .. 0.18 the stems (by height), 0.19 a bladder, 0.2 .. 1 along a blade.
        const int stipes = level == 2 ? 2 : 3;
        const float step = level == 0 ? 0.13f : (level == 1 ? 0.22f : 0.38f);
        const int segs = level == 0 ? 6 : (level == 1 ? 4 : 2);
        const float wk = level == 0 ? 1.0f : (level == 1 ? 1.4f : 2.0f);
        const float H = 1.6f;
        for (int s = 0; s < stipes; ++s) {
            const float sa = 6.2831853f * (float(s) + 0.3f * rnd()) / float(stipes);
            const glm::vec3 out0(std::cos(sa), 0.0f, std::sin(sa));
            const float hs = H * (0.8f + 0.2f * rnd()), lean = 0.10f + 0.12f * rnd(), curl = (rnd() - 0.5f) * 0.5f;
            const glm::vec3 side0 = glm::normalize(glm::cross(up, out0));
            auto stem = [&](float y) {          // the stem's point at height y (a gentle curve)
                float t = y / hs;
                return glm::vec3(0.0f, y, 0.0f) + out0 * (0.03f + lean * y * t) + side0 * (curl * y * t * t);
            };
            // the stem: a 4-sided tube in 4 pieces (uv.y 0 .. 0.18 by height)
            {
                const int SS = level == 2 ? 1 : 4;
                const uint32_t b0 = uint32_t(v.size());
                for (int r = 0; r <= SS; ++r) {
                    float y = hs * float(r) / float(SS) - (r == 0 ? 0.03f : 0.0f);
                    glm::vec3 c = stem(std::max(y, 0.0f));
                    float rad = 0.011f * (1.0f - 0.5f * float(r) / float(SS)) * wk;
                    for (int k = 0; k < 4; ++k) {
                        float a = 1.5707963f * float(k) + 0.785f;
                        glm::vec3 o(std::cos(a) * rad, 0.0f, std::sin(a) * rad);
                        v.push_back({ c + o, glm::normalize(o), { 32.0f + (k < 2 ? -0.4f : 0.4f), 0.18f * float(r) / float(SS) } });
                    }
                }
                for (int r = 0; r < SS; ++r)
                    for (int k = 0; k < 4; ++k) {
                        uint32_t a = b0 + uint32_t(r * 4 + k), b = b0 + uint32_t(r * 4 + (k + 1) % 4);
                        ix.insert(ix.end(), { a, b, a + 4, b, b + 4, a + 4 });
                    }
            }
            // the blades along its upper part
            int bi = 0;
            for (float y = hs * 0.22f + rnd() * step; y < hs - 0.04f; y += step * (0.8f + 0.4f * rnd()), ++bi) {
                const float ba = sa + 2.39996f * float(bi) + (rnd() - 0.5f) * 0.6f;        // (round the stem, a golden angle apart)
                const glm::vec3 out(std::cos(ba), 0.0f, std::sin(ba));
                const glm::vec3 base = stem(y) + out * 0.012f;
                const float len = (0.22f + 0.18f * rnd()) * (level == 2 ? 1.3f : 1.0f);
                const float w0 = (0.035f + 0.025f * rnd()) * wk;
                const float tilt = 0.55f + 0.5f * rnd(), droop = 0.6f + 0.6f * rnd();
                const float twist = (0.5f + 1.0f * rnd()) * 6.2831853f * (rnd() < 0.5f ? -1.0f : 1.0f);
                const float t0 = rnd() * 6.2831853f, rph = rnd() * 6.0f;
                if (level < 2) {
                    // the gas bladder at the blade's base (uv.y 0.19)
                    const uint32_t q0 = uint32_t(v.size());
                    const int RN = level == 0 ? 3 : 2, SN = level == 0 ? 5 : 4;
                    const glm::vec3 bc = base + out * 0.010f;
                    for (int i = 0; i <= RN; ++i) {
                        float th = 3.1415926f * float(i) / float(RN);
                        for (int k = 0; k < SN; ++k) {
                            float ph = 6.2831853f * float(k) / float(SN);
                            glm::vec3 d(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph));
                            v.push_back({ bc + glm::vec3(d.x * 0.010f, d.y * 0.014f, d.z * 0.010f), d, { 32.0f, 0.19f } });
                        }
                    }
                    for (int i = 0; i < RN; ++i)
                        for (int k = 0; k < SN; ++k) {
                            uint32_t a = q0 + uint32_t(i * SN + k), c = q0 + uint32_t(i * SN + (k + 1) % SN);
                            ix.insert(ix.end(), { a, a + uint32_t(SN), c, c, a + uint32_t(SN), c + uint32_t(SN) });
                        }
                }
                // the blade: out from the stem and up, drooping as it goes, twisted, ruffled
                const uint32_t b0 = uint32_t(v.size());
                glm::vec3 p = base + out * 0.02f;
                for (int i = 0; i <= segs; ++i) {
                    float t = float(i) / float(segs);
                    float ang = tilt + droop * t;                                   // (from upright toward the side and down)
                    glm::vec3 dir = glm::normalize(up * std::cos(ang) + out * std::sin(ang));
                    glm::vec3 hside = glm::normalize(glm::cross(dir, out) + glm::vec3(1e-4f));
                    float tw = t0 + twist * t;
                    glm::vec3 sdir = glm::normalize(hside * std::cos(tw) + glm::cross(dir, hside) * std::sin(tw));
                    glm::vec3 n = glm::normalize(glm::cross(sdir, dir));
                    float w = w0 * (0.45f + 0.55f * std::sin(3.1415926f * std::min(1.0f, t * 1.2f + 0.15f))) * (i == segs ? 0.35f : 1.0f);
                    float rf = level == 0 ? 0.005f * std::sin(t * 29.0f + rph) : 0.0f;
                    float tv = 0.2f + 0.8f * t;
                    v.push_back({ p - sdir * (0.5f * w) + n * rf, n, { 32.0f - 0.4f, tv } });
                    v.push_back({ p + sdir * (0.5f * w) - n * rf, n, { 32.0f + 0.4f, tv } });
                    p += dir * (len / float(segs));
                }
                for (int i = 0; i < segs; ++i) {
                    uint32_t a = b0 + uint32_t(2 * i);
                    ix.insert(ix.end(), { a, a + 1, a + 2, a + 1, a + 3, a + 2 });
                }
            }
        }
        return;
    }
    if (kind == 2) {
        // A FISH SHOAL: 16 small silvery fish (13 - 19 cm), each at the origin (scatter.vert places it)
        const int nf = level == 2 ? 8 : 16;
        for (int i = 0; i < nf; ++i) {
            float L = 0.13f + 0.06f * rnd();
            const uint32_t b0 = uint32_t(v.size());
            if (level == 0) {
                const glm::vec3 rings[5] = { { 0.50f * L, 0.004f * L / 0.16f, 0.003f * L / 0.16f }, { 0.30f * L, 0.026f * L / 0.16f, 0.012f * L / 0.16f },
                                             { 0.02f * L, 0.034f * L / 0.16f, 0.016f * L / 0.16f }, { -0.30f * L, 0.014f * L / 0.16f, 0.007f * L / 0.16f },
                                             { -0.40f * L, 0.010f * L / 0.16f, 0.004f * L / 0.16f } };
                sea_spindle(v, ix, rings, 5, 33.0f, 0.4f / (0.5f * L), float(i));
            } else {
                const glm::vec3 rings[3] = { { 0.50f * L, 0.004f * L / 0.16f, 0.003f * L / 0.16f }, { 0.05f * L, 0.034f * L / 0.16f, 0.016f * L / 0.16f },
                                             { -0.40f * L, 0.010f * L / 0.16f, 0.004f * L / 0.16f } };
                sea_spindle(v, ix, rings, 3, 33.0f, 0.4f / (0.5f * L), float(i));
            }
            // the tail fin: a forked vertical fan behind the tail's base
            const uint32_t t0 = uint32_t(v.size());
            const glm::vec3 tb(-0.38f * L, 0.0f, 0.0f);
            v.push_back({ tb, glm::vec3(0, 0, 1), { 33.0f - 0.4f, float(i) } });
            v.push_back({ glm::vec3(-0.62f * L, 0.22f * L, 0.0f), glm::vec3(0, 0, 1), { 33.0f - 0.4f, float(i) } });
            v.push_back({ glm::vec3(-0.54f * L, 0.0f, 0.0f), glm::vec3(0, 0, 1), { 33.0f - 0.4f, float(i) } });
            v.push_back({ glm::vec3(-0.62f * L, -0.22f * L, 0.0f), glm::vec3(0, 0, 1), { 33.0f - 0.4f, float(i) } });
            ix.insert(ix.end(), { t0, t0 + 1, t0 + 2, t0, t0 + 2, t0 + 3 });
            (void)b0;
        }
        return;
    }
    if (kind == 3) {
        // A GULL: a spindle body 0.5 m, wings of 1.35 m span in two panels each (the elbow at 0.35 m),
        // swept back toward the tips, a fan of a tail
        const glm::vec3 rings0[5] = { { 0.27f, 0.006f, 0.006f }, { 0.17f, 0.045f, 0.042f }, { 0.02f, 0.065f, 0.060f }, { -0.14f, 0.040f, 0.038f }, { -0.22f, 0.012f, 0.03f } };
        const glm::vec3 rings1[3] = { { 0.27f, 0.006f, 0.006f }, { 0.03f, 0.06f, 0.055f }, { -0.22f, 0.012f, 0.03f } };
        if (level == 0) sea_spindle(v, ix, rings0, 5, 34.0f, 0.4f / 0.27f, 0.0f);
        else            sea_spindle(v, ix, rings1, 3, 34.0f, 0.4f / 0.27f, 0.0f);
        // tail
        {
            const uint32_t t0 = uint32_t(v.size());
            v.push_back({ glm::vec3(-0.20f, 0.01f, -0.025f), up, { 34.0f - 0.3f, 0.0f } });
            v.push_back({ glm::vec3(-0.20f, 0.01f, 0.025f), up, { 34.0f - 0.3f, 0.0f } });
            v.push_back({ glm::vec3(-0.33f, 0.005f, 0.07f), up, { 34.0f - 0.4f, 0.0f } });
            v.push_back({ glm::vec3(-0.33f, 0.005f, -0.07f), up, { 34.0f - 0.4f, 0.0f } });
            ix.insert(ix.end(), { t0, t0 + 1, t0 + 2, t0, t0 + 2, t0 + 3 });
        }
        const float half = 0.68f;
        for (int sd = -1; sd <= 1; sd += 2) {
            // (root, elbow, tip) leading and trailing edges; uv.y = |z| / half span
            const glm::vec3 lr(0.09f, 0.02f, 0.05f * float(sd)), tr(-0.10f, 0.02f, 0.05f * float(sd));
            const glm::vec3 le(0.07f, 0.03f, 0.36f * float(sd)), te(-0.10f, 0.03f, 0.36f * float(sd));
            const glm::vec3 lt(-0.06f, 0.02f, half * float(sd)), tt(-0.13f, 0.02f, (half - 0.03f) * float(sd));
            const glm::vec3 pts[6] = { lr, tr, le, te, lt, tt };
            const uint32_t w0 = uint32_t(v.size());
            for (int k = 0; k < 6; ++k) {
                float chord = (k & 1) ? -0.4f : 0.4f;
                v.push_back({ pts[k], up, { 34.0f + chord * 0.98f, std::abs(pts[k].z) / half } });
            }
            if (level == 0) ix.insert(ix.end(), { w0, w0 + 1, w0 + 2, w0 + 1, w0 + 3, w0 + 2, w0 + 2, w0 + 3, w0 + 4, w0 + 3, w0 + 5, w0 + 4 });
            else            ix.insert(ix.end(), { w0, w0 + 1, w0 + 4, w0 + 1, w0 + 5, w0 + 4 });
        }
        return;
    }
    if (kind == 4) {
        // A KELP RAFT: torn-off fronds and a stick of driftwood floating together, ~1.5 m across
        const int n = level == 0 ? 18 : (level == 1 ? 9 : 4);
        const float wk = level == 0 ? 1.0f : (level == 1 ? 1.5f : 2.2f);
        for (int i = 0; i < n; ++i) {
            float ang = rnd() * 6.2831853f, l = (0.18f + 0.22f * rnd()) * (level == 2 ? 1.4f : 1.0f), w = (0.03f + 0.03f * rnd()) * wk;
            float rx = rnd() * 2.0f - 1.0f, rz = rnd() * 2.0f - 1.0f;
            glm::vec3 c(rx * 0.55f, 0.01f + 0.02f * rnd(), rz * 0.45f);
            glm::vec3 ax(std::cos(ang) * l, 0.0f, std::sin(ang) * l), az(-std::sin(ang) * w, 0.0f, std::cos(ang) * w);
            size_t v0 = v.size();
            debris_quad(v, ix, c, ax, az, 0.008f, 35.0f);
            float tone = 0.7f * rnd();
            for (size_t q = v0; q < v.size(); ++q) v[q].uv.y = tone + 0.05f * v[q].uv.y;
        }
        if (level < 2) {
            size_t v0 = v.size();
            debris_box(v, ix, glm::vec3(-0.5f, 0.02f, 0.1f), glm::vec3(0.45f, 0.025f, -0.12f), 0.03f, 35.0f);
            for (size_t q = v0; q < v.size(); ++q) v[q].uv.y = 0.95f;
        }
        return;
    }
}
