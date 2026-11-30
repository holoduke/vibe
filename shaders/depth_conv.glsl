// depth_conv.glsl - WHICH WAY THE SCENE'S DEPTH RUNS (2026-11-30). Included wherever a shader reads the
// scene's depth picture, writes gl_FragDepth, or compares a projected depth.
//
// The scene's depth buffer is 32-bit float. A float is finest near 0, and a perspective depth crowds
// everything beyond a few metres against one end of its range. With near = 0 and far = 1 ("standard")
// that end is 1.0, where a float steps by 6e-8: with the near plane at 5 cm the buffer told surfaces
// apart by 1 cm at 100 m, 5 cm at 200 m, 30 cm at 500 m and 120 m at 10 km - wheels flickered into the
// road from a distance and nothing far could be sorted against a hill. REVERSED (near = 1, far = 0:
// build option VIBE_REVERSED_DEPTH, here VIBE_REVZ) puts the crowded end at 0, where a float has all
// its precision: the depth TEST then resolves far better than a millimetre at any distance.
//
// The rule for shader code: all the logic written against standard depth ("0.99999 and beyond is the
// sky", "the smaller is the nearer", distances worked out by hand from the near and far planes) stays
// as it is and reads its depth through dz_std(). Three things must be given the buffer's own value:
//   * the inverse projection (inv_view_proj * vec4(ndc, depth, 1)) - and it is exact that way;
//   * gl_FragDepth - convert a standard value back with dz_buf();
//   * a depth that came out of the projection (clip.z / clip.w) is the buffer's kind: dz_std() it
//     before comparing it with standard values.
// dz_std() of a far depth is no finer than the standard buffer was (1 - d rounds to the same steps):
// code that needs a far DISTANCE exactly should use the inverse projection or the projection's own
// terms (linear = P[3][2] / (depth + P[2][2]), which holds for both ways), not dz_std().
#ifndef DEPTH_CONV_GLSL
#define DEPTH_CONV_GLSL
#ifdef VIBE_REVZ
float dz_std(float d) { return 1.0 - d; }       // the buffer's depth -> standard (near 0 .. far 1)
float dz_buf(float s) { return 1.0 - s; }       // standard -> the buffer's
vec4  dz_std(vec4 d)  { return 1.0 - d; }
#define DZ_CLEAR 0.0                            // what an empty depth buffer holds (the far end)
#define DZ_DEPTH_FARTHER depth_less              // the layout of a gl_FragDepth that only ever moves away from the eye
float dz_farther(float a, float b) { return min(a, b); }                 // of two of the buffer's depths, the one further off
float dz_cap(float d, float std_limit) { return max(d, 1.0 - std_limit); } // the buffer's depth, not beyond a standard limit (the terrain stays this side of "sky")
#else
float dz_std(float d) { return d; }
float dz_buf(float s) { return s; }
vec4  dz_std(vec4 d)  { return d; }
#define DZ_CLEAR 1.0
#define DZ_DEPTH_FARTHER depth_greater
float dz_farther(float a, float b) { return max(a, b); }
float dz_cap(float d, float std_limit) { return min(d, std_limit); }
#endif
#endif
