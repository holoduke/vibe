// crater_cut.glsl - a bomb's crater through PAVING THAT IS A MESH (2026-12-04, the owner: "the crater has road
// texture instead of mud"). Include after scene_ubo.glsl.
//
// The ground's own road takes a crater already (terrain_rm_shading_helpers.glsl crater_road_left / crater_earth: the
// asphalt gone, the earth shown). But much paving is a MESH laid 4 - 15 cm over the ground: the airfield's runway,
// taxiways, apron and the hangar's floor slab, the car parks, forecourts, road aprons and mouths (road_mesh.glsl).
// The hole was dug in the ground under it and the flat slab stayed whole over the hole - a crater of road. Now the
// flat faces of a mesh at the crater's ground level are cut away in its bowl, and round the bowl the paving is
// broken into slabs (the same 1.3 m pieces as the ground's road), so the bowl's mud shows. The SAME test in the
// depth pre-pass (cube_depth.frag) and the colour pass (cube.frag): they must keep the same pixels.
// Not cut: what stands (walls, cars: only faces within 15 degrees of level count) and what is not at the crater's
// ground (a floor upstairs, a car's roof: only from 0.7 m under to 0.62 m over the ground (the hangar's slab: 0.55) the crater was made in).
#ifndef VIBE_CRATER_CUT_GLSL
#define VIBE_CRATER_CUT_GLSL

bool crater_cut(vec3 wp, float flat_ny) {
    int nc = int(scene.crater_info.x + 0.5);
    if (nc <= 0 || flat_ny < 0.966) return false;
    for (int i = 0; i < nc && i < 24; ++i) {
        vec4  c  = scene.craters[i];
        vec2  dv = wp.xz - c.xz;
        float rc = max(c.w, 0.5);
        if (dot(dv, dv) > rc * rc * 1.5) continue;
        float dy = wp.y - c.y;
        if (dy < -0.7 || dy > 0.62) continue;
        float r = length(dv) / rc;
        if (r < 1.0) return true;                                                   // (the bowl: gone)
        vec2  cell = floor(wp.xz / 1.3);
        float h = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);
        float rcell = length((cell + 0.5) * 1.3 - c.xz) / rc;
        if (h >= smoothstep(1.0, 1.22, rcell)) return true;                         // (a slab thrown out with the earth)
    }
    return false;
}

#endif
