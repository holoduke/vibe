// PEOPLE: what a person's pixel keeps in gbuffer1.b besides the normal (written by people.glsl in
// cube.frag, read by deferred_lighting.frag / people_light.glsl). docs/ARCHITECTURE.md "People who
// look like people" (close up: hair, eyes, clothes).
//   material 4  skin     .b = roughness (top 6 bits) and the skin's SPECULAR (low 4 bits) - people_skin_pack;
//                             a pass that reads .b as a plain roughness is off by under 0.015
//   material 9  hair     .b = the strand's direction: its angle round the normal, in a frame made
//                             from the STORED normal (so writer and reader build the same frame)
//   material 10 the eye  .b = the eye's occlusion (lids, corners); the cornea's roughness is fixed
//   material 11 cloth    .b = roughness (the sheen is lit in the deferred pass)
//   material 17 the mouth's inside .b = its occlusion (the lips' opening lets little in: sun, sky and its
//                             reflection held back - people.glsl people_in_mouth); its roughness is fixed
//   material 18 a head's plain parts: brow and lash cards, teeth .b = roughness. Lit as the plain material 1 - no light
//                             under it, no sheen, no edge light - but counted as a PERSON's pixel (kPeoplePlain; 2026-12-10: as
//                             material 1 they missed the people's light in shade, PEOPLE-11, and lagged the skin round them)
// gbuffer1 is A2B10G10R10: the octahedral normal in .xy (10 bits each), .b 10 bits.
#ifndef VIBE_PEOPLE_GBUF_GLSL
#define VIBE_PEOPLE_GBUF_GLSL

const float kPeopleCorneaRough = 0.035;     // a wet cornea (the eye: material 10)
const float kPeopleHairRough   = 0.42;      // hair cards and painted hair (material 9)
const float kPeopleMouthRough  = 0.85;      // the mouth's inside (material 17)
const int   kPeoplePlain      = 18;        // brow and lash cards, teeth (a person's pixel lit as the plain material)

vec3 people_octa_decode(vec2 e) {           // (deferred_lighting.frag octa_decode, the same steps)
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-n.z, 0.0);
    n.x += (n.x > 0.0) ? -t : t;
    n.y += (n.y > 0.0) ? -t : t;
    return normalize(n);
}

// An orthonormal frame round n (Duff et al. 2017): b1, b2 in the surface.
void people_frame(vec3 n, out vec3 b1, out vec3 b2) {
    float s = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (s + n.z);
    float b = n.x * n.y * a;
    b1 = vec3(1.0 + s * n.x * n.x * a, s * b, -s * n.x);
    b2 = vec3(b, s + n.y * n.y * a, -n.y);
}

// The strand's direction t (in the surface) as one number 0..1, against the frame of the stored
// normal nq (the decoded 10-bit normal - the reader has exactly that one).
float people_tangent_encode(vec3 nq, vec3 t) {
    vec3 b1, b2; people_frame(nq, b1, b2);
    float a = atan(dot(t, b2), dot(t, b1));
    return fract(a * 0.15915494 + 1.0);
}
vec3 people_tangent_decode(vec3 nq, float e) {
    vec3 b1, b2; people_frame(nq, b1, b2);
    float a = e * 6.2831853;
    return normalize(b1 * cos(a) + b2 * sin(a));
}

// SKIN (material 4, 2026-12-08 "skinlit"): the roughness and the SPECULAR in one 10-bit value - the roughness in the
// top 6 bits (steps of 1/63), the specular in the low 4 (0..1 in 15 steps, dithered by `dither` 0..1 so the temporal
// filter averages the steps away). The specular is the MetaHuman material's own input (Unreal's "Specular": 0.5 =
// a reflectance of 4 % head-on; skin's F0 = 0.08 x it) times the cavity - pores, creases, the nostrils and the lips'
// corners hold less oil and see less of what they would mirror. 0.5 where a person has no map (the MakeHuman people).
float people_skin_pack(float rough, float spec, float dither) {
    int r = clamp(int(rough * 63.0 + 0.5), 0, 63);
    int s = clamp(int(spec * 15.0 + dither), 0, 15);
    return float(r * 16 + s) / 1023.0;
}
void people_skin_unpack(float b, out float rough, out float spec) {
    int c = int(b * 1023.0 + 0.5);
    rough = float(c >> 4) / 63.0;
    spec  = float(c & 15) / 15.0;
}
// Skin's reflectance head-on from its specular (Unreal's 0.08 x Specular; 0.5 -> 0.04). Skin's own is about 0.028
// (index 1.4): the map's mean over a face is 0.55 - the cavity takes it down where it matters.
float people_skin_f0(float spec) { return 0.056 * spec; }

#endif
