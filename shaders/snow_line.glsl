// snow_line.glsl - THE SUMMER SNOW LINE: ONE RULE FOR EVERY CONSUMER (2026-12-10, agent "terr2"; it replaces the polish
// round's "60 m higher beyond 1.9 km" and the heath's 22 m lift).
// The old line (60 - 96 m by a slow noise and the aspect) lay right over the airfield's terrace (67 - 76 m) and the
// hills beside it, so low hills next to green grass were white in summer, with a hard edge (the band from the
// start to the top was 10 - 30 m, narrowest where the noise was low). Now the line is a real one, well above the
// airfield, its hills (heath to 122 m) and the low country: only home's high ridges (to ~185 m) and the far ranges
// carry summer snow.
//   start  = kSnowLine - kSnowNoise * nz + aspect     nz: the ground's slow snow noise 0..1 (a mesh asks with 0.5)
//   aspect = clamp(nor.z * 30, -16, 16)               a face turned north keeps it lower, one turned south higher
//   snow   = smoothstep(start, start + kSnowBand, y)  soft by height; the ground also by its slope (none on a face)
// Used by: the ground (terrain_rm_shading_helpers.glsl getMaterial; its baked copy), the grass placement
// (tuft_place.comp), the heath's ground (terrain_rm_main_light.glsl), the grass by altitude (scene_ubo.glsl
// grass_alt_dry: dries toward this line), the stones (scatter.frag), the rock formations (rock_form.glsl), the meshes'
// accumulation (cube_main_surfaces.glsl) and the GPU-placed rocks (cube.frag). C++ twin: engine/grass_colour.h
// (tests `[grasscolour]`) - KEEP IN STEP. Winter's snow (scene_ubo.glsl snow_cover) does not read it.
#ifndef VIBE_SNOW_LINE_GLSL
#define VIBE_SNOW_LINE_GLSL
const float kSnowLine   = 158.0;     // where the snow starts on level ground whose noise is 0 (m): 138 - 158 m
const float kSnowNoise  = 20.0;      // the slow noise lowers it by up to this
const float kSnowBand   = 20.0;      // from none to all (m of height)
const float kSnowLowest = 122.0;     // the lowest the start can be (noise 1, a north face): nothing under it
float snow_line_start(float nz, float nor_z) { return kSnowLine - kSnowNoise * nz + clamp(nor_z * 30.0, -16.0, 16.0); }
float snow_summer(float y, float nz, float nor_z) { float s = snow_line_start(nz, nor_z); return smoothstep(s, s + kSnowBand, y); }
#endif
