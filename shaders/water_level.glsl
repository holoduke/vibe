// water_level.glsl - the water's level is not one number any more (2026-11-27, the owner: "make
// the big river a little bit elevated from castle to sea; lower the sea entirely with 1 metre and
// gradually go up to the castle"). The scene's water level (water_params.y) is the DATUM: home's
// castle lake and the river down to below the stone bridge's pool stand at it. The OPEN SEA
// stands 1 m under it, and the river falls from the datum to the sea's level down its course:
// evenly (0.07 m over ~2 km) with three rapids (0.31 m each over 4 m, a hydraulic jump below each - wl_profile; they were 0.23 m over 8 m, before that 0.12 m over 20 m, and did not read). Lakes away from the
// river stand at the datum. CPU twin: vk_engine/water_fx.cpp water_level_at (keep in step).
// Needs world_map.glsl (wm_riv, wm_riv_box) and terrain_rm_water.glsl (kRivCum, wt_sea_k).
// scene.water_wet bit 8192 (VIBE_NO_SLOPED_RIVER=1: one level everywhere, as before).
#ifndef VIBE_WATER_LEVEL_GLSL
#define VIBE_WATER_LEVEL_GLSL

const float kWlSeaDrop = 1.0;          // the open sea under the datum (m)

// The river's surface under the datum at `along` metres down its course (<= 0).
// (2026-11-27, second round, the owner: "rapids still read flat"): the fall is now 0.07 m evenly and
// 0.31 m at each rapid, the face 4 m long (the water accelerates over the brink and falls fastest at
// its lower half), and below each a HYDRAULIC JUMP in the surface itself - the toe 0.18 m under the
// tailwater 3.5 m below the brink's middle, the jump's hump 0.30 m over it 3 m further, then standing
// waves 4.2 m apart (2 pi U^2 / g at ~2.6 m/s), 0.12 m, dying over ~10 m. The hit pass draws it
// (terrain_raymarch.frag: the level's fixed point), the shading takes its slope (terrain_rm_main_water
// THE RIVER'S RAPIDS). wl_drop: the monotone fall alone (the current's speed is taken from it).
float wl_drop(float s) {
    float g = clamp((s - 350.0) / 2050.0, 0.0, 1.0);
    float r = smoothstep(698.0, 702.0, s) + smoothstep(1248.0, 1252.0, s) + smoothstep(1798.0, 1802.0, s);
    return -(0.07 * g + 0.31 * r);
}
float wl_jump(float x) {           // x: metres below a rapid's middle
    if (x < 0.0 || x > 32.0) return 0.0;
    float toe = -0.18 * exp(-((x - 3.5) * (x - 3.5)) / 1.4);
    float hump = 0.30 * exp(-((x - 6.5) * (x - 6.5)) / 2.6);
    float waves = 0.12 * cos(6.2832 * (x - 6.5) / 4.2) * smoothstep(8.0, 10.5, x) * exp(-(x - 10.5) / 10.0) * (1.0 - smoothstep(26.0, 32.0, x));
    return toe + hump + waves;
}
float wl_profile(float s) {
    return wl_drop(s) + wl_jump(s - 700.0) + wl_jump(s - 1250.0) + wl_jump(s - 1800.0);
}

// The metres down the river's course nearest p, and the distance to its line (no bend: the level
// changes slowly, the wander's metres do not matter to it). d = 1e9 away from the river.
float wl_river_along(vec2 p, out float d) {
    d = 1e9;
    if (rm_far_chart()) return 0.0;
    if (p.x < -200.0 || p.x > 2250.0 || p.y < -250.0 || p.y > 900.0) return 0.0;
    // (2026-11-27: the metres of the reaches about as near as the nearest, blended - exp(-(e - e_min) / 4 m).
    //  The nearest reach alone jumped across the bisector on the inside of every bend: the level and the
    //  rapids' white and churn keyed on it had a hard line there)
    float d2 = 1e12, along = 0.0, sw = 0.0, sa = 0.0;
    for (int i = 0; i < 25; ++i) {
        vec2 a = wm_riv[i], ab = wm_riv[i + 1] - a;
        float u = clamp(dot(p - a, ab) / dot(ab, ab), 0.0, 1.0);
        vec2 dv = p - (a + ab * u);
        float e2 = dot(dv, dv);
        float al = kRivCum[i] + u * length(ab);
        if (e2 < d2) { d2 = e2; along = al; }
        float w = exp(-sqrt(e2) / 4.0);
        sw += w; sa += w * al;
    }
    d = sqrt(d2);
    // (the weights relative to the nearest: exp(-e / 4) / exp(-e_min / 4); far off they underflow - the nearest)
    return sw > 1e-30 ? sa / sw : along;
}

// The water's level at p, under the datum (<= 0, m).
float wl_off(vec2 p) {
    if (!SW_ON(8192)) return 0.0;
    float sk = wt_sea_k(p);
    float sea = -kWlSeaDrop + scene.water_sw2.z;      // (+ the tide: water_fx.cpp water_set_tide, 2026-11-29 - on the sea only, the river keeps its level)
    if (sk >= 0.999) return sea;
    float d;
    float s = wl_river_along(p, d);
    float rk = 1.0 - smoothstep(90.0, 170.0, d);
    float riv = rk > 0.0 ? rk * wl_profile(s) : 0.0;
    return mix(riv, sea, sk);
}
float wl_at(vec2 p) { return scene.water_params.y + wl_off(p); }

#endif
