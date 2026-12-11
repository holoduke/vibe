#version 460
#extension GL_GOOGLE_include_directive : require
#include "depth_conv.glsl"

// Ground clutter fragment: rock-textured Lambert with the scene's sun +
// shadow + sky ambient. Ships pre-shaded colour through the gbuffer as
// material 5 (pass-through), same contract as grass.frag, so the
// deferred pass keeps the forward look exactly.

layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec3 vColor;
layout(location = 2) in vec3 vWorldPos;
layout(location = 3) in float vSunShadow;
layout(location = 4) in float vCullKill;
layout(location = 5) in float vDistToCam;
layout(location = 6) in vec4 vPrevClip;
layout(location = 7) in vec2 vUv;
layout(location = 8) in vec3 vObj;
layout(location = 9) flat in vec4 vInst;
layout(location = 10) flat in vec2 vRotSeed;
layout(location = 11) in vec3 vStoneN;
layout(location = 12) flat in float vDry;      // GPU-placed grass: its dryness by altitude (scatter.vert; scene_ubo.glsl grass_alt_dry)
layout(location = 13) flat in vec4 vGround;    // grass blades: the ground's albedo under the clump (rgb) and how dead its grass is (a) - scatter.vert, grass_ground.glsl

layout(push_constant) uniform PC {
    mat4 mvp;
    mat4 model;
    mat4 prev_mvp;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;   // .y = 1 for plants
} pc;

// (Stones are real geometry now; the depth write below is the raster depth.)
#ifdef VIBE_REVZ
layout(depth_less) out float gl_FragDepth;         // (it only ever moves away from the eye; reversed depth: depth_conv.glsl)
#else
layout(depth_greater) out float gl_FragDepth;
#endif
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outMotion;
layout(location = 2) out vec4 outGBuffer0;
layout(location = 3) out vec4 outGBuffer1;

const int kTextureCount = 19;
layout(set = 0, binding = 3) uniform sampler2D u_albedo[kTextureCount];

layout(set = 0, binding = 32) uniform sampler2D u_cloud_shadow;   // sunlight through the cloud layer (clouds.comp)
#define CLOUD_SHADOW_MAP u_cloud_shadow
#include "scene_ubo.glsl"

#include "rock_sdf.glsl"
#include "ground_fx.glsl"      // (VIBE_TEST_DEBRIS: gfx.lsd_fade.z)
#include "water_course.glsl"   // the stream's surface (wc_stream_surface)
#include "shore_wet.glsl"      // materials at the water: a stone at the waterline is wet, weed on its top under water
#include "shore_tidal.glsl"    // the tidal zone on stones by the sea (sw_tidal)
#include "heath_cards_cut.glsl"   // the heath's cards: the cut that keeps a mip's cover (written by tools/foliage/make_heath_cards.py)
#include "sea_life.glsl"       // the sea's life (parts 31..35): sl_sea_level

// The baked ground texture (terrain_bake.cpp; ground_paste.glsl gp_bake reads it the same way): streamed
// scree takes its tone from the ground it lies on.
layout(set = 0, binding = 46) uniform sampler2DArray u_sc_bake_a;
bool sc_ground_colour(vec2 xz, float dist, out vec3 alb) {
    alb = vec3(0.0);
    float t0 = gfx.paste.y;
    if (t0 <= 0.0) return false;
    float l0 = floor(max(log2(max(dist / t0, 1.0)), gfx.paste.z));
    if (l0 > 6.0) return false;
    float span0 = 2048.0 * 0.0075 * exp2(l0);
    if (max(abs(xz.x - scene.camera_pos.x), abs(xz.y - scene.camera_pos.z)) > 0.47 * span0) return false;
    vec4 a = textureLod(u_sc_bake_a, vec3(xz / span0, l0), 0.0);
    alb = a.rgb * a.rgb;
    return true;
}

vec2 _octa_encode(vec3 n) {
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    vec2 e = (n.z >= 0.0)
        ? n.xy
        : ((1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0,
                                     n.y >= 0.0 ? 1.0 : -1.0));
    return e * 0.5 + 0.5;
}

void main() {
    if (vCullKill > 0.5) discard;

    vec3 N = normalize(vNormal);
    bool plant = pc.grass_params.y > 0.5;
    vec3 wpos = vWorldPos;
    gl_FragDepth = gl_FragCoord.z;
    float stone_cav = 0.0, stone_ground = 0.0, stone_acc = 0.0, stone_rough = 1.0;
    vec3 tex_n = N;      // normal for the texture projection weights (the smooth one)
    if (!plant) {
        // Stone: real geometry with a real normal (scatter.vert). Added
        // here: fine cracks / grain as a detail normal + cavity.
        float sc = max(vInst.w, 1e-3);
        float rc = cos(vRotSeed.x), rsn = sin(vRotSeed.x);
        float seed = vRotSeed.y;
        float fp = distance(vWorldPos, scene.camera_pos.xyz) * 2.0 * scene.viewport.w / sc;
        float fine = 1.0 - smoothstep(0.006, 0.03, fp);
        vec3 ngo = normalize(vStoneN);
        vec3 no = rock_detail_normal(vObj, ngo, seed, fine, 0.0, max(fp * 0.7, 0.0025), stone_cav);
        N = normalize(vec3(rc * no.x - rsn * no.z, no.y, rsn * no.x + rc * no.z));
        tex_n = normalize(vec3(rc * ngo.x - rsn * ngo.z, ngo.y, rsn * ngo.x + rc * ngo.z));
        // Foot of the stone: soil-stained, normal eased toward the ground. (2026-12-09, agent "stones": the band
        // was 0.02 - 0.30 of the scale over the instance's base - but the base lies 0.18 of it (scree: 0.12 - 0.54)
        // under the ground, so all but a sliver of the band was buried and the stone stood on the soil with a
        // clean foot. Now from the ground line, 0.15, up to 0.55.)
        stone_ground = 1.0 - smoothstep(0.15, 0.55, (wpos.y - vInst.y) / sc);
        N = normalize(mix(N, vec3(0.0, 1.0, 0.0), stone_ground * 0.5));
    }

    if (plant) {
        // Two-sided cards / fronds: face the normal toward the viewer.
        vec3 V = normalize(scene.camera_pos.xyz - vWorldPos);
        if (dot(N, V) < 0.0) N = -N;
    }

    // Rock albedo: 2-axis "biplanar" sample of the terrain rock layer
    // (slot 7) — full triplanar is overkill for fist-sized clutter.
    vec3 bw = abs(tex_n);
    vec2 uvA = wpos.zy * 2.0;
    vec2 uvB = wpos.xz * 2.0;
    float wA = bw.x + bw.z * 0.5;
    float wB = bw.y;
    vec3 tex = (texture(u_albedo[7], uvA).rgb * wA +
                texture(u_albedo[7], uvB).rgb * wB) / max(wA + wB, 1e-3);
    vec3 albedo = tex * vColor;
    if (!plant && vRotSeed.x > 25.0) {
        // Streamed scree: the tone of the ground it lies on (the baked ground texture under its
        // base), the rock scan for the grain - a stone fallen from the cliff above wears the
        // cliff's and the slope's colour, not a fixed grey.
        vec3 gc;
        if (sc_ground_colour(vInst.xz, vDistToCam, gc)) {
            vec3 tm = textureLod(u_albedo[7], vec2(0.5), 12.0).rgb;
            vec3 grain = tex / max(tm, vec3(0.02));
            float gl = dot(gc, vec3(0.333));
            vec3 tone = mix(vec3(gl), gc, 0.55) * 0.95;          // (the hue toned down: green turf under a stone does not make it green; 0.95, was 1.15 - on the quarry's pale floor the stones stood out chalk-white)
            albedo = mix(albedo, clamp(grain, vec3(0.5), vec3(1.6)) * tone * vColor, 0.7);
        }
    }
    if (!plant) {
        albedo *= 1.0 - 0.5 * clamp(stone_cav, 0.0, 1.0);
        // (the stain is the ground's own colour where the baked ground texture is read - the soil the stone
        //  lies in, with the stone's grain - a fixed brown beyond it: grey sand, green turf and red earth each
        //  leave their own on a stone)
        vec3 gsoil;
        if (stone_ground > 0.001 && sc_ground_colour(vInst.xz, vDistToCam, gsoil)) {
            vec3 grain = clamp(tex / max(textureLod(u_albedo[7], vec2(0.5), 12.0).rgb, vec3(0.02)), vec3(0.6), vec3(1.5));
            albedo = mix(albedo, gsoil * mix(vec3(1.0), grain, 0.5) * 0.85, stone_ground * stone_ground * 0.9);
            albedo *= 1.0 - 0.35 * smoothstep(0.75, 1.0, stone_ground);      // (and darker in the crease where it goes into the ground: the contact the ground cannot shade)
        } else {
            albedo = mix(albedo, albedo * vec3(0.52, 0.47, 0.38), stone_ground * 0.85);
        }
        // What LIES on a stone's up faces - snow above the snow line on every stone, dust on
        // scree (rot > 4 pi: scatter.cpp) - there or not (the reference's accumulation: binary by
        // slope, its edge broken by the detail normal, kept off the raised grain's flanks).
        if ((int(gfx.rock.y + 0.5) & 8) != 0) {
            float hgt  = clamp(0.5 * dot(tex, vec3(0.333)) / max(dot(textureLod(u_albedo[7], vec2(0.5), 12.0).rgb, vec3(0.333)), 0.02), 0.0, 1.0);
            float snow = 0.8 * smoothstep(0.5, 1.0, snow_summer(wpos.y, 0.5, N.z)) * (wpos.y > kSnowLowest ? stream_snow_clear(wpos.xz) : 1.0);      // (none along the stream: scene_ubo.glsl)
            float rate = max(vRotSeed.x > 12.5 ? 0.17 : 0.0, snow);
            float dn   = (N.x - tex_n.x) + (N.z - tex_n.z);
            stone_acc  = ceil(clamp(rate - 1.0 + N.y - 4.0 * dn * dn * (1.0 - hgt), 0.0, 1.0));
            albedo = mix(albedo, snow > 0.17 ? vec3(0.62, 0.65, 0.70) : vec3(0.130, 0.112, 0.082), stone_acc * (snow > 0.17 ? 1.0 : 0.8));
            // the grain in the gloss, near only (gone by 13 m)
            stone_rough = mix(1.0, mix(1.22, 0.74, smoothstep(0.25, 0.75, hgt)), 1.0 - clamp((vDistToCam - 3.0) / 10.0, 0.0, 1.0));
        }
    }
    int part = plant ? int(vUv.x + 0.5) : -1;
    // (part 10 = a flowering stalk of the meadow: a grass blade in everything but its head)
    float stalk_u = 0.0;
    bool  stalk = part == 10;
    if (stalk) { part = 8; stalk_u = 2.0; }
    // (THE HEATH, 2026-12-06 - heath_region.glsl: 11 = a plume grass's stalk and plume, 12 = a heather sprig, 13 = a
    //  plume grass's leaf. Blades in how they stand, move and are lit; what they show is drawn below.)
    bool  plume = part == 11, sprig = part == 12, hleaf = part == 13;
    if (plume || sprig || hleaf) { stalk_u = float(part) - 8.0; part = 8; }
    // (dissolve + 2: the instance's colour is the plant's own - scatter.vert, tuft_place.comp THE HEATH)
    float dis = vRotSeed.y;
    bool  own_col = false;
    if (part == 8 && dis > 1.5) { own_col = true; dis -= 2.0; }
    float ign = 1.0;       // (this pixel's number for the dissolve - and for the plume's haze)
    if (part == 8 && (dis < 0.999 || plume || sprig)) {
        // Grass tufts at the end of their range dissolve (the reference game's foliage pixel
        // shader: interleaved gradient noise against the instance's fade, a new pattern
        // every frame for the temporal filter to even out).
        uint  fr = uint(pc.grass_params.z * 60.0);
        float nn = float((((fr * 73u) & 255u) * 73u + uint(gl_FragCoord.w * 65536.0)) & 255u);
        float noise = fract(52.98292 * fract(dot(gl_FragCoord.xy + nn * vec2(32.665, 11.815), vec2(0.06711056, 0.00583715))));
        if (noise < 1.0 - dis) discard;
        ign = noise;
    }
    if (plant) {
        // Part colours: stems / leaves green (ferns carry their own
        // tint), petals = instance colour, flower centre golden.
        bool fern = vColor.g > vColor.r * 1.5 && vColor.g > vColor.b * 1.5 && vColor.g < 0.35;
        bool reed = vColor.r > 0.28 && vColor.r < 0.5 && vColor.g > 0.3 && vColor.b < 0.25 && vColor.g < vColor.r * 1.25;
        vec3 leaf = fern ? vColor : vec3(0.11, 0.22, 0.05);
        leaf *= 0.8 + 0.4 * vUv.y;                // tips catch more light
        albedo = (part == 0) ? leaf : (part == 1 ? vColor : vec3(0.75, 0.55, 0.04));
        if (part == 9) {
            // Lily pad. Leaf coordinates from the mesh: angle round the pad
            // centre and radius. Glossy deep green; paler veins fan out from
            // the centre and fork toward the rim; a thin brown, slightly
            // nibbled margin. The underside (seen from under water) is the
            // purplish red of a real lily pad, with the veins standing out.
            float pang = (vUv.x - 9.0) / 0.4 * 3.14159265;
            float pr   = clamp(vUv.y * 32.0 / 0.98, 0.0, 1.0);
            float nv   = mix(11.0, 22.0, smoothstep(0.45, 0.75, pr));          // veins fork further out
            float vd   = abs(fract(pang / 6.2831853 * nv + 0.5) - 0.5) * 2.0;
            float vw   = max(fwidth(pang / 6.2831853 * nv) * 2.0, 0.02);
            float veins = (1.0 - smoothstep(0.06, 0.06 + vw + 0.10, vd)) * smoothstep(0.03, 0.2, pr);
            float mott = fract(sin(dot(floor(wpos.xz * 60.0), vec2(12.9898, 78.233))) * 43758.5453);
            vec3 top = mix(vec3(0.045, 0.140, 0.038), vec3(0.085, 0.215, 0.055), veins * 0.75);
            top *= 0.85 + 0.30 * mott;
            top = mix(top, vec3(0.20, 0.16, 0.05), smoothstep(0.90, 1.0, pr) * 0.75);
            top = mix(top, vec3(0.12, 0.10, 0.03), step(0.93, mott) * smoothstep(0.5, 1.0, pr) * 0.6);   // blemishes
            vec3 under = mix(vec3(0.22, 0.07, 0.10), vec3(0.34, 0.20, 0.16), veins);
            // The flowers shade the pads under them (soft contact shadow),
            // and each pad darkens a little toward where the next one
            // overlaps it.
            if (!(vColor.r < 0.05 && vColor.g < 0.05 && vColor.b < 0.05)) {
                float f1 = length(vObj.xz - vec2(0.15, -0.12)), f2 = length(vObj.xz - vec2(-0.30, 0.24));
                top *= mix(0.42, 1.0, smoothstep(0.03, 0.17, f1)) * mix(0.50, 1.0, smoothstep(0.02, 0.12, f2));
            }
            top *= mix(0.80, 1.0, smoothstep(0.0, 0.25, pr));          // deeper green at the centre
            bool from_below = scene.camera_pos.y < wpos.y;
            albedo = from_below ? under : top;
        }
        if (part >= 20 && part <= 30) {
            // Small debris (scatter_debris_meshes.inl): the colour the placement gave it, a little
            // variation along the piece; the litter's scrap of paper (uv.x .25 over the can) white-grey.
            albedo = vColor * (0.85 + 0.3 * fract(vUv.y * 3.7 + vRotSeed.y));
            if (part == 25 && fract(vUv.x) > 0.1) albedo = vec3(0.62, 0.61, 0.57);
            // The strand line (tuft_place.comp THE STRAND LINE): wrack - each frond its own shade, the
            // air bladders a paler yellow-brown; shells - fine growth rings, the mussel blue-black;
            // driftwood - the grain running along it, cracks darker.
            if (part == 28) albedo = vUv.y > 0.9 ? vColor * vec3(1.9, 1.7, 1.2) : vColor * (0.7 + 0.6 * fract(vUv.y * 1.43));
            if (part == 29) {
                float rings = 0.88 + 0.12 * sin(length(vObj.xz) * 900.0);
                albedo = vUv.y > 0.85 ? vec3(0.035, 0.040, 0.060) : vColor * rings * (0.85 + 0.3 * fract(vUv.y * 5.3));
            }
            if (part == 30) {
                float grain = 0.82 + 0.18 * sin(dot(vObj, vec3(9.0, 40.0, 63.0)) + 3.0 * sin(dot(vObj, vec3(31.0, 0.0, 17.0))));
                albedo = vColor * grain;
            }
            if (gfx.lsd_fade.z > 0.5) albedo = vec3(1.0, 0.0, 1.0);       // (VIBE_TEST_DEBRIS=1: where it lies)
        }
        if (part >= 31) {
            // THE SEA'S LIFE (sea_life.glsl; meshes scatter_sea_meshes.inl). t: along the blade / frond.
            float t = clamp(vUv.y, 0.0, 1.0);
            float u = clamp((vUv.x - float(part)) / 0.4, -1.0, 1.0);
            vec3  Vv = normalize(scene.camera_pos.xyz - vWorldPos);
            if (part == 31) {
                // sea grass: deep green, paler toward the tips, a few tips browned and frayed
                albedo = vColor * mix(0.55, 1.15, smoothstep(0.0, 0.8, t));
                float dead = step(0.8, fract(vInst.x * 0.37 + vInst.z * 0.61 + floor(vObj.x * 40.0) * 0.13));
                albedo = mix(albedo, vec3(0.20, 0.16, 0.07), dead * smoothstep(0.65, 0.95, t));
            } else if (part == 32) {
                // kelp: the stipe dark, the fronds olive-brown, lighter and yellower toward their edges and tips
                // kelp (scatter_sea_meshes.inl: stipes t < 0.185, bladders t = 0.19, blades 0.2 .. 1):
                // olive-brown, darker toward the base; faint streaks along the blade; the edges rippled
                // (a normal pattern across the blade's width); seen AGAINST the light the blade lets it
                // through tinted green-gold (lit as a leaf - material 2 - the back-light takes this hue),
                // seen with the light it stays brown
                vec3  Ls = normalize(scene.sun_direction.xyz);
                float back = smoothstep(0.0, 0.7, dot(-Vv, Ls));
                if (t < 0.185) albedo = vColor * 0.45;
                else if (t < 0.195) albedo = vColor * vec3(1.35, 1.25, 0.8);
                else {
                    float streak = 0.88 + 0.12 * sin(u * 7.0 + t * 23.0 + vObj.x * 37.0);
                    albedo = vColor * mix(0.55, 1.05, smoothstep(0.2, 0.75, t)) * streak;
                    albedo *= mix(0.6, 1.0, smoothstep(0.0, 1.3, vObj.y));          // (darker toward the stand's base)
                    albedo = mix(albedo, albedo * vec3(1.15, 1.45, 0.55), back);
                    // the rippled edge: the normal tilted across the blade, a wave along its length, strongest at the edges
                    vec3  dp1 = dFdx(vWorldPos), dp2 = dFdy(vWorldPos);
                    vec2  du1 = dFdx(vec2(u, t)), du2 = dFdy(vec2(u, t));
                    vec3  Tu = dp1 * du2.y - dp2 * du1.y;
                    if (dot(Tu, Tu) > 1e-12) {
                        Tu = normalize(Tu - N * dot(N, Tu));
                        float rip = sin(t * 95.0 + vObj.y * 13.0) * smoothstep(0.35, 1.0, abs(u)) * sign(u);
                        N = normalize(N + Tu * (0.45 * rip));
                    }
                }
            } else if (part == 33) {
                // a fish: countershaded - a dark back, silver flanks, a white belly; a dark line along its side
                float ny = normalize(vNormal).y;
                albedo = mix(vec3(0.50, 0.53, 0.56), vec3(0.045, 0.065, 0.075), smoothstep(0.15, 0.6, ny));
                albedo = mix(albedo, vec3(0.78, 0.79, 0.78), 1.0 - smoothstep(-0.7, -0.3, ny));
                albedo *= 1.0 - 0.45 * (1.0 - smoothstep(0.03, 0.12, abs(ny - 0.08)));
                albedo *= 0.85 + 0.3 * vColor.g;
            } else if (part == 34) {
                // a gull: a white body and underwings, grey above, black wing tips with a white spot
                bool under = dot(normalize(vNormal), Vv) < 0.0;
                float span = vUv.y;
                albedo = span < 0.01 ? (normalize(vNormal).y > 0.55 ? vec3(0.55, 0.57, 0.60) : vec3(0.85, 0.85, 0.83))
                                     : (under ? vec3(0.82, 0.82, 0.80) : vec3(0.52, 0.54, 0.58));
                float tip = smoothstep(0.80, 0.84, span);
                albedo = mix(albedo, vec3(0.035), tip);
                float spot = (1.0 - smoothstep(0.015, 0.03, abs(span - 0.93))) * step(0.0, u) * tip;
                albedo = mix(albedo, vec3(0.85), 0.9 * spot);
            } else {
                // a kelp raft: wet olive-brown fronds and a pale stick
                albedo = vUv.y > 0.9 ? vec3(0.46, 0.44, 0.40) : vec3(0.10, 0.075, 0.032) * (0.7 + 0.6 * fract(vUv.y * 1.43));
            }
            // under the water: the bed's tint by depth (shore_wet.glsl) and the light lost on its way down
            float below = sl_sea_level() - vWorldPos.y;
            if (below > 0.0 && part != 34) {
                float rk;
                vec3 tb = sw_bed_tint(albedo, below, clamp(scene.water_color.rgb * 2.5, vec3(0.01), vec3(0.9)), rk);
                albedo = mix(albedo, tb, part == 32 ? 0.45 : 1.0) * exp(-0.06 * below);      // (kelp keeps more of its own brown)
            }
        }
        if ((part == 1 || part == 2) && vColor.r < 0.05 && vColor.g < 0.05 && vColor.b < 0.05) discard;   // lily raft without a flower
        if (part == 1 && vColor.r > 0.85 && vColor.b > 0.5) {
            // Lily petals: translucent, a touch warmer toward the base.
            // Petals: warm and shaded deep in the cup, clean at the tips,
            // the inner faces a touch darker than the lit outsides.
            float ph = smoothstep(0.0, 0.07 * vInst.w, wpos.y - vInst.y - 0.03 * vInst.w);
            float pr2 = min(length(vObj.xz - vec2(0.15, -0.12)) / 0.13, length(vObj.xz - vec2(-0.30, 0.24)) / 0.09);
            albedo = vColor * mix(vec3(0.78, 0.66, 0.50), vec3(1.0), smoothstep(0.10, 0.75, pr2));
            albedo *= mix(0.80, 1.0, ph);
        }
        if (part == 6) {
            // Mushroom stem + gills: pale cream, fibrous streaks, gills darker.
            float gn = fract(sin(dot(floor(wpos * vec3(420.0, 60.0, 420.0)), vec3(12.9898, 78.233, 37.719))) * 43758.5453);
            albedo = vec3(0.70, 0.64, 0.52) * (0.85 + 0.25 * gn);
            albedo *= mix(0.55, 1.0, smoothstep(-0.3, 0.6, N.y + 0.6));   // undersides (gills) in their own shade
        }
        if (part == 7) {
            // Mushroom cap: instance colour, paler toward the rim, fine
            // mottling; red ones get the white flecks of a fly agaric.
            float m1 = fract(sin(dot(floor(wpos * 160.0), vec3(12.9898, 78.233, 37.719))) * 43758.5453);
            albedo = vColor * (0.88 + 0.22 * m1) * mix(1.0, 1.25, smoothstep(0.55, 1.0, N.y < 0.9 ? 1.0 - N.y : 0.0));
            if (vColor.r > 0.6 && vColor.g < 0.2) {
                float fl = fract(sin(dot(floor(wpos * 70.0), vec3(7.13, 157.1, 113.7))) * 43758.5453);
                albedo = mix(albedo, vec3(0.86, 0.84, 0.78), step(0.86, fl) * smoothstep(0.2, 0.6, N.y));
            }
        }
        if (part == 5) {
            // Cattail head: dense, velvety, dark chocolate brown with fine
            // vertical grain and a slightly lighter, worn top.
            float gn = fract(sin(dot(floor(wpos * vec3(260.0, 90.0, 260.0)), vec3(12.9898, 78.233, 37.719))) * 43758.5453);
            albedo = vec3(0.16, 0.085, 0.04) * (0.80 + 0.40 * gn);
            albedo = mix(albedo, vec3(0.26, 0.17, 0.10), smoothstep(0.75, 1.0, fract(wpos.y * 4.0)) * 0.3);
        }
        if (part == 4) {
            // Petal: the photographed petal structure (atlas right half), tinted.
            float pu = clamp((vUv.x - 4.0) / 0.4, -1.0, 1.0);
            float pt = clamp(fract(vUv.y * 32.0) / 0.98, 0.0, 1.0);
            vec3 pet = texture(u_albedo[18], vec2(0.5 + (pu * 0.5 + 0.5) * 0.5, (1.0 - pt) * 0.498)).rgb;      // (the atlas is the slot's upper half: world_textures.cpp)
            vec3 pm  = textureLod(u_albedo[18], vec2(0.75, 0.25), 9.0).rgb;
            albedo = vColor * clamp(pet / max(pm, vec3(0.05)), vec3(0.5), vec3(1.4));
            albedo *= mix(0.80, 1.0, smoothstep(0.0, 0.35, pt));      // deeper toward the centre
        }
        if (part == 8) {
            // Grass tuft blade: the instance tint is the grass colour. Darker
            // and shaded toward the root (the clump shades itself), a pale
            // midrib, lighter and a little yellower toward the tip.
            float u = clamp((vUv.x - 8.0 - stalk_u) / 0.4, -1.0, 1.0);
            float t = clamp(fract(vUv.y * 32.0) / 0.98, 0.0, 1.0);
            float mid = 1.0 - smoothstep(0.0, 0.35, abs(u));
            vec3 bladec = vColor;
            // (a plume grass's leaves: fine, grey-green, flushed with the clump's own red toward the tips)
            if (hleaf) bladec = mix(vec3(0.085, 0.125, 0.050), vColor * 0.55, 0.18 + 0.42 * smoothstep(0.35, 1.0, t));
            albedo = bladec * mix(0.42, 1.12, smoothstep(0.0, 0.75, t));
            albedo = mix(albedo, albedo * vec3(1.25, 1.18, 0.80), smoothstep(0.6, 1.0, t) * 0.6);
            albedo *= 1.0 + 0.18 * mid;
            if (!own_col) {
            // (a dry area: the blade itself a little yellower too - scene_ubo.glsl meadow_dry_area; the ground's hue below has it as well)
            albedo = meadow_dry_tint(albedo, meadow_dry_area(vWorldPos.xz) * smoothstep(0.5, 6.0, vWorldPos.y - scene.water_params.y));
            // (GRASS BY ALTITUDE: a little yellower toward the snow line, fresh by the stream - the clump's own number, scatter.vert)
            albedo = grass_alt_tint(albedo, vDry);
            // One surface with the ground (the reference game's foliage tint, read from its compiled
            // foliage shader pixel shader): the blade takes the HUE of the ground it stands on and
            // keeps its own brightness - albedo -> sqrt(ground * albedo), scaled back to the
            // albedo's luminance. Wholly at the root (where blade and turf meet), partly above.
            {
                const vec3 kLum = vec3(0.212671, 0.71516, 0.072169);
                // (2026-12-11: the ground's own albedo under the clump - its dry earth / green mix, red sand, the meadow's
                //  patches, drier with height: grass_ground.glsl, once per clump in scatter.vert. It was the grass tint
                //  alone, so the brown patches the ground shows from 40 m ended where the grass began.)
                vec3  gcol = vGround.rgb;
                vec3  g    = sqrt(max(gcol * albedo, vec3(0.0)));
                vec3  hued = g * (dot(albedo, kLum) / max(dot(g, kLum), 0.001));
                albedo = mix(albedo, hued, mix(0.9, 0.4, smoothstep(0.0, 0.3, t)));
                // DEAD GRASS ON BROWN GROUND (2026-12-11, the owner: "a more brownish / dead colour of the grass on those
                // spots"): where the ground's hue is brown (vGround.a, grass_ground_dead) the blades turn straw - pale
                // yellow to dull brown, less saturated, a little lighter (dry leaves) - each blade its own shade and
                // amount, so a dead patch is a mix of dead and half-dead blades, not one flat colour.
                if (vGround.a > 0.001) {
                    float bh = fract(sin(floor(vUv.y * 32.0) * 12.9898 + vInst.x * 0.37 + vInst.z * 0.61) * 43758.5453);
                    vec3  sc = mix(vec3(1.50, 1.28, 0.60), vec3(1.32, 1.00, 0.66), bh);
                    vec3  straw = sc * (dot(albedo, kLum) / dot(sc, kLum)) * mix(0.95, 1.18, fract(bh * 7.13));
                    albedo = mix(albedo, straw, vGround.a * mix(0.55, 1.0, fract(bh * 3.71)));
                }
            }
            }
            // THE HEATH (second pass, 2026-12-06). A plume's head and a heather spray are CARDS (scatter_plant_meshes.inl
            // heath_strip): u across, t along; what they show is cut out of the heath's four pictures in the lower half
            // of slot 18 (assets/foliage/heath_cards.png, tools/foliage/make_heath_cards.py; world_textures.cpp packs
            // it): R = flower (the clump's own colour), G = leaf, the rest wood; B = brightness; A = cover.
            // THE CUT KEEPS ITS COVER AT ANY DISTANCE: a card is cut where its cover passes a level, and the level is
            // the one at which THIS mip leaves as much of the card standing as the full picture cut at one half
            // (heath_cards_cut.glsl: a mip's texel is a mean, so cut at one half a far spray thins away or closes
            // into a slab). The plume's edge is thinned by the dissolve's noise, a new pattern every frame for the
            // temporal filter: hairs, not a cut-out. Past the last mips of a card the pixel is kept by the card's own
            // mean cover (the same noise): a far clump is a haze of its colour, not a quad.
            if (plume || sprig) {
                float bi  = floor(vUv.y * 32.0);
                float hsh = fract(sin(bi * 12.9898 + vInst.x * 0.37 + vInst.z * 0.61) * 43758.5453);      // (this card of this clump)
                float tt  = sprig ? t : (t - 0.58) / 0.42;          // (0.58: ScatterSet::kPlumeHead - the stalk is bare below it)
                if (tt > 0.0) {
                    float col = (sprig ? 0.0 : 2.0) + step(0.5, hsh);
                    float uu  = fract(hsh * 7.31) < 0.5 ? u : -u;
                    vec2  cuv = vec2((col + 0.5 + 0.47 * uu) * 0.25, 0.5 + 0.5 * clamp(1.0 - tt, 0.004, 0.996));
                    float lod = max(textureQueryLod(u_albedo[18], cuv).y - 0.5, 0.0);      // (the mip the read below takes)
                    vec4  card = texture(u_albedo[18], cuv, -0.5);
                    int   l0  = int(min(lod, 6.0));
                    float cut = sprig ? mix(kHeathCutHeather[l0], kHeathCutHeather[l0 + 1], clamp(lod - float(l0), 0.0, 1.0))
                                      : mix(kHeathCutPlume[l0], kHeathCutPlume[l0 + 1], clamp(lod - float(l0), 0.0, 1.0));
                    float far = smoothstep(5.0, 7.0, lod);                       // (the card is a few texels: a haze by its mean cover)
                    float soft = sprig ? 0.04 : 0.22;                            // (the plume: an airy edge)
                    float keep = clamp((card.a - cut) / soft + 0.5, 0.0, 1.0);
                    keep = mix(keep, clamp(card.a * 1.6, 0.0, 1.0), far);
                    if (keep <= ign * 0.999) discard;
                    float lum = 0.40 + 0.95 * card.b;
                    float woodk = max(1.0 - card.r - card.g, 0.0);
                    if (sprig) {
                        // heather: the bells in the clump's colour, scale leaves green (brown-green toward the foot), wood dark
                        vec3 leafc = mix(vec3(0.062, 0.058, 0.028), vec3(0.046, 0.078, 0.030), smoothstep(0.10, 0.45, t));
                        albedo = (vColor * 1.18 * card.r + leafc * card.g + vec3(0.085, 0.060, 0.040) * woodk) * lum;
                        albedo *= mix(0.58, 1.0, smoothstep(0.0, 0.6, t));          // (the cushion's inside is in its own shade)
                    } else {
                        // plume: spikelets and awns in the clump's colour, the axis and the branches straw; paler, pinker tips
                        // (a seed head is silk on straw: the clump's pink only half way)
                        albedo = (mix(vColor, vec3(0.44, 0.35, 0.26), 0.5) * 1.12 * card.r + vec3(0.30, 0.24, 0.13) * (card.g + woodk)) * lum;
                        albedo = mix(albedo, albedo * 1.22 + vec3(0.04, 0.022, 0.03), tt * tt * 0.5);
                    }
                } else albedo = mix(vec3(0.20, 0.17, 0.08), vColor * 0.6, 0.35) * mix(0.6, 1.0, t / 0.58);      // (the plume's bare stalk)
            }

            // (the game brightens the face turned from the camera a little: thin blades let light through)
            if (!gl_FrontFacing) albedo *= 1.1;
            // The meadow's flower head: yellow from where the stalk swells, a little deeper at its
            // base and paler at the tip, each clump its own shade (from its tint).
            if (stalk && !plume && !sprig && !hleaf) {
                float hd = smoothstep(0.58, 0.68, t);
                float sh = dot(vColor, vec3(2.0, 1.2, 4.0));
                vec3  yel = mix(vec3(0.80, 0.50, 0.02), vec3(0.93, 0.72, 0.05), clamp(sh * 0.9 - 0.25 + 0.4 * t, 0.0, 1.0));
                albedo = mix(albedo, yel * (gl_FrontFacing ? 1.0 : 1.08), hd);
            }
        }
        if (part == 3) {
            // Leaf blade with real leaf-space coordinates: u across (-1..1),
            // t along (0 base .. 1 tip). Procedural venation - a pale midrib,
            // side veins sweeping forward from it, fine cross-veining - plus
            // the colour structure of a real leaf (paler along the veins and
            // toward the base, darker blade, slightly yellowed margin) and a
            // matching relief in the shading normal.
            float u = clamp((vUv.x - 3.0) / 0.4, -1.0, 1.0);
            float t = clamp(fract(vUv.y * 32.0) / 0.98, 0.0, 1.0);
            float au = abs(u);
            float fw = max(fwidth(u), 1e-3);
            float mid = 1.0 - smoothstep(0.035, 0.035 + fw * 1.5 + 0.03, au);
            float vph = t * 7.0 - au * 1.6;                       // veins angle toward the tip
            float vd  = abs(fract(vph) - 0.5) * 1.8;
            float vfw = max(fwidth(vph), 1e-3);
            float side = (1.0 - smoothstep(0.03, 0.03 + vfw * 1.5 + 0.04, vd)) *
                         smoothstep(0.02, 0.15, au) * (1.0 - smoothstep(0.75, 1.0, au)) *
                         (1.0 - smoothstep(0.25, 0.9, vfw));     // fade out when sub-pixel
            float fine = sin(vph * 6.2832 * 4.0 + au * 23.0) * 0.5 + 0.5;
            fine *= 1.0 - smoothstep(0.08, 0.5, vfw * 4.0);
            float vein = max(mid * 0.8, side * 0.38);
            vec3 blade = vec3(0.085, 0.20, 0.045) * (0.86 + 0.20 * fine);
            blade = mix(blade, blade * vec3(1.25, 1.12, 0.75), smoothstep(0.7, 1.0, au));   // margin
            blade *= mix(1.15, 0.92, t);                                                   // paler base
            albedo = mix(blade, vec3(0.30, 0.42, 0.14), vein);
            // Photographed leaf surface (atlas left half) as the fine structure.
            {
                vec3 lt = texture(u_albedo[18], vec2((u * 0.5 + 0.5) * 0.5, (1.0 - t) * 0.498)).rgb;
                vec3 lm = textureLod(u_albedo[18], vec2(0.25, 0.25), 9.0).rgb;
                albedo *= clamp(lt / max(lm, vec3(0.03)), vec3(0.55), vec3(1.6));
                if (fern) albedo = albedo * (vColor / vec3(0.085, 0.20, 0.045)) * 0.9;   // ferns keep their own green
                // Reed blades: grey-green with straw tips, parallel veins only.
                if (reed) albedo = mix(albedo, vColor * 0.55, 0.6) * mix(1.0, 1.25, smoothstep(0.75, 1.0, t)) +
                                   vec3(0.10, 0.08, 0.02) * smoothstep(0.82, 1.0, t);
            }
            // Relief: the blade bulges between the veins.
            vec3 across = normalize(cross(N, vec3(0.0, 1.0, 0.0)) + vec3(1e-4));
            float bump = (fract(vph) - 0.5) * (1.0 - vein) * (1.0 - smoothstep(0.25, 0.9, vfw));
            N = normalize(N + across * (sign(u) * 0.10 * (1.0 - mid)) + cross(N, across) * (bump * 0.35));
        }
    }

    vec3  L = normalize(scene.sun_direction.xyz);
    // Plant-scale light and dark side. Every leaf / petal is shaded on its
    // own (two-sided, wrapped), so a whole flower or fern came out evenly
    // lit. The half of the plant turned away from the sun sits in the
    // plant's own shade: darken it by where the point lies around the
    // plant's centre, seen from the sun.
    if (plant) {
        float sc  = max(vInst.w, 0.05);
        // Horizontal offset from the plant's axis, against the sun's compass
        // direction: the far half of a flower head / fern is in shade even
        // with a high sun. Lower parts are shaded by the parts above them.
        vec2  rel = wpos.xz - vInst.xz;
        float rl  = length(rel);
        vec2  Lh  = L.xz / max(length(L.xz), 1e-3);
        float side = rl > 1e-4 ? dot(rel / rl, Lh) : 0.0;  // +1 sun side .. -1 shade side
        float k    = smoothstep(0.0, 0.05 * sc, rl);
        if (part == 6 || part == 7) k *= 0.25;                         // mushrooms: solid caps keep their own shape
        if (part >= 20) k = 0.0;                                       // (debris: lying flat, no plant-scale shade)
        float lit_side = mix(0.38, 1.10, smoothstep(-0.8, 0.7, side));
        float h01  = clamp((wpos.y - vInst.y) / (0.45 * sc), 0.0, 1.0);
        // Plant-level normal (the crown trick of the trees): bend the
        // shading normal outward from the stem, so the deferred sun term
        // itself goes dark on the far side. Scaling the albedo alone was
        // washed out by the bright sun after tone mapping.
        vec3 outw = normalize(vec3(rel.x, 0.55 * rl + 0.02 * sc, rel.y));
        N = normalize(mix(N, outw, 0.88 * k));
        if (part >= 31) h01 = 1.0;                                     // (the sea's life: its own shading above)
        albedo *= mix(1.0, mix(0.55, 1.05, smoothstep(-0.8, 0.7, side)), k) * mix(0.62, 1.0, h01);
        // THE PLUME GRASS AGAINST THE LIGHT: a seed head is a cloud of fine hairs - it takes the light from wherever it
        // comes (its normal leans to the sun), and seen toward a low sun it glows: the light comes through it, paler
        // and pinker than the head lit from the front. The heather's bells let a little through as well.
        if (plume || sprig) {
            vec3  Vv   = normalize(scene.camera_pos.xyz - vWorldPos);
            float day  = smoothstep(0.0, 0.12, L.y);
            float back = smoothstep(-0.15, 0.85, dot(-Vv, L)) * day;
            if (plume) {
                N = normalize(mix(N, L, 0.55 * day));
                albedo = mix(albedo, albedo * vec3(2.10, 1.60, 1.35) + vec3(0.05, 0.022, 0.02), back);
            } else albedo *= 1.0 + 0.30 * back;
        }
    }
    // Plants grow OUT of the ground (2026-11-27; the reference game's foliage takes the ground's
    // colour at its root): within a band over the plant's foot the albedo takes the hue of the
    // ground it stands on (the baked ground texture under it - sc_ground_colour; the blade's own
    // brightness kept, sqrt(ground x albedo) as the tufts' rule above), the soil itself at the very
    // foot, and the foot is in the plant's own shade. Not the lily rafts (parts 1, 2, 9: on the
    // water) nor the debris (>= 20: lying flat).
    if (plant && part != 1 && part != 2 && part != 9 && part < 20) {
        float zone = (part == 8 ? 0.09 : 0.14) * clamp(vInst.w, 0.4, 2.5);
        float rb = 1.0 - smoothstep(0.0, zone, wpos.y - vInst.y);
        vec3 gcl;
        if (rb > 0.001 && sc_ground_colour(vInst.xz, vDistToCam, gcl)) {
            const vec3 kLumR = vec3(0.212671, 0.71516, 0.072169);
            vec3 g = sqrt(max(gcl * albedo, vec3(0.0)));
            vec3 hued = g * (dot(albedo, kLumR) / max(dot(g, kLumR), 0.001));
            albedo = mix(albedo, hued, 0.75 * rb);
            albedo = mix(albedo, gcl, 0.35 * rb * rb);
        }
        if (part != 8) albedo *= mix(1.0, 0.72, rb);       // (a tuft's blade is shaded toward its root already)
    }
    // STONES LIE IN THE GROUND (2026-12-09, agent "stones"; the owner: "blend the stones with the terrain better close
    // up"). The debris' pebbles, gravel and stones (parts 22, 26, 27: tuft_place.comp gives them one plain grey) were
    // the same grey on chalk, sand and red earth - and on a pale quarry floor they stood out chalk-white, with a clean
    // foot. Now a piece is the rock of the ground it lies on (the baked ground under it, as the streamed scree's tone:
    // the piece's own grey kept as its variation, the hue toned down), its lower part takes the soil, and the crease
    // where it goes into the ground is darker (the contact the ground cannot shade: the pieces are not in the TLAS).
    if (plant && (part == 22 || part == 26 || part == 27)) {
        vec3 gcl;
        if (sc_ground_colour(vInst.xz, vDistToCam, gcl)) {
            float hgt  = max(wpos.y - vInst.y, 0.0);                          // (over the piece's base, metres)
            float foot = 1.0 - smoothstep(0.004, part == 27 ? 0.06 : 0.018, hgt);
            vec3  tone = mix(vec3(dot(gcl, vec3(0.333))), gcl, 0.55);
            // (0.34: the grey tuft_place.comp gives them - their own colour a variation round it, held to 0.6 .. 1.25 x the
            //  ground's tone: 2026-12-10, the sandstone country's stones were 1.5 x and lay chalk white on the quarry's floor)
            albedo = mix(albedo, tone * clamp(albedo / 0.34, vec3(0.6), vec3(1.25)) * 0.9, 0.65);
            albedo = mix(albedo, gcl * 0.8, foot * foot * 0.8);
            albedo *= 1.0 - (part == 27 ? 0.45 : 0.35) * smoothstep(0.6, 1.0, foot);      // (a stone's crease deeper: it reads as lying in the ground)
        }
    }
    // Half-Lambert wrap (same reason as grass.frag): hard Lambert on
    // randomly-rotated faceted rocks floors half the faces to black.
    float ndl_raw = dot(N, L);
    float wrap = ndl_raw * 0.5 + 0.5;
    float ndl = wrap * wrap;
    float lit_sun = ndl * (1.0 - vSunShadow * 0.7) * cloud_shadow(vWorldPos);
    float sky_up  = N.y * 0.5 + 0.5;
    vec3  amb = mix(scene.ambient.rgb, scene.sky_color.rgb * 0.45, sky_up) *
                scene.rt_params.z;
    vec3 lit = albedo * (scene.sun_color.rgb * scene.sun_color.a * lit_sun
                          + amb);

    outColor = vec4(lit, 1.0);
    // Material 1: the deferred pass re-shades with RT sun shadows, AO and
    // GI like the rest of the world (was pre-lit material 5 with only
    // the coarse shadow map).
    // (material 2 = a grass tuft: lit as a leaf, with the game's back-light - deferred_lighting.frag)
    // (the sea's weed - sea grass, kelp, a raft's fronds - is lit as a leaf too: thin, the light comes through)
    bool sea_leaf = part == 31 || part == 32 || part == 35;
    outGBuffer0 = vec4(clamp(albedo, vec3(0.0), vec3(1.0)), (part == 8 || sea_leaf ? 2.0 : 1.0) / 255.0);
    // Plants: flagged as leaves so the deferred pass lights them with the
    // foliage scattering model (wrap + transmission).
    // Mushrooms (parts 6 / 7) are solid vegetation: no leaf transmission.
    // Grass blades: glossier close by, matt with distance (the game's rule - a field of small
    // highlights far off turns to noise).
    float rough = part == 8 ? min(vDistToCam * 0.005 + 0.45, 0.99) : (part >= 20 ? 0.8 : 0.6);
    // (the strand line and the sea's life: wet wrack and weed glossy, shells half, driftwood dry and
    //  matt, fish sleek, a gull's feathers matt)
    if (part == 28 || sea_leaf) rough = 0.38;
    else if (part == 29) rough = 0.45;
    else if (part == 30) rough = 0.9;
    else if (part == 33) rough = 0.22;
    else if (part == 34) rough = 0.75;
    if (!plant) rough = mix(clamp(rough * stone_rough, 0.05, 1.0), 1.0, stone_acc);
    // At the water (shore_wet.glsl, as the ground and the meshes): the stones' wet band, weed on
    // their submerged tops, the tint by depth. (Stones only; the light above is the forward fallback.)
    // First THE TIDAL ZONE on a stone by the sea (shore_tidal.glsl sw_tidal: wrack, green weed,
    // barnacles, lichen by height over the sea; VIBE_NO_SHORE_DETAIL) - under the water's rules, as
    // cube.frag; and at the open sea the line is the sea's own level (as cube.frag).
    if (!plant && scene.water_params.x > 0.5 && SW_ON(1)) {
        if (SW_ON(131072)) {
            float tk;
            vec3 ta = sw_tidal(albedo, N, rough, vWorldPos, 0.5, tk);
            if (tk > 0.0) { albedo = ta; outGBuffer0 = vec4(clamp(albedo, vec3(0.0), vec3(1.0)), 1.0 / 255.0); }
        }
        float st = wc_stream_surface(vWorldPos.xz);
        float wl0 = scene.water_params.y;
        if (SW_ON(131072) && SW_ON(8192)) wl0 = mix(wl0, wl0 - 1.0 + scene.water_sw2.z, sw_sea_k_cheap(vWorldPos.xz));
        float wl = max(wl0, st);
        float W  = st > wl0 ? scene.water_wet.w : scene.water_wet.z;
        if (vWorldPos.y < wl + W) {
            float v = sw_band(vWorldPos.y, wl, W, vWorldPos.xz), m = sw_wet_m(v);
            albedo = sw_wet_albedo(albedo, m);
            rough = sw_wet_rough(rough, v, m);
            float below = wl - vWorldPos.y;
            if (below > 0.0) {
                float g = sw_growth(vWorldPos.xz, 0.5, N.y, below);
                if (g > 0.0) { float gh; albedo = mix(albedo, sw_growth_col(vWorldPos.xz, gh), g); rough = mix(rough, 0.6, g); }
                float rk;
                albedo = sw_bed_tint(albedo, below, clamp(scene.water_color.rgb * 2.5, vec3(0.01), vec3(0.9)), rk);
            }
            outGBuffer0 = vec4(clamp(albedo, vec3(0.0), vec3(1.0)), (part == 8 ? 2.0 : 1.0) / 255.0);
        }
    }
    outGBuffer1 = vec4(_octa_encode(N), rough, plant ? ((part == 6 || part == 7 || (part >= 20 && !sea_leaf)) ? 1.0 / 3.0 : 1.0) : 0.0);
    {
        vec2 current_uv = gl_FragCoord.xy * scene.viewport.zw;
        if (vPrevClip.w > 0.0) {
            vec2 prev_ndc = vPrevClip.xy / vPrevClip.w;
            // Unjittered motion, same convention as cube.frag.
            outMotion = current_uv - (prev_ndc * 0.5 + 0.5) - scene.restir_params.zw;
        } else {
            outMotion = vec2(0.0);
        }
    }
}
