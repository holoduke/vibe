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
    return c + sky * ((0.04 + 0.96 * g5) * (0.25 + gloss));
}
#endif
#include "road_probe.glsl"      // (a debug ruler for both programs that light a road)
