// A TANGENT-SPACE NORMAL OUT OF A NORMAL MAP'S TEXEL (2026-12-05) - the one place that knows how the
// map is stored. A normal map that is nothing but a unit normal is kept as TWO channels (BC5: x and y,
// each with its own 8-bit endpoints - engine/tex_format.h chooses, engine/texture.cpp makes the view):
// such an image samples blue as 0, which no stored normal has (z >= 0 is blue >= 0.5), and z is what x
// and y leave of a unit vector. Any other map (RGBA8, BC7: normal + height in alpha, the first run
// before the copy is made) carries its own z, read as before.
//
// EVERY shader that reads a normal out of u_normal[] goes through nm_unpack - a site that does not gets
// z = -1 from a two-channel map (the light on that surface turns inside out: easy to see).
// The same sum in C++ for the unit tests: engine/tex_format.cpp nm_unpack / normal_z.
#ifndef NORMAL_MAP_GLSL
#define NORMAL_MAP_GLSL

vec3 nm_unpack(vec3 s) {
    vec2 xy = s.xy * 2.0 - 1.0;
    return vec3(xy, s.z < 0.25 ? sqrt(max(1.0 - dot(xy, xy), 0.0)) : s.z * 2.0 - 1.0);
}

// The texel itself with its blue put back (0..1 as stored): for code that carries a texel on and decodes it later.
vec3 nm_full(vec3 s) {
    if (s.z >= 0.25) return s;
    vec2 xy = s.xy * 2.0 - 1.0;
    return vec3(s.xy, sqrt(max(1.0 - dot(xy, xy), 0.0)) * 0.5 + 0.5);
}

#endif
