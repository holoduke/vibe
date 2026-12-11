// road_sheen.glsl - what asphalt mirrors (2026-12-04): ONE formula for the ground's road (terrain_rm_main_gi.glsl)
// and for a mesh's asphalt (deferred_lighting.frag, material 16). Pure arithmetic: needs nothing.
#ifndef ROAD_SHEEN_GLSL
#define ROAD_SHEEN_GLSL
// THE SHEEN: asphalt is matt seen from above and glares toward a low sun, the polished wheel tracks and the tar
// more so; and toward the horizon it mirrors the sky. n: the surface's normal, v: from the surface to the eye,
// l: to the sun; gloss: rm_hw_asphalt's; sun: the sun's light reaching the point (colour x strength x what
// shadows leave); sky: the sky's colour x the occlusion. Returns light to ADD to the lit colour.
vec3 road_sheen(vec3 n, vec3 v, vec3 l, float gloss, vec3 sun, vec3 sky) {
    vec3  hv = normalize(l + v);
    float nh = max(dot(n, hv), 0.0), vh = max(dot(v, hv), 0.0);
    float f5 = 1.0 - vh; f5 *= f5 * f5 * f5 * f5;
    float shin = mix(18.0, 260.0, gloss);
    vec3 c = sun * ((0.04 + 0.96 * f5) * pow(nh, shin) * (shin + 8.0) * 0.04 * max(dot(n, l), 0.0) * (0.5 + 1.5 * gloss));
    float fre_in = clamp(1.0 - dot(v, n), 0.0, 1.0);
    float g5 = fre_in * fre_in; g5 *= g5 * fre_in;
    // (2026-12-11, the intro's low shot: dry asphalt seen from 12 cm read blue-grey and WET. The grazing Fresnel rise
    //  was taken whole - a mirror's - whatever the surface: a rough surface's own relief hides and shadows most of it
    //  toward the horizon (the masking term of a microfacet surface; the split-sum's grazing value falls with the
    //  roughness). Its share now goes with the smoothness squared: dry grain (gloss 0.22) mirrors 0.09 of the sky at
    //  grazing instead of 0.42, the polished tracks and tar more, a wet road's own sheen is the rain's code.)
    float sm = 0.05 + 0.9 * gloss;
    return c + sky * (0.04 + 0.96 * g5 * sm * sm);
}
// A LOCAL LIGHT THAT GRAZES THE ROAD (terrain_rm_main_gi.glsl "LIGHT THAT GRAZES THE GROUND"): ONE rule for every
// local light - the lamps of the light list AND the beam in the flashlight slot (the nearest car's dipped beam:
// what a driver sees of his own road) -, on the ground and on a mesh's asphalt. ndl_f: the cosine with the fine
// normal (the grain), ndl_m: with the surface without its grain, t: metres from the eye. Until 2026-12-04 the
// beam in the flashlight slot took the fine normal as it was: under one's own head lamps the ground's road
// glittered like wet gravel and a mesh's asphalt beside it lay smooth - a line across every join at night.
float road_graze_ndl(float ndl_f, float ndl_m, float t) {
    float w_fine = smoothstep(0.08, 0.45, ndl_m) * (1.0 - smoothstep(40.0, 160.0, t));
    float rel = clamp((ndl_f - ndl_m) / (max(ndl_m, 0.0) + 0.06), -1.0, 1.0);
    return mix(ndl_m > 0.0 ? ndl_m * (1.0 + 0.30 * (1.0 - smoothstep(25.0, 70.0, t)) * rel) : ndl_m, ndl_f, w_fine);
}
// HOW MUCH OF A WET ROAD IS STANDING WATER (terrain_rm_main_gi.glsl "PUDDLES IN THE HOLLOWS", the same numbers):
// pn the puddle noise at the place, pl the puddles' level (wx_puddle x what is open to the rain), hb the
// material's height 0..1, ny the normal's y.
float road_puddle(float pn, float pl, float hb, float ny) {
    float fl = clamp(2.0 * (ny - 0.5), 0.0, 1.0); fl *= fl * fl;
    float x = clamp(2.5 * pl * smoothstep(0.15, 0.75, pn) - 1.5 * hb, 0.0, 1.0);
    return clamp((x - 0.5) * 2.5 + 0.5, 0.0, 1.0) * fl * smoothstep(0.2, 0.6, pl);
}
#endif
#include "road_probe.glsl"      // (a debug ruler for both programs that light a road)
