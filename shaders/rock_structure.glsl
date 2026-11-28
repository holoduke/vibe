// rock_structure.glsl - THE STRUCTURE FIELD: which way the rock's beds run, region by region.
// CPU twin: rockf::structure_at (src/engine/vk_engine/rock_cliffs.cpp) - keep the two in step.
//
// Every region of rock (cells of ~600 m whose borders are bent by a slow noise - where two meet
// is a fault) has one BEDDING: a strike (the bearing of a level line on a bed, radians) and a
// dip (how steeply the beds lean, 22 - 90 degrees), and how MASSIVE the rock is (0 well bedded,
// 1 massive with upright jointing). One massif's strata dip one way at 40 degrees, the next
// stands near vertical, another is massive granite. The beds' coordinate on a face is
// dot(p, bed normal) - one plane family for the whole region, so a face and every piece on it
// carry the same grain. Used by: the breaker pattern's orientation (rock_breaker.glsl), the
// rock's colour bands (rock_form.glsl rf_colour, terrain_rm_main_ground.glsl "A steep face is
// ROCK"), and the cliff walls' choice of piece (rock_cliffs.cpp).
#ifndef ROCK_STRUCTURE_GLSL
#define ROCK_STRUCTURE_GLSL

float rs_h21(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float rs_vn(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(rs_h21(i), rs_h21(i + vec2(1.0, 0.0)), f.x), mix(rs_h21(i + vec2(0.0, 1.0)), rs_h21(i + vec2(1.0, 1.0)), f.x), f.y);
}

// x = strike (radians), y = dip (radians), z = massive 0..1 - at a place (x, z), metres.
vec3 rs_field(vec2 xz) {
    vec2 w = vec2(rs_vn(xz * (1.0 / 410.0) + vec2(3.1, 7.7)), rs_vn(xz * (1.0 / 410.0) + vec2(-11.3, 2.9))) - 0.5;
    vec2 c = floor((xz + 260.0 * w) * (1.0 / 600.0));
    float a = rs_h21(c + vec2(17.0, 31.0)), b = rs_h21(c + vec2(-41.0, 5.0)), m = rs_h21(c + vec2(9.0, -23.0));
    // (dips: a third near upright, the rest spread over 22 - 75 degrees)
    float dip = a < 0.33 ? radians(mix(78.0, 90.0, a / 0.33)) : radians(mix(22.0, 75.0, (a - 0.33) / 0.67));
    return vec3(b * 6.2831853, dip, smoothstep(0.6, 0.75, m));
}
// The beds' normal (unit; y up).
vec3 rs_bed_normal(vec2 xz) {
    vec3 f = rs_field(xz);
    return vec3(sin(f.y) * cos(f.x), cos(f.y), sin(f.y) * sin(f.x));
}

#endif
