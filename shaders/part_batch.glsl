// part_batch.glsl - the batched mesh-part draws (vk_engine/mesh_part_cull.cpp; docs/ARCHITECTURE.md
// "Mesh parts on the GPU"). Included by cube.vert / cube.frag when built with VIBE_PART_BATCH
// (cube_batch.vert, cube_batch.frag, cube_gbuf_batch.frag; the includer enables
// GL_EXT_buffer_reference and GL_EXT_buffer_reference_uvec2 at its top).
//
// One vkCmdDrawIndexedIndirectCount draws every visible mesh part of a pass; each draw's
// firstInstance is the part's slot, and what the per-part draw pushed as constants is read from
// the slot's record instead. The rest of the shader keeps reading `pc.*` - here a global filled
// once at the top of main() by part_batch_load.

struct PartInst {                 // = PartCullState::PartInst (mesh_part_cull.h), 192 bytes
    mat4 model;
    mat4 prev_model;
    vec4 color;
    vec4 emissive;
    vec4 tex_params;
    vec4 grass_params;
};
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer PartInstBuf { PartInst d[]; };

layout(push_constant) uniform PartBatchPC {
    mat4  vp;                     // this pass's view-projection
    mat4  prev_vp;                // last frame's (motion vectors)
    uvec4 inst_addr;              // .xy the records' device address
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
    PartInst I = PartInstBuf(pcb.inst_addr.xy).d[slot];
    pc.model = I.model;
    // (vp x identity is exact: the "model = identity" path of cube.vert keeps its precision)
    pc.mvp = pcb.vp * I.model;
    pc.prev_mvp = pcb.prev_vp * I.prev_model;
    pc.color = I.color;
    pc.emissive = I.emissive;
    pc.tex_params = I.tex_params;
    pc.grass_params = I.grass_params;
}
