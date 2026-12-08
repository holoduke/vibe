// terrain_rm_water.glsl - part of terrain_raymarch.frag (included there, in place; not a standalone shader).
// Water: flow, normals, foam pattern, ripples

// Cheap animated ocean normal — two scrolling sin/cos directions
// summed at slightly off-axis frequencies. `scale` multiplies the
// base frequencies (1.0 = ~30 m wavelengths; 2.0 = half-wavelength
// finer ripples; 0.5 = bigger sweeping waves).
// Lake-style multi-octave wave normal. Combines a low-frequency
// directional swell (wind blowing along +X) with three cross-direction
// chops, then layers two high-frequency ripples for the close-up
// detail. Each octave is biased toward sharper crests via a sin²-ish
// shape (we use cos for the analytical derivative, equivalent up to
// a phase shift). The result reads as proper lake water rather than
// the previous uniform sinusoidal grid.
// ---- Alternative water style: P_Malin "Where the River Goes" port -----
// Advected FBM-with-derivative normal, blended over two time slices for
// stable directional flow. Flow direction is sampled from the terrain
// gradient at the water plane (water flows downhill). Used when
// rt_.water_style >= 1.
//
// Original Shadertoy: https://www.shadertoy.com/view/4dlGW2 by P_Malin
float pm_hash(float p) {
    vec2 p2 = fract(vec2(p) * vec2(4.438975, 3.972973));
    p2 += dot(p2.yx, p2.xy + 19.19);
    return fract(p2.x * p2.y);
}
vec2 pm_hash2(float p) {
    vec3 p3 = fract(vec3(p) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 19.19);
    return fract((p3.xx + p3.yz) * p3.zy);
}
// Value noise + analytic XY derivative in one call (P_Malin's
// SmoothNoise_DXY). Returns (dx, dy, val).
vec3 pm_noise_dxy(vec2 o) {
    vec2 p = floor(o);
    vec2 f = fract(o);
    float n = p.x + p.y * 57.0;
    float a = pm_hash(n);
    float b = pm_hash(n + 1.0);
    float c = pm_hash(n + 57.0);
    float d = pm_hash(n + 58.0);
    vec2 f2 = f * f, f3 = f2 * f;
    vec2 t  = 3.0 * f2 - 2.0 * f3;
    vec2 dt = 6.0 * f  - 6.0 * f2;
    float u = t.x, v = t.y;
    float res = a + (b - a) * u + (c - a) * v + (a - b + d - c) * u * v;
    float dx  = (b - a) * dt.x + (a - b + d - c) * dt.x * v;
    float dy  = (c - a) * dt.y + (a - b + d - c) * u * dt.y;
    return vec3(dx, dy, res);
}
// 4-octave FBM with per-octave flow advection (P_Malin's FBM_DXY).
vec3 pm_fbm_dxy(vec2 p, vec2 flow, float ps, float df) {
    vec3 f = vec3(0.0);
    float tot = 0.0;
    float a = 1.0;
    for (int i = 0; i < 4; ++i) {
        p += flow;
        flow *= -0.75;
        vec3 v = pm_noise_dxy(p);
        f += v * a;
        p += v.xy * df;
        p *= 2.0;
        tot += a;
        a *= ps;
    }
    return f / tot;
}
// Two-slice time blend of an advected normal (P_Malin's
// SampleFlowingNormal). Returns vec4(normal_xyz, foam_amount).
vec4 pm_flowing_normal(vec2 uv, vec2 flow_rate, float foam, float time) {
    float mag = 2.5 / (1.0 + dot(flow_rate, flow_rate) * 5.0);
    float t0 = fract(time);
    float t1 = fract(time + 0.5);
    float i0 = floor(time);
    float i1 = floor(time + 0.5);
    float o0 = t0 - 0.5;
    float o1 = t1 - 0.5;
    vec2 uv0 = uv + pm_hash2(i0);
    vec2 uv1 = uv + pm_hash2(i1);
    float ga = 0.25 + (foam * -1.5);   // gradient ascent factor
    vec3 d0 = pm_fbm_dxy(uv0 * 20.0, flow_rate * 20.0 * o0, 0.75 + foam * 0.25, ga);
    vec3 d1 = pm_fbm_dxy(uv1 * 20.0, flow_rate * 20.0 * o1, 0.75 + foam * 0.25, ga);
    float fade = max(0.25, 1.0 - foam * 5.0);
    vec3 n0 = mix(vec3(0.0, 1.0, 0.0),
                   normalize(vec3(d0.x, mag, d0.y)), fade);
    vec3 n1 = mix(vec3(0.0, 1.0, 0.0),
                   normalize(vec3(d1.x, mag, d1.y)), fade);
    float w = abs(t0 - 0.5) * 2.0;
    vec3 n = normalize(mix(n0, n1, w));
    float foam_tex = mix(d0.z, d1.z, w) * fade;
    return vec4(n, foam_tex);
}
// Underwater depth at world XZ (P_Malin's GetFlowDistance, adapted).
// Returns 0 outside the water plane; positive metres below the surface.
float pm_flow_depth(vec2 wp, float water_y, float ray_t) {
    // Mesh-terrain mode: river flow follows the real mesh bed (texture
    // lookup) instead of the FBM, so flow/foam agree with the ground.
    if (scene.terrain_local_info.x > 0.5)
        return max(0.0, water_y - meshHeight(wp));
    return max(0.0, water_y - terrainM_lod(wp, ray_t));
}
// Full P_Malin GetFlowRate port. Returns vec3(flow.x, flow.y, foam).
// Flow is the local water velocity in XZ; foam is a 0..1 amount that
// rises in shallow / turbulent zones. The engine's water plane is
// flat so we treat +X as the nominal downstream and let the terrain
// gradient distort the flow from there.
vec3 pm_get_flow_rate(vec2 wp, float water_y, float ray_t) {
    // Sample depth at centre + 4 taps for the gradient.
    const float eps_g = 0.5;
    // (in one loop: one copy of the ground's height in the compiled shader, not five)
    float d_c = 0.0, d_xp = 0.0, d_xn = 0.0, d_zp = 0.0, d_zn = 0.0;
    RM_ONE_COPY for (int i = 0; i < 5; ++i) {
        vec2 o = i < 3 ? vec2(eps_g, 0.0) : vec2(0.0, eps_g);
        float d = pm_flow_depth(i == 0 ? wp : ((i & 1) == 1 ? wp + o : wp - o), water_y, ray_t);
        if (i == 0) d_c = d; else if (i == 1) d_xp = d; else if (i == 2) d_xn = d; else if (i == 3) d_zp = d; else d_zn = d;
    }
    // P_Malin's GetGradient is the derivative of (-terrainH) so it
    // points toward deeper water. Use that sign convention.
    vec2 grad = vec2(d_xp - d_xn, d_zp - d_zn) / (2.0 * eps_g);

    // Nominal downstream + gradient-driven push toward deeper water.
    // Gradient term falls off where it's already deep so eddies form
    // in shallow regions, not in the middle of the lake.
    vec2 base = vec2(1.0, 0.0);
    vec2 flow = base + grad * 40.0 / (1.0 + d_c * 1.5);
    // Slow down with depth — surface velocity is highest in shallows.
    flow *= 1.0 / (1.0 + d_c * 0.5);

    // Slow down BEHIND obstacles. dot(normalised_grad, -normalised_flow)
    // is +1 when flow runs into a rising bed → big slowdown; -1 when
    // the bed slopes away ahead → no slowdown. behind ∈ [0..1].
#ifndef VIBE_WATER
    // Compare squared lengths to avoid two sqrt() in the guard; if
    // both pass, use inversesqrt() to normalize and dot in one pass.
    float grad_l2 = dot(grad, grad);
    float flow_l2 = dot(flow, flow);
#else /* VIBE_WATER */
    float grad_len = length(grad);
    float flow_len = length(flow);
#endif /* VIBE_WATER */
    float behind = 0.0;
#ifndef VIBE_WATER
    if (grad_l2 > 1e-6 && flow_l2 > 1e-6) {
        float inv_g = inversesqrt(grad_l2);
        float inv_f = inversesqrt(flow_l2);
        behind = 0.5 - dot(grad * inv_g, -flow * inv_f) * 0.5;
#else /* VIBE_WATER */
    if (grad_len > 1e-3 && flow_len > 1e-3) {
        behind = 0.5 - dot(grad / grad_len,
                            -flow / flow_len) * 0.5;
#endif /* VIBE_WATER */
    }
    float slow = clamp(d_c * 5.0, 0.0, 1.0);
    slow = mix(slow * 0.9 + 0.1, 1.0, behind * 0.9);
    slow = 0.5 + slow * 0.5;
    flow *= slow;

    // Foam amount — concentrates where flow is fast over shallow
    // water (rapids/eddies). P_Malin's exact mapping.
#ifndef VIBE_WATER
    // Recover the (pre-`flow *= slow`) length from the squared length
    // computed above — one sqrt vs the previous length()+sqrt pair we
    // already paid; behind-test now uses inversesqrt so flow_len wasn't
    // computed there anymore.
    float flow_len = sqrt(flow_l2);
#else /* VIBE_WATER */
    // flow_len was already computed above; after `flow *= slow` the new
    // length is flow_len * slow. Skips a second length() (sqrt+dot) per
    // pixel. abs() of a non-negative length was a no-op — dropped.
#endif /* VIBE_WATER */
    float foam = flow_len * slow * 0.5;
    foam += clamp(foam - 0.4, 0.0, 1.0);
    foam = 1.0 - pow(max(0.0, d_c), foam * 0.35);

    return vec3(flow * 0.6, foam);
}
// Foam pattern (P_Malin's SampleWaterFoam). Returns 0..1 mask.
float pm_foam_pattern(vec2 uv, vec2 flow_rate, float time) {
    float t0 = fract(time);
    float t1 = fract(time + 0.5);
    float o0 = t0 - 0.5;
    float o1 = t1 - 0.5;
    vec2 uv0 = uv + pm_hash2(floor(time));
    vec2 uv1 = uv + pm_hash2(floor(time + 0.5));
    float f0 = pm_fbm_dxy(uv0 * 30.0, flow_rate * 50.0 * 0.25 * o0, 0.8, -0.5).z;
    float f1 = pm_fbm_dxy(uv1 * 30.0, flow_rate * 50.0 * 0.25 * o1, 0.8, -0.5).z;
    float w  = abs(t0 - 0.5) * 2.0;
    return mix(f0, f1, w);
}

// ---- Alternative water style: misty-lake-style with bump fade -------
// Inspired by the distance-based bump falloff trick from Reinder
// Nijhoff's "Misty Lake" (Shadertoy, CC BY-NC-SA 4.0). The defining
// visual element is that the water surface goes glassy at distance
// instead of staying chaotic — far water becomes a pure mirror, near
// water keeps its ripples. Implementation uses the engine's noise2
// directly; animation comes from time-shifted FBM samples.
//
// Returns a world-space normal at world XZ, distance-faded.
//   uv_scale  scales sample frequency
//   strength  bump amplitude
//   t         seconds for animation
//   cam_dist  distance from camera to the surface point
//   fade_dist metres at which bumps fade to flat (mirror)
vec3 lakeWaterNormal(vec2 worldXZ, float uv_scale, float strength,
                     float t, float cam_dist, float fade_dist) {
    // Distance falloff: 1 close to camera, 0 past fade_dist.
    float bump_w = 1.0 - smoothstep(0.0, max(0.5, fade_dist), cam_dist);
    if (bump_w < 1e-3) return vec3(0.0, 1.0, 0.0);

    vec2 p = worldXZ * uv_scale;
    // 3-octave FBM with time as a phase offset across octaves so the
    // surface evolves smoothly over time without UV advection.
    // Centred-FD normal extraction — sample 4 neighbours of p.
    const float dx_step = 0.05;
    const float inv_2_dx = 1.0 / (2.0 * 0.05);   // 1/(2*dx_step), folded
    // Octave-1 + octave-2 time offsets are loop-invariants — compute once
    // (was: 4 + 4 redundant vec2(t*a, t*b) builds in the noise calls).
    vec2 t_off_1 = vec2(t * 0.07,  t * 0.04);
    vec2 t_off_2 = vec2(t * 0.13, -t * 0.09);
    vec2 p_o1 = p + t_off_1;
    vec2 p_o2 = p * 2.7 + t_off_2;
    float n_xp = noise2(p_o1 + vec2(dx_step, 0.0));
    float n_xn = noise2(p_o1 - vec2(dx_step, 0.0));
    float n_zp = noise2(p_o1 + vec2(0.0, dx_step));
    float n_zn = noise2(p_o1 - vec2(0.0, dx_step));
    // Add a second octave (higher freq) for ripple texture.
    n_xp += 0.5 * noise2(p_o2 + vec2(dx_step, 0.0));
    n_xn += 0.5 * noise2(p_o2 - vec2(dx_step, 0.0));
    n_zp += 0.5 * noise2(p_o2 + vec2(0.0, dx_step));
    n_zn += 0.5 * noise2(p_o2 - vec2(0.0, dx_step));
    float dx = (n_xp - n_xn) * inv_2_dx;
    float dz = (n_zp - n_zn) * inv_2_dx;
    return normalize(vec3(-dx * strength * bump_w,
                           1.0,
                          -dz * strength * bump_w));
}

vec3 waterNormal(vec2 worldXZ, float t, float strength, float scale) {
    // Wind axis biased on +X — most lakes have a dominant direction.
    // (the wind's mean way, kWaterAxis - scene_ubo.glsl: the live wind's veer turned these trains about the world's origin
    //  and sent them sideways; the cross trains keep their angles to it)
    vec2 wind  = kWaterAxis;
    vec2 cross1 = vec2(0.7071 * (wind.x + wind.y), 0.7071 * (wind.y - wind.x));
    vec2 cross2 = vec2(-0.5 * wind.x - 0.85 * wind.y, 0.85 * wind.x - 0.5 * wind.y) / 0.9862;

    // Octaves: low (long swell) → high (ripple) wave numbers.
    // amp[i] decays so high frequencies don't dominate the normal.
    const int kOct = 6;
    float k_base[6]   = float[6](0.06, 0.11, 0.18, 0.27, 0.42, 0.65);
    float spd_base[6] = float[6](0.55, 0.70, 0.95, 1.20, 1.55, 2.10);
    float amp[6]      = float[6](1.00, 0.75, 0.55, 0.40, 0.28, 0.18);

    float dx = 0.0;
    float dz = 0.0;
    // Two octaves go along the wind axis; rest distributed across
    // the cross directions for a non-grid wave field.
    vec2  dir;
    for (int i = 0; i < kOct; ++i) {
        if (i < 2)        dir = wind;
        else if (i < 4)   dir = cross1;
        else              dir = cross2;
        float k = k_base[i] * scale;
        // Phase: dir·worldXZ * k - speed * t.
        float ph = (worldXZ.x * dir.x + worldXZ.y * dir.y) * k -
                   spd_base[i] * t;
        // d/dx of sin(ph) wrt worldXZ = cos(ph) * k * dir.x. Sharpen
        // by raising to a 1.4 power on the absolute term — keeps the
        // sign while pinching crests.
        float c = cos(ph);
        float abs_c = abs(c);
        float sharp = sign(c) * pow(abs_c, 1.4);
        dx += amp[i] * k * dir.x * sharp;
        dz += amp[i] * k * dir.y * sharp;
    }
    return normalize(vec3(-dx * strength, 1.0, -dz * strength));
}

// Splash rings (water_fx.cpp): each impact starts a wave PACKET - a few
// crests travelling outward behind a front, spreading and fading - like
// the capillary-gravity rings a stone makes. Returns the summed surface
// slope (xy, added to the wave normal) and a foam amount (z) for the
// churned patch at the impact point.
vec3 water_ripples(vec2 p) {
    int n = int(scene.ripple_info.x + 0.5);
    vec2 g = vec2(0.0);
    float foam = 0.0;
    // (inside the ripple field's window the field carries the rings - water_sim.cpp feeds every
    //  new ring into it; here only their churned foam then)
    vec2 rip_uv = scene.water_rip.w > 0.5 ? (p - scene.water_rip.xy) / scene.water_rip.z : vec2(-1.0);
    bool in_field = all(greaterThan(rip_uv, vec2(0.12))) && all(lessThan(rip_uv, vec2(0.88)));
    for (int i = 0; i < n; ++i) {
        vec4 r = scene.ripples[i];
        float s = clamp(r.w * 28.5, 1.0, 6.0);          // size class: bullet 1 .. bomb 6
        float age = r.z;
        float c = 1.15 * sqrt(s);                       // front speed (m/s)
        float front = c * age + 0.12 * s;
        vec2 d = p - r.xy;
        float d2 = dot(d, d);
        float reach = front + 0.5 * s;
        if (d2 > reach * reach) continue;
        float dist = sqrt(d2);
        float life = 2.5 + 1.5 * s;
        float fade = clamp(1.0 - age / life, 0.0, 1.0);
        float k = 11.0 / s;                             // wavelength ~0.57 m x size
        float back = max(front - dist, 0.0);
        float wid = s * (0.55 + 0.45 * age);            // packet lengthens as it travels
        float packet = smoothstep(front + 0.35 * s, front - 0.10 * s, dist) * exp(-back * back / (wid * wid));
        float att = r.w * fade * sqrt(fade) / (1.0 + 0.30 * dist / s);
        if (!in_field) g += d / max(dist, 1e-3) * (att * packet * k * cos(k * (dist - c * age)));
        foam += smoothstep(0.015, 0.035, r.w) *                // droplet rings carry no foam
                (1.0 - smoothstep(0.06 * s, 0.26 * s + 0.10 * s * age, dist)) *
                clamp(1.0 - age / (0.6 + 0.35 * s), 0.0, 1.0);
    }
    // Rain: every cell of a jittered grid gets drops at random moments;
    // each makes one small ring that widens and dies in under a second.
    float rain = scene.ripple_info.y;
    if (rain > 0.01) {
        float tm = scene.water_params.w;
        for (int L = 0; L < 3; ++L) {
            float sc = 1.9 + 1.3 * float(L);
            vec2 q = p * sc + vec2(17.3, 5.1) * float(L);
            vec2 id = floor(q);
            vec2 fq = fract(q) - 0.5;
            float h1 = fract(sin(dot(id, vec2(127.1, 311.7)) + float(L) * 3.7) * 43758.5453);
            float h2 = fract(sin(dot(id, vec2(269.5, 183.3)) + float(L) * 9.1) * 43758.5453);
            float ph = tm * (0.9 + 0.5 * h1) + h2 * 11.0;
            float cyc = floor(ph);
            float tt = fract(ph);
            // a new drop position each cycle; light rain skips most cycles
            float h3 = fract(sin(dot(id + cyc, vec2(41.3, 289.1))) * 43758.5453);
            if (h3 > rain * 0.9 + 0.08) continue;
            vec2 c = (vec2(fract(h3 * 17.0), fract(h3 * 53.0)) - 0.5) * 0.5;
            vec2 d = fq - c;
            float r = length(d);
            float rr = tt * 0.42;
            // (a ring 2 - 3 crests wide, its slope up to 0.8: at 0.3 and one crest the rings did not
            //  read against the mirror in heavy rain at two metres - the rain fell on a still lake)
            float band = 1.0 - smoothstep(0.0, 0.10, abs(r - rr));
            float wv = sin((r - rr) * 55.0) * band * (1.0 - tt) * (1.0 - tt);
            g += d / max(r, 1e-3) * (wv * 0.80);
        }
    }
    return vec3(g, clamp(foam, 0.0, 1.0));
}


// ==== The wind on the water, the swell, the surf, the caustics, the river's current ==========
// After the reference game's sea (its formulas and constants; the code is ours).
// scene.water_wind: xy = the way the wind blows, z = speed m/s, w = the swell's height scale
// pow(saturate(speed / 30), 2.2) (environment.cpp water_wind_now).

// How much of the sea's wind waves the wind raises (1 at 8 m/s; a glassy sea in still air).
float wt_chop() { return clamp(0.12 + scene.water_wind.z / 9.0, 0.12, 1.8); }
// ... and of a lake's or the river's: little fetch, so they stay calm longer and rise less.
float wt_lake() { return clamp(0.10 + scene.water_wind.z * 0.11, 0.10, 1.5); }

// The open sea: beyond home's lakes and not land-locked water (CPU twin: water_fx.cpp).
// THE ESTUARY (2026-11-27, the owner: "the river at the bridge has some hard border with seawater"):
// the sea's weight below is the continent field's coast, which crosses the river's mouth within a
// few metres - the river's level, murk, waves, current and foam all switched there in a line under
// the coast highway's bridge. In a corridor along the river's last reaches the weight is instead a
// ramp along the river over ~120 m round the point where the coast crosses its centre line (found
// by bisection on the continent field: the same for every pixel), faded into the plain coast over
// 50 - 130 m to either side. CPU twin: vk_engine/water_fx.cpp sea_weight (keep in step).
float wt_mouth_y(float x) {        // (the river's line near its mouth: world_map.glsl wm_riv's last points)
    if (x < 1600.0) return mix(584.0, 604.0, clamp((x - 1464.0) / 136.0, 0.0, 1.0));
    if (x < 1752.0) return mix(604.0, 616.0, (x - 1600.0) / 152.0);
    return mix(616.0, 620.0, clamp((x - 1752.0) / 198.0, 0.0, 1.0));
}
float wt_coast_x() {               // (where the coast crosses the river's line: the continent field at 0.01)
    float lo = 1500.0, hi = 2200.0;
    for (int i = 0; i < 9; ++i) {
        float m = 0.5 * (lo + hi);
        if (rm_continent(vec2(m, wt_mouth_y(m))) > 0.01) lo = m; else hi = m;
    }
    return 0.5 * (lo + hi);
}
float wt_sea_k(vec2 xz) {
    float k = smoothstep(1350.0, 1750.0, rm_home_dist(xz));
    if (k > 0.0) {
        float kc = 1.0 - smoothstep(0.0, 0.02, rm_continent(xz));
        if (!rm_far_chart() && xz.x > 1450.0 && xz.x < 2300.0 && abs(xz.y - 610.0) < 200.0) {
            float w = 1.0 - smoothstep(50.0, 130.0, abs(xz.y - wt_mouth_y(xz.x)));
            if (w > 0.0) {
                float xc = wt_coast_x();
                kc = mix(kc, smoothstep(xc - 70.0, xc + 50.0, xz.x), w);
            }
        }
        k *= kc;
    }
    return k;
}
// NO SURF ON THE RIVER MOUTH'S BANKS (2026-12-01, the owner: "the river mouth to the sea also got waves
// to its side ... more correct if waves go inside the river for a short while, but not to the side"). The
// surf's fronts (water_surf.glsl) run along the distance to the nearest shore - in the mouth that is the
// river's own banks, so they broke sideways onto them. In a NARROW corridor along the river's line (35 m to
// either side, faded out by 70 m: the channel and its banks only - wider took the surf off the sea's beaches beside the mouth), from inside the river out to where its channel drops into deep water, 105 - 145 m beyond where the coast crosses its line (x 1662; the bed lies 2 - 3 m under the level as far as x ~1780), the surf's
// weight is 0: what comes in there is the sea's swell and waves, which the sea's weight already lets run
// up the river over its ramp. 1 everywhere else. Every user of su_at multiplies by it; CPU twin:
// water_fx.cpp surf_weight (keep in step).
float wt_surf_k(vec2 xz) {
    if (rm_far_chart() || xz.x < 1450.0 || xz.x > 2300.0 || abs(xz.y - 610.0) > 200.0) return 1.0;
    // (2026-12-01, the owner's pose by the mouth: the swash ended in a straight line - the fade ran along x = const
    //  over 40 m. The same width and place again (v0.9.4 widened it to 100 m and the beach lost its surf - the owner), both edges wobbled (sines, so the CPU twin water_fx.cpp
    //  surf_weight is the same): the sheet thins out along the beach instead of stopping in a line)
    float wa = 5.0 * sin(xz.x * 0.071 + 0.7) + 3.0 * sin(xz.x * 0.19 + xz.y * 0.05);
    float w = 1.0 - smoothstep(35.0, 70.0, abs(xz.y - wt_mouth_y(xz.x)) + wa);
    if (w <= 0.0) return 1.0;
    float xc = wt_coast_x();
    float wb = 10.0 * sin(xz.y * 0.043 + 1.3) + 5.0 * sin(xz.y * 0.11 + xz.x * 0.05);
    return 1.0 - w * (1.0 - smoothstep(xc + 105.0, xc + 145.0, xz.x + wb));
}
// The swell fades out toward the coast by the depth under the water level, always faster than
// the water gets shallow: a trough never drops below the bed and a crest never floods the beach
// (with the swell's whole height Hn = 32.5 S, a trough reaches 0.43 Hn below the level).
float wt_swell_shore(float depth, float S) { return smoothstep(0.0, 1.0, depth / (2.0 + 39.0 * S)); }

// The five swell waves (lengths 400 / 180 / 150 / 130 / 120 m; CPU twin water_fx.cpp
// water_swell_height - keep the constants and the clock in step). Returns the height about
// the mean level for S = 1 and its slope (xz).
const float kSwK[5]    = float[5](0.015708, 0.034907, 0.041888, 0.048332, 0.052360);
const float kSwF[5]    = float[5](0.0937143, 0.2142082, 0.3162719, 0.3835667, 0.4790747);
const float kSwA[5]    = float[5](13.0, 8.0, 7.0, 2.5, 2.0);
const float kSwWarp[5] = float[5](50.0, 10.0, 100.0, 200.0, 180.0);
const vec2  kSwRot[5]  = vec2[5](vec2(1.0, 0.0), vec2(0.7660444, 0.6427876), vec2(0.8910065, -0.4539905),
                                 vec2(0.9612617, 0.2756374), vec2(0.9781476, -0.2079117));
const float kSwMean    = 0.30547;      // the mean of 1.3 exp(sin p - 1) - 0.3: taken off, the sea's mean level stays put
float wt_swell_noise(vec2 x) {
    vec2 q = x * 0.005 - scene.water_swell.yz * 0.125;       // (drifting down the wind: water_swell.yz, the wind summed over time)
    float s = 0.5 * sin(1.5 * q.x) * sin(1.5 * q.y);
    vec2 r = vec2(0.8 * q.x - 0.6 * q.y, 0.6 * q.x + 0.8 * q.y);
    s += 0.25 * sin(3.03 * r.x) * sin(3.03 * r.y);
    r = 2.02 * vec2(0.8 * r.x - 0.6 * r.y, 0.6 * r.x + 0.8 * r.y); s += 0.125 * sin(3.045 * r.x) * sin(3.045 * r.y);
    r = 2.03 * vec2(0.8 * r.x - 0.6 * r.y, 0.6 * r.x + 0.8 * r.y); s += 0.0625 * sin(3.015 * r.x) * sin(3.015 * r.y);
    return abs(s * 1.032258);
}
vec3 wt_swell(vec2 x, float t) {
    vec2 wd = kWaterAxis;       // (2026-12-08: not the live wind - its veer turned the crests about the world's origin, 3 km off at the beach: scene_ubo.glsl kWaterAxis)
    float n = wt_swell_noise(x);
    float h = 0.0;
    vec2 g = vec2(0.0);
    for (int i = 0; i < 5; ++i) {
        vec2 c = kSwRot[i];
        vec2 d = -vec2(wd.x * c.x - wd.y * c.y, wd.x * c.y + wd.y * c.x);       // (minus the wind, turned: the crests run with the wind)
        float ph = 6.2831853 * fract(kSwF[i] * t) + kSwK[i] * (dot(d, x) + kSwWarp[i] * n);
        float e = 1.3 * exp(sin(ph) - 1.0);
        h += kSwA[i] * (e - 0.3 - kSwMean);
        g += d * (kSwA[i] * kSwK[i] * e * cos(ph));
    }
    return vec3(h, g);
}

// Caustics on the bed (the same pattern as compose.frag uw_caustic, the view from below;
// after Dave Hoskins' "Tileable Water Caustic"): thin bright lines, ~0..1.5.
float wt_caustic(vec2 uv, float t) {
    const float TAU = 6.28318530718;
    vec2 p = mod(uv * TAU, TAU) - 250.0;
    vec2 i = p;
    float c = 1.0;
    const float inten = 0.005;
    for (int n = 0; n < 4; ++n) {
        float tt = t * (1.0 - (3.5 / float(n + 1)));
        i = p + vec2(cos(tt - i.x) + sin(tt + i.y), sin(tt - i.y) + cos(tt + i.x));
        c += 1.0 / length(vec2(p.x / (sin(i.x + tt) / inten), p.y / (cos(i.y + tt) / inten)));
    }
    c /= 4.0;
    c = 1.17 - pow(c, 1.4);
    return clamp(pow(abs(c), 8.0), 0.0, 1.5);
}

// The river's course at xz (world_map.glsl wm_river's polyline and its bend): xy = the way it
// flows (unit, toward the sea), z = the distance from the centre line (m), w = the channel's
// half width there. z < 0: not by the river (home chart only).
const float kRivCum[26] = float[26](0.0, 41.6, 85.9, 144.0, 206.1, 270.6, 339.6, 401.3, 503.5, 617.4, 733.9, 847.1, 941.3, 1056.7, 1158.5, 1272.8, 1370.5, 1466.5, 1572.9, 1668.9, 1791.4, 1907.9, 2009.1, 2146.5, 2299.0, 2497.0);   // (metres down the course to each point of wm_riv)
// `along`: metres down the course from the spring by the castle (the nearest reach's).
// `frame`: metres down the course and across it, in the bent coordinate the channel is cut along. Both are blended from the
// nearest reaches with the same weights as the direction, so they are smooth across a bend
// (the nearest reach's own values jump on the bisector). They are the frame the river's patterns
// are laid in: a pattern laid by projecting the absolute position on the flow's direction
// (dot(wp, dir)) has a lever of a kilometre - the direction turning by a hundredth of a radian
// over a metre moved it by ten metres: the streaks broke into thin lines a few pixels apart
// (the white lines across the river by the confluence).
vec4 wt_river(vec2 wp, out float along, out vec2 frame) {
    along = 0.0; frame = vec2(0.0);
    if (rm_far_chart() || wp.x < -85.0 || wp.x > 2095.0 || wp.y < -110.0 || wp.y > 780.0) return vec4(0.0, 0.0, -1.0, 0.0);
    vec2 q = wp + 12.0 * vec2(sin(wp.y * 0.043 + 1.3), sin(wp.x * 0.037 + 0.4)) + 5.0 * vec2(sin(wp.y * 0.113), sin(wp.x * 0.097 + 2.0));
    float pool = 1.0 - smoothstep(22.0, 55.0, distance(wp, vec2(43.4, 297.4)));
    q -= pool * 6.0 * vec2(0.719, 0.695);
    float d2 = 1e12;
    vec2 tan_ = vec2(1e-4, 0.0);
    float fw = 1e-9, fal = 0.0, flat_ = 0.0;
    for (int c = 0; c < 5; ++c) {
        vec4 b = wm_riv_box[c];
        if (q.x < b.x || q.y < b.y || q.x > b.z || q.y > b.w) continue;
        for (int i = c * 5; i < c * 5 + 5; ++i) {
            vec2 a = wm_riv[i], ab = wm_riv[i + 1] - a;
            vec2 dv = q - (a + ab * clamp(dot(q - a, ab) / dot(ab, ab), 0.0, 1.0));
            float e2 = dot(dv, dv);
            if (e2 < d2) along = kRivCum[i] + clamp(dot(q - a, ab) / dot(ab, ab), 0.0, 1.0) * length(ab);
            d2 = min(d2, e2);
            float wq = 1.0 / (1.0 + e2 * (1.0 / 400.0));          // (the nearest reaches, weighted: no seam where two meet at a bend)
            tan_ += normalize(ab) * (wq * wq);
            float w4 = wq * wq * wq * wq;      // (the frame: sharper, so far reaches do not pull it)
            fw += w4;
            fal += w4 * (kRivCum[i] + clamp(dot(q - a, ab) / dot(ab, ab), 0.0, 1.0) * length(ab));
            vec2 abn = normalize(ab);
            flat_ += w4 * (abn.x * (q - a).y - abn.y * (q - a).x);
        }
    }
    frame = vec2(fal, flat_) / fw;
    if (d2 > 60.0 * 60.0) return vec4(0.0, 0.0, -1.0, 0.0);
    // The channel is cut along the BENT coordinate q: its way in the world is the polyline's
    // way taken back through the bend (q = wp + wander: the inverse of its Jacobian - the
    // wander turns the channel by up to 45 degrees from its polyline).
    float ja = 0.516 * cos(wp.y * 0.043 + 1.3) + 0.565 * cos(wp.y * 0.113);      // d q.x / d z
    float jb = 0.444 * cos(wp.x * 0.037 + 0.4) + 0.485 * cos(wp.x * 0.097 + 2.0); // d q.y / d x
    vec2 tq = normalize(tan_);
    tan_ = vec2(tq.x - ja * tq.y, tq.y - jb * tq.x) * sign(1.0 - ja * jb);
    tan_ = dot(tan_, tan_) > 1e-12 ? normalize(tan_) : tq;       // (a singular bend: no NaN - water_fx.cpp river_at, the same)
    return vec4(tan_, sqrt(d2), 7.0 + 9.0 * smoothstep(1450.0, 1900.0, wp.x) + 4.0 * pool);
}

// The river's water along its course (the reference game paints it per vertex; here a table by
// the metres down the course, wt_river's `along`): rgb = the colour it scatters back, w = how
// fast light dies in it (/m). Clear at the spring by the castle, green in the pool under the
// stone bridge, a greenish brown down the valley, silty toward the mouth.
vec4 wt_river_murk(float s) {
    const vec4 kSpring = vec4(0.06, 0.11, 0.10, 0.22);
    const vec4 kPool   = vec4(0.05, 0.12, 0.06, 0.85);
    // (2026-11-27: a river fed by snow peaks is clear and blue-green, not an opaque pea green - the
    //  riffles' stones and the bars' slopes show through, the pools read dark by their depth.
    //  Was 0.08 0.11 0.06 at 0.60 /m)
    const vec4 kValley = vec4(0.055, 0.105, 0.085, 0.40);
    const vec4 kMouth  = vec4(0.15, 0.13, 0.08, 1.60);
    vec4 m = mix(kSpring, kPool, smoothstep(150.0, 250.0, s));
    m = mix(m, kValley, smoothstep(330.0, 480.0, s));
    return mix(m, kMouth, smoothstep(1700.0, 2150.0, s));
}

// One octave of value noise with its slope (pm_noise_dxy), as a surface normal's tilt: the
// river's near layers (the reference game: 1.4 and 1.05 /m, each drifting at its own speed).
vec2 wt_near_slope(vec2 p) {
    vec3 n = pm_noise_dxy(p);
    return n.xy;
}

// THE CONFLUENCE (2026-11-27, the owner's "where the stream joins the river the look switches hard"):
// how much of the STREAM's look (its colour, current, white-water rules) a pixel takes, 0..1 - one
// field for both bodies, 0.5 at the stream's last point (its mouth, scene.stream_pts[n - 1]): up the
// stream from 6 m to 26 m to 1; in the river a plume carried down the current (3 x as long downstream,
// widening a little), to 0 between 6 and 26 m of its stretched distance (~80 m downstream). Across
// the line where the stream's water meets the river's the two sides now differ by at most ~0.1
// instead of the whole switch. rdir = the river's (or the stream's) flow at p.
float wt_stream_share(vec2 p, vec2 rdir, bool in_stream) {
    int n = min(int(scene.stream_info.x + 0.5), 128);
    if (n < 2) return in_stream ? 1.0 : 0.0;
    vec2 e = p - scene.stream_pts[n - 1].xy;
    if (in_stream) return 0.5 + 0.5 * smoothstep(6.0, 26.0, length(e));
    float a = dot(e, rdir), c = dot(e, vec2(-rdir.y, rdir.x));
    float dp = length(vec2(a > 0.0 ? a / 3.0 : a, c / (1.0 + 0.02 * max(a, 0.0))));
    return 0.5 * (1.0 - smoothstep(6.0, 26.0, dp));
}

// The water round the piers and rocks standing in it (scene.river_piers: xy = the middle,
// z = its radius in the current; scene.water_swell.w = how many - water_fx.cpp river_piers,
// the rocks from rock_formations.cpp). In the current's own frame (fdir, speed m/s):
//   * the current parts round it: potential flow round a cylinder (dflow; the CPU twin bends
//     the same way: water_fx.cpp obstacle_bend);
//   * a pillow of water heaped against the upstream face (glassy: a bulge in the normal, no white);
//   * a V-shaped wake from its sides and a trail of foam in its lee;
//   * EDDIES: vortices shed left and right in turn (a vortex street: one every D / (0.21 U)
//     seconds), carried downstream at 0.8 U, growing and fading over a few seconds - they turn
//     the surface's normal round their centres (slope) and draw foam spirals.
// Everything is stronger where the current is faster.
// dframe (2026-11-28, the owner: "why is the water flowing through those two rocks? I would expect it to go
// round"): the current already bent round each stone (dflow), but the patterns that show the water moving
// - the streaks, the lace, the ripples - are laid in the course's frame (metres down, metres across) and
// ran in straight lines under the stone and out the other side. dframe moves that frame along the flow's
// own lines round a cylinder: across by the stream function (lat (1 - a^2/r^2): the lines part round the
// stone and close behind it), along by the potential (down (1 + a^2/r^2)), faded out from 2.5 to 5 radii.
struct WtObs { vec2 dflow; vec2 slope; float foam; float hole; vec2 dframe; float collar; };
WtObs wt_obstacles(vec2 p, vec2 fdir, float speed, float t, float wy) {      // (wy: the water surface here)
    WtObs o;
    o.dflow = vec2(0.0); o.slope = vec2(0.0); o.foam = 0.0; o.hole = 0.0; o.dframe = vec2(0.0); o.collar = 0.0;
    int n = int(scene.water_swell.w + 0.5);
    vec2 ac = vec2(-fdir.y, fdir.x);
    float U = max(speed, 0.15);
    float vis = smoothstep(0.2, 0.9, speed);
    for (int i = 0; i < n; ++i) {
        vec4 P = scene.river_piers[i];
        vec2 d = p - P.xy;
        float a = max(P.z, 0.2);
        float reach = max(a * (5.0 + 4.0 * U) + 5.0, 2.0 * (a * (6.0 + 4.0 * U) + 4.0));     // (the foam lines run to twice their length scale)
        float r2 = dot(d, d);
        if (r2 > reach * reach) continue;
        float r = sqrt(r2);
        float down = dot(d, fdir), lat = dot(d, ac);
        // (potential flow round a cylinder)
        // (2026-11-27, "faint rings round the big rocks": it was cut at r = a - from 2 U at the flanks to the
        //  plain current inside -, a seam in the carried pattern all round the circle, which is wider than
        //  a long rock's narrow side. Inside the circle it now fades to nothing toward the middle.)
        {
            float k = a * a / max(r2, a * a);
            float c2 = (down * down - lat * lat) / max(r2, 1e-4), s2 = 2.0 * down * lat / max(r2, 1e-4);
            o.dflow += (fdir * (-k * c2) + ac * (-k * s2)) * (speed * smoothstep(0.0, a, r));
            // (the patterns' frame along the flow's lines round it - see dframe above)
            float ff = 1.0 - smoothstep(2.5 * a, 5.0 * a, r);
            o.dframe += vec2(down * k, -lat * k) * ff;
        }
        float ring = r - a;
        // the pillow on the upstream face
        float upf = 1.0 - smoothstep(-0.2 * a, 0.5 * a, down);
        float pillow = upf * exp(-max(ring, 0.0) / (0.25 + 0.12 * a + 0.15 * U)) * smoothstep(-0.7 * a, -0.15 * a, ring);
        // (2026-11-27: the pillow is glassy - a bulge in the normal, no white: the reference makes no foam
        //  for water heaped against a stone; it was a static white cap upstream of every rock)
        // (2026-11-27: a slope of 0.3 U - 17 degrees at 1 m/s - drew the pillow as a bright / dark ring in the
        //  sky's reflection round every stone; a pillow of U^2 / 2g (5 cm at 1 m/s) over half a metre is ~0.1.
        //  It no longer ends in a step a quarter of the radius inside the circle, either.)
        o.slope += (d / max(r, 1e-3)) * (pillow * min(0.10 * U, 0.25));
        // THE COLLAR (2026-11-28, the owner: "the water must stream round the rocks, small ones too -
        // foam must also go round it"): the water that meets a stone wraps round it, and the froth it
        // whips up rides round its sides with it - a broken band hugging the stone from the front,
        // round both flanks, into the lee. Its pattern drifts round the stone at the speed the water
        // runs along a cylinder's side (2 U sin of the angle from the front), so it visibly flows
        // round; thin at the glassy pillow in front, fullest on the flanks; stronger the faster the
        // current, some even in slow water. Inside the circle it runs on under the stone (a rock is
        // seldom round: the band reaches its real edge, the stone hides the rest).
        {
            float th = acos(clamp(-down / max(r, 1e-3), -1.0, 1.0));      // 0 at the front, pi in the lee
            float cw = 0.07 + 0.08 * a + 0.05 * U;                         // the band's width out from the stone
            float band = exp(-max(ring, 0.0) / cw) * smoothstep(-0.45 * a - 0.1, -0.05 * a, ring);
            if (band > 0.01) {
                float sa = th * a - (1.4 * U + 0.2) * t;                  // (along the stone's side, drifting round it)
                // (the two flanks' patterns blended over a fifth of the radius across the middle line - a hard
                //  switch on the sign of lat was a seam at the stone's nose and in its lee)
                float cnR = noise2(vec2(sa * 3.2 + 17.0 + float(i) * 5.3, ring * 7.0)) * 0.65 + noise2(vec2(sa * 8.5 + 5.0, ring * 15.0 + float(i))) * 0.35;
                float cnL = noise2(vec2(sa * 3.2 - 17.0 + float(i) * 5.3, ring * 7.0)) * 0.65 + noise2(vec2(sa * 8.5 - 5.0, ring * 15.0 + float(i))) * 0.35;
                float cn = mix(cnL, cnR, smoothstep(-0.1 * a, 0.1 * a, lat));
                float wrap = mix(0.3, 1.0, smoothstep(0.25, 1.3, th)) * (1.0 - 0.45 * smoothstep(2.4, 3.1, th));
                float cvis = smoothstep(0.1, 0.6, speed) * mix(0.55, 1.0, smoothstep(0.8, 2.2, U));
                o.foam = max(o.foam, band * wrap * smoothstep(0.32, 0.62, cn) * 0.75 * cvis);
                // (2026-11-29, the owner: "the water / foam is not going round those two stones": laced and faded in slow
                //  water the collar was a few grey specks, and inside the solver's window round the player it was switched
                //  off with the rest. Its own term: a solid band, some even in still water, drawn past the lace and the
                //  solver - terrain_rm_main_water.glsl wt_obs_collar.)
                // (only round a stone that stands out of the water - P.w its top, 1e5 a pier or rock standing out: round
                //  one under the surface the solid band drew white circles on the water, 2026-11-29)
                float sout = smoothstep(wy - 0.02, wy + 0.08, P.w);
                o.collar = max(o.collar, band * wrap * smoothstep(0.30, 0.58, cn) * mix(0.55, 1.0, smoothstep(0.1, 0.8, speed)) * sout);
                // (the water wrapping round lifts a little where it runs fastest, on the flanks)
                o.slope += (d / max(r, 1e-3)) * (band * sin(th) * 0.05 * min(U, 2.5));
            }
        }
        if (down > 0.0) {
            // The wake's white water dies within a few of the stone's own widths (it was 6 - 30 m
            // whatever the stone: in the stream, with a boulder every few metres, the trails and V
            // arms of the 24 nearest covered the whole water in opaque froth - the stream read as
            // a pale sheet; on the river they were long thin white arcs).
            // the V of the wake (its arms open at about 20 degrees): mostly a standing wave, a little foam
            float arm = abs(abs(lat) - (a * 0.9 + down * 0.36));
            float vw = exp(-arm * arm / (0.06 + 0.012 * down)) * exp(-down / (1.0 + 1.5 * a + 1.5 * U)) * smoothstep(0.0, 0.5 * a, down);      // (it began at full strength on the line across the middle: a seam beside the stone)
            // (white on its arms only in fast water - in the river's slow reaches a thin white V
            //  drawn tens of metres long read as ruled lines on the water)
            o.foam = max(o.foam, vw * 0.35 * vis * smoothstep(1.2, 2.5, U));
            o.slope += ac * (clamp(lat / max(0.1 * a, 0.02), -1.0, 1.0) * vw * 0.12 * U);
            // the trail in the lee
            float wl = a * (0.9 + 0.06 * down);
            float tail = exp(-lat * lat / (wl * wl)) * exp(-down / (a * (2.0 + 1.2 * U) + 0.8)) * smoothstep(1.2 * a, 3.0 * a, down);
            o.foam = max(o.foam, tail * 0.25 * vis * smoothstep(1.0, 2.0, U));      // (2026-11-27: was 0.6 at any speed - a standing white patch in the lee)
            // the foam LINES off its flanks (2026-11-27): on a real river the shear lines behind a
            // stone or pier draw its white water out into two thin ribbons that drift on for many
            // of its widths, closing slowly, wandering, broken into lengths. The noise is laid in a
            // frame moving down the current at 0.9 U, so they drift at the surface speed. (Inside
            // the solver's window the caller fades this out: the solver's drift foam does it there.)
            float Ll = a * (6.0 + 4.0 * U) + 4.0;
            if (down < 2.0 * Ll) {
                float sd = down - 0.9 * U * t;
                float off = a * (1.0 - 0.35 * smoothstep(0.0, Ll, down));
                float wv = (noise2(vec2(sd * 0.25, float(i) * 3.1)) - 0.5) * (0.3 + 0.05 * down);
                float lw = 0.10 + 0.02 * down + 0.05 * a;
                float e1 = lat - off - wv, e2 = lat + off - wv;
                // (2026-11-29: each line its own break-up - it was picked by sign(lat), and far down, where the two
                //  lines close over the middle, the switch drew a straight seam down the pool along the flow)
                float brk1 = smoothstep(0.35, 0.65, noise2(vec2(sd * 0.4 + 13.0, float(i) * 7.7)));
                float brk2 = smoothstep(0.35, 0.65, noise2(vec2(sd * 0.4 - 13.0, float(i) * 7.7)));
                float lv = min(exp(-e1 * e1 / (lw * lw)) * brk1 + exp(-e2 * e2 / (lw * lw)) * brk2, 1.0);
                o.foam = max(o.foam, lv * exp(-down / Ll) * smoothstep(0.5 * a, 1.5 * a, down) * 0.5 * vis);
            }
            // the HOLE right behind it: the water drops into the lee and turns back - dark, no
            // white (it breaks a white sheet into a dark gap), before the trail begins
            float hl = a * 0.85;
            o.hole = max(o.hole, exp(-lat * lat / (hl * hl)) * exp(-down / (1.2 * a + 0.6 * U)) * smoothstep(0.0, 0.35 * a, down) * vis);
            o.slope -= fdir * (exp(-lat * lat / (hl * hl)) * exp(-down / (1.2 * a + 0.6 * U)) * 0.25 * U);      // (the surface dips into it)
        }
        // the eddies: a vortex street behind it
        float D = 2.0 * a;
        float Tsh = D / (0.21 * U);
        float ph = t / Tsh;
        float base = floor(ph);
        for (int j = 0; j < 6; ++j) {
            float nj = base - float(j);
            float age = (ph - nj) * Tsh;
            float side = (mod(nj, 2.0) < 0.5) ? 1.0 : -1.0;
            vec2  c = P.xy + fdir * (a + 0.8 * U * age) + ac * (side * 0.33 * D);
            vec2  e = p - c;
            float R = 0.55 * a + 0.12 * U * age + 0.2;
            float er2 = dot(e, e);
            if (er2 > 9.0 * R * R) continue;
            float er = sqrt(er2);
            float str = side * exp(-age / (2.5 + 1.5 * a)) * smoothstep(0.0, 0.5, age);
            float sw = exp(-er2 / (R * R));
            vec2  tang = vec2(-e.y, e.x) / max(R, 0.1);
            o.slope += tang * (sw * str * 0.35 * U);
            // (the eddy's spin is NOT added to the flow that carries the ripple pattern: the
            //  pattern is carried for up to 4 s, and a spin that fast wound it into rings of fine
            //  stripes round every stone. The eddy shows through the slope and its foam spiral.)
            float ang = atan(e.y, e.x);
            float spiral = 0.5 + 0.5 * sin(2.0 * ang + side * (er / R) * 5.0 - side * t * 2.5 * U);
            o.foam = max(o.foam, sw * abs(str) * smoothstep(0.55, 0.95, spiral) * 0.3 * vis);
        }
    }
    return o;
}

// FLOW STREAKS (2026-12-01): the pattern of water torn into strands along its flow - the stream's
// waterfall sheet and its steep chutes share it (terrain_rm_main_water.glsl). `across` in metres
// across the flow; `along` is the coordinate down the flow already scaled to the coarse strand's
// length (the fall passes its time of flight x 2.6, a chute its carried metres x 0.35). Three sizes
// of strand, each ~10x longer than wide (30, 8 and 3 cm across); `px` = metres per pixel - a size a
// pixel is wider than goes to its mean (no sparkle far off; 0 = no fade). 0..1, mean ~0.5.
float wt_flow_streaks(float across, float along, float px) {
    float s1 = noise2(vec2(across * 4.5, along) + 7.0);
    float s2 = noise2(vec2(across * 13.0, along * 2.5) + 2.0);
    float s3 = noise2(vec2(across * 31.0, along * 5.77) + 5.0);
    float k2 = 1.0 - smoothstep(0.05, 0.14, px), k3 = 1.0 - smoothstep(0.02, 0.06, px);
    return s1 * 0.5 + mix(0.5, s2, k2) * 0.32 + mix(0.5, s3, k3) * 0.18;
}


// FOAM AS LACE (2026-11-26, the owner's "huge white spots"): the reference draws white water as
// amount x a foam TEXTURE - bubble walls with open water between, thick foam with narrow holes,
// thin foam mostly holes. The stream's and the solver's white was drawn as the amount alone
// (smooth noises of 0.4 - 12 m), mixed in at 85 % opacity: smooth opaque blobs and veils. This
// turns an amount into coverage: two sizes of cells (38 and 14 cm), carried with the current in
// two phases (2 s cycle), broken into patches where thin, and the mean coverage where a pixel is
// larger than the cells (no sparkle far off).
float wt_foam_lace_at(vec2 q, float thick) {
    // (2026-11-28, the owner: "the foam parts must be way smaller" - 38 and 14 cm cells were half-metre blots
    //  seen from the bank; now 19 and 7 cm, the size of the bubbles' walls in real froth)
    float c1 = foam_cells(q * 5.2);
    float c2 = foam_cells(q * 14.0 + 7.3);
    float wall1 = 1.0 - smoothstep(0.04 + 0.22 * thick, 0.16 + 0.55 * thick, c1);
    float wall2 = 1.0 - smoothstep(0.03 + 0.15 * thick, 0.14 + 0.40 * thick, c2);
    return max(wall1, 0.75 * wall2 * mix(0.4, 1.0, clamp(wall1 + thick, 0.0, 1.0)));
}
// FOAM AS PART OF THE WATER (2026-11-27). The reference shades its river foam as
// 1.5 soft saturate(T F - 0.015 (1 - F) + 0.1 F^3): F the solver's foam (its particles are 7 mm spheres
// in the G-buffer on top), T a bubble-and-streak foam TEXTURE carried by the current in two phases, so a
// thin F shows only T's brightest walls (lace) and a thick F the whole sheet. Its T is a painted texture;
// ours is cells: bubble walls whose distance metric is stretched along the current (the lattice stays
// world-aligned, so the pattern does not swirl where the current turns), up to 2 x at 1.5 m/s - streaks
// of froth drawn out along the flow - over a coarse clumping, carried in two phases by the current.
float wt_cells_aniso(vec2 p, vec2 dir, float s) {
    vec2 ip = floor(p), fp = fract(p);
    float f1 = 9.0, f2 = 9.0, is2 = 1.0 / (s * s);
    for (int j = -1; j <= 1; ++j)
    for (int i = -1; i <= 1; ++i) {
        vec2 g = vec2(float(i), float(j));
        vec2 o = g + peb_h3(ip + g + 113.0).xy - fp;
        float a = dot(o, dir), b = o.x * dir.y - o.y * dir.x;
        float d = a * a * is2 + b * b;
        if (d < f1) { f2 = f1; f1 = d; } else if (d < f2) f2 = d;
    }
    return sqrt(f2) - sqrt(f1);
}
// (2026-11-27, the owner's "honeycomb round a wader": the cell walls above were a regular lattice of
//  near-equal cells - read as a mesh, never as foam. T is now made of noise only, in the current's own
//  frame (a = along, b = across): no cells, nothing that repeats.)
//  - streaks: long along the flow, narrow across, the across coordinate bent by a slow warp so they
//    wander instead of running in parallel lines;
//  - veins: ridged noise (1 - |2n - 1|), domain-warped, two sizes (~40 and ~13 cm) - the thin irregular
//    walls of real froth, of every shape and size;
//  - clumps: a coarse noise that opens the sheet into rafts and holes (3 - 4 m);
//  - fizz: a fine speckle (4 cm) so a close sheet is never smooth.
//  The octaves are rotated against each other (no lattice axis shows) and stretched by s (1 .. 2) along
//  the flow, as before.
float wt_foam_tex_at(vec2 q, vec2 dir, float s) {
    vec2 f = vec2(dot(q, dir), q.x * dir.y - q.y * dir.x);          // (along, across)
    vec2 wp = vec2(noise2(f * vec2(0.45, 0.9) + 3.1), noise2(f * vec2(0.45, 0.9) + 11.7)) - 0.5;
    vec2 g = f + wp * vec2(1.2, 0.7);                               // (the warp: streaks wander, veins bend)
    float st = noise2(vec2(g.x * 0.9 / s, g.y * 5.6)) * 0.65
             + noise2(mat2(0.96, 0.28, -0.28, 0.96) * vec2(g.x * 2.4 / s, g.y * 13.0) + 5.3) * 0.35;
    vec2 g1 = mat2(0.80, 0.60, -0.60, 0.80) * vec2(g.x / s, g.y) * 4.6 + 19.0;      // (2026-11-28: finer - ~22 and ~7 cm veins)
    float v1 = 1.0 - abs(2.0 * noise2(g1 + (wp * 2.4)) - 1.0);
    vec2 g2 = mat2(0.36, -0.93, 0.93, 0.36) * vec2(g.x / (0.6 + 0.4 * s), g.y) * 14.0 + 41.0;
    float v2 = 1.0 - abs(2.0 * noise2(g2 + wp * 4.0) - 1.0);
    float veins = 0.6 * v1 * v1 * v1 + 0.4 * v2 * v2 * v2;
    float clump = noise2(mat2(0.6, 0.8, -0.8, 0.6) * q * 0.30 + 17.0);
    float fizz = noise2(mat2(0.28, 0.96, -0.96, 0.28) * q * 24.0 + 7.0);
    float T = 0.42 * st + 0.55 * veins + 0.12 * fizz + 0.55 * (clump - 0.5) + 0.04;
    return clamp(0.5 + (T - 0.5) * 1.5, 0.0, 1.0);
}
// T at p, carried by `flow` (m/s) in two phases of 1.5 s; px = a pixel's size (m): the mean far off.
float wt_foam_tex(vec2 p, vec2 flow, float t, float px) {
    float sp = length(flow);
    vec2 dir = sp > 1e-3 ? flow / sp : vec2(1.0, 0.0);
    float s = 1.0 + smoothstep(0.15, 1.5, sp);
    float far = smoothstep(0.03, 0.09, px);      // (2026-11-28: the finer texture fades out sooner)
    if (far >= 1.0) return 0.5;
    float cyc = t / 1.5, ph0 = fract(cyc), ph1 = fract(cyc + 0.5);
    float w0 = 1.0 - abs(1.0 - 2.0 * ph0);
    vec2 q0 = p - flow * (ph0 * 1.5) + pm_hash2(floor(cyc) + 71.0) * 11.0;
    vec2 q1 = p - flow * (ph1 * 1.5) + pm_hash2(floor(cyc + 0.5) + 83.0) * 11.0;
    float T = mix(wt_foam_tex_at(q1, dir, s), wt_foam_tex_at(q0, dir, s), w0);
    T = clamp(0.5 + (T - 0.5) / sqrt(w0 * w0 + (1.0 - w0) * (1.0 - w0)), 0.0, 1.0);   // (the two phases' mix keeps its contrast)
    return mix(T, 0.5, far);
}
float wt_foam_lace(vec2 p, vec2 flow, float amt, float t, float px) {
    if (amt <= 0.002) return 0.0;
    float thick = clamp(amt, 0.0, 1.0);
    float cyc = t * 0.5, ph0 = fract(cyc), ph1 = fract(cyc + 0.5);
    float w0 = 1.0 - abs(1.0 - 2.0 * ph0);
    vec2 q0 = p - flow * (ph0 * 2.0) + pm_hash2(floor(cyc) + 41.0) * 9.0;
    vec2 q1 = p - flow * (ph1 * 2.0) + pm_hash2(floor(cyc + 0.5) + 53.0) * 9.0;
    float far = smoothstep(0.02, 0.06, px);          // (a pixel over a third of the small cells)
    float lace = 0.30 + 0.55 * thick;                // (about the lace's mean coverage)
    // (2026-11-29, the owner: "i dont see these foam textures anymore ... bring that back, was really nice": the
    //  lace is the foam's own cell walls again, as on 2026-11-28 - today's ridged veins, then the thresholded
    //  foam texture, lost it)
    if (far < 1.0) lace = mix(mix(wt_foam_lace_at(q1, thick), wt_foam_lace_at(q0, thick), w0), lace, far);
    // (thin foam comes in patches that break up; thick foam keeps holes - 2026-11-27, the owner's "hard line
    //  between quiet water and foam": a big area was one uniform sheet with a hard rim; now open water shows
    //  through it in rafts and holes, and it thins out toward its edge with the amount)
    float bn = mix(noise2(q1 * 0.55 + 3.0), noise2(q0 * 0.55 + 3.0), w0);
    float brk = mix(smoothstep(0.30, 0.70, bn), smoothstep(0.14, 0.44, bn), thick);
    return clamp(min(amt * 1.4, 1.0) * mix(lace, 1.0, 0.12 * thick * thick) * brk, 0.0, 1.0);
}

// THE OPEN SEA'S FOAM (2026-12-03, the owner: "the waves of the sea are super bright and white ... more
// like reality, more streaks"). Two patterns for terrain_rm_main_water.glsl's whitecap block:
//
// wt_sea_lace: broken foam - veins, holes, clots - whose cell size follows the pixel (two neighbouring
// octaves cross-faded, never under 0.35 m), so foam reads as LACE at 10 m and at 400 m. (wt_foam_tex
// goes to its flat mean where a pixel passes 9 cm - about 35 m off at the test window's size - and every
// whitecap beyond that was a smooth milky smear.)
float wt_sea_lace_at(vec2 q) {
    vec2 wp = vec2(noise2(q * 0.7 + 3.1), noise2(q * 0.7 + 11.7)) - 0.5;
    vec2 g = q + wp * 0.9;
    float v1 = 1.0 - abs(2.0 * noise2(g * 1.9 + 19.0) - 1.0);
    float v2 = 1.0 - abs(2.0 * noise2(mat2(0.36, -0.93, 0.93, 0.36) * g * 4.3 + 41.0) - 1.0);
    float cl = noise2(q * 0.45 + 17.0);
    return clamp(0.55 * v1 * v1 + 0.30 * v2 * v2 + 0.6 * (cl - 0.5) + 0.08, 0.0, 1.0);
}
float wt_sea_lace(vec2 p, float px) {
    float l = log2(max(px * 14.0, 0.35) / 0.35);
    float l0 = floor(l), f = l - l0;
    float s0 = 0.35 * exp2(l0);
    return mix(wt_sea_lace_at(p / s0), wt_sea_lace_at(p / (2.0 * s0) + 31.7), f);
}
// wt_windrows: the foam the wind draws out into long thin lines down the wind (windrows: what breaking
// crests leave behind is gathered into lanes by the wind's rolls, stretches and dissolves). q = (metres
// down the wind, metres across it); pxa = the pixel's footprint ACROSS the wind (m). Four sets of lines
// 2.2, 6, 16 and 44 m apart and 10 - 50 cm wide, each the level line of a noise stretched 40 : 1 along the
// wind (so a line is thin, long and wanders - not a thresholded band, which gave ribbons metres wide with
// hard rims), broken along its length. A line thinner than a pixel is drawn a pixel wide and as much
// fainter (its coverage), so the far sea keeps its streaks instead of losing them or going milky.
// THIRD ROUND (2026-12-04, the owner: "in the sea I see long stripes across the sea. like white
// stripes"). What made them stripes: (1) a line thinner than a pixel was kept a pixel wide (fainter by
// its coverage), so every set stayed in the picture out to the horizon as unbroken pale lines; the 44 m
// set (50 cm lines, noise 400 m long down the wind) drew them hundreds of metres long across the view;
// (2) a set wider than a quarter of its spacing was dropped at once - a step in brightness along a
// line of distance. Now a set FADES OUT as its line becomes thinner than ~1.5 pixels (the far sea shows
// its mean, no lines), there is no 44 m set, the lines are shorter (noise stretched 18 : 1, not 40 : 1)
// and more broken along their length. VIBE_OLD_SEA_STRIPES=1 (water_wet.cpp bit 1048576 cleared): as before.
float wt_windrows(vec2 q, float pxa) {
    q.y += 7.0 * (noise2(q * vec2(0.004, 0.02)) - 0.5) + 1.3 * (noise2(q * vec2(0.03, 0.11) + 4.0) - 0.5);
    bool old = !SW_ON(1048576);
    const float kS[4] = float[4](2.2, 6.0, 16.0, 44.0);
    const float kW[4] = float[4](0.10, 0.18, 0.30, 0.50);
    float r = 0.0;
    for (int i = 0; i < (old ? 4 : 3); ++i) {
        float S = kS[i], fi = float(i);
        float w = max(kW[i], pxa * 1.5);                    // the drawn width (m)
        if (w > 0.25 * S) continue;                         // (lines that would merge: this set is the sea's mean there)
        // (new: thinner than ~1.5 px the set fades out - kept a pixel wide it drew pale lines to the horizon)
        float keep = old ? 1.0 : smoothstep(0.7, 1.6, kW[i] / max(pxa, 1e-4));
        if (keep <= 0.0) continue;
        vec3  nd = noised(vec2(q.x * (old ? 0.11 : 0.25) / S, q.y / S) + fi * 17.3);
        // (metres from the level line n = 0.5, with a soft rim of half a pixel at least: a band with an edge -
        //  a peaked profile's long tails lay over the sea as a veil of mist)
        //  The distance is the noise's own: |n - 0.5| over its slope across the wind - where the noise lies
        //  flat near 0.5 (every lattice row of a value noise) there is NO line, instead of a blob metres wide.
        float gy = abs(nd.z);
        // (second round: the rim is the whole half width - with the foam in the reconstruction's guide a line
        //  with a 15 % rim came out as a ruled chalk line on the sea; old foam has no edge, it thins out)
        float d = abs(nd.x - 0.5) * S / max(gy, 0.2), e = max(0.5 * w, 0.5 * pxa);
        float line = (1.0 - smoothstep(0.5 * w - e, 0.5 * w + e, d)) * smoothstep(0.15, 0.45, gy);
        float along = noise2(vec2(q.x * (old ? 0.5 : 0.9) / S, q.y * 0.35 / S) + fi * 5.1 + 9.0);
        r = max(r, line * (kW[i] / w) * keep * (old ? smoothstep(0.30, 0.52, along) : smoothstep(0.42, 0.62, along)));
    }
    return r;
}
