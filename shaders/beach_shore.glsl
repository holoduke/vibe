// beach_shore.glsl - SHORESIDE BEACH'S SHOREFACE (2026-12-07): a `ground feature` (number 2; place `beach_shore`
// of assets/world/home.places). Beyond the slope's outline (16 m past the waterline) the bay's bed goes on as a
// beach's shoreface and SHELF (second pass, 2026-12-07: the pale band's hard outline): the 1 in 20 bent down by one
// smooth curve (kBsA x d^2 + kBsC x d^3) to meet the natural bed in a smooth max (kBsSoft); toward the bay's
// ends the shelf sinks away over 80 m (kBsEnd). Never below the ground under it.
// It replaced a sand platform with a wall round it (a pale plate and a light ring in the sea).
// CPU twin: src/engine/beach.h shore_ground (and slope_y) - KEEP IN STEP.
#ifndef BEACH_SHORE_GLSL
#define BEACH_SHORE_GLSL
const float kBsX = 2088.0, kBsA = 0.0005, kBsC = 3.0e-5, kBsSoft = 12.0, kBsEnd = 12.0;
const vec4  kBsZ = vec4(2600.0, 2680.0, 2740.0, 2820.0);         // (beach.h kShoreZ)
const vec4  kBsBox = vec4(2080.0, 2600.0, 2220.0, 2820.0);       // (beach.h kShoreBox)
const vec4  kBsSlope = vec4(2018.0, 23.0, 2250.0, 11.4);         // (beach.h kOriginX, kOriginY, kSlopeLowX, kSlopeLowY)
float bs_ground(float h, vec2 p) {
    if (p.x < kBsBox.x || p.x > kBsBox.z || p.y < kBsBox.y || p.y > kBsBox.w) return h;
    float w = smoothstep(kBsZ.x, kBsZ.y, p.y) * (1.0 - smoothstep(kBsZ.z, kBsZ.w, p.y));
    if (w <= 0.0) return h;
    float d = max(p.x - kBsX, 0.0);
    float sl = kBsSlope.y + (kBsSlope.w - kBsSlope.y) * clamp((p.x - kBsSlope.x) / (kBsSlope.z - kBsSlope.x), 0.0, 1.0);
    float q = sl - kBsA * d * d - kBsC * d * d * d - kBsEnd * (1.0 - w) * min(1.0, (d + 8.0) / 40.0);
    float k = kBsSoft * smoothstep(40.0, 70.0, d);
    float m = max(h, q);
    if (k > 0.0) { float t = max(k - abs(h - q), 0.0) / k; m += t * t * k * 0.25; }
    return h + (m - h) * smoothstep(0.0, 0.35, w) * (1.0 - smoothstep(kBsBox.z - 15.0, kBsBox.z, p.x));
}
#endif
