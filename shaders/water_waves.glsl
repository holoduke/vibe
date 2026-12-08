// water_waves.glsl - the water's one set of wave functions. Every body of water - the open sea, the
// lakes, the river, the stream - takes its fine waves, its ripples and its distance to the shore
// from these, scaled by fetch, depth and flow (no separate code per kind of water).
// Their data come from vk_engine/water_sim.cpp (shaders/water_sim.comp): the wind sea's four FFT
// cascades (slope, fold, height with mips; the displacement) and the ripple field round the camera.
//
// The includer declares its samplers and names them before including (after scene_ubo.glsl):
//   #define WW_GRAD <sampler2DArray>   slope xy, fold z, height w (scene binding 51)
//   #define WW_DISP <sampler2DArray>   choppy x, height, choppy z (52)          (optional)
//   #define WW_RIP  <sampler2D>        the ripple field: x height, y last step's (53) (optional)
#ifndef VIBE_WATER_WAVES_GLSL
#define VIBE_WATER_WAVES_GLSL

bool ww_fft_on() { return scene.water_fft.x > 0.5; }

// How much of each cascade (41, 13.7, 4.4, 1.37 m) a body of water raises: a wave does not grow
// longer than about a thirtieth of the stretch of water the wind blows over (its fetch) - a pond
// has only the short ones, the open sea all of them.
vec4 ww_fetch_w(float fetch) {
    return clamp(vec4(fetch) / (30.0 * scene.water_fft_L), vec4(0.0), vec4(1.0));
}

#ifdef WW_GRAD
// Slope (xy, rise per metre along x and z) and fold (z; > 0 where the choppy surface crowds
// together, > 1 where it folds over: whitecaps) of the cascades at p, each weighted by w.
// gx, gy: the pixel's footprint on the water (m) along its two axes - the mips (and the
// anisotropic filter along a grazing view) average the slopes, so far water flattens; that is the
// reference's only distance filter. `rot`: the frame the waves are laid in (unit; (1, 0) = the
// world's: the wind sea; a river passes its course's frame so the waves run with the current).
// A CASCADE SEEN FROM CLOSER THAN ITS TEXELS (2026-12-03, the owner: "the resolution or mesh seems to be very
// low. can it be more smooth"). A cascade is 64 x 64: the 41 m one has texels of 64 cm, the 13.7 m one of
// 21 cm. Near the eye a pixel is far smaller than that, and the slope between texels was the sampler's
// bilinear blend - continuous but with a crease along every texel edge, so the sea's mirror was cut into
// flat facets with hard rims (measured: the same at full render size - not the upscaler, not the grid).
// Where a cascade is magnified its slope is taken through a cubic B-spline (four bilinear taps): smooth
// in its first and second derivative, so the mirror bends instead of breaking.
vec4 ww_cubic(vec3 uvl) {
    vec2 sz = vec2(textureSize(WW_GRAD, 0).xy);
    vec2 st = uvl.xy * sz - 0.5, f = fract(st), i = floor(st);
    vec2 f2 = f * f, f3 = f2 * f;
    vec2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0, w1 = (3.0 * f3 - 6.0 * f2 + 4.0) / 6.0;
    vec2 w3 = f3 / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 g0 = w0 + w1, g1 = w2 + w3;
    vec2 t0 = (i + 0.5 + (w1 / g0 - 1.0)) / sz, t1 = (i + 0.5 + (w3 / g1 + 1.0)) / sz;
    return g0.y * (g0.x * textureLod(WW_GRAD, vec3(t0.x, t0.y, uvl.z), 0.0) + g1.x * textureLod(WW_GRAD, vec3(t1.x, t0.y, uvl.z), 0.0))
         + g1.y * (g0.x * textureLod(WW_GRAD, vec3(t0.x, t1.y, uvl.z), 0.0) + g1.x * textureLod(WW_GRAD, vec3(t1.x, t1.y, uvl.z), 0.0));
}
// One cascade's slope / fold / slope-square at p over the footprint gx, gy: the mips where a pixel covers
// texels, the cubic where texels cover pixels (scene.water_fft.y >= 2: with the choppy sea seen right).
vec4 ww_tap(vec2 p, vec2 gx, vec2 gy, int i) {
    float L = scene.water_fft_L[i];
    vec4 g = textureGrad(WW_GRAD, vec3(p / L, float(i)), gx / L, gy / L);
    if (scene.water_fft.y > 1.5) {
        float tx = L / float(textureSize(WW_GRAD, 0).x);
        float la = length(gx), lb = length(gy);
        float k = smoothstep(0.8, 1.8, tx / max(min(la, lb), 1e-5)) * (1.0 - smoothstep(1.5, 3.0, max(la, lb) / tx));
        if (k > 0.0) g = mix(g, ww_cubic(vec3(p / L, float(i))), k);
    }
    return g;
}
vec3 ww_fft_slope(vec2 p, vec2 gx, vec2 gy, vec4 w) {
    vec3 s = vec3(0.0);
    for (int i = 0; i < 4; ++i) {
        if (w[i] <= 0.001) continue;
        vec4 g = ww_tap(p, gx, gy, i);
        s += w[i] * g.xyz;
    }
    return s;
}
// The same, plus (w) the slope variance the pixel's footprint hides: per cascade E[s^2] - |E[s]|^2 from
// the mips of the slope and of its square (water_sim.comp mode 3), summed with the weights squared -
// waves too small for the pixel become a wider glint lobe (roughness), not sparkle (LEAN / Toksvig).
vec4 ww_fft_slope_var(vec2 p, vec2 gx, vec2 gy, vec4 w) {
    vec4 s = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        if (w[i] <= 0.001) continue;
        vec4 g = ww_tap(p, gx, gy, i);
        s.xyz += w[i] * g.xyz;
        s.w += w[i] * w[i] * max(g.w - dot(g.xy, g.xy), 0.0);
    }
    return s;
}
// THE OPEN SEA FROM AFAR WITHOUT TILES (2026-12-07; the owner: "from a large distance the sea has a tile-like pattern ... like
// from a few hundred metres"). Each cascade repeats every L (41, 13.7, 4.4, 1.37 m); near the eye the four together hide it,
// but from a few hundred metres the short ones have averaged away in their mips and the 41 m one stands alone - its one
// pattern ruled across the whole sea. Far out (from 60 m, fully at 220 m) the two long cascades are therefore each read
// twice - as they are and turned 0.31 rad and stretched 1.23 times (no common period: the sum never repeats) - and blended
// by a slow noise (patches ~3.7 L across) with weights cos / sin, so the slopes' spread (their variance: the glint's
// width) stays what one cascade gives; and from 150 m a longer octave is laid over them: the 41 m cascade again, turned
// -0.27 rad and stretched 3.4 times (140 m waves, at 0.55 of its slope by 450 m) - the long, uneven swell a sea shows
// from the air. Turned only a little, so the waves still run down the wind. Only the slopes (the light) - the height and
// the choppy motion, which the geometry and the CPU twin share, are as they were. VIBE_OLD_SEA_TILES=1 (SW_ON 4194304 off): the old sea.
float ww_vn(vec2 x) {
    vec2 i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    vec4 h = fract(sin(vec4(dot(i, vec2(127.1, 311.7)), dot(i + vec2(1.0, 0.0), vec2(127.1, 311.7)),
                             dot(i + vec2(0.0, 1.0), vec2(127.1, 311.7)), dot(i + vec2(1.0, 1.0), vec2(127.1, 311.7)))) * 43758.5453);
    return mix(mix(h.x, h.y, f.x), mix(h.z, h.w, f.x), f.y);
}
// One cascade read at the place R p / s (turned by R, stretched s times; the heights stretched with it, so the slopes keep
// their size): its slope back in the world's frame (R^T), the fold and the slope-square as they are.
vec4 ww_tap_xf(vec2 p, vec2 gx, vec2 gy, int i, mat2 R, float s) {
    float L = scene.water_fft_L[i] * s;
    vec4 g = textureGrad(WW_GRAD, vec3((R * p) / L, float(i)), (R * gx) / L, (R * gy) / L);
    g.xy = transpose(R) * g.xy;
    return g;
}
vec4 ww_fft_slope_var_sea(vec2 p, vec2 gx, vec2 gy, vec4 w, float dist) {
    float far = smoothstep(60.0, 220.0, dist);
    if (far <= 0.0) return ww_fft_slope_var(p, gx, gy, w);
    const mat2 R1 = mat2(0.9523, 0.3051, -0.3051, 0.9523);       // (0.31 rad)
    const mat2 R2 = mat2(0.9638, -0.2667, 0.2667, 0.9638);       // (-0.27 rad)
    vec4 s = vec4(0.0);
    for (int i = 0; i < 4; ++i) {
        if (w[i] <= 0.001) continue;
        vec4 g = ww_tap(p, gx, gy, i);
        float v = max(g.w - dot(g.xy, g.xy), 0.0);
        if (i < 2) {
            vec4 g2 = ww_tap_xf(p + vec2(31.7, 17.3) * float(i + 1), gx, gy, i, R1, 1.23);
            float th = 1.5707963 * far * ww_vn(p / (3.7 * scene.water_fft_L[i]) + vec2(7.1 * float(i), 3.3));
            float a = cos(th), b = sin(th);
            v = a * a * v + b * b * max(g2.w - dot(g2.xy, g2.xy), 0.0);
            g.xyz = vec3(a * g.xy + b * g2.xy, a * a * g.z + b * b * g2.z);
        }
        s.xyz += w[i] * g.xyz;
        s.w += w[i] * w[i] * v;
    }
    float mk = 0.55 * smoothstep(150.0, 450.0, dist) * w[0];
    if (mk > 0.001) {
        vec4 gm = ww_tap_xf(p + vec2(-113.0, 57.0), gx, gy, 0, R2, 3.4);
        s.xy += mk * gm.xy;
        s.w += mk * mk * max(gm.w - dot(gm.xy, gm.xy), 0.0);
    }
    return s;
}
// Running water: the cascades laid in the course's own frame (fp = metres down the course and
// across it, carried with the current as the caller's two phases do) so that their waves run
// DOWN the current instead of with the wind - the spectrum's wind axis is put along the course.
// ax: the way the water runs (world, unit); gx, gy: the footprint (world). Slope back in world x z.
// THE FRAME DOES NOT TURN WITH THE WIND (2026-12-08, agent "water"; the owner: "the river shader has a wave effect that is
// moving super quickly ... sideways ... not always like that. it changes over time. the direction too"). The frame used to be
// put on the LIVE wind's axis (scene.water_wind.xy). That axis veers all the time (environment.cpp water_wind_now: up to
// 0.01 rad/s), and fp.x is metres down the WHOLE course - 1 - 2 km by the lower river and the stream: turning a point 1.5 km
// from the frame's origin by 0.01 rad/s moves it 15 m/s, so the cascades raced sideways across the water, faster or slower,
// one way then the other, as the veer went. Now the frame sits on the FIXED axis kWaterAxis (scene_ubo.glsl, the wind's
// mean way): nothing in it turns, the waves run down the course at the spectrum's own speed. The spectrum itself still
// follows the live wind, so its waves run within the veer (about +-25 degrees) of the current. RULE: never turn a pattern
// by a time-varying angle about a far origin (a kilometre lever turns any slow veer into fast motion).
vec3 ww_fft_slope_flow(vec2 fp, vec2 ax, vec2 gx, vec2 gy, vec4 w) {
    vec2 ay = vec2(-ax.y, ax.x);
    vec2 wd = kWaterAxis, wp = vec2(-wd.y, wd.x);
    vec2 p  = fp.x * wd + fp.y * wp;                                   // frame -> the cascades' own place
    vec2 fx = vec2(dot(gx, ax), dot(gx, ay)), fy = vec2(dot(gy, ax), dot(gy, ay));
    vec3 s = ww_fft_slope(p, fx.x * wd + fx.y * wp, fy.x * wd + fy.y * wp, w);
    vec2 sf = vec2(dot(s.xy, wd), dot(s.xy, wp));                      // the cascades' slope -> the frame's
    return vec3(ax * sf.x + ay * sf.y, s.z);
}
#endif

#ifdef WW_DISP
// The height of the cascades at p (m about the level), each cascade faded out where a pixel
// (`foot`, m) is wider than its waves. (CPU twin: water_sim.cpp water_fft_height - with every
// cascade: the twin serves the player's own surroundings.)
float ww_fft_height(vec2 p, float foot, vec4 w) {
    float h = 0.0;
    for (int i = 0; i < 4; ++i) {
        float L = scene.water_fft_L[i];
        float k = w[i] * (1.0 - smoothstep(0.03, 0.12, foot / L));
        if (k <= 0.001) continue;
        h += k * textureLod(WW_DISP, vec3(p / L, float(i)), 0.0).y;
    }
    return h;
}
// THE CHOPPY SURFACE SEEN FROM ABOVE (2026-12-01). The cascades move each point of the sea sideways
// (x z: the choppy displacement) as well as up; the projected grid draws them so, but a pixel's hit is
// a place x on the DISPLACED surface. The point of the undisplaced sea that ended up at x is u with
// u + k D(u) = x - found by fixed-point iteration (two steps: |dD/du| is well under 1 except where the
// sea folds). The height there and every shading input (slope, fold, foam) belong to u, as the
// reference's pixel shader samples them at the undisplaced place its vertices carry.
// k: the cascades' weight here (the coast's fade); foot: the pixel's footprint (m) - a cascade whose
// waves are smaller than it is left out, as ww_fft_height does.
vec2 ww_fft_undisplace(vec2 x, float foot, float k) {
    if (k <= 1e-4) return x;
    vec2 u = x;
    for (int it = 0; it < 2; ++it) {
        vec2 d = vec2(0.0);
        for (int i = 0; i < 4; ++i) {
            float L = scene.water_fft_L[i];
            float c = 1.0 - smoothstep(0.03, 0.12, foot / L);
            if (c <= 0.001) continue;
            d += c * textureLod(WW_DISP, vec3(u / L, float(i)), 0.0).xz;
        }
        u = x - k * d;
    }
    return u;
}
// The cascades' height at the DISPLACED place x (m about the level, x k): ww_fft_height at the
// undisplaced point that moved there.
float ww_fft_height_at(vec2 x, float foot, float k) {
    if (k <= 1e-4) return 0.0;
    return k * ww_fft_height(ww_fft_undisplace(x, foot, k), foot, vec4(1.0));
}
#endif

#ifdef WW_RIP
// The ripple field (wakes, rings off the banks): its slope (xy) and height (z) at p; nothing
// outside its window round the camera, faded over its last metres.
vec3 ww_ripple(vec2 p) {
    if (scene.water_rip.w < 0.5) return vec3(0.0);
    vec2 uv = (p - scene.water_rip.xy) / scene.water_rip.z;
    vec2 eu = min(uv, 1.0 - uv);
    float e = smoothstep(0.0, 0.08, min(eu.x, eu.y));
    if (e <= 0.0) return vec3(0.0);
    const float tx = 1.0 / 512.0;
    float cell = scene.water_rip.z * tx;
    float hc = textureLod(WW_RIP, uv, 0.0).x;
    float hr = textureLod(WW_RIP, uv + vec2(tx, 0.0), 0.0).x, hl = textureLod(WW_RIP, uv - vec2(tx, 0.0), 0.0).x;
    float hu = textureLod(WW_RIP, uv + vec2(0.0, tx), 0.0).x, hd = textureLod(WW_RIP, uv - vec2(0.0, tx), 0.0).x;
    return vec3(vec2(hr - hl, hu - hd) / (2.0 * cell), hc) * e;
}
bool ww_ripple_covers(vec2 p) {
    if (scene.water_rip.w < 0.5) return false;
    vec2 uv = (p - scene.water_rip.xy) / scene.water_rip.z;
    return all(greaterThan(uv, vec2(0.1))) && all(lessThan(uv, vec2(0.9)));
}
#endif

// The distance to the shore (m), from the depth and the slope of the bed (the first-order
// distance to where the depth is 0: depth / |grad depth|). The reference keeps a signed distance
// field per region made by jump flooding; here the analytic ground answers "how deep" anywhere, and
// along a coast this is that distance where it matters (within a few tens of metres; further out
// it only has to be large). `bed_g`: the bed's gradient (rise per metre).
float ww_shore_dist(float depth, vec2 bed_g) {
    return depth / max(length(bed_g), 0.004);
}

#endif
