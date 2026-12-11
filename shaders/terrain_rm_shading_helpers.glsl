// terrain_rm_shading_helpers.glsl - part of terrain_raymarch.frag (included there, in place; not a standalone shader).
// Normal, terrain / grass shadows, road weights, ground material, reflection marches

// Terrain cavity occlusion from the baked heightmap: horizon scan in 6
// directions x 4 radii (0.8 .. 12 m), measured against the local tangent
// plane so an even slope reads as open and only gullies, ditches, bank
// feet and other narrow places darken. Texture taps only - no FBM, no rays.
float terrainCavityAO(vec2 p) {
    float h0 = meshHeight(p);
    const float ge = 0.75;
    vec2 g = vec2(meshHeight(p + vec2(ge, 0.0)) - meshHeight(p - vec2(ge, 0.0)),
                  meshHeight(p + vec2(0.0, ge)) - meshHeight(p - vec2(0.0, ge))) / (2.0 * ge);
    const float kR[4] = float[4](0.8, 2.0, 5.0, 12.0);
    float occ = 0.0;
    for (int i = 0; i < 6; ++i) {
        float a = 0.35 + float(i) * 1.04719755;
        vec2 d = vec2(cos(a), sin(a));
        float e = 0.0;
        for (int k = 0; k < 4; ++k) {
            float r = kR[k];
            e = max(e, (meshHeight(p + d * r) - h0) / r - dot(g, d));
        }
        occ += e * inversesqrt(1.0 + e * e);   // sin of the horizon angle
    }
    return clamp(1.0 - 1.5 * occ / 6.0, 0.12, 1.0);
}

float grassEligibility(vec2 worldXZ, float terrainY);
vec3 calcNormal(vec3 pos, float t) {
    g_nb_ok = false;
    // From the air (hits of raymarch_far, beyond the normal range): the slope of the
    // landscape itself over about a pixel. The screen-space path below is too coarse out
    // there (the hit positions are only that exact) and left the ground a flat sheet.
    if (t > 1500.0) {
        float e = max(0.0025 * t, 3.0);
        g_rm_fp_only = true;
        vec3 h3 = rm_m3_corner(pos.xz, e, t);       // (terrain_rm_heightfield.glsl: one copy of the height in a loop)
        float h0 = h3.x;
        vec3 nf = normalize(vec3(h0 - h3.y, e, h0 - h3.z));
        g_rm_fp_only = false;
        return nf;
    }
    // Far-distance fast path: derive the normal from screen-space
    // derivatives of the hit position itself (`dFdx(pos)` and
    // `dFdy(pos)` are the tangents along screen x/y). Zero terrainH
    // calls vs the 3× finite-difference path. Per-quad-constant — gives
    // a faceted look up close — but at lod_far_m+ the FBM is LOD'd to
    // few octaves anyway, so the surface has no per-pixel detail to lose.
    // Threshold is pc.emissive.z (the existing lod_far_m). Past this we
    // already snap to lod_min_octaves on the FBM, so swapping the normal
    // method costs nothing visible.
    if (t > pc.emissive.z || RMDBG(512)) {
        vec3 dpdx = dFdx(pos);
        vec3 dpdy = dFdy(pos);
        vec3 Nfast = cross(dpdy, dpdx);
        // Cheap sign-flip in case the quad winding lands us pointing
        // into the ground.
        if (Nfast.y < 0.0) Nfast = -Nfast;
        return normalize(Nfast);
    }
    // 3-tap finite-difference is the only path that preserves the
    // per-octave `1/(1+|d|²)` damp variation — that variation IS what
    // makes rocks visible in snow and defines mountain ridges. Two
    // attempts at the analytic gradient (terrainH_grad_lod) were tried
    // (30 m gate and 200 m gate); both visibly lost detail. Until a
    // proper analytic gradient WITH the damp-derivative term is
    // implemented (needs running Hessian alongside the gradient — see
    // IQ's morenoise article), this stays at 3-tap FD. The cheaper
    // sampleHeightDelta gate inside the LOD FBM funcs is kept —
    // that's invisible past 80 m.
    float eps = 0.02 + 0.0008 * t;
    // Close up the stones are centimetres across: sample the slope at about
    // one pixel's width, or the pebbles would be smoothed away.
    // The 3 taps are within ~2 cm of each other — well below the
    // plateau blend's 20 m smoothstep width — so plateauWeight is
    // identical at all three points. Compute it once, pass it into
    // the FBM via terrainH_lod_pw, save 2 redundant evaluations.
    float tpl = plateauWeight(pos.xz);
    // (The stones are left out of these three full-terrain taps and added
    // below from three cheap stone-only taps at about one pixel's width.)
    // Under a dense lawn (settings: simpler relief under grass) the three taps read the
    // relief's main rills only: the blades hide the rest.
    float lawn = -1.0;
    if ((int(scene.rm_perf.x) & 2) != 0 && t < 26.0) {
        lawn = grassEligibility(pos.xz, pos.y);
        g_rm_relief_lite = lawn > 0.80;
    }
    g_pebN_h = -1.0; g_pebN_k = 0.0; g_pebN_ao = 0.0;   // -1: no stones looked up for this pixel
    g_peb_mode = -1;
    // (the landscape and the relief on it apart: see terrainB_lod_pw)
    float bC, bR, bU;
    if (RMDBG(2048)) {         // profiling / comparison: the three passes this replaced
        RM_ONE_COPY for (int i = 0; i < 3; ++i) {      // (one copy of the height in the code)
            float b = terrainB_lod_pw(pos.xz + (i == 1 ? vec2(eps, 0.0) : i == 2 ? vec2(0.0, eps) : vec2(0.0)), t, tpl);
            if (i == 0) bC = b; else if (i == 1) bR = b; else bU = b;
        }
    } else {
        bC = terrainB_slope(pos.xz, t, tpl, eps, bR, bU);
    }
    g_nb = vec2(bC - bR, bC - bU) / eps; g_nb_h = bC; g_nb_ok = true;
    if (RMDBG(524288)) g_rm_relief_lite = true;       // profiling: the normal's relief from the main rills alone
    vec3 d3;
    // (the three taps in one loop: one copy of the relief in the compiled shader)
    d3 = vec3(0.0);
    RM_ONE_COPY for (int i = 0; i < (RMDBG(1048576) ? 1 : 3); ++i) {
        float dd = rm_ground_detail(i == 0 ? pos.xz : pos.xz + (i == 1 ? vec2(eps, 0.0) : vec2(0.0, eps)), t, i == 0 ? bC : (i == 1 ? bR : bU));
        if (i == 0) d3.x = dd; else if (i == 1) d3.y = dd; else d3.z = dd;
    }
    if (RMDBG(1048576)) d3.yz = d3.xx;            // profiling: one tap of the relief, not three (its slope is lost)
    float hC = bC + d3.x * (1.0 - tpl);
    float hR = bR + d3.y * (1.0 - tpl);
    float hU = bU + d3.z * (1.0 - tpl);
    g_peb_mode = 0;
    g_rm_relief_lite = false;
    vec3 gN = vec3(hC - hR, eps, hC - hU) / eps;
    g_nrm_plain = normalize(gN);
    if (t < 26.0 && tpl < 0.99 && !RMDBG(2)) {
        float pw = (1.0 - smoothstep(10.0, 26.0, t)) * (1.0 - tpl) * g_rm_detail_mul;
        // Under a dense lawn the stones cannot be seen: skip all their work
        // there (most of the terrain).
        if (pw > 0.01) pw *= 1.0 - smoothstep(0.55, 0.80, lawn >= 0.0 ? lawn : grassEligibility(pos.xz, pos.y));
        if (pw > 0.01) {
            if (RMDBG(4096)) {      // profiling / comparison: the three look-ups this replaced
                float pe = max(0.0015, 1.5 * t * 2.0 * scene.viewport.w);
                float pR = rm_pebbles(pos.xz + vec2(pe, 0.0), t);
                float pU = rm_pebbles(pos.xz + vec2(0.0, pe), t);
                float pC = rm_pebbles(pos.xz, t);          // last: its stone id / rim stay in the globals
                g_pebN_h = pC; g_pebN_id = g_peb_id; g_pebN_k = g_peb_k; g_pebN_sz = g_peb_sz;
                gN.xz += vec2(pC - pR, pC - pU) / pe * pw;
            } else {
                // (one look-up: the stone's slope comes from its formula - rm_pebbles_g)
                vec2 pg;
                float pC = rm_pebbles_g(pos.xz, t, pg);
                g_pebN_h = pC; g_pebN_id = g_peb_id; g_pebN_k = g_peb_k; g_pebN_sz = g_peb_sz; g_pebN_ao = g_peb_ao * pw;
                gN.xz -= pg * pw;
            }
        }
    }
    vec3 N = normalize(gN);

    // Closeup micro-bump — two-octave high-frequency noise gradient
    // tilts the surface normal so near-camera ground reads as rocky
    // / pebbly instead of glass-smooth. Falls off past 60 m so it
    // only costs the always-near pixels and never aliases at depth.
    // Uses noised() which returns (value, dN/dx, dN/dy) in one call.
    // Tightened from 0.001 → 0.05: pixels in the 50–60 m band were
    // paying full noised() cost for sub-1 % blend weight. The lost
    // detail is invisible at the cutoff distance.
    float detail_w = (1.0 - smoothstep(15.0, 60.0, t)) * g_rm_detail_mul;
    if (detail_w > 0.05) {
        vec3 d1 = noised(pos.xz * 4.0);
        vec3 d2 = noised(pos.xz * 13.0);
        vec2 grad = (d1.yz * 0.30 + d2.yz * 0.18) * detail_w;
        // Project the noise gradient as a tangent-plane perturbation.
        N = normalize(N + vec3(-grad.x, 0.0, -grad.y) * 0.45);
    }

    return N;
}

// Classic heightfield soft-shadow march — `min(k·h/t)`. k ties to
// the global Shadow softness slider (rt_params.x) so a single
// control softens both terrain self-shadow AND PCSS castle/box
// shadows. Slider 0 → k=64 (razor sharp), slider 0.15 → k=4
// (very soft). Cubic smoothstep at the end softens the linear
// penumbra ramp.
float calcShadow(vec3 pos, vec3 sunDir) {
    // Driven by global Shadow softness slider × per-terrain
    // softness scale. Same combination the PCSS below uses so both
    // shadow types respond to the same UI controls in lock-step.
    float soft_g = scene.rt_params.x;
    if (scene.terrain_params.w > 0.0) {
        soft_g *= max(0.05, scene.terrain_params.w);
    }
    float soft = clamp(soft_g / 0.15, 0.0, 1.0);
    float k    = mix(64.0, 4.0, soft);
    float res = 1.0;
    int kSteps = int(pc.tex_params.y);
    // Receiver-distance shadow budget: shadows on far receivers are
    // sub-pixel at typical FOV — even 4 taps look identical to 96
    // after TAA absorbs the residual noise. Was already capped to
    // 10/6 past 200/500 m by P20; tighten further:
    //   8 past 80 m, 4 past 200 m. ~3× faster on long-shot vistas.
    float recv_dist = length(pos - scene.camera_pos.xyz);
    if (recv_dist > 200.0) kSteps = min(kSteps, 4);
    else if (recv_dist > 80.0)  kSteps = min(kSteps, 8);
    else if (recv_dist > 40.0)  kSteps = min(kSteps, 16);
    // Skip the receiver-adjacent first step. At t = 0.05 we're 5 cm
    // above the surface we just shaded, so terrain(p.xz) ≈ pos.y →
    // h ≈ 0.05·sun.y → res update is bounded near 1.0 (no shadow
    // contribution). Just go straight to min_step (the smallest
    // useful step size we'd take next anyway). Saves 1 FBM call per
    // shadowed pixel — shadow pixels are most of the screen so the
    // sum is meaningful.
    // min_step is a function of recv_dist only — loop-invariant. Hoist out
    // of the per-iteration body (was being recomputed up to kSteps times,
    // each call a mix+smoothstep). Single value used both for the start
    // offset and the clamp inside the loop — the two callsites computed
    // the same number, so collapse to one.
    float min_step = mix(0.5, 4.0, smoothstep(100.0, 500.0, recv_dist));
    float t   = max(0.5, min_step);
    // Open air: while the baked heightmap proves the ray is far enough
    // above the ground that this step cannot lower `res` (k * h / t >= 1
    // even with the bake's 2 m margin), one texture fetch replaces the full
    // FBM - the result is identical, the step merely a little shorter.
    // Those steps are free: only FBM steps count against `kSteps` (so the
    // march reaches at least as far as before).
    float maxH_sh = terrainMaxHeight();
    int fbm_steps = 0;
    bool  nf_recv = false;
    float nf_d0 = 0.0;
    if (any(greaterThan(abs(pos.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) {
        float n0 = nf_height(pos.xz);
        if (n0 > -1e8) { nf_recv = true; nf_d0 = pos.y - n0; }
    }
    // At home the baked ground casts, as the ground baked round the camera does beyond it
    // (below). The formula was asked for every step within 2.5 m of the bake - the first five
    // or so of every lit pixel, 40 octaves, as much as the normal - to shadow by a landscape
    // the bake already holds (it has one octave more than the march; the stones and the small
    // relief were never in this march). The ray starts as far above the bake as the receiver
    // stands. RMDBG 16384: the formula again (comparison).
    bool  hm_recv = false;
    float hm_d0 = 0.0;
#ifndef VIBE_WATER
    if (!nf_recv && !RMDBG(16384) && all(lessThan(abs(pos.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) {
        hm_recv = true; hm_d0 = pos.y - meshHeight(pos.xz);
    }
#endif
    for (int i = 0; i < 96; ++i) {
        vec3 p = pos + t * sunDir;
        if (p.y > maxH_sh) break;                         // above every summit: nothing left to hit
        if (all(lessThan(abs(p.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) {
            if (hm_recv) {
                float hn = p.y - hm_d0 - meshHeight(p.xz);
                if (hn < 0.001) { res = 0.0; break; }
                res = min(res, k * hn / t);
                t += clamp(hn, min_step, 100.0);
                if (t > 800.0 || res < 0.001) break;
                continue;
            }
            float hb = p.y - meshHeight(p.xz) - 2.0;
            if (hb > 0.5 && k * hb >= t) {
                t += clamp(hb, min_step, 100.0);
                if (t > 800.0) break;
                continue;
            }
        } else if (nf_recv) {
            // Beyond the home tile, on the ground baked round the camera: that ground is what
            // casts (one texture fetch a step, as home's shadows come from its baked ground),
            // with the ray starting as far above the bake as the receiver itself stands.
            float nh = nf_height(p.xz);
            if (nh > -1e8) {
                float hn = p.y - nf_d0 - nh;
                if (hn < 0.001) { res = 0.0; break; }
                res = min(res, k * hn / t);
                t += clamp(hn, min_step, 100.0);
                if (t > 800.0 || res < 0.001) break;
                continue;
            }
        }
        if (++fbm_steps > kSteps) break;
        // Coarse FBM (same user octaves, no sculpt-delta tap).
        // Local-Lipschitz overstep doesn't help here — the shadow
        // march already uses full `h` per step (no global kStep
        // factor to shrink), so the only effect would be SMALLER
        // steps on cliffs (i.e. a regression). Keep the simple
        // h-clamp behaviour.
        // (the detail of the ground that casts: as fine as the ground it falls on is drawn -
        // a far hillside is drawn with few octaves, and its shadow was marched with all of them)
        float h = p.y - terrainM_shadow(p.xz, max(t, recv_dist));
        if (h < 0.001) { res = 0.0; break; }
        res = min(res, k * h / t);
        // Bigger min-step and lower hard-cap at distance — same logic
        // as the primary march. Combined with the receiver-distance
        // step budget above, distant shadow contributions converge in
#ifndef VIBE_WATER
        // 4 jumps instead of crawling 24+ tiny steps. min_step hoisted
        // above the loop (loop-invariant).
#else /* VIBE_WATER */
        // 4 jumps instead of crawling 24+ tiny steps.
#endif /* VIBE_WATER */
        t += clamp(h, min_step, 100.0);
        if (t > 800.0 || res < 0.001) break;
    }
    res = clamp(res, 0.0, 1.0);
    return res * res * (3.0 - 2.0 * res);
}

// Fake grass-cast shadow on the raymarched terrain. Walks the grass
// mask along the sun's XZ direction from the terrain pixel toward
// the sun; cells with grass presence accumulate a soft shadow.
// Cheap (≤8 mask taps), and "good enough" because grass blades are
// sub-pixel at the kind of distance where the player would notice
// shadow inaccuracy. Returns 0..1 (0 = no grass shadow, 1 = fully
// in a grass cell's shadow). Caller multiplies the diffuse term by
// (1 - grass_shadow * strength).
#ifndef VIBE_WATER
// ---- Exact grass blade shadows (shared with cube.frag) ----
#include "grass_blades.glsl"
// Light visibility 0..1 at ground point `p` (on the terrain surface).
float grass_blade_shadow(vec3 p, vec3 L) {
    if (L.y < 0.05) return 1.0;
    return grass_blade_vis(p, p.y, L, 0.01);
}


#endif /* ! VIBE_WATER */
float grassCastShadow(vec3 pos, vec3 sunDir) {
    float strength = scene.grass_shadow_params.x;
    int   N        = int(scene.grass_shadow_params.y);
    float reach    = max(scene.grass_shadow_params.z, 0.1);
    if (strength < 1e-3 || N <= 0) return 0.0;
    // Sun's XZ direction (from terrain toward sun). Skip when the
    // sun is near vertical (sun_xz_len → 0) — no horizontal shadow
    // projection then.
    vec2 sun_xz = sunDir.xz;
    float sun_xz_len = length(sun_xz);
    if (sun_xz_len < 0.05) return 0.0;
    sun_xz /= sun_xz_len;
    float shadow = 0.0;
    for (int i = 1; i <= 8; ++i) {
        if (i > N) break;
        float dist = reach * (float(i) / float(N));
        vec2 sample_xz = pos.xz + sun_xz * dist;
        vec2 uv = (sample_xz / kHeightmapSide) + vec2(0.5);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) continue;
        float presence = textureLod(u_grass_mask, uv, 0.0).r;
        // Falloff with distance: nearer grass casts a stronger
        // contribution; far samples are smaller blades / lower sun
        // angle penetration.
        float falloff = 1.0 - smoothstep(0.0, 1.0, dist / reach);
        shadow = max(shadow, presence * falloff);
    }
    return shadow;
}

// Sample the CPU-baked grass mask (binding 13, RG8). Single source of
// truth shared with grass_raymarch.frag.
//   R = presence  (fixed at bake time)
//   G = slope mag (raw |∇h| / 2, un-normalized here)
// Slope cutoff is applied per-frame so the slider (grass_slope_n_min)
// affects both blades and the green underground tint in lock-step.
// Altitude + water gating stay per-pixel since they need terrainY.
float grassEligibility(vec2 worldXZ, float terrainY) {
    vec2 mask_uv = (worldXZ / kHeightmapSide) + vec2(0.5);
    if (mask_uv.x < 0.0 || mask_uv.x > 1.0 ||
        mask_uv.y < 0.0 || mask_uv.y > 1.0) return 0.0;
    vec2 mg = textureLod(u_grass_mask, mask_uv, 0.0).rg;
    float slope_n_min = scene.grass_extra.z;
    float slope_max = sqrt(max(1e-4, 1.0 / max(slope_n_min * slope_n_min, 1e-4) - 1.0));
    float slope_mag = mg.g * 2.0;
    float slope_w   = 1.0 - smoothstep(slope_max * 0.7,
                                        slope_max * 1.2, slope_mag);
    float alt_factor = 1.0 - smoothstep(55.0, 75.0, terrainY);
    // No lawn in the water, and none on the strip the water laps over:
    // a band of bare sand and pebbles runs along every shore.
    float underwater = (scene.water_params.x > 0.5)
        ? smoothstep(scene.water_params.y + 0.22, scene.water_params.y + 0.50, terrainY) : 1.0;
    return mg.r * slope_w * alt_factor * underwater;
}

// How much of a flower field a place is in: 1 inside, 0 outside, the edge frayed - the rule the
// meadow's plants are placed by (tuft_place.comp field_w and crowd_noise: keep in step).
float rm_field_noise(vec2 p) {
    float n = 0.5 * sin(p.x * 1.5) * sin(p.y * 1.5);
    vec2  q = vec2(0.8 * p.x - 0.6 * p.y, 0.6 * p.x + 0.8 * p.y);
    n += 0.25 * sin(q.x * 3.03) * sin(q.y * 3.03);
    q = vec2(0.8 * q.x - 0.6 * q.y, 0.6 * q.x + 0.8 * q.y) * 2.02;
    n += 0.125 * sin(q.x * 3.045) * sin(q.y * 3.045);
    q = vec2(0.8 * q.x - 0.6 * q.y, 0.6 * q.x + 0.8 * q.y) * 2.03;
    n += 0.0625 * sin(q.x * 3.015) * sin(q.y * 3.015);
    q = vec2(0.8 * q.x - 0.6 * q.y, 0.6 * q.x + 0.8 * q.y) * 2.01;
    n += 0.03125 * sin(q.x * 3.06) * sin(q.y * 3.06);
    q = vec2(0.8 * q.x - 0.6 * q.y, 0.6 * q.x + 0.8 * q.y) * 2.04;
    n += 0.015625 * sin(q.x * 3.015) * sin(q.y * 3.015);
    return n;
}
// (the limit of the meadow's cut by size on the screen rides in F.w's fraction - scene_ubo.glsl)
float g_meadow_lim = 0.0;
float rm_flower_field(vec2 xz) {
    float w = 0.0;
    for (int i = 0; i < 4; ++i) {
        vec4 F = scene.flower_field[i];
        if (F.z <= 0.0) continue;
        g_meadow_lim = fract(F.w * 2.0) * 0.5;
        F.w = floor(F.w * 2.0) * 0.5;
        float d = distance(xz, F.xy);
        if (d > F.z + F.w) continue;
        w = max(w, 1.0 - smoothstep(F.z - F.w, F.z, d + rm_field_noise(xz * 0.07) * F.w));
    }
    return w;
}

// The share of the meadow's clumps that the cut by size on the screen has taken at distance d
// (engine/veg_lod.h meadow_gone, tuft_place.comp steps 5: keep in step - the numbers are the
// meadow's in plant_gpu.cpp: height 0.66 m, range 230 m, thinning from 0.12 to 0.50 of it, a
// fifth keeps its size). Call rm_flower_field first.
float rm_meadow_gone(float d) {
    if (g_meadow_lim <= 0.0) return 0.0;
    float f = 1.0 - clamp((d - 0.12 * 230.0) / ((0.50 - 0.12) * 230.0), 0.0, 1.0);
    float grown = inversesqrt(max(0.20 + 0.80 * f * f, 0.05));
    float r = clamp(0.66 * grown / max(d, 0.1) / g_meadow_lim, 0.0, 1.0);
    return 1.0 - r * r;
}

// Castle road, as on the mesh terrain (cube.frag "Castle road"): exact XZ
// distance to the road polyline in the scene UBO gives the cobble / dirt-
// verge weights; the bisector-partitioned second loop gives a road-space
// UV (across, along) that stays continuous through the bends, so the
// cobble rows follow the curve. Returns (road_w, verge_w).
// How much a bomb crater has destroyed the surface at q (1 in the bowl,
// fading out over the rim): paving and verge give way to the crater mud.
float crater_cover(vec2 q) {
    float c = 0.0;
    int nc = int(scene.crater_info.x + 0.5);
    for (int i = 0; i < nc && i < 24; ++i) {
        float r = length(q - scene.craters[i].xz) / max(scene.craters[i].w, 0.5);
        c = max(c, 1.0 - smoothstep(1.05, 1.45, r));
    }
    return c;
}
// [bomb 2026-12-03] The earth of a bomb's crater over whatever colour the ground had at `pos`: getMaterial ends with it,
// and the main ground lays it once more over what it adds to the material afterwards (the turf's colour under the
// grass, the far fields, the woods' floor: terrain_rm_main_light.glsl) - a crater's floor came out green.
vec3 crater_earth(vec3 col, vec3 pos) {
    int nc = int(scene.crater_info.x + 0.5);
    for (int i = 0; i < nc && i < 24; ++i) {
        vec4  c  = scene.craters[i];
        vec2  dv = pos.xz - c.xz;
        float r  = length(dv) / max(c.w, 0.5);
        if (r > 2.1) continue;
        float ang = atan(dv.y, dv.x);
        float ray = noise2(vec2(ang * 4.0 + c.x * 0.37, c.z * 0.37)) * 0.65 +
                    noise2(vec2(ang * 11.0 - c.z * 0.21, c.x * 0.21)) * 0.35;      // ejecta rays
        float n1 = tile_noise2(pos.xz, 1.7, vec2(3.0)), n2 = tile_noise2(pos.xz, 6.3, vec2(0.0));
        float bowl   = 1.0 - smoothstep(0.82, 1.06 + 0.12 * (n1 - 0.5), r);
        float ejecta = (1.0 - smoothstep(1.0, 1.15 + 0.9 * ray, r)) * (1.0 - bowl);
        // [bomb 2026-12-03] only earth: the thrown earth round the hole is dry and lighter (and covers all of what was
        // there out to 1.5 radii - no grass is placed on it either, tuft_place.comp), the bowl dark and churned, its
        // middle scorched black, the rim's crest pale where the dry subsoil came up.
        vec3  soil = vec3(0.20, 0.155, 0.105) * mix(0.72, 1.20, n1) * mix(0.85, 1.1, n2);
        vec3  mud  = vec3(0.070, 0.050, 0.033) * mix(0.70, 1.30, n2) * mix(0.85, 1.15, n1);
        mud = mix(vec3(0.012, 0.011, 0.010), mud, smoothstep(0.10, 0.62 + 0.25 * (ray - 0.5), r));
        float crest = (1.0 - smoothstep(0.0, 0.14, abs(r - 1.04))) * 0.5;
        float apron = max(ejecta, (1.0 - smoothstep(1.35, 1.6 + 0.2 * (n1 - 0.5), r)) * (1.0 - bowl));
        col = mix(col, soil, apron * 0.96);
        col = mix(col, mud, bowl);
        col = mix(col, vec3(0.27, 0.22, 0.16) * mix(0.8, 1.15, n2), crest);
    }
    return col;
}
// [bomb 2026-12-03] WHAT A BOMB LEAVES OF A ROAD at q (1: the paving as it was, 0: gone). In the bowl and on its rim
// nothing; round it the asphalt has broken into slabs (1.3 m pieces: the nearer the hole the more of them are gone,
// thrown out with the earth) and what stays is cracked along the pieces' edges out to two radii. The main ground
// multiplies the highway's paving and verge by it (terrain_rm_main_ground.glsl): the crater's earth shows through.
float crater_road_left(vec2 q) {
    float left = 1.0;
    int nc = int(scene.crater_info.x + 0.5);
    for (int i = 0; i < nc && i < 24; ++i) {
        vec4  c = scene.craters[i];
        vec2  dv = q - c.xz;
        float rc = max(c.w, 0.5);
        if (dot(dv, dv) > rc * rc * 4.4) continue;
        vec2  cell = floor(q / 1.3), f = fract(q / 1.3);
        float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
        float rcell = length((cell + 0.5) * 1.3 - c.xz) / rc;
        float keep = step(h, smoothstep(1.12, 1.62, rcell));                // (this slab is still there)
        float e = min(min(f.x, 1.0 - f.x), min(f.y, 1.0 - f.y)) * 1.3;      // (metres to the slab's edge)
        float crack = (1.0 - smoothstep(0.012, 0.05, e + (noise2(q * 5.0) - 0.5) * 0.03)) * (1.0 - smoothstep(1.5, 2.05, rcell));
        float r = length(dv) / rc;
        left = min(left, keep * (1.0 - 0.9 * crack) * smoothstep(1.06, 1.16, r));
    }
    return left;
}
vec2 roadWeights(vec2 q, out vec2 road_uv, out vec2 r_dir) {
    road_uv = vec2(0.0);
    r_dir = vec2(0.0, 1.0);
    if (RMDBG(4194304)) return vec2(0.0);                 // profiling: no material (see getMaterial)
    int rn = int(scene.road_info.x + 0.5);
    if (rn < 2 || any(lessThan(q, scene.road_bbox.xy)) || any(greaterThan(q, scene.road_bbox.zw)))
        return vec2(0.0);
    float best = 1e9;
    for (int i = 0; i < 63; ++i) {
        if (i + 1 >= rn) break;
        vec2 a = scene.road_pts[i].xz, b = scene.road_pts[i + 1].xz;
        vec2 ab = b - a;
        float s = clamp(dot(q - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);
        vec2 dv = q - (a + ab * s);
        best = min(best, dot(dv, dv));
    }
    float rd = sqrt(best);
    float hw = scene.road_info.y, vw = scene.road_info.z;
    if (rd > hw + vw + 1.5) return vec2(0.0);
    // The main road runs straight through a junction: wherever a pixel lies
    // on the main road's paving, the main road's rows are used; the side
    // road's paving only starts at the main road's edge.
    int sp0 = int(scene.road_info.w + 0.5) / 128, sp1 = int(scene.road_info.w + 0.5) % 128;
    float best_lat = 1e9, r_along = 0.0;
    float main_lat = 1e9, main_along = 0.0; vec2 main_dir = vec2(0.0, 1.0);
    for (int i = 0; i < 63; ++i) {
        if (i + 1 >= rn) break;
        vec2 a = scene.road_pts[i].xz, b = scene.road_pts[i + 1].xz;
        // The side road comes back along its own points: only its outward
        // half lays the paving rows (the way back would mirror them).
        int sp_tip = sp0 + (sp1 - sp0) / 2;
        if (i >= sp_tip && i < sp1) continue;
        vec2 sd = normalize(b - a);
        // At the dead end the neighbouring points coincide (the polyline
        // turns straight back): there the segment's own direction is used,
        // and the last segment carries on past its end to cover the tip.
        vec2 ta_r = b - scene.road_pts[max(i - 1, 0)].xz;
        vec2 tb_r = scene.road_pts[min(i + 2, rn - 1)].xz - a;
        bool dead_end = dot(tb_r, tb_r) < 1e-4;
        vec2 ta = dot(ta_r, ta_r) < 1e-4 ? sd : normalize(ta_r);
        vec2 tb = dead_end ? sd : normalize(tb_r);
        float da = dot(q - a, ta), db = dot(q - b, tb);
        if (da < 0.0 && i > 0) continue;
        if (db > 0.0 && i + 2 < rn && !dead_end) continue;
        float lat = sd.x * (q - a).y - sd.y * (q - a).x;
        float f = da / max(da - db, 1e-4);
        bool spur = i >= sp0 && i < sp1;
        if (!spur && abs(lat) < abs(main_lat)) {
            main_lat = lat;
            main_along = mix(scene.road_pts[i].w, scene.road_pts[i + 1].w, f);
            main_dir = normalize(mix(ta, tb, clamp(f, 0.0, 1.0)));
        }
        if (abs(lat) < abs(best_lat)) {
            best_lat = lat;
            r_along = mix(scene.road_pts[i].w, scene.road_pts[i + 1].w, f);
            r_dir = normalize(mix(ta, tb, clamp(f, 0.0, 1.0)) + sd * 1e-3);
        }
    }
    if (abs(main_lat) < hw + 0.35) { best_lat = main_lat; r_along = main_along; r_dir = main_dir; }
    float g_tile = RM_ROAD_TILE;
    if (best_lat < 1e8) road_uv = vec2(best_lat, r_along) / g_tile;
    float jit = (noise2(q * 1.7) - 0.5) * 0.45 + (noise2(q * 0.31 + 17.0) - 0.5) * 0.6;
    float road_w  = 1.0 - smoothstep(hw - 0.12, hw + 0.12, rd + jit);
    float verge_w = (1.0 - smoothstep(hw + 0.4 * vw, hw + vw + 0.5, rd + jit * 1.6)) * (1.0 - road_w);
    return vec2(road_w, verge_w) * (1.0 - crater_cover(q));
}

// Layered material: rock base, grass on flats, snow up high (with
// noise-broken transition), sand near the floor. Multi-frequency
// noise (`nz`) breaks regularity in the transition lines.
#ifdef VIBE_BAKE
float g_bake_cam_d = 0.0;       // the level's distance, where the material asks how far the camera is (terrain_rm_bake.glsl)
#endif
// The palette's bands by height (close by): the caller may hand over the height of the scan
// shown at the point (0..1) and how much of the rule to apply (1 near .. 0 far); then rock comes
// up through the earth stone by stone, and sand lies in the scan's hollows first, instead of
// the bands fading through each other (rm_height_blend). -1: plain cross-fades.
float g_mat_h = -1.0, g_mat_hk = 0.0;
float g_mat_snow = 0.0;      // (getMaterial's summer snow there: the scan's tint gives way under it - terrain_rm_main_light.glsl)
vec3  g_mat_nm = vec3(0.0, 1.0, 0.0);   // the landscape's normal at ~6 m for the summer snow (set by the caller near the snow line)
bool  g_mat_nm_ok = false;
// The ground layers close by (terrain_rm_main_ground.glsl "GROUND LAYERS"): the rock layer's colour and how far it
// stands in for the palette's rock, the scree's colour and share, the turf scan round its mean and its share.
float g_gl_lw = 0.0, g_gl_scree_w = 0.0, g_gl_turf_w = 0.0;
vec3  g_gl_rock_c = vec3(0.0), g_gl_scree_c = vec3(0.0), g_gl_turf_k = vec3(1.0);
#include "sandstone_region.glsl"   // where the white sandstone is (sand_ground): getMaterial's sandy-cream ground
#include "heath_region.glsl"       // where the heath grows (heath_cover): the ground under it, its colour from afar (terrain_rm_main_light.glsl)
float rm_band(float h_under, float h_over, float w) {
    if (g_mat_h < 0.0 || g_mat_hk <= 0.0 || w <= 0.001 || w >= 0.999) return w;
    return mix(w, rm_height_blend(h_under, h_over, w), g_mat_hk);
}
vec3 getMaterial(vec3 pos, vec3 nor) {
    // Profiling (VIBE_RM_SKIP bit 4194304, with 1, 2 and 512): the ground without its material -
    // one colour, no road, no highway surface. What is left is the light; the difference is the
    // most a baked ground texture could save.
    if (RMDBG(4194304)) return vec3(0.09, 0.10, 0.06);
    float slope = nor.y;
    float h = pos.y;
    float nz = tile_noise2(pos.xz, 0.04, vec2(0.0)) * tile_noise2(pos.xz, 0.005, vec2(0.0));
    vec3 rock  = scene.rm_rock.rgb;
    if (g_gl_lw > 0.0) rock = mix(rock, g_gl_rock_c, g_gl_lw);            // (ground layers: the rock scan itself close by)
    // Dry earth .. green ground (settings palette). `green amount` pushes
    // the noise toward green (0 = the old mostly-brown mix).
    float gmix = clamp(mix(nz, 1.0, scene.rm_ground_dry.w) + (nz - 0.25) * 0.5, 0.0, 1.0);
    vec3 grass = mix(scene.rm_ground_dry.rgb, scene.rm_ground_green.rgb, gmix);
    // GRASS BY ALTITUDE (2026-12-06; scene_ubo.glsl grass_alt_dry): the green ground and the grass on it a little
    // yellower toward the snow line as it lies HERE (snow_line_start: the snow mask below begins there), fresh along
    // the stream and by the water. The blades take the same (scatter.vert / scatter.frag). Here for the wider
    // world's green, further down for the grass's own colour.
    // (the snow asks the LANDSCAPE's slope and aspect - g_mat_nm, the caller's coarse normal - not the pixel's: see below)
#ifdef VIBE_WATER
    vec3  nor_snow = nor;                       // (the water build is at SPIR-V's id limit: the pixel's normal there, as before)
#else
    vec3  nor_snow = g_mat_nm_ok ? g_mat_nm : nor;
#endif
    float snow_line = snow_line_start(nz, nor_snow.z);      // (THE SUMMER SNOW LINE: snow_line.glsl)
    float alt_dry = grass_alt_dry(pos.xz, h, snow_line);
    grass = grass_alt_tint(grass, alt_dry);
    vec3 snow  = vec3(0.62, 0.65, 0.70);
    vec3 sand  = scene.terrain_sand_color.rgb;
    vec3 col = rock;
    // (earth over rock: the earth fills the scan's low places, the rock's high places stand through)
    col = mix(col, grass, 1.0 - rm_band(0.5, g_mat_h, 1.0 - smoothstep(0.5, 0.8, slope)));
    if (g_gl_scree_w > 0.0) col = mix(col, g_gl_scree_c, g_gl_scree_w);   // (ground layers: scree between turf and rock)
    // THE SUMMER SNOW (snow_line.glsl: one rule for every consumer): soft by height over kSnowBand from where it
    // starts HERE - lower on a face turned north, higher on one turned south, moved by the slow noise - and none on
    // a steep face.
    // (2026-12-11, terr3 - "white flecks over green inside the band": the line's aspect term (+-16 m by nor.z) and the
    //  slope gate read the PIXEL's normal, landscape octaves down to centimetres and the close relief. On every clod
    //  the face turned north had the line up to 30 m lower than the face turned south, inside a 20 m band: snow on
    //  one side of each bump, green on the other - flecks from any distance. Now both ask the landscape's own normal
    //  at about 6 m (g_mat_nm: terrain_rm_main_light.glsl, before this call); the pixel's normal still shades it.)
    float snowMask = smoothstep(snow_line, snow_line + kSnowBand, h)
                   * smoothstep(0.3, 0.7, nor_snow.y);
    if (snowMask > 0.001) snowMask *= stream_snow_clear(pos.xz) * sand_snow_keep(pos.xz);     // (none in the dry white sandstone country, thinning out in patches round it: sandstone_region.glsl)
    g_mat_snow = snowMask;
    col = mix(col, snow, snowMask);
    float beachMask = smoothstep(2.5, 1.0, h) * smoothstep(0.5, 0.9, slope);
    col = mix(col, sand, rm_band(g_mat_h, 0.42, beachMask));       // (sand in the hollows first)
    // Grass-density green tint — drives the ground colour where the
    // raymarched grass pass (grass_raymarch.frag) would place blades.
    // Two colours (close + far) blend with camera distance so meadows
    // can read as bright lit-green near the player and a darker
    // muted hue at distance (or whatever the user picks).
    float grass_amt = grassEligibility(pos.xz, pos.y);
#ifdef VIBE_BAKE
    float cam_d     = g_bake_cam_d;      // (the baked ground texture: the level's own distance - terrain_rm_bake.glsl)
#else
    float cam_d     = distance(pos, scene.camera_pos.xyz);
#endif
    // Red sand (terra rossa): irregular patches on flats and gentle slopes
    // below the snow, thinner where grass grows thick; a reddish stain
    // also creeps onto the dry slopes around them.
    float red_amt = scene.rm_ground_green.w;
    if (red_amt > 1e-3) {
        float rs = 1.0 / max(scene.rm_red_sand.w, 0.2);
        vec2  rq = pos.xz * rs;
        float rn = tile_noise2(pos.xz, 0.018 * rs, vec2(41.0)) * 0.6 + tile_noise2(pos.xz, 0.071 * rs, vec2(7.0)) * 0.28 + tile_noise2(pos.xz, 0.31 * rs, vec2(0.0)) * 0.12;
        float patchm = smoothstep(0.66 - 0.16 * red_amt, 0.80 - 0.14 * red_amt, rn);
        float flat_w = smoothstep(0.55, 0.85, slope);
        float alt_w  = 1.0 - smoothstep(55.0, 80.0, h);
        float red_w  = patchm * flat_w * alt_w * (1.0 - 0.65 * grass_amt) * min(1.0, red_amt * 1.4) * 0.85;
        vec3 red = scene.rm_red_sand.rgb * mix(0.85, 1.15, tile_noise2(pos.xz, 0.9, vec2(0.0)));
        col = mix(col, red, rm_band(g_mat_h, 0.42, red_w));
        // Stain on the bare dry ground around the patches.
        col = mix(col, col * mix(vec3(1.0), scene.rm_red_sand.rgb / max(dot(scene.rm_red_sand.rgb, vec3(0.333)), 1e-3), 0.35),
                  smoothstep(0.45, 0.65, rn) * (1.0 - grass_amt) * alt_w * red_amt * 0.35);
    }
    // Same anchor distances the grass-blade alpha ramp uses, so the
    // blade-fade and the ground-tint transition stay aligned.
    // Far anchor from rt_.grass_ground_tint_far_distance (UI slider,
    // packed into grass_color_ground_far.w). Near anchor is 0 so the
    // close→far ramp is one continuous gradient — no slope-spike
    // inflection band that reads as a hard line. Matches grass.
    float tint_far  = max(50.0, scene.grass_color_ground_far.w);
    float ground_t  = smoothstep(0.0, tint_far, cam_d);
    vec3 ground_base = mix(scene.grass_color_ground.rgb,
                            scene.grass_color_ground_far.rgb,
                            ground_t);
    vec3 grass_top  = mix(ground_base, ground_base * 0.7, nz);
    // THE MEADOW IS NOT ONE GREEN (2026-11-29, the owner: "make it nicer and more beautiful"). A
    // hillside of grass was a single colour, darker and lighter only: from fifty metres a green
    // carpet. Real grassland lies in patches of its own making - the sward thin and sun-bleached
    // to an olive straw on the dry rises and the steeper ground, deep and cool where water
    // gathers (the hollows, the banks within a few metres of the water's level). Two slow
    // fields (about 90 m and 27 m) say where; the ground's slope and its height over the water
    // push them the way the land would.
    // (scene_ubo.glsl meadow_tint: the grass's blades take the same - scatter.frag, grass_raymarch.frag)
    grass_top = meadow_tint(grass_top, pos.xz, pos.y, slope);
    grass_top = grass_alt_tint(grass_top, alt_dry);      // (GRASS BY ALTITUDE, above)
    float tint_str  = clamp(scene.grass_color_ground.w, 0.0, 1.0);
    col = mix(col, grass_top, grass_amt * tint_str);
#ifndef VIBE_WATER
    // Grass floor: close up, what shows between the blades is the matted
    // base of the lawn - old flattened leaves in the blades' own shadow -
    // not soil in the meadow's (much lighter) far colour. Gaps between the
    // blades then read as more grass. Fades out with distance, where the
    // tint above stands in for the whole lawn. Shading only (not the march).
    if (grass_amt > 0.2 && cam_d < 45.0) {
        float fw = smoothstep(0.2, 0.65, grass_amt) * (1.0 - smoothstep(14.0, 45.0, cam_d)) * 0.85;
        // Two sets of fine streaks: leaves lying this way and that.
        float s1 = tile_noise2_rot(pos.xz, vec3(4.0, 3.0, 5.0), vec2(70.0, 7.0), vec2(0.0));
        float s2 = tile_noise2_rot(pos.xz, vec3(-7.0, 24.0, 25.0), vec2(70.0, 7.0), vec2(31.0));
        float th = mix(0.5, max(s1, s2), 1.0 - smoothstep(6.0, 20.0, cam_d));   // (finer than a pixel further out)
        vec3 lo = scene.grass_color_bottom.rgb * 0.55;
        vec3 hi = mix(scene.grass_color_bottom.rgb, scene.grass_color_top.rgb, 0.6);
        vec3 fl = mix(lo, hi, smoothstep(0.45, 0.95, th));
        // (ground layers: the matted turf scan in the floor's own colour, in place of the drawn streaks)
        if (g_gl_turf_w > 0.0) fl = mix(fl, mix(lo, hi, 0.75) * 0.9 * g_gl_turf_k, min(g_gl_turf_w * 1.3, 1.0));
        // Dry litter: under the dry-stalk patches (grass_blades.glsl), and a little everywhere.
        vec3 straw = dot(scene.grass_color_top.rgb, vec3(0.3333)) * vec3(1.90, 1.55, 0.75);
        fl = mix(fl, straw * 0.6, smoothstep(0.66, 0.71, gs_type_noise(pos.xz)) * 0.5 + 0.12 * smoothstep(0.7, 0.95, s1));
        col = mix(col, grass_alt_tint(fl, alt_dry), fw);
    }
#endif

    // THE WHITE SANDSTONE COUNTRY (sandstone_region.glsl sand_ground; the formations on it:
    // rock_sandstone.cpp): the ground between the formations is sand weathered out of them -
    // cream, a little pink in places - lying in the scan's hollows first; steep ground there is
    // the pale rock itself. Its grass is thinned where the grass mask is made (terrain_textures.cpp).
    {
        float sw = sand_ground(pos.xz);
        if (sw > 0.001) {
            // (2026-12-01, second pass - "a flat, bland near-white": warm buff sand, its tone wandering
            //  at three scales between buff, a pinkish and a pale cream; drifts of paler wind-blown
            //  sand; darker, damper sand in the hollows - the scan's low places and the slow dips)
            float sn = tile_noise2(pos.xz, 0.07, vec2(19.0)), sn2 = tile_noise2(pos.xz, 0.011, vec2(23.0)), sn3 = tile_noise2(pos.xz, 0.33, vec2(29.0));
            vec3  buff  = vec3(0.47, 0.35, 0.22), pinkb = vec3(0.50, 0.33, 0.24), pale = vec3(0.56, 0.47, 0.33);
            vec3  sandc = mix(buff, pinkb, smoothstep(0.50, 0.80, sn2));
            sandc = mix(sandc, pale, smoothstep(0.55, 0.85, sn) * 0.7);                     // drifts
            sandc *= mix(0.88, 1.08, sn3);
            float hollow = (g_mat_h >= 0.0 ? smoothstep(0.45, 0.15, g_mat_h) : 0.0) * 0.6 + smoothstep(0.45, 0.25, sn) * 0.4;
            sandc = mix(sandc, sandc * vec3(0.72, 0.66, 0.62), clamp(hollow, 0.0, 1.0) * 0.8);   // damp hollows
            // (2026-12-01, fourth pass - "the steep faces read grey": the slopes between the flats and
            //  the cliffs were a dull brown mixed by sw, whose 28 m noise (0.62 .. 1) let the grey
            //  rock show through. Now the layered cream sandstone itself - the formations' palette
            //  from level strata in the world (sandstone_region.glsl sand_strata_key), as the cliffs
            //  - at full weight once in the country.)
            float sw_in = smoothstep(0.0, 0.35, sw);
            vec3  srock = sand_key_colour(sand_strata_key(pos, nor, max(cam_d, 1.0) * 0.0016)) * 0.66 * mix(0.9, 1.06, sn);
            float flat_s = smoothstep(0.55, 0.85, slope);
            col = mix(col, srock, sw_in * (1.0 - flat_s));
            col = mix(col, sandc, rm_band(g_mat_h, 0.42, sw * flat_s * (1.0 - 0.5 * grass_amt)));
            // THE QUARRY's working ground (quarry_region.glsl qr_haul: the pit's floor, the yard, the
            // ramp): crushed sand and stone driven hard - paler, greyer, finer than the sand round it;
            // darker bands where the wheels run (along x, the yard's lanes), oil and wet patches.
            float qh = qr_haul(pos.xz) * flat_s;
            if (qh > 0.001) col = mix(col, qr_grit(pos.xz, cam_d), qh);      // (quarry_region.glsl qr_grit; the light pass lays it again over the scan's tint)
        }
    }

    // Two-region shore tint — grass-area gets one colour, bare-
    // terrain gets another. Both fade smoothly with height above the
    // water level. Each is gated by grass_amt so they never compete.
    float h_above_water = max(0.0, pos.y - scene.water_params.y);
    {
        // Grass-area shore tint (rt_.terrain_shore_*).
        float ts_strength = scene.terrain_shore_color.a;
        if (ts_strength > 1e-3 && grass_amt > 0.001) {
            float ts_fade = max(0.05, scene.terrain_shore_params.x);
            float ts_w = 1.0 - smoothstep(0.0, ts_fade, h_above_water);
            col = mix(col, scene.terrain_shore_color.rgb,
                      ts_w * ts_strength * grass_amt);
        }
    }
    {
        // Bare-terrain shore tint (rt_.terrain_shore_general_*).
        float gt_strength = scene.terrain_shore_general_color.a;
        if (gt_strength > 1e-3 && grass_amt < 0.999) {
            float gt_fade = max(0.05, scene.terrain_shore_general_params.x);
            float gt_w = 1.0 - smoothstep(0.0, gt_fade, h_above_water);
            col = mix(col, scene.terrain_shore_general_color.rgb,
                      gt_w * gt_strength * (1.0 - grass_amt));
        }
    }
    // Ground saturation (settings).
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = max(mix(vec3(lum), col, scene.rm_rock.w), vec3(0.0));
    // Bomb craters (scene.craters): churned, wet mud in the bowl - darkest
    // at the bottom where water collects - and dry thrown earth on the rim,
    // reaching out in irregular rays. Applied after everything else so no
    // grass / sand tint survives in the hole.
    col = crater_earth(col, pos);
    // Winter: snow on everything that faces up (not on the lake bed).
    {
        float sc = snow_cover(nor, pos);
        if (scene.water_params.x > 0.5 && pos.y < scene.water_params.y) sc = 0.0;
        col = mix(col, vec3(0.86, 0.89, 0.93), sc);
    }
    return col;
}

// Cheap raymarch for water-reflection rays. Same conservative-step
// heightfield trace as `raymarch()` but with a fixed reduced step
// count (the reflected rays usually hit within 30-50 steps because
// the surface is close to the camera). Skips jitter to avoid
// per-pixel reflection noise that wouldn't denoise temporally.
float raymarchReflect(vec3 ro, vec3 rd) {
    float maxH = terrainMaxHeight();
    float t = 0.0;
    if (ro.y > maxH && rd.y >= 0.0) return -1.0;
    if (ro.y > maxH) {
        t = (ro.y - maxH) / max(-rd.y, 1e-4);
    }
    const int kReflSteps = 64;
    const float kReflStep = 0.5;     // slightly aggressive
    for (int i = 0; i < kReflSteps; ++i) {
        vec3 pos = ro + t * rd;
        float h = pos.y - terrainM_lod(pos.xz, t);
        if (abs(h) < 0.005 * t) break;     // looser threshold than primary
        if (t > 800.0) return -1.0;        // shorter range than primary
        t += kReflStep * h;
    }
    return t;
}

// === Mesh-terrain heightmap marches (water-only mode) ===============
// Defined here (after the Scene UBO) so they can read
// scene.terrain_local_info.y = mesh max height + pad for the empty-air
// early-out. The baked mesh is smooth (bilinear texels), so an
// aggressive height-proportional step + the air skip keep these cheap
// — the same tricks the FBM marcher uses to stay off the TDR watchdog.
float raymarchMesh(vec3 ro, vec3 rd, float t_max) {
    float maxH = scene.terrain_local_info.y;
    if (ro.y > maxH && rd.y >= 0.0) return -1.0;
    float t = 0.0;
    if (ro.y > maxH) t = (ro.y - maxH) / max(-rd.y, 1e-4);
    for (int i = 0; i < 96; i++) {
        vec3 p = ro + rd * t;
        if (p.y > maxH && rd.y >= 0.0) return -1.0;
        float h = p.y - meshHeight(p.xz);
        if (h < 0.012 * t + 0.05) return t;
        t += max(0.5 + t * 0.012, h * 0.85);
        if (t > t_max) break;
    }
    return -1.0;
}
// Reflection ray over the baked heightmap (one texture fetch per step).
// Steps grow with distance so 96 of them reach the far mountains; a ray
// that runs out of steps or range is a MISS (the old FBM version returned
// wherever it had got to, which painted a dark sheet over the lake).
// `lod` 0..1 (2026-11-29, the water's distance LOD): the reflection in water FAR from the eye. A
// pixel of water 300 m off covers a metre or more of surface, and what it mirrors is seen
// through that blur: the march takes steps up to four times as long, at most a third as many,
// and three bisections. 0: as it was.
float raymarchReflectHM(vec3 ro, vec3 rd, float lod) {
    float maxH = terrainMaxHeight();
    if (rd.y >= 0.0 && ro.y > maxH) return -1.0;
    float t = 0.5 + 2.0 * lod, t_prev = 0.0;
    float stride = 1.0 + 3.0 * lod;
    int n_max = int(mix(96.0, 30.0, lod)), n_bis = lod > 0.5 ? 3 : 5;
    for (int i = 0; i < n_max; ++i) {
        vec3 p = ro + rd * t;
        if (p.y > maxH && rd.y >= 0.0) return -1.0;
        if (any(greaterThan(abs(p.xz), vec2(kHeightmapSide * 0.5 - 2.0)))) return -1.0;
        float h = p.y - meshHeight(p.xz);
        if (h < 0.0) {
            float a = t_prev, b = t;
            for (int k = 0; k < n_bis; ++k) {
                float m = 0.5 * (a + b);
                vec3 q = ro + rd * m;
                if (q.y - meshHeight(q.xz) > 0.0) a = m; else b = m;
            }
            return a;
        }
        t_prev = t;
        t += max((0.6 + t * 0.03) * stride, h * 0.6);
        if (t > 1600.0) break;
    }
    return -1.0;
}
float raymarchReflectHM(vec3 ro, vec3 rd) { return raymarchReflectHM(ro, rd, 0.0); }
float raymarchReflectMesh(vec3 ro, vec3 rd) {

    float maxH = scene.terrain_local_info.y;
    if (ro.y > maxH && rd.y >= 0.0) return -1.0;
    float t = 0.0;
    if (ro.y > maxH) t = (ro.y - maxH) / max(-rd.y, 1e-4);
    for (int i = 0; i < 64; i++) {
        vec3 p = ro + rd * t;
        if (p.y > maxH && rd.y >= 0.0) return -1.0;
        float h = p.y - meshHeight(p.xz);
        if (h < 0.04 * t + 0.1) return t;
        t += max(0.8 + t * 0.02, h * 0.9);
        if (t > 700.0) break;
    }
    return -1.0;
}
float calcShadowMesh(vec3 pos, vec3 sunDir) {
    float t = 1.5;
    for (int i = 0; i < 18; i++) {
        vec3 p = pos + sunDir * t;
        if (p.y > scene.terrain_local_info.y) break;
        if (p.y - meshHeight(p.xz) < 0.0) return 0.0;
        t += 3.0 + t * 0.15;
        if (t > 140.0) break;
    }
    return 1.0;
}


#include "road_at.glsl"      // the anti-tiling of the tiled ground scans (rm_at, rm_at_normal, rm_at_albedo, rm_det_sample; shared with cube.frag)
// A SLOPE'S OWN PROJECTION for the rock and scree scans (2026-12-09). A scan laid from above is stretched down a
// slope by 1 / n.y, one laid on the wall by 1 / sqrt(1 - n.y^2): at 45 degrees both are 1.4 times as long as wide
// and their blend is a smear of two. So between the ground plane and the wall there is a third plane, tilted 45
// degrees toward the slope's side (x or z, whichever the normal leans to more): the scan is stretched by a tenth at most
// where the slope faces along an axis, by about a sixth where it faces between two. uv0 = the plane the normal is nearest to, uv1 / w1 = the next one and its share where two meet
// (0: one sample). k0 / k1: how the scan's normal turns into the ground's frame (dT = x on the surface, dB = -z):
// xy' = (k.x * n.x + k.y * n.y, k.z * n.x + k.w * n.y). The top plane is the old one: level ground is untouched.
void rm_slope_proj(vec3 p, vec3 n, out vec2 uv0, out vec2 uv1, out float w1, out vec4 k0, out vec4 k1) {
    bool  ax = abs(n.x) > abs(n.z);
    float s  = ax ? (n.x < 0.0 ? -1.0 : 1.0) : (n.z < 0.0 ? -1.0 : 1.0);
    vec2  dg = ax ? vec2(p.z, (p.y - s * p.x) * 0.70711) : vec2(p.x, (p.y - s * p.z) * 0.70711);
    vec2  wl = ax ? p.zy : p.xy;
    vec4  kt = vec4(1.0, 0.0, 0.0, 1.0);
    vec4  ks = ax ? vec4(0.0, s, -1.0, 0.0) : vec4(1.0, 0.0, 0.0, -s);       // (the tilted plane and the wall turn alike)
    float a = smoothstep(0.86, 0.94, n.y);       // 1: the ground plane
    float b = smoothstep(0.32, 0.44, n.y);       // 0: the wall
    if (a > 0.5)      { uv0 = p.xz; k0 = kt; uv1 = dg; k1 = ks; w1 = 1.0 - a; }
    else if (b > 0.5) { uv0 = dg; k0 = ks; if (a > 0.0) { uv1 = p.xz; k1 = kt; w1 = a; } else { uv1 = wl; k1 = ks; w1 = 1.0 - b; } }
    else              { uv0 = wl; k0 = ks; uv1 = dg; k1 = ks; w1 = b; }
}
vec4 rm_slope_turn(vec4 n, vec4 k) {
    vec2 v = n.xy - 0.5;
    return vec4(vec2(k.x * v.x + k.y * v.y, k.z * v.x + k.w * v.y) + 0.5, n.zw);
}
// rm_det_sample on the slope's own plane(s): sc tiles a metre, off the layer's own shift.
void rm_det_sample_slope(int idx, vec3 p, vec3 pn, float sc, vec2 off, float lod, out vec4 n, out vec3 a) {
    vec2 u0, u1; float w1; vec4 k0, k1;
    rm_slope_proj(p, pn, u0, u1, w1, k0, k1);
    rm_det_sample(idx, u0 * sc + off, lod, n, a);
    n = rm_slope_turn(n, k0);
    if (w1 > 0.02) {
        vec4 n2; vec3 a2;
        rm_det_sample(idx, u1 * sc + off, lod, n2, a2);
        n = mix(n, rm_slope_turn(n2, k1), w1); a = mix(a, a2, w1);
    }
}
