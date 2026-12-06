// beach_place.glsl - SHORESIDE'S BEACH (2026-12-06): where the sand of the bay below the residential
// quarter lies, 0..1 at a place (x, z), home coordinates. The bay's GROUND is a `ground slope` of
// assets/world/home.places (`place beach`); this is only its sand: the palette's beach reaches about
// 1.5 m over the sea and the bay's dry sand lies up to 3 m over it and on the foot of the bluff.
// CPU twin: engine/beach.h beach::sand (tests `[beach]`) - KEEP THE TWO IN STEP (the box; the CPU has
// no ragged edge). Included by sandstone_region.glsl (after its noise sg_vn), so by everything that
// asks where sand is.
#ifndef BEACH_PLACE_GLSL
#define BEACH_PLACE_GLSL
const vec4 kBeachSandBox = vec4(2009.0, 2616.0, 2175.0, 2804.0);     // min x, min z, max x, max z
float beach_sand(vec2 p) {
    if (p.x < kBeachSandBox.x - 9.0 || p.x > kBeachSandBox.z + 9.0 || p.y < kBeachSandBox.y - 9.0 || p.y > kBeachSandBox.w + 9.0) return 0.0;
    float d = max(max(kBeachSandBox.x - p.x, p.x - kBeachSandBox.z), max(kBeachSandBox.y - p.y, p.y - kBeachSandBox.w));
    d += 7.0 * (sg_vn(p * (1.0 / 7.0) + vec2(3.1, 8.7)) - 0.5) + 2.0 * (sg_vn(p * (1.0 / 1.3)) - 0.5);      // (a ragged edge: tongues of sand into the bluff's grass)
    return 1.0 - smoothstep(-3.0, 1.5, d);
}
#endif
