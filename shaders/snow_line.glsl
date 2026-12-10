// snow_line.glsl - THE SUMMER SNOW LINE BEYOND HOME (2026-12-10, agent "polish"; the owner: the hills by the
// shopping centre and round the dirt race track "look snow-dusted in summer").
// The summer snow line (scene_ubo.glsl snow_line_start: 60 - 96 m by a slow noise and the aspect) was set for home's
// ring of white mountains. Beyond home the world map lowers the land (world_map.glsl wm_height_land: "beyond home the
// land is low (under the snow line), with a high range only where a slow noise says so") - but its rises and the
// coastal plain's hills still reach 80 - 110 m, where the mall (68 - 74 m), the race track (77 m) and their hills
// stand: the line ran through them, and their tops and north faces were white in summer. So beyond home the line
// stands higher, by the world map's own home weight (the same 1450 - 1900 m from home's middle): the low country is
// under it, the high ranges keep their snow higher up, home's mountains are as they were.
// EVERY summer snow rule adds it (the ground - getMaterial -, the grass placement - tuft_place.comp -, the heath's
// ground, the stones - scatter.frag -, the rock formations - rock_form.glsl - and the meshes' accumulation -
// cube_main_surfaces.glsl). C++ twin: engine/grass_colour.h snow_lift_beyond_home (tests `[grasscolour]`).
// Winter's snow (scene_ubo.glsl snow_cover) does not read it.
#ifndef VIBE_SNOW_LINE_GLSL
#define VIBE_SNOW_LINE_GLSL
const float kSnowLiftBeyondHome = 60.0;      // metres higher, all of it from 1900 m out
float snow_lift_beyond_home(vec2 p) { return kSnowLiftBeyondHome * smoothstep(1450.0, 1900.0, length(p)); }
#endif
