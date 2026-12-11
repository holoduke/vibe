// PEOPLE: how a skinned character's surface is coloured (cube.frag, the skinned branch of
// cube_main_surfaces.glsl). docs/ARCHITECTURE.md "People who look like people".
//
// The character files (tools/character/make_people.py) carry a REGION in the whole part of each
// vertex's u: u = region * 4 + u_atlas. Skin, the garments to be tinted, hair and the iris are
// stored normalised in the atlas (a linear 0.5 is the tile's mean); their colour is the person's,
// from the LOOK BLOCK: six rows of the bone palette after the 62 bones of the character's region
// (player_body.cpp people_look), found through vTexParams.z = the character's first palette row.
//   L0 skin tone (linear albedo), a: 1 = the older skin's texture, 2 = a woman's
//   L1 hair colour,               a: scalp hair (0 shaved .. 1 a full head)
//   L2 the unit's shade (camouflage, vest, helmet; 1 = as painted), a: beard
//   L3 top garment colour,        a: moustache
//   L4 bottom garment colour,     a: stubble
//   L5 iris colour,               a: shoes (0 black .. 1 brown)
// What it writes besides the colour: the G-buffer material (4 skin, 9 hair, 10 an eye, 11 cloth,
// 1 the rest - the deferred pass lights these their own way) and the roughness (or, for hair and
// the eye, what people_gbuf.glsl says).

layout(set = 0, binding = 33, std430) readonly buffer PeopleLook { vec4 people_rows[]; };

const int   kPeopleLookRow = 62 * 3;           // (player_body.cpp kLookRow)
const vec2  kAtlas = vec2(4096.0, 5120.0);     // (make_people.py ATLAS x ATLAS_H)
// atlas tiles (make_people.py LAYOUT), in texture space: origin (u, v of the tile's bottom row
// in the image the game samples - v is flipped there) and size
const vec2  kSkinYoung = vec2(0.0, 2048.0) / kAtlas, kSkinOld = vec2(1024.0, 2048.0) / kAtlas, kMaskT = vec2(2048.0, 3584.0) / kAtlas,
            kSkinFemale = vec2(0.0, 4096.0) / kAtlas;
const vec2  kSkinSize = vec2(1024.0) / kAtlas, kMaskSize = vec2(512.0) / kAtlas;

// THE PEOPLE'S OWN TEXTURES (2026-12-07; make_people.py sections 4b and "THE NORMAL ATLAS"; slots: vk_engine.h kTexPeople):
//   u_albedo[53] the faces (people_face.jpg): the head's island of the skin pictures at their full resolution, a
//                column (1024 x 2048) each for the young, the older and the women's skin; the fourth column the
//                teeth, the tongue and the eyelashes (region 10)
//   u_normal[53] the faces' relief (rg, tangent space of the skin's uv, +y up the picture), roughness (b) - the cavity is
//                folded into the colour; the lashes' tile of the colour holds their coverage
//   u_normal[54] the atlas' normal maps, uv for uv with the colour atlas at half its size (garments' own, skin)
const int   kPeopleFaceSlot = 53, kPeopleNormalSlot = 54;
const vec4  kFaceRect = vec4(0.625, 0.125, 0.375, 0.75);     // the head's island in the skin's own uv (v up): u0, v0, du, dv (make_people.py FACE_RECT)
const vec2  kFaceTex = vec2(4096.0, 2048.0);                 // (make_people.py FW, FH; FACEX: teeth (3072, 1024, 1024), tongue (3072, 512, 512), lashes (3584, 512, 512))

int   g_people_mat = 0;        // 0 = not a person's pixel (or the plain material)
float g_people_rough = -1.0;
vec3  g_people_T = vec3(0.0, -1.0, 0.0);   // hair (9): the strand's direction, world (root to tip)
float g_people_aux = 1.0;                  // the eye (10), the mouth's inside (17): its occlusion
float g_people_spec = 0.5;                 // skin (4): its specular x cavity (people_gbuf.glsl people_skin_pack)

#include "people_gbuf.glsl"

float people_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

// The image is stored bottom row first: a tile at atlas (x, y) is at v = 1 - (y + s) / 5120 .. 1 - y / 5120.
vec2 people_tile_uv(vec2 uv, vec2 from, vec2 from_size, vec2 to, vec2 to_size) {
    vec2 a = vec2(uv.x, 1.0 - uv.y);                         // back to the atlas' own rows
    vec2 t = (a - from) / from_size;
    vec2 b = to + t * to_size;
    return vec2(b.x, 1.0 - b.y);
}

vec3 people_surface_base(sampler2D atlas, vec2 vuv, int base, inout vec3 N, vec3 p);

// WOUNDS (2026-11-30; player_body.cpp avatar_wound): up to three, two rows each after the look
// block - where the bullet passed (posed, this frame) and how long ago, the way it came from and
// its size. Shown along the bullet's line, so the hole is on whatever surface the body has
// there: small where it went in, larger and more torn where it came out; the blood round it
// spreads over a minute (soaked into cloth, a film on skin that runs down), wet and dark red,
// drying browner. p: the point in the palette's space (vObjectPos).
const int kPeopleWoundRow = 64 * 3;            // (people.h kWoundRow)
vec3 people_wounds(vec3 col, vec3 p, int base) {
    for (int i = 0; i < 3; ++i) {
        vec4 A = people_rows[base + kPeopleWoundRow + 2 * i];
        if (A.w < 0.0) continue;
        vec4 B = people_rows[base + kPeopleWoundRow + 2 * i + 1];
        vec3 v = p - A.xyz;
        float along = dot(v, B.xyz);
        if (abs(along) > 0.32) continue;
        bool out_side = along < 0.0;
        vec3 rad = v - B.xyz * along;
        float age = A.w;
        // (the blood runs down: below the hole the stain reaches further, more as time goes on)
        float run = 1.0 + 2.2 * smoothstep(2.0, 40.0, age);
        vec3 rr = rad; if (rr.y < 0.0) rr.y /= run;
        float r = length(rr);
        float n = people_hash(floor(p.xz * 400.0) + floor(p.y * 400.0) * 0.37);
        r *= 0.85 + 0.3 * n;
        float hole = (out_side ? 0.011 : 0.005) * B.w;
        float stain = ((out_side ? 0.030 : 0.016) + 0.045 * smoothstep(0.0, 45.0, age)) * B.w;
        float b = 1.0 - smoothstep(stain * 0.6, stain, r);
        float h = 1.0 - smoothstep(hole * 0.6, hole, r);
        float dry = smoothstep(25.0, 150.0, age);
        vec3 blood = mix(vec3(0.24, 0.010, 0.008), vec3(0.075, 0.016, 0.010), dry);
        col = mix(col, blood * mix(0.8, 1.1, n), b * 0.92);
        col = mix(col, vec3(0.018, 0.003, 0.003), h);
        if (b > 0.3) { g_people_rough = mix(g_people_rough, mix(0.22, 0.6, dry), b); if (g_people_mat == 9) g_people_mat = 1; }
    }
    return col;
}

// A PARAMEDIC'S REFLECTIVE BANDS (2026-12-01; player_body.cpp people_look, Dress::Medic: L3.a = -1): two
// bands of silver-grey tape round the jacket (chest and waist height, arms included) and two round the
// trousers' legs above the boots - at heights in the body's own space (p: feet at 0), so they stay level
// as the person walks.
vec3 people_medic_bands(vec3 col, vec2 vuv, int base, vec3 p) {
    int region = int(floor(vuv.x * 0.25));
    // (a quarry worker - Dress::Worker, L3.a = -2: the helmet, region 8, is a hard hat in L2's colour, smooth plastic)
    if (region == 8 && people_rows[base + kPeopleLookRow + 3].a < -1.5) {
        g_people_rough = 0.35; g_people_mat = 1;
        return people_rows[base + kPeopleLookRow + 2].rgb * mix(0.85, 1.0, clamp(dot(col, vec3(0.333)) * 2.0, 0.0, 1.0));
    }
    if ((region != 3 && region != 4) || people_rows[base + kPeopleLookRow + 3].a > -0.5) return col;
    float y = p.y;
    float band = region == 3 ? max(step(abs(y - 1.20), 0.030), step(abs(y - 1.03), 0.030))
                             : max(step(abs(y - 0.33), 0.026), step(abs(y - 0.22), 0.026));
    if (band > 0.5) { g_people_rough = 0.32; g_people_mat = 1; return vec3(0.62, 0.63, 0.62); }     // (tape, not cloth: no sheen)
    return col;
}

vec3 people_surface(sampler2D atlas, vec2 vuv, int base, inout vec3 N, vec3 p) {
    return people_wounds(people_medic_bands(people_surface_base(atlas, vuv, base, N, p), vuv, base, p), p, base);
}

// CLOSE UP (2026-12-01; after the reference game's character shaders, dev notes in
// cd-shaders/characters/REPORT.md): hair strands with a direction, the eye seen through its
// cornea, cloth with a weave and a sheen. These need the surface's texture directions: from the
// screen derivatives (worked out before any branch, so every pixel of a quad has them).
//   Tu, Tv: how far the point moves (m) per unit of u, of v;  gu, gv: how u, v change per metre.
void people_uv_frame(vec2 uv, vec3 N, out vec3 Tu, out vec3 Tv, out vec3 gu, out vec3 gv, out vec2 du1, out vec2 du2) {
    vec3 dp1 = dFdx(vWorldPos), dp2 = dFdy(vWorldPos);
    du1 = dFdx(uv); du2 = dFdy(uv);
    vec3 dp2p = cross(dp2, N), dp1p = cross(N, dp1);
    float D = dot(dp1, dp2p);
    float det = du1.x * du2.y - du2.x * du1.y;
    gu = abs(D) > 1e-24 ? (dp2p * du1.x + dp1p * du2.x) / D : vec3(0.0);
    gv = abs(D) > 1e-24 ? (dp2p * du1.y + dp1p * du2.y) / D : vec3(0.0);
    Tu = abs(det) > 1e-20 ? (dp1 * du2.y - dp2 * du1.y) / det : vec3(0.0);
    Tv = abs(det) > 1e-20 ? (dp2 * du1.x - dp1 * du2.x) / det : vec3(0.0);
}

// THE EYE (region 7; the reference's eye material: the iris is found by a search along the
// view ray in the iris' height map, the pupil scaled by the exposure). Here: the eyeball mesh
// is the wet cornea (its normal stays the G-buffer's: the highlight and the reflection of the
// world - the catch-light - are on it); the iris lies behind it, a dome kIrisDepth deep in the
// middle; the view ray is bent at the cornea (n 1.376) and followed down to the iris (three
// fixed-point steps), the texture read there. The pupil opens in the dark. The occlusion of the
// lids and corners grows away from the iris (the eyeball's visible part is an almond round it).
// The two eyes of the atlas tile (make_people.py "eyes", MakeHuman's eye texture): their iris
// centres and radius in texture space (v as the game samples it: 0 at the image's top).
const vec2  kEyeC0 = vec2(2710.0 / 4096.0, 1891.0 / 5120.0), kEyeC1 = vec2(2920.0 / 4096.0, 1688.0 / 5120.0);
const vec2  kIrisR = vec2(57.0 / 4096.0, 57.0 / 5120.0);
const float kPupilTex = 17.0 / 57.0;          // the pupil's radius in the texture, of the iris'
const float kIrisDepth = 0.0022;              // m: cornea surface to iris at the middle
// THE IRIS'S SIZE (2026-12-01). On the game's eyeballs the texture's iris (57 texels) filled
// nearly the whole opening of the lids (VIBE_OLD_EYES=1 shows it so too: the mesh and texture,
// not the shading) - about 60 % of the opening's width where a real one is about 40 % (11.7 mm in
// some 30 mm). The iris is drawn kIrisShow times its texture size: inside that the iris is read
// scaled up to fill it, outside the white is read stretched from the iris' edge to the white's
// own edge (kScleraTex iris radii), so the texture's white is all used and nothing is cut.
const float kIrisShow = 0.66;
const float kScleraTex = 2.5;
// texture radius (iris radii) read for a point shown at radius r (iris radii of the texture)
float people_iris_remap(float r) {
    if (r < kIrisShow) return r / kIrisShow;
    if (r < kScleraTex) return 1.0 + (r - kIrisShow) * (kScleraTex - 1.0) / (kScleraTex - kIrisShow);
    return r;
}
vec3 people_eye(sampler2D atlas, vec2 uv, vec3 N, vec3 gu, vec3 gv, vec2 du1, vec2 du2, vec3 L5) {
    vec2  c = length((uv - kEyeC0) / kIrisR) < length((uv - kEyeC1) / kIrisR) ? kEyeC0 : kEyeC1;
    if ((scene.lp_flags.x & 4096) != 0) {          // VIBE_OLD_EYES=1: as before (plain, roughness 0.06)
        vec4 t0 = texture(atlas, uv);
        g_people_rough = 0.06;
        return mix(t0.rgb, t0.r * 2.0 * L5.rgb, t0.a);
    }
    vec3  V = normalize(scene.camera_pos.xyz - vWorldPos);
    vec3  Nc = dot(N, V) < 0.0 ? -N : N;
    vec3  Rf = refract(-V, Nc, 1.0 / 1.376);
    // The iris is a flat disc across the eye's axis. The axis from this point's normal: on the
    // ball (radius about 2.05 shown iris radii), a point r shown iris radii from the middle has
    // its normal tilted out by asin(r / 2.05), toward where r grows (tout).
    vec2  d0 = (uv - c) / kIrisR;
    vec3  tout = d0.x * gu / max(dot(gu, gu), 1e-12) + d0.y * gv / max(dot(gv, gv), 1e-12);
    tout -= Nc * dot(tout, Nc);
    float sa = clamp(length(d0) / (2.05 * kIrisShow), 0.0, 0.9);
    vec3  ax = dot(tout, tout) > 1e-16 ? normalize(Nc - normalize(tout) * sa) : Nc;
    float cosr = max(-dot(Rf, ax), 0.25);
    // where the bent ray meets the disc, against where the straight line down the axis meets it
    // (a straight ray, no bending, reads the texture where it is: no shift), per metre of depth
    vec3  slide = Rf / cosr + ax;
    vec2  q = uv;
    for (int i = 0; i < 3; ++i) {
        vec2  d = (q - c) / (kIrisR * kIrisShow);       // (shown iris radii)
        vec3  o = slide * (kIrisDepth * max(1.0 - dot(d, d), 0.0));
        q = uv + vec2(dot(o, gu), dot(o, gv));
    }
    // shown radius -> the texture's radius; then the pupil: wide in the dark, narrow by day
    // (the texture's own pupil: kPupilTex of the iris)
    vec2  d = (q - c) / kIrisR;
    float r = length(d);
    float rt = people_iris_remap(r);
    float day = smoothstep(-0.05, 0.35, scene.sun_direction.y);
    float pup = mix(0.46, 0.25, day);
    if (rt < 1.0) rt = rt < pup ? rt / pup * kPupilTex : kPupilTex + (rt - pup) / (1.0 - pup) * (1.0 - kPupilTex);
    q = c + d * (rt / max(r, 1e-5)) * kIrisR;
    // (the texture's derivatives as the shown point moves: the remap stretches the white)
    vec4  t = textureGrad(atlas, q, du1 / kIrisShow, du2 / kIrisShow);
    float r0 = length((uv - c) / kIrisR) / kIrisShow;   // (shown iris radii)
    g_people_aux = 1.0 - 0.55 * smoothstep(1.6, 3.5, r0);
    g_people_mat = 10;
    g_people_rough = kPeopleCorneaRough;
    return mix(t.rgb, t.r * 2.0 * L5.rgb, t.a);
}

// HAIR CARDS (region 5): the strand's direction. The reference reads it from a flow texture; the
// MakeHuman hair has none, so it is read off the colour itself: strands are lines, the colour
// changes across them - the direction is the one along which it changes least (a gradient of
// four taps a texel and a half apart at the mip in use). Where the texture says little, the
// texture's v (MakeHuman's cards run root to tip down v). Pointed root to tip (+v).
vec3 people_hair_tangent(sampler2D atlas, vec2 uv, vec3 N, vec3 Tu, vec3 Tv, vec2 du1, vec2 du2) {
    float lod = max(0.0, log2(max(length(du1 * kAtlas), length(du2 * kAtlas))));
    vec2  o = 1.5 * exp2(lod) / kAtlas;
    const vec3 Y = vec3(0.2126, 0.7152, 0.0722);
    float lx = dot(textureLod(atlas, uv + vec2(o.x, 0.0), lod).rgb - textureLod(atlas, uv - vec2(o.x, 0.0), lod).rgb, Y);
    float ly = dot(textureLod(atlas, uv + vec2(0.0, o.y), lod).rgb - textureLod(atlas, uv - vec2(0.0, o.y), lod).rgb, Y);
    vec2  g = vec2(lx, ly);
    float gl = length(g);
    vec2  s = vec2(0.0, 1.0);
    if (gl > 1e-4) {
        vec2 a = vec2(-g.y, g.x) / gl;
        if (a.y < 0.0) a = -a;
        s = normalize(mix(s, a, smoothstep(0.05, 0.20, gl) * 0.40));      // (2026-12-07: 0.85 - each texel its own direction: noisy white sparks)
    }
    vec3 T = s.x * Tu + s.y * Tv;
    T -= N * dot(T, N);
    if (dot(T, T) < 1e-12) { T = vec3(0.0, -1.0, 0.0) - N * (-N.y); }
    return dot(T, T) > 1e-12 ? normalize(T) : vec3(0.0, -1.0, 0.0);
}

// CLOTH (regions 2 - 4): a weave in the normal, only close by (the reference: per-garment detail
// normal maps tiled over the garment; there are none here, so a plain weave - a thread over,
// a thread under, h = sin(pi x) sin(pi y) in thread units - pitch kWeave texels of the
// garment's tile, about 2 mm). Faded out before the threads get under two pixels (no shimmer).
const float kWeave = 1.0;             // threads per atlas texel (2026-12-07: 0.5 - threads of 3 mm, a coarse diamond grid over a T-shirt at 3 m)
vec3 people_weave(vec2 uv, vec3 N, vec3 gu, vec3 gv, vec2 du1, vec2 du2) {
    vec2  fw = (abs(du1) + abs(du2)) * kAtlas * kWeave;          // threads per pixel
    float fade = 1.0 - smoothstep(0.25, 0.5, max(fw.x, fw.y));
    if (fade <= 0.0 || dot(gu, gu) < 1e-12 || dot(gv, gv) < 1e-12) return N;
    vec2  a = uv * kAtlas * kWeave * 3.14159265;
    vec2  dh = vec2(cos(a.x) * sin(a.y), sin(a.x) * cos(a.y));
    // (and fibres: a fine ridge along each thread)
    dh += 0.25 * vec2(cos(a.x * 6.0) * step(0.0, sin(a.y)), cos(a.y * 6.0) * step(sin(a.y), 0.0));
    vec3  eu = gu - N * dot(gu, N), ev = gv - N * dot(gv, N);
    eu = normalize(eu); ev = normalize(ev);
    return normalize(N - 0.32 * fade * (dh.x * eu + dh.y * ev));
}

// THE RELIEF (PEOPLE-9, 10 of 2026-12-01 guessed it at run time from the painted colour, darker = deeper,
// x3: painted folds became deep creases, a sunlit leg blotches). Since 2026-12-07 it is baked: the garments'
// own normal maps and the skin's (people_atlas_normal), the faces' (people_face_uv) - make_people.py.
// Smooth noise 0..1 (the skin's uneven colour).
float people_vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(people_hash(i), people_hash(i + vec2(1.0, 0.0)), f.x), mix(people_hash(i + vec2(0.0, 1.0)), people_hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// A tangent-space normal (0..1 encoded; +x along u, +y UP the picture = against the game's v, which is flipped)
// laid onto N in the frame of the uv's gradients (gu, gv: per metre). k: its strength (1 = as stored).
vec3 people_tangent_normal(vec2 nxy, vec3 N, vec3 gu, vec3 gv, float k) {
    if (dot(gu, gu) < 1e-12 || dot(gv, gv) < 1e-12) return N;
    vec3  eu = gu - N * dot(gu, N), ev = gv - N * dot(gv, N);
    if (dot(eu, eu) < 1e-14 || dot(ev, ev) < 1e-14) return N;
    vec2  t = (nxy * 2.0 - 1.0) * k;
    return normalize(N + t.x * normalize(eu) - t.y * normalize(ev));
}
// The atlas' normal map at a garment's / the body skin's uv (u_normal[54]; flat where a tile has none).
vec3 people_atlas_normal(vec2 uv, vec3 N, vec3 gu, vec3 gv, vec2 du1, vec2 du2, float k) {
    vec2 n = textureGrad(u_normal[kPeopleNormalSlot], uv, du1, du2).rg;
    return people_tangent_normal(n, N, gu, gv, k);
}
// Where a skin pixel is in the faces' texture: t = the skin's own uv (v up); col 0 young, 1 older, 2 a woman's.
// Returns the face texture's uv (game v), or x < 0 outside the head's island.
vec2 people_face_uv(vec2 t, int col) {
    vec2 f = (t - kFaceRect.xy) / kFaceRect.zw;
    if (any(lessThan(f, vec2(0.0))) || any(greaterThan(f, vec2(1.0)))) return vec2(-1.0);
    return vec2((float(col) + clamp(f.x, 0.0005, 0.9995)) * 0.25, 1.0 - f.y);
}

// What a person's pixel writes to gbuffer1 (cube.frag): the normal quantised as the target
// stores it (so the frame for the hair's direction is built from the very normal the deferred
// pass reads), and in .b the hair's direction / the eye's occlusion / the roughness
// (people_gbuf.glsl).
vec4 people_gbuf1(vec3 N, vec4 g1) {
    vec2 e = round(clamp(g1.xy, 0.0, 1.0) * 1023.0) / 1023.0;
    vec3 nq = people_octa_decode(e);
    float b = g1.z;
    if (g_people_mat == 9) b = people_tangent_encode(nq, g_people_T);
    else if (g_people_mat == 10 || g_people_mat == 17) b = clamp(g_people_aux, 0.0, 1.0);
    else if (g_people_mat == 4) b = people_skin_pack(clamp(g1.z, 0.0, 1.0), clamp(g_people_spec, 0.0, 1.0),
                                                     people_hash(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 5.31, 11.0)));
    return vec4(e, b, g1.w);
}

// How deep inside the mouth this pixel is, 0..1 (cube_skin.vert: vObjectNormal's length - make_people.py mouth_cavity).
float people_cavity() { return clamp((length(vObjectNormal) - 1.0) * 0.25, 0.0, 1.0); }
// THE MOUTH'S INSIDE (2026-12-07, the owner: "the mouth is bright from the inside"): the light comes in only through the
// lips' opening. Material 17 (people_gbuf.glsl): plain - no light under the skin, no rim - rough, and its occlusion
// in gbuffer1.b holds back the sun, the sky and the sky's reflection in the deferred pass (an albedo alone left a grey
// haze of sky glare); darker deeper in. The tissue itself a little darker too.
void people_in_mouth(float c, inout vec3 alb) {
    if (c <= 0.0) return;
    alb *= mix(1.0, 0.55, c);
    if (c < 0.08) return;
    g_people_mat = 17;
    g_people_aux = mix(1.0, 0.03, smoothstep(0.08, 0.6, c));
}

// METAHUMANS (2026-12-08; engine/mh_people.h, tools/character/make_mh_people.py). Region 16 + part. Which identity: the look
// block's row 0, a (player_body.cpp people_look). Two atlases (vk_engine.h kTexMetaHuman), each colour (+ coverage in a) in
// u_albedo and normal xy (+y up the picture) / roughness / specular in u_normal:
//   55 THE SKIN: per identity a tile of 2048 x 1024 texels - its head's picture on the left, its body's on the right - four
//      tiles to a row, in the cast's order; the files' uv is the tile's own (0..1), placed here.
//   56 THE WARDROBE: what the cast shares, each once - garments, hair and brow cards, eyes, teeth, lashes; the files' uv
//      is the atlas' own.
// Parts: 0 the head's skin, 1 the body's; 2 a garment in the look's top colour (L3) over its own shading, 3 in the bottom
// colour (L4), 12 in the third (L2); 10 a garment in its own colours, 11 shoes (leather, its own colours); 4 hair cards,
// 5 brows, 8 lashes (coverage dithered); 6 the eyes; 7 the teeth; 9 the far hair's helmet (the hair's colour).
// HAIR (2026-12-08, stage 3 - it read grey and noisy): a MetaHuman card atlas draws single strands a pixel or two wide
// (13 % coverage) and gets its colour from the groom's melanin, not from a picture. Dithered as they were, at the distance
// people are seen the strands fell between pixels and the temporal filter mixed the background through them: grey
// frizz. The cook now turns the strands into LOCKS (the coverage spread across the strands of a card, the tips thinning
// out), puts the strands in the colour (the gaps darker, the roots darker than the tips) and the strand's DIRECTION in the
// normal atlas (rg; root to tip, smoothed over the strands near it: the highlight runs along the lock, no sparkle); the
// colour itself is the identity's hair colour (L1, from its melanin). people_gbuf / the deferred pass light it as hair.
const int kPeopleMhSlot = 55;                  // (vk_engine.h kTexMetaHuman: 55 the skin, 56 the wardrobe)
const vec2 kMhSkinTile = vec2(2048.0, 1024.0);
// SKIN'S MICRO DETAIL (2026-12-08 "skinlit"; the data comes from the cook, make_mh_people.py): the MetaHuman material's
// tiling micro normal - pores and fine lines finer than the skin picture's texels - repeated kMhMicroTiles times over
// each half of a skin tile (head picture, body picture), laid over the picture's normal close by and faded out before
// it is under two pixels (no sparkle). Where it is in the WARDROBE's normal atlas (slot 56): kMhMicroRect = u0, v0, du,
// dv in that atlas' uv (game v: 0 at the image's top), rg the normal as every normal there (+y up the picture). du = 0:
// nothing is added. (2026-12-09, "peoplelit": cooked - the atlas' top-left 1/16, 256 texels of the 4096 atlas, no
// gutter: it tiles by itself, so fract() wraps it without a seam; the fade counts the atlas' own texels.)
const vec4  kMhMicroRect  = vec4(0.0, 0.0, 0.0625, 0.0625);
const float kMhMicroTiles = 24.0;              // repeats over a 1024-texel half of a skin tile (a head: ~1.2 cm a repeat)
const float kMhMicroK     = 0.6;               // its strength against the picture's normal
vec3 people_mh_micro(vec2 uv, vec3 N, vec3 gu, vec3 gv, vec2 du1, vec2 du2) {
    if (kMhMicroRect.z <= 0.0) return N;
    vec2  t  = uv * vec2(2.0, 1.0) * kMhMicroTiles;              // (each half of the tile its own repeats)
    vec2  g1 = du1 * vec2(2.0, 1.0) * kMhMicroTiles, g2 = du2 * vec2(2.0, 1.0) * kMhMicroTiles;
    vec2  ws = vec2(textureSize(u_normal[kPeopleMhSlot + 1], 0));
    vec4  mr = kMhMicroRect * vec4(1.0, ws.x / ws.y, 1.0, ws.x / ws.y);      // (v in the atlas' width: THE WARDROBE'S SECOND PAGE)
    vec2  tx = ws * mr.zw;                                      // (the micro tile's texels a repeat)
    float fw = max(length(g1 * tx), length(g2 * tx));           // (... the texels a pixel covers)
    float fade = 1.0 - smoothstep(0.5, 2.0, fw);
    if (fade <= 0.0) return N;
    vec2  muv = mr.xy + fract(t) * mr.zw;
    vec2  n = textureGrad(u_normal[kPeopleMhSlot + 1], muv, g1 * mr.zw, g2 * mr.zw).rg;
    return people_tangent_normal(mix(vec2(0.5), n, fade), N, gu, gv, kMhMicroK);
}
vec3 people_mh_surface(int region, vec2 uv, int base, inout vec3 N, vec3 pgu, vec3 pgv, vec3 pTu, vec3 pTv, vec2 pdu1, vec2 pdu2, vec3 p) {
    int  part = region - 16;
    vec4 L0 = people_rows[base + kPeopleLookRow + 0], L1 = people_rows[base + kPeopleLookRow + 1], L2 = people_rows[base + kPeopleLookRow + 2],
         L3 = people_rows[base + kPeopleLookRow + 3], L4 = people_rows[base + kPeopleLookRow + 4];
    if (part <= 1) {                           // skin: the head's, the body's - the identity's tile of the skin atlas
        int  id = int(L0.a + 0.5);
        vec2 as = vec2(textureSize(u_albedo[kPeopleMhSlot], 0));
        int  cols = max(int(as.x / kMhSkinTile.x), 1);
        vec2 s = kMhSkinTile / as;
        vec2 auv = (vec2(float(id % cols), float(id / cols)) + uv) * s;
        vec4 c = textureGrad(u_albedo[kPeopleMhSlot], auv, pdu1 * s, pdu2 * s);
        vec4 nm = textureGrad(u_normal[kPeopleMhSlot], auv, pdu1 * s, pdu2 * s);
        g_people_mat = 4;
        g_people_rough = clamp(nm.b, 0.3, 0.85);
        // (2026-12-08 "skinlit": the map's SPECULAR - a, the MetaHuman material's Specular, 0.5 the usual; the cook puts no
        //  cavity in it - into the G-buffer: the deferred pass takes skin's reflectance from it, people_skin_f0)
        g_people_spec = nm.a;
        N = people_tangent_normal(nm.rg, N, pgu, pgv, 1.0);
        N = people_mh_micro(uv, N, pgu, pgv, pdu1, pdu2);
        // THE DARKEST SKIN (2026-12-10, agent "castfix"; the owner's tour: "a walking beach woman is near BLACK in full sun"). Three
        // of the cast's skin tiles (zuri, mikel, kaia: the darkest preset) have a base colour of 0.04 / 0.013 / 0.008 linear - made
        // for a skin shader whose scattering and sheen give most of what the eye sees of very dark skin; lit here as a surface it
        // is a silhouette in the sun and nothing in the shade (the other tiles: 0.09 .. 0.42). The colour is lifted where it is
        // darker than skin is: x 2.2 at luminance 0.02 and under, nothing from 0.12 up (the hue kept). Lighter tiles
        // are untouched but for their creases and nostrils.
        // (2026-12-10, agent "plight", the review: with the gain on a smoothstep the lifted luminance was NOT monotonic - 0.08 ->
        //  0.1138, 0.09 -> 0.1130, 0.10 -> 0.1125, 0.11 -> 0.1137: everything between 0.07 and 0.12 came out as one tone, so the
        //  pores and creases of the darker tiles (0.09 on average) lost their contrast. The same end points on a curve that
        //  always rises - 0.04 -> 0.075, 0.06 -> 0.093, 0.09 -> 0.108, 0.12 -> 0.12, slope never under 0.3. Only the colour
        //  changes: the specular (the map's own, g_people_spec), the roughness and the normal are untouched, and the lighting
        //  pass and the denoiser's guides read the same lifted colour from the G-buffer.)
        float sl = dot(c.rgb, vec3(0.2126, 0.7152, 0.0722));
        float lt = clamp((sl - 0.02) / 0.10, 0.0, 1.0);
        return c.rgb * (1.0 + 1.2 * pow(1.0 - lt, 1.5));
    }
    // THE WARDROBE'S SECOND PAGE (2026-12-09, agent cast2): a file's wardrobe v counts in the atlas' WIDTH (8192 texels = 1), so the
    // atlas can grow downward past its first square (make_mh_people.py WAT_H) without a single file cooked again: v is
    // scaled here by width / height (1 for a square atlas, as before).
    {
        vec2 wsz = vec2(textureSize(u_albedo[kPeopleMhSlot + 1], 0));
        float vs = wsz.x / wsz.y;
        uv.y *= vs; pdu1.y *= vs; pdu2.y *= vs;
    }
    vec4 c = textureGrad(u_albedo[kPeopleMhSlot + 1], uv, pdu1, pdu2);
    vec4 nm = textureGrad(u_normal[kPeopleMhSlot + 1], uv, pdu1, pdu2);
    if (part == 2 || part == 3 || part == 12 || part == 10 || part == 11) {     // garments: cloth (the sheen), their own normal map
        g_people_mat = part == 11 ? 1 : 11;
        g_people_rough = clamp(nm.b, 0.3, 0.95);
        N = people_tangent_normal(nm.rg, N, pgu, pgv, 1.0);
        // (2026-12-11, agent "uniform": A FIELD UNIFORM'S WEB BELT - L3.a -4, an outfit's "belt 1" (player_body.cpp
        //  people_mh_player_look): olive webbing round the waist at the police belt's height, on whatever is worn there (the
        //  made jacket is an own-coloured garment, part 10), a dull metal buckle at the front - the model faces -Z)
        if ((part == 2 || part == 3 || part == 10) && L3.a < -3.5 && abs(p.y - 1.005) < 0.024) {
            if (p.z < 0.0 && abs(p.x) < 0.030 && abs(p.y - 1.005) < 0.020) { g_people_rough = 0.40; g_people_mat = 1; return vec3(0.20, 0.20, 0.18); }
            g_people_rough = 0.85; g_people_mat = 11;
            return vec3(0.070, 0.078, 0.042) * (0.85 + 0.15 * step(0.5, fract(p.y * 420.0)));      // (the webbing's ribs)
        }
        if (part >= 10 && part <= 11) return c.rgb;
        // (2026-12-08, mh4c: a tinted garment's a = how much of the person's colour; where it is 0 - a print, a trim,
        //  stitching, a zipper, buttons - the rgb is the garment's own colour; the cook, make_mh_people.py "THE PERSON'S COLOURS")
        // (2026-12-09, agent cast2: a paramedic's and a worker's uniform - L3.a -1 / -2, player_body.cpp UNIFORMS - has the reflective
        //  bands round the jacket and the trousers at the MakeHuman uniform's heights: every MetaHuman file is on the canonical scale)
        if ((part == 2 || part == 3) && L3.a < -0.5 && L3.a > -2.5) {
            float band = part == 2 ? max(step(abs(p.y - 1.20), 0.030), step(abs(p.y - 1.03), 0.030))
                                   : max(step(abs(p.y - 0.33), 0.026), step(abs(p.y - 0.22), 0.026));
            if (band > 0.5) { g_people_rough = 0.32; g_people_mat = 1; return vec3(0.62, 0.63, 0.62); }
        }
        // (2026-12-10, agent "cops": A POLICE OFFICER - L3.a -3, player_body.cpp UNIFORMS - the owner saw officers "dressed as
        //  civilians": a plain shirt over dark trousers is what half the street wears. Marked as police: a band of reflective
        //  yellow and blue squares, two rows, round the chest (and the sleeves where they pass it), and a black duty belt at the
        //  waist on whichever garment is there. Heights on the canonical scale, as the bands above.)
        if ((part == 2 || part == 3) && L3.a < -2.5) {
            if (abs(p.y - 1.005) < 0.026) { g_people_rough = 0.45; g_people_mat = 1; return vec3(0.018, 0.018, 0.02); }     // (the belt: leather)
            if (part == 2 && abs(p.y - 1.215) < 0.042) {
                float round_m = atan(p.x, p.z) * 0.16;                                     // (metres round the chest, about)
                float chk = mod(floor(round_m / 0.042) + floor((p.y - 1.173) / 0.042), 2.0);
                g_people_rough = 0.32; g_people_mat = 1;
                return chk < 0.5 ? vec3(0.80, 0.66, 0.03) : vec3(0.015, 0.035, 0.20);
            }
        }
        return mix(c.rgb, c.r * 2.0 * (part == 2 ? L3.rgb : part == 3 ? L4.rgb : L2.rgb), c.a);
    }
    float k = people_hash(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 3.17, 0.0));
    if (part == 4 || part == 5 || part == 8) {     // cards: the coverage dithered (the temporal filter softens it), kept as the mip shrinks
        float lod = log2(max(max(length(pdu1 * 8192.0), length(pdu2 * 8192.0)), 1.0));
        if (clamp(c.a * (1.0 + 0.25 * lod), 0.0, 1.0) * (part == 5 ? 0.75 : 1.0) < mix(0.25, 0.75, k)) discard;
        if (part == 4) {
            g_people_mat = 9;
            g_people_rough = kPeopleHairRough;
            // (the inside of the hair - a lock's back over the shoulder, the hair behind the neck - turned toward the eye and
            //  darkened as the head shades it, as the old cards: the cards carry the head shell's normal, cube_skin.vert)
            float inside = 1.0;
            vec3 Vh = normalize(scene.camera_pos.xyz - vWorldPos);
            float nv = dot(N, Vh);
            if (nv < 0.0) { N = normalize(N - 2.0 * nv * Vh); inside = mix(1.0, 0.62, smoothstep(0.0, 0.4, -nv)); }
            vec2 d = nm.rg * 2.0 - 1.0;                  // (the strand, root to tip, in the atlas' x right / y down)
            if (dot(d, d) < 0.04) d = vec2(0.0, 1.0);
            vec3 T = d.x * pTu + d.y * pTv;
            T -= N * dot(T, N);
            g_people_T = dot(T, T) > 1e-12 ? normalize(T) : vec3(0.0, -1.0, 0.0);
            return c.r * 2.0 * L1.rgb * inside;
        }
        g_people_mat = kPeoplePlain;      // (brow and lash cards: a person's pixel, lit plain - people_gbuf.glsl)
        g_people_rough = 0.65;
        // (2026-12-10, agent "brows": the brows were the hair's colour x 0.6 - but the hair itself is drawn well above its colour
        //  (the strand lobes, people_light.glsl), so mid-brown hair came with near-black brows. A brow is a little darker than
        //  the hair AS SEEN and still the hair's hue: dark hair's colour x 1.9, going to x 0.85 for fair hair (red 0.3 up) -
        //  brown 0.076 -> 0.14 (was 0.046), black 0.012 -> 0.023, blond 0.35 -> 0.30. And three quarters of the cards'
        //  coverage: single hairs over the shade painted under them, not a dotted bar. The lashes stay deep.)
        if (part == 5) return L1.rgb * mix(1.9, 0.85, smoothstep(0.03, 0.30, L1.r)) + vec3(0.004);
        return L1.rgb * 0.30 + vec3(0.006);
    }
    if (part == 6) {                           // the eyes: the MetaHuman's own iris and white, wet
        g_people_mat = 10;
        g_people_aux = 1.0;
        g_people_rough = kPeopleCorneaRough;
        return c.rgb;
    }
    if (part == 9) {                           // the far hair's helmet: the hair's colour
        g_people_mat = 9;
        g_people_rough = kPeopleHairRough;
        vec3 T = vec3(0.0, -1.0, 0.0) - N * (-N.y);
        g_people_T = dot(T, T) > 1e-6 ? normalize(T) : vec3(1.0, 0.0, 0.0);
        return L1.rgb * 0.85;
    }
    g_people_mat = kPeoplePlain;               // teeth (a person's pixel, lit plain - people_gbuf.glsl)
    g_people_rough = 0.25;
    // (2026-12-08, agent "nadia": the rig's teeth picture is yellow-green; in a talk's close-up under the bar's warm light
    //  the front teeth read olive - 40 % of its colour taken out)
    vec3 a = mix(c.rgb, vec3(dot(c.rgb, vec3(0.299, 0.587, 0.114))), 0.4) * 0.85;
    people_in_mouth(people_cavity(), a);
    return a;
}

vec3 people_surface_base(sampler2D atlas, vec2 vuv, int base, inout vec3 N, vec3 p) {
    int   region = int(floor(vuv.x * 0.25));
    vec2  uv = vec2(vuv.x - 4.0 * float(region), vuv.y);
    vec3  pTu, pTv, pgu, pgv; vec2 pdu1, pdu2;
    people_uv_frame(uv, N, pTu, pTv, pgu, pgv, pdu1, pdu2);
    if (region >= 16) return people_mh_surface(region, uv, base, N, pgu, pgv, pTu, pTv, pdu1, pdu2, p);
    vec4  t = texture(atlas, uv);
    g_people_mat = 1;
    g_people_rough = 0.85;
    if (region == 0) return t.rgb;
    vec4 L0 = people_rows[base + kPeopleLookRow + 0], L1 = people_rows[base + kPeopleLookRow + 1],
         L2 = people_rows[base + kPeopleLookRow + 2], L3 = people_rows[base + kPeopleLookRow + 3],
         L4 = people_rows[base + kPeopleLookRow + 4], L5 = people_rows[base + kPeopleLookRow + 5];
    if (region == 1) {
        // SKIN: the detail of the younger or the older texture, the person's own tone; hair and
        // beard painted where they grow (the mask in the skin's texture space)
        vec2 suv = uv;
        if (L0.a > 0.5) suv = people_tile_uv(uv, kSkinYoung, kSkinSize, L0.a > 1.5 ? kSkinFemale : kSkinOld, kSkinSize);
        vec3 d = (L0.a > 0.5 ? texture(atlas, suv).rgb : t.rgb) * 2.0;
        // THE FACE (2026-12-07): the head's island from the faces' own texture - twice the atlas' texels, its
        // relief (pores, creases), its roughness (oily forehead and nose, wet lips), its cavity.
        vec2 tsk = (vec2(uv.x, 1.0 - uv.y) - kSkinYoung) / kSkinSize;          // (the skin's own uv, v up)
        vec2 fuv = people_face_uv(tsk, L0.a > 1.5 ? 2 : (L0.a > 0.5 ? 1 : 0));
        vec4 fn = vec4(0.5, 0.5, -1.0, 1.0);
        bool face = fuv.x >= 0.0 && scene.people_info.y < 0.5;
        bool p2s = scene.people_info.y < 0.125;          // (round two - VIBE_OLD_PEOPLE_LIGHT=1: as before)
        // PEOPLE2-5: THE SEAM ROUND THE FACE'S PICTURE. Inside the head's island the colour, relief and roughness are the
        // faces' own texture, outside the atlas' skin: two pictures of a different finish met in a line across the
        // scalp and the temples (on a shaved head a glossy cap with an edge). The last 6 % of the island fades into the
        // atlas' skin (fw: 1 inside, 0 at the edge).
        float fw = 1.0;
        vec3  d_atlas = d;
        if (face) {
            vec2 g1 = pdu1 / kSkinSize / kFaceRect.zw * vec2(0.25, 1.0), g2 = pdu2 / kSkinSize / kFaceRect.zw * vec2(0.25, 1.0);
            d = textureGrad(u_albedo[kPeopleFaceSlot], fuv, g1, g2).rgb * 2.0;
            fn = textureGrad(u_normal[kPeopleFaceSlot], fuv, g1, g2);
            if (p2s) {
                vec2 fr = (tsk - kFaceRect.xy) / kFaceRect.zw;
                fw = smoothstep(0.0, 0.06, min(min(fr.x, 1.0 - fr.x), min(fr.y, 1.0 - fr.y)));
                d = mix(d_atlas, d, fw);
            }
        }
        vec3 alb = d * L0.rgb;
        vec3 m = texture(atlas, people_tile_uv(uv, kSkinYoung, kSkinSize, kMaskT, kMaskSize)).rgb;
        m = pow(max(m, vec3(0.0)), vec3(1.0 / 2.2));           // (stored as data, sampled as colour)
        // a strand of hair, a pore: noise at the texel scale of the skin (about 0.3 mm on a face)
        vec2  q = uv * kAtlas * 2.0;          // (the texel scale of the young tile; a woman's is the same size)
        float n = people_hash(floor(q)), n2 = people_hash(floor(q * 0.5) + 17.0);
        float scalp = m.r * L1.a, beard = max(m.g * L2.a, m.b * max(L3.a, L2.a));
        float stub = max(m.g, m.b) * L4.a + m.r * (L1.a < 0.05 ? 0.35 : 0.0);      // (shaved: the scalp shows the dark of the roots)
        vec3  hc = L1.rgb;
        // a cropped head of hair or a beard: the colour of the hair over the skin, thinner at the edge
        float cover = clamp(max(scalp, beard), 0.0, 1.0);
        float dense = smoothstep(0.15, 0.85, cover) * mix(0.75, 1.0, n);
        alb = mix(alb, hc * mix(0.7, 1.15, n2), dense * 0.92);
        alb *= 1.0 - clamp(stub, 0.0, 1.0) * 0.45 * mix(0.6, 1.0, n) * (1.0 - dense);
        // cavities (the darker detail of the texture) hold less oil: rougher
        float cav = clamp(dot(d, vec3(0.333)), 0.4, 1.3);
        g_people_rough = face ? fn.b : clamp(0.50 + (1.0 - cav) * 0.35, 0.35, 0.8);     // (the face: its own map)
        if (face && p2s) g_people_rough = mix(clamp(0.50 + (1.0 - cav) * 0.35, 0.35, 0.8), fn.b, fw);
        g_people_rough = mix(g_people_rough, 0.72, dense);
        g_people_mat = dense > 0.6 ? 9 : 4;
        if (p2s) {
            // PEOPLE2-6: A SHAVED HEAD IS NOT A GLOSSY CAP. The scalp's skin under the roots of shaved hair is broken by
            // them - stubble scatters the highlight - and has the roots' blue-grey under it: rougher (0.66) and a little
            // cooler where the scalp mask says hair grows and was shaved (it read as a polished dome).
            float shaven = m.r * (1.0 - smoothstep(0.0, 0.35, L1.a)) * (1.0 - dense);
            g_people_rough = mix(g_people_rough, 0.66, shaven);
            alb *= mix(vec3(1.0), vec3(0.90, 0.93, 0.98), shaven);
            // PEOPLE2-7: SKIN'S MICRO FINISH. Pores and fine lines break skin's oily sheen into a fine mottle (one even
            // gloss over a whole face or arm is what reads as plastic): the roughness varies +-0.07 at the pores' scale,
            // and a slower +-0.05 (oilier and drier patches) - only the highlight shows it.
            float pn = people_vnoise(q * 0.5) - 0.5, pb = people_vnoise(q * 0.03 + 5.0) - 0.5;
            g_people_rough = clamp(g_people_rough + pn * 0.14 + pb * 0.10, 0.28, 0.9);
        }
        // PEOPLE-5: skin was as bright as paper (its tone x the detail x 2: an albedo of 0.7 and more) - in
        // shade a face glowed beside a wall. Skin reflects 30 - 55 % at its lightest.
        bool pfx = scene.people_info.y < 0.5;        // (VIBE_PEOPLE_FLAT=1: as before)
        if (pfx) alb *= 0.84;
        // PEOPLE-9: skin is not one colour - blood shows where it is thin and in every hollow (redder,
        // a little darker), and no two patches are the same; its pores and lines turn the light.
        if (pfx) {
            // (2026-12-07: the mottling and the hollows' redness halved - with the relief guessed from the colour at x3
            //  a sunlit leg was blotches; the relief is BAKED now: the face's own map, the body's tile of the atlas'
            //  normal maps - make_people.py skin_relief)
            float mt = people_vnoise(suv * kAtlas / 46.0) * 0.6 + people_vnoise(suv * kAtlas / 11.0) * 0.4;
            alb *= mix(vec3(0.993, 1.0, 1.003), vec3(1.025, 0.982, 0.97), mt);
            alb *= mix(vec3(1.0), vec3(1.02, 0.965, 0.95), clamp((1.0 - cav) * 1.6, 0.0, 1.0) * (1.0 - dense));
            if (g_people_mat == 4) {
                vec3 Na = people_atlas_normal(suv, N, pgu, pgv, pdu1, pdu2, 1.0);
                N = face ? (fw < 0.999 ? normalize(mix(Na, people_tangent_normal(fn.rg, N, pgu, pgv, 1.0), fw))
                                       : people_tangent_normal(fn.rg, N, pgu, pgv, 1.0))
                         : Na;
            }
        }
        if (g_people_mat == 9) {                 // (painted hair: the strands taken to run down the head)
            vec3 T = vec3(0.0, -1.0, 0.0) - N * (-N.y);
            g_people_T = dot(T, T) > 1e-6 ? normalize(T) : normalize(cross(N, vec3(1.0, 0.0, 0.0)));
        }
        people_in_mouth(people_cavity(), alb);       // (the lips' inside)
        return alb;
    }
    // garments: cloth (material 11 - the sheen in deferred_lighting.frag), a weave close by
    // (PEOPLE-10: the folds and seams painted into a garment's picture, as relief - then the weave)
    // (3: at 7 a T-shirt looked like rough plaster)
    // (2026-12-07, "clothes look like crumpled plastic": the relief guessed from the painted picture at x3 made every
    //  painted fold a deep crease. Now each garment's OWN normal map - MakeHuman's, in the atlas' normal maps; the
    //  vest's, the shoes' too - and nothing guessed.)
    if (((region >= 2 && region <= 4) || region == 8 || region == 9) && scene.people_info.y < 0.5) N = people_atlas_normal(uv, N, pgu, pgv, pdu1, pdu2, 1.0);
    if (region == 2) { g_people_rough = 0.88; g_people_mat = 11; N = people_weave(uv, N, pgu, pgv, pdu1, pdu2); return t.rgb * L2.rgb; }
    if (region == 3) { g_people_rough = 0.86; g_people_mat = 11; N = people_weave(uv, N, pgu, pgv, pdu1, pdu2); return t.r * 2.0 * L3.rgb; }
    if (region == 4) { g_people_rough = 0.80; g_people_mat = 11; N = people_weave(uv, N, pgu, pgv, pdu1, pdu2); return t.r * 2.0 * L4.rgb; }
    if (region == 5 || region == 6) {
        // HAIR CARDS, BROWS: the coverage dithered (the temporal filter makes it soft; no blending)
        float k = people_hash(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 3.17, 0.0));
        // PEOPLE2-4 (round two): the coverage kept as the texture shrinks - a mip level averages a strand with the gap
        // beside it and the card thinned out a level at a time (at 3 m the crown was half holes onto the layer under).
        // Each mip level above the first adds a quarter (the usual coverage-keeping scale for alpha-tested foliage).
        float ca = t.a;
        if (scene.people_info.y < 0.125) {
            float lod = log2(max(max(length(pdu1 * kAtlas), length(pdu2 * kAtlas)), 1.0));
            ca = clamp(t.a * (1.0 + 0.25 * lod), 0.0, 1.0);
        }
        if (ca < mix(0.25, 0.75, k)) discard;
        g_people_mat = region == 5 ? 9 : kPeoplePlain;
        g_people_rough = region == 5 ? kPeopleHairRough : 0.7;
        // (round two: a card's normal is the head's shell's now - cube_skin.vert PEOPLE2-3. Where the shell faces away from
        //  the eye this is the INSIDE of the hair - the back of a lock over the shoulder, the hair behind the neck: it is
        //  turned toward the eye (mirrored across the view) and darkened as the head shades it, not lit as the back of
        //  the head would be - a hard black block)
        float inside = 1.0;
        if (region == 5 && scene.people_info.y < 0.125) {
            vec3 Vh = normalize(scene.camera_pos.xyz - vWorldPos);
            float nv = dot(N, Vh);
            if (nv < 0.0) { N = normalize(N - 2.0 * nv * Vh); inside = mix(1.0, 0.62, smoothstep(0.0, 0.4, -nv)); }
        }
        if (region == 5) g_people_T = people_hair_tangent(atlas, uv, N, pTu, pTv, pdu1, pdu2);
        // PEOPLE-11: a head of hair is locks of slightly different shades, and darker where the strands
        // are packed (the dark of the card's picture) - it was one flat colour
        float lock = people_vnoise(vec2(uv.x * kAtlas.x / 9.0, uv.y * kAtlas.y / 140.0));
        float deep = smoothstep(0.55, 0.15, t.r);
        if (scene.people_info.y > 0.5) { lock = 0.556; deep = 0.0; }
        return t.r * 2.0 * L1.rgb * (region == 6 ? 0.75 : mix(0.80, 1.16, lock) * mix(1.0, 0.72, deep) * inside);
    }
    if (region == 7) return people_eye(atlas, uv, N, pgu, pgv, pdu1, pdu2, L5.rgb);   // THE EYE: wet; the iris the person's colour, seen through the cornea
    // PEOPLE2-8: LEATHER (round two): shoes (9) and the boots of the gear (8, below the shins) had one plain gloss.
    // Leather is a fine pebbled grain - a bump at the grain's scale, faded out before it is under two pixels - and a
    // finish that is not one: polished on the toe and the creases' crowns, duller in the creases and where it is
    // scuffed (roughness 0.36 .. 0.66 by a slow noise and the grain). The rest of the gear (vest, webbing, helmet
    // cover) is woven: the cloth's sheen (material 11).
    bool p2g = scene.people_info.y < 0.125;
    if ((region == 9 || (region == 8 && p.y < 0.28)) && p2g) {
        vec2  gq = uv * kAtlas * 1.6;
        vec2  fwg = (abs(pdu1) + abs(pdu2)) * kAtlas * 1.6;
        float fade = 1.0 - smoothstep(0.3, 0.6, max(fwg.x, fwg.y));
        float g0 = people_vnoise(gq), gx = people_vnoise(gq + vec2(0.35, 0.0)), gy = people_vnoise(gq + vec2(0.0, 0.35));
        if (fade > 0.0 && dot(pgu, pgu) > 1e-12 && dot(pgv, pgv) > 1e-12) {
            vec3 eu = normalize(pgu - N * dot(pgu, N)), ev = normalize(pgv - N * dot(pgv, N));
            N = normalize(N - 0.35 * fade * ((gx - g0) * eu + (gy - g0) * ev) / 0.35);
        }
        float scuff = people_vnoise(uv * kAtlas / 24.0);
        g_people_rough = clamp(mix(0.36, 0.62, scuff) + (g0 - 0.5) * 0.08, 0.3, 0.7);
        g_people_mat = 1;
        if (region == 9) return t.r * 2.0 * mix(vec3(0.030, 0.028, 0.026), vec3(0.20, 0.11, 0.055), L5.a) * mix(0.92, 1.05, g0);
        return t.rgb * L2.rgb * mix(0.92, 1.05, g0);
    }
    if (region == 8) {
        // (not the helmet - steel under paint - nor a hard hat)
        if (p2g && p.y < 1.45 && people_rows[base + kPeopleLookRow + 3].a > -1.5) { g_people_rough = 0.80; g_people_mat = 11; N = people_weave(uv, N, pgu, pgv, pdu1, pdu2); }
        else g_people_rough = 0.72;
        return t.rgb * L2.rgb;
    }
    if (region == 9) { g_people_rough = 0.5; return t.r * 2.0 * mix(vec3(0.030, 0.028, 0.026), vec3(0.20, 0.11, 0.055), L5.a); }
    if (region == 10) {
        // TEETH, TONGUE, EYELASHES (2026-12-07; the faces' texture, its fourth column - make_people.py FACEX)
        vec4  c = texture(u_albedo[kPeopleFaceSlot], uv);
        vec2  px = vec2(uv.x, 1.0 - uv.y) * kFaceTex;                      // (texels, rows up)
        g_people_mat = kPeoplePlain;      // (lashes and teeth: a person's pixel, lit plain; the tongue below is skin)
        if (px.x >= 3584.0 && px.y < 1024.0) {
            // the lashes: their coverage dithered as the brows', the hair's colour much deepened
            float k = people_hash(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 3.17, 0.0));
            if (pow(c.r, 1.0 / 2.2) < mix(0.25, 0.75, k)) discard;      // (coverage stored as data, read as colour)
            g_people_rough = 0.6;
            return L1.rgb * 0.30 + vec3(0.008);
        }
        // (inside the mouth: the light comes in only through the lips' opening - 2026-12-07, the face shapes: an open
        //  jaw showed the tongue lit as the cheek, and it read as stuck out: people_in_mouth, by the depth baked per vertex.)
        vec3 a;
        if (px.y >= 1024.0) { g_people_rough = 0.22; a = c.rgb * 0.92; }    // teeth: enamel (plain: no light under it)
        else { g_people_mat = 4; g_people_rough = 0.32; a = c.rgb * 0.85; }  // the tongue: wet
        people_in_mouth(people_cavity(), a);
        return a;
    }
    return t.rgb;
}
