// Weather on surfaces over time: one pixel's share of the weather state that environment.cpp
// steps in game time (engine/weather_surface.h; scene.weather / scene.weather_b, scene_ubo.glsl).
// Used by deferred_lighting.frag (every mesh, car and person), the raymarched ground
// (terrain_rm_main_gi.glsl) and the glass (glass.frag). Include after scene_ubo.glsl.
// With WX_RAYS defined (deferred_lighting.frag, after its ray helpers) also wx_sky_cover.

float wx_h12(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

// How wet a surface is now, 0..1: the film the rain left less what has dried since. `rate` is the
// surface's own drying speed (1 standard; porous / rough and upright faces faster, smooth stone
// and metal slower, under a crown slower), `sunlit` 0..1 how much of the sun's drying it gets.
// (the same rule as WeatherSurface::wet_at)
float wx_wet(float rate, float sunlit) {
    float D = (scene.weather.y + scene.weather_b.x * clamp(sunlit, 0.0, 1.0)) * rate;
    return scene.weather.x * (1.0 - smoothstep(0.0, 1.0, D));
}
float wx_puddle() { return scene.weather.z; }

// A surface's drying rate from what the G-buffer knows: rough (porous: plaster, wood, cloth,
// soil) dries faster than smooth (polished stone, paint, metal); upright faces shed their water.
float wx_rate(float roughness, vec3 N) {
    return mix(0.75, 1.45, smoothstep(0.30, 0.85, roughness)) * mix(1.0, 1.6, 1.0 - smoothstep(0.35, 0.85, N.y));
}

// Water running down a steep face in heavy rain (scene.weather.w): thin streams along the fall
// line, wobbling, broken, with pulses running down them. Roads from ~5 degrees, walls fully.
// `px` = metres a pixel covers there (beyond a few pixels a stream is only its mean darkening).
// Returns its strength 0..1; `tilt` = how it leans the normal across the stream (a rounded bead).
float wx_streams(vec3 wp, vec3 N, float t, float px, out vec3 tilt) {
    tilt = vec3(0.0);
    float R = scene.weather.w;
    if (R < 0.01) return 0.0;
    float s = length(N.xz);                                  // sine of the slope
    float steep = smoothstep(0.08, 0.20, s) * smoothstep(-0.25, 0.0, N.y);   // (not on faces turned down)
    if (steep < 0.01) return 0.0;
    vec3 g = normalize(vec3(0.0, -1.0, 0.0) + N * N.y);     // the fall line in the surface
    vec3 a = normalize(cross(N, g));                          // across it
    float u = dot(wp, a), v = dot(wp, g);
    float sp = mix(0.9, 0.45, smoothstep(0.3, 0.9, s));      // streams this far apart (m)
    float wob = 0.30 * sin(v * 0.9 + u * 0.4) + 0.15 * sin(v * 2.3 - u * 1.1);
    float x = u / sp + wob;
    float id = floor(x);
    float h1 = wx_h12(vec2(id, 3.1)), h2 = wx_h12(vec2(id, 7.7)), h3 = wx_h12(vec2(id, 11.3));
    float on = step(h1, 0.25 + 0.55 * R);
    float f = fract(x) - 0.5 - (h2 - 0.5) * 0.5;
    float w = (0.035 + 0.05 * h3) * (0.7 + 0.6 * R) / sp;   // half width, in cells
    float seg = smoothstep(0.15, 0.45, 0.5 + 0.5 * sin(v * (0.25 + 0.2 * h2) + id * 2.3));
    float pulse = 0.65 + 0.35 * smoothstep(0.55, 1.0, fract(v * 0.8 - t * (1.2 + 0.8 * h3) + h1 * 5.0));
    float pxc = px / sp;                                      // a pixel, in cells
    float far_k = smoothstep(0.5 * w, 2.0 * w, pxc);          // 1: the stream is under a pixel
    float prof = 1.0 - smoothstep(w * 0.45 + 0.5 * pxc, w + 0.5 * pxc, abs(f));
    float mean = w * 1.2;                                     // (its share of a cell, seen from far)
    float m = mix(prof, mean, far_k) * on * seg;
    tilt = a * clamp(f / max(w, 1e-3), -1.0, 1.0) * 0.6 * prof * (1.0 - far_k);
    return clamp(R * steep * m * mix(pulse, 1.0, far_k), 0.0, 1.0);
}

// Rain drops on glass (glass.frag): beads sitting on the pane (scene.weather_b.y: they outlast the
// wet film) and, while it rains on an upright pane, drops running down with a wet trail. Nothing
// on a pane with a roof on both sides of it. `px` = metres a pixel covers (drops are millimetres:
// they fade out past ~1 cm a pixel, the pane keeps a faint haze). Returns xyz = how the drops
// bend the pane's normal (world), w = how much of the pixel is drop.
// `car_wet` >= 0: the glass of a car, which carries its own wetness (scene_ubo.glsl car_wet_at).
vec4 wx_glass_drops(vec3 wp, vec3 N, float px, float car_wet) {
    float G = scene.weather_b.y, rn = scene.weather_b.w;
    if (car_wet >= 0.0) { G = car_wet * 0.9; rn *= smoothstep(0.3, 0.8, car_wet); }
    else if (scene_sheltered(wp + N * 0.3) && scene_sheltered(wp - N * 0.3)) return vec4(0.0);
    if (G < 0.01 && rn < 0.02) return vec4(0.0);
    vec3 tx = cross(vec3(0.0, 1.0, 0.0), N);
    tx = dot(tx, tx) > 1e-4 ? normalize(tx) : vec3(1.0, 0.0, 0.0);
    vec3 ty = cross(N, tx);                                  // up along an upright pane
    vec2 q = vec2(dot(wp, tx), dot(wp, ty));
    float vert = 1.0 - abs(N.y);
    float vis = 1.0 - smoothstep(0.004, 0.012, px);
    if (vis < 0.01) return vec4(0.0, 0.0, 0.0, 0.10 * G);
    vec2 n2 = vec2(0.0);
    float cov = 0.0;
    // beads, two sizes
    for (int L = 0; L < 2; ++L) {
        float cs = L == 0 ? 0.016 : 0.009;
        vec2 gq = q / cs + float(L) * vec2(0.37, 0.71);
        vec2 id = floor(gq);
        vec2 f = fract(gq) - 0.5;
        float h = wx_h12(id + float(L) * 17.0);
        if (h > G * (L == 0 ? 0.55 : 0.8)) continue;
        vec2 c = (vec2(wx_h12(id + 3.3), wx_h12(id + 9.1)) - 0.5) * 0.45;
        float r = 0.16 + 0.24 * wx_h12(id + 5.7);
        vec2 d = f - c;
        d.y *= mix(1.0, 0.82, vert);                           // (a bead on an upright pane sags)
        float l = length(d) / r;
        if (l < 1.0) {
            float k = 1.0 - smoothstep(0.80, 1.0, l);
            n2 += d / r * 0.9 * k;
            cov = max(cov, k);
        }
    }
    // running drops while it rains on an upright pane: one per 3 cm column now and then
    if (rn > 0.02 && vert > 0.5) {
        float cw = 0.03, period = 0.55;
        float col = floor(q.x / cw);
        float h = wx_h12(vec2(col, 41.0));
        if (h < rn * 0.6) {
            float sp = 0.06 + 0.16 * wx_h12(vec2(col, 43.0));
            float y = mod(q.y + scene.water_params.w * sp + h * 7.0, period);   // 0 at the head, up the trail
            float xo = (fract(q.x / cw) - 0.5) * cw + 0.003 * sin(q.y * 40.0 + col);
            float hr = 0.0045;
            vec2 d = vec2(xo, y - hr) / hr;
            float l = length(d);
            if (l < 1.0) {
                float k = 1.0 - smoothstep(0.75, 1.0, l);
                n2 += d * 0.9 * k;
                cov = max(cov, k);
            } else if (y > hr && y < 0.16) {
                float tw = 0.0012 * (1.0 - y / 0.16);
                float k = (1.0 - smoothstep(tw * 0.5, tw, abs(xo))) * 0.5;
                n2 += vec2(xo / max(tw, 1e-4), 0.0) * 0.4 * k;
                cov = max(cov, k);
            }
        }
    }
    return vec4((tx * n2.x + ty * n2.y) * vis, max(cov * vis, 0.10 * G));
}

#ifdef WX_SHELTER_MAP
// THE SHELTER MAP (weather_shelter.cpp / weather_shelter.comp; scene binding 66, window in
// scene.weather_c): what is over the ground round the player, traced from above. Returns
// x = 1 under a roof (anything solid more than ~0.3 m over the point: a mesh roof, the station's
// canopy, a bridge, a car), y = how much a crown's leaves over it hold back (0 .. 0.95). Outside
// the window (or with no map: dry weather, VIBE_NO_SHELTER_MAP) the listed shelter boxes only.
layout(set = 0, binding = 66) uniform sampler2D u_wx_shelter;
vec2 wx_cover(vec3 wp) {
    if (scene_sheltered(wp)) return vec2(1.0, 0.0);
    vec4 W = scene.weather_c;
    if (W.z <= 0.0) return vec2(0.0);
    vec2 uv = (wp.xz - W.xy) / W.z;
    float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
    if (edge <= 0.0) return vec2(0.0);
    vec4 s = textureLod(u_wx_shelter, uv, 0.0);
    float h = wp.y - W.w;
    float fade = smoothstep(0.0, 0.04, edge);
    float roof = smoothstep(0.25, 0.6, s.r - h);
    float crown = s.g * smoothstep(0.2, 1.0, s.b - h);
    return vec2(roof, crown) * fade;
}
#endif

#ifdef WX_RAYS
// One ray straight up (40 m) from a surface: 1 = a roof - anything solid over it (no rain, no
// snow reaches it); else how much the leaves of a crown over it hold back, 0 (open sky) .. 0.95.
// A person's traced copy is looked through (a ray from a shoulder meets its own head).
float wx_sky_cover(vec3 o) {
    float T = 1.0;
    float t0 = 0.0;
    for (int k = 0; k < 3; ++k) {
        rayQueryEXT rq;
        rayQueryInitializeEXT(rq, topLevelAS, gl_RayFlagsTerminateOnFirstHitEXT, 0x01u, o + vec3(0.0, t0, 0.0), 0.001, vec3(0.0, 1.0, 0.0), 40.0 - t0);
        while (rayQueryProceedEXT(rq)) {
            if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                vec4 s = leaf_card_sample(rq);
                if (s.a > 0.33 && max(max(s.r, s.g), s.b) > 1e-3) T *= 0.6;     // (a leaf: some rain still drips by; bare twigs none)
            }
        }
        if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionTriangleEXT) break;
        if (rayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetEXT(rq, true) != 1u) return 1.0;
        t0 += rayQueryGetIntersectionTEXT(rq, true) + 0.01;
        if (t0 > 39.0) break;
    }
    return min(1.0 - T, 0.95);
}
#endif
