// road_paving.glsl - the castle road's paving colour, shared by the raymarched ground
// (terrain_rm_main_light.glsl "Road") and the stone bridge's deck, a mesh part drawn with the
// same paving set in slot 14 (cube_main_surfaces.glsl). Needs scene_ubo.glsl (tile_noise2).
//
// The scan's cobbles are mostly dark field stones in PALE sand mortar; the castle road's are
// sandy limestone - buff to a greyer sand, a few ochre ones (2026-11-27, the owner: "too white -
// a bit more like sand colour"). The scan's own light and dark (each stone's grain, its edges)
// is kept, measured against the scan's mean; the joints are darkened by the paving's HEIGHT
// (normal map alpha, PavingStones142_SSDM: joint 0, top 1) - the height the screen-space
// displacement raises the stones by - so the colour's stones are the displaced ones (2026-12-01:
// by luminance alone the pale mortar drew light lines exactly over the displacement's joints).
//   scan  the paving set's albedo at the pixel x 0.5 (the ground palette's scale)
//   lm    the luminance of the set's mean (its last mip) x 0.5
//   h     the paving's height 0..1 at the pixel
//   wp    world position (x, z): which stone gets which tone
vec3 rp_cobble_colour(vec3 scan, float lm, float h, vec2 wp) {
    const vec3 kLum = vec3(0.2126, 0.7152, 0.0722);
    float detail = clamp(dot(scan, kLum) / max(lm, 0.01), 0.35, 1.7);
    float tone = tile_noise2(wp, 3.1, vec2(23.0));                                   // (stone to stone)
    vec3 lime = mix(vec3(0.300, 0.235, 0.145), vec3(0.280, 0.235, 0.170), smoothstep(0.35, 0.65, tone));
    lime = mix(lime, vec3(0.31, 0.22, 0.12), smoothstep(0.82, 0.95, tone));
    vec3 cob = mix(scan, lime * mix(1.0, detail, 0.65), 0.88);
    cob *= mix(0.50, 1.0, smoothstep(0.04, 0.40, h));
    // patches of lighter / darker and slightly warmer / cooler stone
    float cv1 = tile_noise2(wp, 6.5, vec2(9.1)) * 0.6 + tile_noise2(wp, 2.1, vec2(1.7)) * 0.4, cv2 = tile_noise2(wp, 0.55, vec2(3.3));
    cob *= mix(0.74, 1.22, cv1) * mix(vec3(1.06, 1.0, 0.92), vec3(0.94, 0.98, 1.05), cv2);
    return cob;
}
