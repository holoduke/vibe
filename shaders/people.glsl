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
// What it writes besides the colour: the G-buffer material (4 skin, 9 hair, 1 the rest - the
// deferred pass lights skin and hair their own way) and the roughness.

layout(set = 0, binding = 33, std430) readonly buffer PeopleLook { vec4 people_rows[]; };

const int   kPeopleLookRow = 62 * 3;           // (player_body.cpp kLookRow)
const vec2  kAtlas = vec2(4096.0, 5120.0);     // (make_people.py ATLAS x ATLAS_H)
// atlas tiles (make_people.py LAYOUT), in texture space: origin (u, v of the tile's bottom row
// in the image the game samples - v is flipped there) and size
const vec2  kSkinYoung = vec2(0.0, 2048.0) / kAtlas, kSkinOld = vec2(1024.0, 2048.0) / kAtlas, kMaskT = vec2(2048.0, 3584.0) / kAtlas,
            kSkinFemale = vec2(0.0, 4096.0) / kAtlas;
const vec2  kSkinSize = vec2(1024.0) / kAtlas, kMaskSize = vec2(512.0) / kAtlas;

int   g_people_mat = 0;        // 0 = not a person's pixel (or the plain material)
float g_people_rough = -1.0;

float people_hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

// The image is stored bottom row first: a tile at atlas (x, y) is at v = 1 - (y + s) / 5120 .. 1 - y / 5120.
vec2 people_tile_uv(vec2 uv, vec2 from, vec2 from_size, vec2 to, vec2 to_size) {
    vec2 a = vec2(uv.x, 1.0 - uv.y);                         // back to the atlas' own rows
    vec2 t = (a - from) / from_size;
    vec2 b = to + t * to_size;
    return vec2(b.x, 1.0 - b.y);
}

vec3 people_surface_base(sampler2D atlas, vec2 vuv, int base, inout vec3 N);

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
    if ((region != 3 && region != 4) || people_rows[base + kPeopleLookRow + 3].a > -0.5) return col;
    float y = p.y;
    float band = region == 3 ? max(step(abs(y - 1.20), 0.030), step(abs(y - 1.03), 0.030))
                             : max(step(abs(y - 0.33), 0.026), step(abs(y - 0.22), 0.026));
    if (band > 0.5) { g_people_rough = 0.32; return vec3(0.62, 0.63, 0.62); }
    return col;
}

vec3 people_surface(sampler2D atlas, vec2 vuv, int base, inout vec3 N, vec3 p) {
    return people_wounds(people_medic_bands(people_surface_base(atlas, vuv, base, N), vuv, base, p), p, base);
}

vec3 people_surface_base(sampler2D atlas, vec2 vuv, int base, inout vec3 N) {
    int   region = int(floor(vuv.x * 0.25));
    vec2  uv = vec2(vuv.x - 4.0 * float(region), vuv.y);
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
        g_people_rough = clamp(0.50 + (1.0 - cav) * 0.35, 0.35, 0.8);
        g_people_rough = mix(g_people_rough, 0.72, dense);
        g_people_mat = dense > 0.6 ? 9 : 4;
        return alb;
    }
    if (region == 2) { g_people_rough = 0.88; return t.rgb * L2.rgb; }
    if (region == 3) { g_people_rough = 0.86; return t.r * 2.0 * L3.rgb; }
    if (region == 4) { g_people_rough = 0.80; return t.r * 2.0 * L4.rgb; }
    if (region == 5 || region == 6) {
        // HAIR CARDS, BROWS: the coverage dithered (the temporal filter makes it soft; no blending)
        float k = people_hash(gl_FragCoord.xy + vec2(float(scene.rt_flags.w & 63) * 3.17, 0.0));
        if (t.a < mix(0.25, 0.75, k)) discard;
        g_people_mat = region == 5 ? 9 : 1;
        g_people_rough = region == 5 ? 0.45 : 0.7;
        return t.r * 2.0 * L1.rgb * (region == 6 ? 0.75 : 1.0);
    }
    if (region == 7) {
        // THE EYE: wet; the iris the person's colour
        g_people_rough = 0.06;
        return mix(t.rgb, t.r * 2.0 * L5.rgb, t.a);
    }
    if (region == 8) { g_people_rough = 0.72; return t.rgb * L2.rgb; }
    if (region == 9) { g_people_rough = 0.5; return t.r * 2.0 * mix(vec3(0.030, 0.028, 0.026), vec3(0.20, 0.11, 0.055), L5.a); }
    return t.rgb;
}
