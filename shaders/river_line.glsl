// river_line.glsl - the big river's course as data: its polyline (wm_riv, from the castle lake
// to the sea) and the metres down it to each point (kRivCum). Shared by world_map.glsl (the
// landscape's channel), terrain_rm_water.glsl (the current) and river_level.glsl (the water's
// level - also on the meshes: cube.frag, scatter.frag). src/engine/terrain.cpp has the same course:
// keep the two in step.
#ifndef VIBE_RIVER_LINE_GLSL
#define VIBE_RIVER_LINE_GLSL
const vec2 wm_riv[26] = vec2[26](vec2(62.0, 36.0), vec2(86.0, 70.0), vec2(100.0, 112.0), vec2(96.0, 170.0), vec2(74.0, 228.0), vec2(56.0, 290.0), vec2(22.0, 350.0), vec2(48.0, 406.0), vec2(150.0, 412.0), vec2(248.0, 470.0), vec2(344.0, 536.0), vec2(410.0, 628.0), vec2(504.0, 634.0), vec2(600.0, 570.0), vec2(696.0, 536.0), vec2(792.0, 474.0), vec2(888.0, 456.0), vec2(984.0, 456.0), vec2(1080.0, 410.0), vec2(1176.0, 410.0), vec2(1272.0, 486.0), vec2(1368.0, 552.0), vec2(1464.0, 584.0), vec2(1600.0, 604.0), vec2(1752.0, 616.0), vec2(1950.0, 620.0));
const float kRivCum[26] = float[26](0.0, 41.6, 85.9, 144.0, 206.1, 270.6, 339.6, 401.3, 503.5, 617.4, 733.9, 847.1, 941.3, 1056.7, 1158.5, 1272.8, 1370.5, 1466.5, 1572.9, 1668.9, 1791.4, 1907.9, 2009.1, 2146.5, 2299.0, 2497.0);   // (metres down the course to each point of wm_riv)
#endif
