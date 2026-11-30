// shadow_hiz_test.glsl - shadow-caster occlusion against last time's sun shadow map
// (docs/ARCHITECTURE.md "Mesh parts on the GPU", shadow casters; built by build_shadow_pyramid in
// vk_engine/mesh_part_cull.cpp; used by mesh_part_cull.comp and static_cluster_cull.comp).
//
// The pyramid holds, per texel, the MAX (farthest from the sun) of the depths the shadow map
// stored there last time it was drawn - standard depth of the sun's orthographic box (0 at the
// box's sun side, 1 at its far side, 1 where nothing was drawn). A caster all of whose shadow-map
// texels already hold something nearer the sun than the caster's nearest point adds nothing to
// the map: it is dropped. The reference game's rule: visible while zNear < zOcc + saturate(zNear * 0.003),
// here with both depths in metres along the sun.
//   lvp   last time's light view-projection (the pyramid's)
//   info  .xy pyramid level-0 size, .z mip count, .w the box's depth range (m)
// A box partly off last time's map, or reaching in front of its near plane, counts as visible.
bool shadow_box_hidden(sampler2DArray pyr, vec3 lo, vec3 hi, mat4 lvp, vec4 info) {
    vec2 rlo = vec2(1e9), rhi = vec2(-1e9);
    float zmin = 1e9;
    for (int i = 0; i < 8; ++i) {
        vec3 p = vec3((i & 1) != 0 ? hi.x : lo.x, (i & 2) != 0 ? hi.y : lo.y, (i & 4) != 0 ? hi.z : lo.z);
        vec4 c = lvp * vec4(p, 1.0);                  // (orthographic: w = 1)
        vec3 n = c.xyz / c.w;
        vec2 uv = n.xy * 0.5 + 0.5;
        rlo = min(rlo, uv); rhi = max(rhi, uv);
        zmin = min(zmin, n.z);
    }
    if (rlo.x < 0.0 || rlo.y < 0.0 || rhi.x > 1.0 || rhi.y > 1.0 || zmin <= 0.0) return false;
    // The level where the rect spans at most 4 texels a side (at most 4 x 4 reads, all of them).
    vec2 ext = (rhi - rlo) * info.xy;
    int mip = int(clamp(ceil(log2(max(max(ext.x, ext.y), 1.0))) - 2.0, 0.0, info.z - 1.0));
    ivec2 a, b;
    for (;;) {
        ivec2 sz = textureSize(pyr, mip).xy;
        a = clamp(ivec2(floor(rlo * vec2(sz))), ivec2(0), sz - 1);
        b = clamp(ivec2(floor(rhi * vec2(sz))), ivec2(0), sz - 1);
        if ((b.x - a.x < 4 && b.y - a.y < 4) || mip >= int(info.z) - 1) break;
        ++mip;
    }
    float zocc = 0.0;
    for (int y = a.y; y <= b.y; ++y)
        for (int x = a.x; x <= b.x; ++x)
            zocc = max(zocc, texelFetch(pyr, ivec3(x, y, 0), mip).r);
    if (zocc >= 1.0) return false;                    // (somewhere under it nothing was drawn)
    float zn = zmin * info.w, zo = zocc * info.w;
    return !(zn < zo + clamp(zn * 0.003, 0.0, 1.0));
}
