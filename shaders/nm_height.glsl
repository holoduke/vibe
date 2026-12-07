#ifndef NM_HEIGHT_GLSL
#define NM_HEIGHT_GLSL
// THE HEIGHT OF A NORMAL-MAPPED SURFACE (2026-12-05; C++ vk_engine/nheight.h - the rule is there).
//
// The surfaces made at start-up keep their height in a grey texture of their own (BC4) beside the normal
// map (BC5), no longer in the normal map's alpha (four channels kept RGBA8). u_nheight[slot] is that
// texture, or a white texel for a slot whose height (if any) is still the alpha. The height is the smaller
// of the two: a split slot's normal map has alpha 1, an unsplit slot's height texel is 1 - so every slot
// reads right without the shader knowing which is which.
//
// Every read of a height out of u_normal[...].a that can meet one of those slots goes through these.
// (55 = cube.frag kTextureCount - keep the same.)
layout(set = 0, binding = 74) uniform sampler2D u_nheight[55];

float nm_height(int slot, float alpha, vec2 uv) { return min(alpha, texture(u_nheight[slot], uv).r); }
float nm_height_lod(int slot, float alpha, vec2 uv, float lod) { return min(alpha, textureLod(u_nheight[slot], uv, lod).r); }
float nm_height_grad(int slot, float alpha, vec2 uv, vec2 dx, vec2 dy) { return min(alpha, textureGrad(u_nheight[slot], uv, dx, dy).r); }

#endif
