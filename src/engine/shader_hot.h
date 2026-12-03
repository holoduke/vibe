#pragma once
// SHADER HOT RELOAD (docs/ARCHITECTURE.md "Build speed"): edit a shader while the game runs and see it
// without a build and without a restart.
//
//   VIBE_HOT=1          the game watches the shader SOURCES (the folder the build compiled them from).
//                       A changed file - a .glsl header counts for every shader that includes it - is
//                       compiled again by glslc with exactly the command line of the build (written by
//                       CMake to <shaders>/hot_manifest.txt), the pipelines made from it are built again
//                       in the background and taken into use when they are ready.
//   An error            (glslc's, or the pipeline's): the old pipeline stays, the message goes to the log
//                       (`[hot] ...`) and on the screen until the next good compile.
//
// Off unless asked for: several sessions edit shaders in this tree, and a game somebody is playing
// must not take over a half-written edit. `build/trshot/run.sh <name> <frames> VIBE_HOT=1` turns it on
// for a test run.
//
// How it reaches every pipeline without each owner knowing: vk_engine/internal.h maps
// vkCmdBindPipeline / vkDestroyPipeline / vkCreateComputePipelines to the hooks below (the engine's
// files all include it), and vkpipe::build_graphics_pipeline tells note_graphics what it made. A rebuilt
// pipeline is an ALIAS of the one its owner holds: the owner's handle stays what it was, the bind
// hook swaps it. Nothing of this runs unless VIBE_HOT is set (one relaxed atomic read per bind).
//
// What it cannot do: a shader edit that changes what the C++ must supply (a new binding, another
// push-constant block, another vertex layout) needs the C++ change and a restart, as before.

#include <vulkan/vulkan.h>

#include <string>

namespace vibe::vkpipe { struct GraphicsPipelineConfig; }

namespace vibe::hot {

bool enabled();
void start(VkDevice device);          // after the device exists (no-op unless enabled)
void quiesce();                       // shutdown begins: the watcher stops, a running rebuild is finished
void stop(VkDevice device);           // the device is idle and about to go: what was rebuilt is destroyed

// What vkpipe::build_graphics_pipeline made, and from which shader files (names without folder and ".spv").
void note_graphics(VkPipeline p, const vkpipe::GraphicsPipelineConfig& cfg, const std::string names[4]);

// The hooks (vk_engine/internal.h).
VkResult create_compute_pipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                  const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* alloc,
                                  VkPipeline* out);
void cmd_bind_pipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline);
void destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* alloc);

// The message on the screen (ImGui's foreground list; call inside a frame). Draws nothing when there is none.
void draw_notice();
// For tests and logs: how many pipelines were swapped in so far, how many compiles failed.
int  swaps();
int  failures();

// A file's write time as a number (0: no such file) - also used by the settings file's watch.
uint64_t file_stamp(const std::string& path);

} // namespace vibe::hot
