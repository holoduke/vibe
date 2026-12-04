// road_probe.glsl - THE LIGHT'S TERMS AS NUMBERS (2026-12-04). A road is lit by the ground's shader
// (terrain_rm_main_gi.glsl) or, as asphalt on a mesh, by deferred_lighting.frag (material 16): two programs that
// must give one picture. A debug colour cannot compare them (it passes the tone curve); this view can:
// VIBE_RM_SKIP=1342177280 (bits 1073741824 + 268435456) draws, in eight bands down the screen, one term each as
// a ruler - every 160 pixels across are 16 stripes of 10, stripe k is white where the term > (k + 0.5) / 16 of
// the band's full scale. Count the white stripes on each side of a seam: the same count = the same number.
//   band 0  the lit colour (luminance)                       full scale 0.4
//   band 1  the albedo                                       0.16
//   band 2  the sun's light on the surface (before albedo)   2.0
//   band 3  the sky's fill (before albedo)                   1.0
//   band 4  the bounce light (before albedo)                 0.5
//   band 5  the sheen (sun + sky, as added)                  0.1
//   band 6  the occlusion as applied                         1.0
//   band 7  the lamps and every other local light (before albedo)   4.0
// With bit 134217728 as well (VIBE_RM_SKIP=1476395008): the ground is worked out per pixel, not read from its baked
// texture (terrain_raymarch.frag) - the two must give the same ruler.
#ifndef ROAD_PROBE_GLSL
#define ROAD_PROBE_GLSL
vec3 road_probe(vec2 frag, vec3 lit, vec3 albedo, vec3 sun, vec3 fill, vec3 bounce, vec3 sheen, float ao, vec3 lamps) {
    const vec3 kY = vec3(0.2126, 0.7152, 0.0722);
    int   band = clamp(int(frag.y * 8.0 / max(scene.viewport.y, 1.0)), 0, 7);
    float v = band == 0 ? dot(lit, kY) / 0.4 : band == 1 ? dot(albedo, kY) / 0.16 : band == 2 ? dot(sun, kY) / 2.0
            : band == 3 ? dot(fill, kY) : band == 4 ? dot(bounce, kY) / 0.5 : band == 5 ? dot(sheen, kY) / 0.1
            : band == 6 ? ao : dot(lamps, kY) / 4.0;
    float k = floor(mod(frag.x, 160.0) / 10.0);
    float by = fract(frag.y * 8.0 / max(scene.viewport.y, 1.0));
    if (by < 0.04) return vec3(0.0, 0.0, 0.6);                    // (a band's upper edge)
    if (mod(frag.x, 160.0) < 1.5) return vec3(0.6, 0.0, 0.0);     // (a ruler's start)
    return vec3(v > (k + 0.5) / 16.0 ? 1.0 : 0.0);
}
#endif
