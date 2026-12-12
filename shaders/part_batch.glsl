// part_batch.glsl - the batched mesh-part draws (vk_engine/mesh_part_cull.cpp; docs/ARCHITECTURE.md
// "Mesh parts on the GPU"). Included by cube.vert / cube.frag when built with VIBE_PART_BATCH
// (cube_batch.vert, cube_batch.frag, cube_gbuf_batch.frag; the includer enables
// GL_EXT_buffer_reference and GL_EXT_buffer_reference_uvec2 at its top).
//
// One vkCmdDrawIndexedIndirectCount draws every visible mesh part of a pass; each draw's
// firstInstance is the part's slot, and what the per-part draw pushed as constants is read from
// the slot's record instead. The rest of the shader keeps reading `pc.*` - here a global filled
// once at the top of main() by part_batch_load.

struct PartInst {                 // = PartCullState::PartInst (mesh_part_cull.h), 208 bytes
    mat4 model;
    mat4 prev_model;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
    vec4 lod_fade;                // .x the cross-fade between two levels, 0..1 (0: none) - part_lod_dither_drop
};

// LEVEL CROSS-FADE (mesh_part_cull.cpp, 2026-12-01): while a part changes its level of detail both
// levels are drawn for a few frames, each keeping the pixels the other drops (a screen-door dither,
// the same pattern in the depth pre-pass and the colour pass). The new level's draw has the plain
// slot; the old one's has kPartOldLevelBit set in its instance index.
const uint kPartOldLevelBit = 0x40000u;
const uint kPartSlotMask = 0x3FFFFu;
float g_part_lod_fade = 0.0;
bool part_lod_dither_drop(uint inst, vec2 frag) {
    if (g_part_lod_fade <= 0.0) return false;
    const float n = fract(52.9829189 * fract(dot(floor(frag), vec2(0.06711056, 0.00583715))));     // interleaved gradient noise
    return (inst & kPartOldLevelBit) != 0u ? n < g_part_lod_fade : n >= g_part_lod_fade;
}
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer PartInstBuf { PartInst d[]; };

layout(push_constant) uniform PartBatchPC {
    mat4  vp;                     // this pass's view-projection
    mat4  prev_vp;                // last frame's (motion vectors)
    uvec4 inst_addr;              // .xy the records' device address
    vec4  cam;                    // .xyz the eye, .w 1: a part with a place of its own is drawn relative to it (state/rel_view.h)
    vec4  prev_cam;               // last frame's (.w 0: none - the absolute way)
    vec4  proj3;                  // the projection's last column: with vp's first three, projection x the view's rotation
} pcb;

struct PartPC {                   // the same fields as the per-part push constants
    mat4 mvp;
    mat4 model;
    mat4 prev_mvp;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
};
PartPC pc;

void part_batch_load(uint slot) {
    PartInst I = PartInstBuf(pcb.inst_addr.xy).d[slot & kPartSlotMask];
    g_part_lod_fade = I.lod_fade.x;
    pc.model = I.model;
    // (vp x identity is exact: the "model = identity" path of cube.vert keeps its precision)
    pc.mvp = pcb.vp * I.model;
    pc.prev_mvp = pcb.prev_vp * I.prev_model;
    // (2026-12-12: a part with a place of its own - a bus, a car - relative to the eye. "vp x model" lets the eye's and the
    //  part's kilometres cancel in floats: up to a millimetre off, another way every frame while it moves - from inside the
    //  moving bus its seats trembled a pixel against the screen. The static world's parts, model = identity, stay exact.)
    if (pcb.cam.w > 0.5 && I.model[3].xyz != vec3(0.0)) {
        mat4 m = I.model;
        m[3].xyz -= pcb.cam.xyz;
        pc.mvp = mat4(pcb.vp[0], pcb.vp[1], pcb.vp[2], pcb.proj3) * m;
        if (pcb.prev_cam.w > 0.5) {
            mat4 pm = I.prev_model;
            pm[3].xyz -= pcb.prev_cam.xyz;
            pc.prev_mvp = mat4(pcb.prev_vp[0], pcb.prev_vp[1], pcb.prev_vp[2], pcb.proj3) * pm;
        }
    }
    pc.color = I.color;
    pc.emissive = I.emissive;
    pc.tex_params = I.tex_params;
    pc.grass_params = I.grass_params;
}
