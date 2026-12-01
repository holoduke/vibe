#version 460
// The sea's life in the depth pre-pass (vk_engine/plant_gpu.cpp draw_sea_life_depth): scatter.vert
// places it exactly as the colour pass does; here only what it culled is dropped. No colour.
layout(location = 4) in float vCullKill;

void main() {
    if (vCullKill > 0.5) discard;
}
