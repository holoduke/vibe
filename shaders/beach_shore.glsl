// beach_shore.glsl - SHORESIDE BEACH'S SHOREFACE (2026-12-07): a `ground feature` (number 2; place `beach_shore`
// of assets/world/home.places). Beyond the slope's outline (16 m past the waterline) the bay's bed goes on as a
// beach's shoreface - the 1 in 20 bent down from kBsX by kBsK x (x - kBsX)^2 - where that lies above the ground
// under it (max): it meets the natural bed about 35 m down, never digs below it. Faded out across the bay's ends.
// It replaced a sand platform with a wall round it (a pale plate and a light ring in the sea).
// CPU twin: src/engine/beach.h shore_ground (and slope_y) - KEEP IN STEP.
#ifndef BEACH_SHORE_GLSL
#define BEACH_SHORE_GLSL
const float kBsX = 2088.0, kBsK = 0.04;
const vec4  kBsZ = vec4(2610.0, 2625.0, 2795.0, 2810.0);         // (beach.h kShoreZ)
const vec4  kBsBox = vec4(2080.0, 2600.0, 2220.0, 2820.0);       // (beach.h kShoreBox)
const vec4  kBsSlope = vec4(2018.0, 23.0, 2250.0, 11.4);         // (beach.h kOriginX, kOriginY, kSlopeLowX, kSlopeLowY)
float bs_ground(float h, vec2 p) {
    if (p.x < kBsBox.x || p.x > kBsBox.z || p.y < kBsBox.y || p.y > kBsBox.w) return h;
    float w = smoothstep(kBsZ.x, kBsZ.y, p.y) * (1.0 - smoothstep(kBsZ.z, kBsZ.w, p.y));
    if (w <= 0.0) return h;
    float d = max(p.x - kBsX, 0.0);
    float sl = kBsSlope.y + (kBsSlope.w - kBsSlope.y) * clamp((p.x - kBsSlope.x) / (kBsSlope.z - kBsSlope.x), 0.0, 1.0);
    return h + (max(h, sl - kBsK * d * d) - h) * w;
}
#endif
