cmake_minimum_required(VERSION 3.24)
project(vibe CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- How the game is compiled (docs/ARCHITECTURE.md "Build setup"; the configs are in CMakePresets.json) ---
#   dev  (the default; `build/`, what build.ps1 and build/trshot/bld.sh make): every optimisation of
#        one translation unit, no whole-program pass - a changed .cpp is compiled and linked in seconds.
#   ship (-DVIBE_SHIP=ON; `build_ship/`, what a release is made from): the same, plus whole-program
#        optimisation (/GL + /LTCG) and, with VIBE_PGO, profile-guided optimisation (tools/perf/pgo.sh).
option(VIBE_SHIP "A build for players: whole-program optimisation (slow to link)" OFF)
set(VIBE_PGO "off" CACHE STRING "Ship builds: off | instrument (records a profile while it runs) | use (optimises by that profile)")
set_property(CACHE VIBE_PGO PROPERTY STRINGS off instrument use)
option(VIBE_PCH "Precompiled headers for the engine and the tests" ON)

if(MSVC)
    # /Zc:inline  an inline function nobody calls leaves nothing in the object file (smaller objects, faster link)
    add_compile_options(/W4 /permissive- /Zc:preprocessor /Zc:inline)
    # Debug information in every configuration, so the StackWalk-based crash dumper names file:line.
    # /Z7 (in the object file) instead of /Zi (one .pdb the compilers queue up for): parallel
    # compiles do not wait for each other and a precompiled header needs no shared .pdb.
    add_compile_options(/Z7)
    add_link_options(/DEBUG /INCREMENTAL:NO)

    #   /O2        (CMake's Release default) speed: includes /Oi (intrinsics) /Ot /Gy /GF
    #   /Ob3       more inlining than /O2's /Ob2
    #   /Gy /Gw    each function / each global its own section, so /OPT:REF,ICF can drop and fold them
    #   /arch:AVX2 AVX2 + FMA + BMI: the baseline of every CPU that can sit next to a ray-tracing GPU
    #              (src/cpu_check.cpp says so in words on an older CPU instead of an illegal-instruction crash)
    # Left out on purpose:
    #   /fp:fast   bisected to a sky-coloured wash over the picture on the owner's GPU (a per-frame
    #              uniform went wrong), and the server module must give the same numbers on every machine
    #   /Qpar      (was on until 2026-12-03) loops handed to a hidden thread pool that competes with jobs.h
    #   /GS-       the stack cookies stay: the game parses packets from the network; the cost is in the noise
    #   /guard:cf  off (the default): indirect calls are not checked - it costs 1-2 % in call-heavy code
    add_compile_options(
        $<$<CONFIG:Release>:/Ob3>
        $<$<CONFIG:Release>:/Gy>
        $<$<CONFIG:Release>:/Gw>
        $<$<CONFIG:Release>:/arch:AVX2>
    )
    # /DEBUG turns OPT:REF/ICF off by default; re-enable both so unused
    # functions + identical COMDATs get folded out.
    add_link_options(
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
    if(VIBE_SHIP)
        add_compile_options($<$<CONFIG:Release>:/GL>)
        add_link_options($<$<CONFIG:Release>:/LTCG>)     # (the profile switches of VIBE_PGO: on the game's exe alone, at the end of this file)
        # (static libraries of /GL objects)
        set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "${CMAKE_STATIC_LINKER_FLAGS_RELEASE} /LTCG")
    endif()
    message(STATUS "Vibe build: ${CMAKE_BUILD_TYPE}, ship=${VIBE_SHIP}, pgo=${VIBE_PGO}, pch=${VIBE_PCH}")
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    # -ffast-math symmetrically dropped (matches MSVC /fp:fast removal).
    add_compile_options(
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-flto>
    )
    # AVX2 baseline only on x86_64 — Apple Silicon (arm64) doesn't have it.
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64")
        add_compile_options($<$<CONFIG:Release>:-march=x86-64-v3>)
    endif()
    add_link_options($<$<CONFIG:Release>:-flto>)
endif()

find_package(Vulkan REQUIRED COMPONENTS glslc)

include(FetchContent)
set(FETCHCONTENT_QUIET FALSE)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.5.1
    GIT_SHALLOW TRUE)

FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.3
    GIT_SHALLOW TRUE)

FetchContent_Declare(vk_bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG v1.4.363
    GIT_SHALLOW TRUE)

FetchContent_Declare(vma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG v3.5.0
    GIT_SHALLOW TRUE)

FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.16.1
    GIT_SHALLOW TRUE)

# Jolt Physics — used for non-player rigid bodies (the player is custom Quake-style).
set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC OFF CACHE BOOL "" FORCE)
set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
# What a game ships of the physics library: no debug renderer, no profiler hooks in every scope, no
# floating-point traps, no serialisation classes (none of them is used by the game; they were on because
# the library only drops them in its own "Distribution" configuration), and its warnings are not errors.
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
# Skip Jolt's install/export plumbing — it tries to write JoltConfig-$config.cmake
# with a literal $config when its export() runs from inside FetchContent, which
# trips a "$<CONFIG:$Config>" generator-expression error during Generate.
set(ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG v5.7.0
    SOURCE_SUBDIR Build
    GIT_SHALLOW TRUE)

FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.93.0
    GIT_SHALLOW TRUE)

# (2.9.x on purpose: 3.x is a rewrite with a C API - tiny_gltf.h and the bundled stb_image.h
# moved to its attic/ - and would mean rewriting gltf_loader.cpp.)
# tinygltf — header-only glTF 2.0 loader. Used to load the optional viewmodel
# asset (drop a .glb at assets/gun.glb to activate). Opted out of its loader
# for stb_image_write / json header generation; we only need the parser.
set(TINYGLTF_HEADER_ONLY ON CACHE BOOL "" FORCE)
set(TINYGLTF_INSTALL OFF CACHE BOOL "" FORCE)
set(TINYGLTF_BUILD_LOADER_EXAMPLE OFF CACHE BOOL "" FORCE)
set(TINYGLTF_BUILD_GL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(TINYGLTF_BUILD_VALIDATOR_EXAMPLE OFF CACHE BOOL "" FORCE)
set(TINYGLTF_BUILD_BUILDER_EXAMPLE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(tinygltf
    GIT_REPOSITORY https://github.com/syoyo/tinygltf.git
    GIT_TAG v2.9.7
    GIT_SHALLOW TRUE)

# tinyexr — OpenEXR loader. Used to load the HDR equirect skybox (.exr) so
# the sun pixel keeps its real radiance and blooms naturally instead of
# being a clamped LDR disc + procedural overlay. tinyexr ships its own CMake
# target that bundles miniz — we link it directly rather than re-instantiate
# TINYEXR_IMPLEMENTATION ourselves (which would also need miniz on our include
# path).
set(TINYEXR_BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
FetchContent_Declare(tinyexr
    GIT_REPOSITORY https://github.com/syoyo/tinyexr.git
    GIT_TAG v3.4.0
    GIT_SHALLOW TRUE)

# miniaudio — single-header audio engine (MIT-0). Built-in 3D spatial
# sources with WAV/MP3/FLAC decoding; Vorbis comes via the bundled
# stb_vorbis. We pull just the source tree and wire a header-only
# INTERFACE target ourselves; the implementation goes in vma_impl.cpp's
# sibling (audio.cpp) so MINIAUDIO_IMPLEMENTATION lives in exactly one TU.
FetchContent_Declare(miniaudio
    GIT_REPOSITORY https://github.com/mackron/miniaudio.git
    GIT_TAG 0.11.26
    GIT_SHALLOW TRUE)

# FastNoiseLite — single-header noise (MIT). Used by the procedural
# terrain generator (src/engine/terrain.cpp).
FetchContent_Declare(fastnoiselite
    GIT_REPOSITORY https://github.com/Auburn/FastNoiseLite.git
    GIT_TAG v1.1.1
    GIT_SHALLOW TRUE)

# ENet - reliable UDP for games (MIT). LAN multiplayer transport (src/engine/net).
FetchContent_Declare(enet
    GIT_REPOSITORY https://github.com/lsalzman/enet.git
    GIT_TAG v1.3.18
    GIT_SHALLOW TRUE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# meshoptimizer - index / vertex order for the GPU, simplification, meshlets (MIT).
# Used by src/engine/mesh_opt.h; the base for cluster LOD work.
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG v1.3
    GIT_SHALLOW TRUE)

# ozz-animation - skeletons, compressed clips, sampling, blending, local-to-model, IK jobs (MIT).
# The character animation library (src/anim) is built on it; it is hidden behind
# anim::IAnimationRuntime. Only the runtime and the offline builders are built.
set(ozz_build_tools OFF CACHE BOOL "" FORCE)
set(ozz_build_fbx OFF CACHE BOOL "" FORCE)
set(ozz_build_gltf OFF CACHE BOOL "" FORCE)
set(ozz_build_data OFF CACHE BOOL "" FORCE)
set(ozz_build_samples OFF CACHE BOOL "" FORCE)
set(ozz_build_howtos OFF CACHE BOOL "" FORCE)
set(ozz_build_tests OFF CACHE BOOL "" FORCE)
set(ozz_build_simd_ref OFF CACHE BOOL "" FORCE)
set(ozz_build_postfix OFF CACHE BOOL "" FORCE)
set(ozz_build_msvc_rt_dll ON CACHE BOOL "" FORCE)
FetchContent_Declare(ozz
    GIT_REPOSITORY https://github.com/guillaumeblanc/ozz-animation.git
    GIT_TAG 0.17.0
    GIT_SHALLOW TRUE)

FetchContent_MakeAvailable(glfw glm vk_bootstrap vma Catch2 JoltPhysics imgui tinygltf tinyexr miniaudio fastnoiselite enet meshoptimizer ozz)
# Jolt is built with warnings as errors; at link-time code generation its vehicle sources warn
# that a __forceinline operator delete was not inlined (C4714) - harmless, but it failed the link.
if(MSVC AND TARGET Jolt)
    target_compile_options(Jolt PRIVATE /wd4714)
endif()

# AMD FidelityFX-FSR2 — vendored as a git submodule under
# external/FidelityFX-FSR2 (MIT license; LICENSE.txt preserved). Use as-is
# via the SDK's public API; no port, no clean-room reimplementation.
#
# Phase 2 (build wiring):
#   - DX12 backend disabled; we only need Vulkan.
#   - FSR2's CMakeLists hard-FATAL_ERRORs unless CMAKE_GENERATOR_PLATFORM
#     or CMAKE_EXE_LINKER_FLAGS picks x64/Win32 — set the linker-flag
#     hint temporarily to satisfy that check under Ninja, then restore.
#   - EXCLUDE_FROM_ALL so we only build it when something links to it.
#   - Auto-shader-compilation calls FidelityFX_SC.exe (bundled at
#     external/FidelityFX-FSR2/tools/sc/), which then invokes the
#     glslangValidator next to it — both are in the submodule, no
#     external DXC dependency required for the Vulkan path.
if(EXISTS "${CMAKE_SOURCE_DIR}/external/FidelityFX-FSR2/src/ffx-fsr2-api/CMakeLists.txt")
    set(FFX_FSR2_API_DX12 OFF CACHE BOOL "" FORCE)
    set(FFX_FSR2_API_VK   ON  CACHE BOOL "" FORCE)
    set(FSR2_BUILD_AS_DLL OFF CACHE BOOL "" FORCE)

    # Satisfy FSR2's platform check (FATAL_ERROR on non-x64) — we use
    # Ninja so CMAKE_GENERATOR_PLATFORM is unset; spoof via linker flag.
    set(_vibe_orig_exe_linker_flags "${CMAKE_EXE_LINKER_FLAGS}")
    if(NOT CMAKE_GENERATOR_PLATFORM)
        set(CMAKE_EXE_LINKER_FLAGS "/machine:x64")
    endif()

    add_subdirectory(external/FidelityFX-FSR2/src/ffx-fsr2-api EXCLUDE_FROM_ALL)

    # Restore — the FSR2 CMake only reads CMAKE_EXE_LINKER_FLAGS at
    # configure-time inside its top-level if() block.
    set(CMAKE_EXE_LINKER_FLAGS "${_vibe_orig_exe_linker_flags}")
else()
    message(STATUS "FidelityFX-FSR2 submodule not present — run "
                   "`git submodule update --init --recursive` to enable.")
endif()

# AMD FSR SDK (FSR 3.1 / FSR 4 upscaling + frame generation) - a submodule at
# external/FidelityFX-SDK, checked out at v2.4.0 (MIT). It ships signed DLLs
# behind a C ABI (Kits/FidelityFX/signedbin): fsr3.cpp loads
# amd_fidelityfx_loader_vk.dll at run time, and that one picks
# amd_fidelityfx_upscaler_vk.dll / amd_fidelityfx_framegeneration_vk.dll.
# We only take the headers and copy the DLLs next to the exe.
# (Until 2026-11-24: v1.1.4, one amd_fidelityfx_vk.dll in PrebuiltSignedDLL/.)
set(FFX_SDK_ROOT "${CMAKE_SOURCE_DIR}/external/FidelityFX-SDK")
set(FFX_SDK_KIT "${FFX_SDK_ROOT}/Kits/FidelityFX")
set(FFX_SDK_DLLS amd_fidelityfx_loader_vk.dll amd_fidelityfx_upscaler_vk.dll amd_fidelityfx_framegeneration_vk.dll)
if(EXISTS "${FFX_SDK_KIT}/signedbin/amd_fidelityfx_loader_vk.dll")
    add_library(ffx_sdk_vk INTERFACE)
    target_include_directories(ffx_sdk_vk INTERFACE
        "${FFX_SDK_KIT}/api/include"
        "${FFX_SDK_KIT}/upscalers/include"
        "${FFX_SDK_KIT}/framegeneration/include")
    message(STATUS "AMD FSR SDK 2.4.0 signed VK DLLs + headers found")
else()
    message(STATUS "FidelityFX SDK not present at external/FidelityFX-SDK — "
                   "FSR3 disabled. Run `git submodule update --init --recursive` "
                   "and check out v2.4.0 in the submodule.")
endif()

# tinyexr enables -Weverything -Werror; clang on Apple Silicon flags
# /usr/local/include via -Wpoison-system-directories. Disable warnings for it.
if(TARGET tinyexr)
    target_compile_options(tinyexr PRIVATE -w)
endif()
if(TARGET miniz)
    target_compile_options(miniz PRIVATE -w)
endif()

# Dear ImGui ships without CMakeLists; build our own target from its sources.
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC Vulkan::Vulkan glfw)

# vibe_core: pure logic with no Vulkan/GLFW deps. Tests link this directly.
add_library(vibe_core STATIC
    src/engine/world_places.cpp
    src/npc/npc.cpp
    src/npc/commute.cpp
    src/npc/road_graph.cpp
    src/npc/medic.cpp
    src/npc/quarry.cpp
    src/npc/vehicle_space.cpp
    src/npc/traffic_centre.cpp
    src/npc/security.cpp
    src/npc/manoeuvre.cpp
    src/npc/taxi.cpp
    src/engine/car_damage.cpp
    src/engine/car_deform.cpp
    src/engine/cage_car.cpp
    src/engine/car_entry.cpp
    src/engine/flight_model.cpp
    src/engine/site_store.cpp
    src/engine/globe.cpp
    src/engine/sector.cpp
    src/engine/region_tile.cpp
    src/game/physics.cpp
    src/game/collision.cpp
    src/game/tri_collision.cpp
    src/game/level.cpp
    src/game/player.cpp
    src/game/mesh_pack.cpp
    src/engine/tex_pack.cpp
    src/engine/tex_stream.cpp
    tools/third_party/bc7enc/bc7enc.cpp
    tools/third_party/bc7enc/bc7decomp.cpp
    src/engine/seg_pack.cpp
    src/engine/frustum.cpp
    src/engine/gpu_particles.cpp
)
target_include_directories(vibe_core PUBLIC src)
target_compile_definitions(vibe_core PRIVATE VIBE_ASSET_ROOT="${CMAKE_SOURCE_DIR}")      # (a last place to look for a level's file: tests and tools run from the build folder)
target_include_directories(vibe_core PUBLIC tools/third_party/bc7enc)   # (BC7 encoder: engine/tex_cache.cpp, vibe_texpack)
target_link_libraries(vibe_core PUBLIC glm::glm meshoptimizer)

# vibe_server_core: THE SERVER MODULE (src/server): the world's simulation and its replication. It links
# vibe_core alone - nothing of the engine. The game links it; so does `vibe_server`, a world with no window.
add_library(vibe_server_core STATIC
    src/server/replication.cpp
    src/server/views.cpp
    src/server/server.cpp
    src/server/level.cpp
)
target_link_libraries(vibe_server_core PUBLIC vibe_core)
# The server module without a game round it (tools/server/server_main.cpp): no window, no Vulkan, no socket.
add_executable(vibe_server tools/server/server_main.cpp)
target_link_libraries(vibe_server PRIVATE vibe_server_core)
target_compile_definitions(vibe_core PUBLIC
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL
    GLM_FORCE_INLINE             # aggressive inline for hot paths
    # GLM_FORCE_INTRINSICS intentionally NOT defined — it routes vec
    # construction through SIMD intrinsics that MSVC can't evaluate at
    # constexpr (breaks `static constexpr glm::vec3` in player.h etc.).
    # The scalar path with /arch:AVX2 + /fp:fast gets auto-vectorised
    # by the compiler anyway.
)

# vibe_anim: character animation (skeleton + clip runtime on ozz, motion matching, layers, IK).
# No Vulkan, no engine headers; tests and the cook tool link it directly.
add_library(vibe_anim STATIC
    src/anim/types.cpp
    src/anim/skeleton_def.cpp
    src/anim/asset.cpp
    src/anim/ozz_runtime.cpp
    src/anim/motion_db.cpp
    src/anim/trajectory.cpp
    src/anim/motion_matcher.cpp
    src/anim/inertializer.cpp
    src/anim/airborne.cpp
    src/anim/character_animator.cpp
    src/anim/life_layers.cpp
    src/anim/hold_layer.cpp
)
target_link_libraries(vibe_anim PUBLIC vibe_core PRIVATE ozz_animation ozz_base)

# Offline half: importers, retargeting, cooking (never linked into the game).
add_library(vibe_anim_offline STATIC
    src/anim/offline/bvh.cpp
    src/anim/offline/raw_clip.cpp
    src/anim/offline/retarget.cpp
    src/anim/offline/cook.cpp
    src/anim/offline/motion_build.cpp
)
target_link_libraries(vibe_anim_offline PUBLIC vibe_anim PRIVATE ozz_animation_offline ozz_animation ozz_base)

add_executable(vibe_animcook tools/anim/cook_main.cpp)
target_link_libraries(vibe_animcook PRIVATE vibe_anim_offline)

# What animation costs for 1 .. 1000 characters on this machine (docs/animation/performance.md).
add_executable(vibe_animbench tools/anim/bench_main.cpp)
target_link_libraries(vibe_animbench PRIVATE vibe_anim)

# Release packing (tools/release/stage.sh): textures to BC7 .vtex (src/engine/tex_pack.h, the
# encoder is tools/third_party/bc7enc, MIT), .mesh text to .pmesh (src/game/mesh_pack.h).
add_executable(vibe_texpack tools/texpack/texpack_main.cpp)   # (bc7enc comes with vibe_core)
target_include_directories(vibe_texpack PRIVATE tools/third_party/bc7enc ${tinygltf_SOURCE_DIR})
target_link_libraries(vibe_texpack PRIVATE vibe_core)
add_executable(vibe_meshpack tools/texpack/meshpack_main.cpp)
target_link_libraries(vibe_meshpack PRIVATE vibe_core)

# vibe_live_engine: an engine simulated while it is heard (src/engine/live_engine.h), for the
# car the player drives. It wraps an open-source engine simulator (MIT) that is NOT part of this
# repository: a checkout with its core built as static libraries (its vibe/build.bat) is looked
# for next to this one. Not found, or not a Release build (the libraries are Release): the class
# is a stub and every engine plays its recorded loops.
set(VIBE_ENGINE_SIM_DIR "${CMAKE_SOURCE_DIR}/../engine-sim" CACHE PATH "engine simulator checkout (optional)")
add_library(vibe_live_engine STATIC src/engine/live_engine.cpp)
target_include_directories(vibe_live_engine PRIVATE src)
if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Release" AND EXISTS "${VIBE_ENGINE_SIM_DIR}/vbuild/engine_sim_script.lib")
    set(_es "${VIBE_ENGINE_SIM_DIR}")
    target_compile_definitions(vibe_live_engine PRIVATE VIBE_LIVE_ENGINE ATG_ENGINE_SIM_PIRANHA_ENABLED NOMINMAX _USE_MATH_DEFINES)
    target_include_directories(vibe_live_engine PRIVATE ${_es} ${_es}/dependencies/submodules ${_es}/include
        ${_es}/dependencies/submodules/simple-2d-constraint-solver/include
        ${_es}/dependencies/submodules/piranha/include ${_es}/dependencies/submodules/piranha/dependencies/libraries/flex/include
        ${_es}/vbuild)
    set_target_properties(vibe_live_engine PROPERTIES CXX_STANDARD 17)
    target_link_libraries(vibe_live_engine PUBLIC ${_es}/vbuild/engine_sim_script.lib ${_es}/vbuild/engine_sim_core.lib
        ${_es}/vbuild/piranha.lib ${_es}/vbuild/scs.lib)
    message(STATUS "Live engines: simulator found at ${_es}")
else()
    message(STATUS "Live engines: simulator not found (engines play their loops)")
endif()

# vibe_engine: rendering, windowing, Vulkan. Depends on vibe_core.
add_library(vibe_engine STATIC
    src/engine/window.cpp
    src/engine/vk_initializers.cpp
    src/engine/vk_engine.cpp
    src/engine/vk_engine/game_loop.cpp
    src/engine/vk_engine/game_loop_test.cpp
    src/engine/vk_engine/private_state.cpp
    src/engine/vk_engine/terrain_patches.cpp
    src/engine/vk_engine/terrain_bake.cpp
    src/engine/vk_engine/ground_sun.cpp
    src/engine/vk_engine/ground_fx.cpp
    src/engine/vk_engine/regions.cpp
    src/engine/vk_engine/sites.cpp
    src/engine/vk_engine/highway_field.cpp
    src/engine/vk_engine/light_port.cpp
    src/engine/vk_engine/lights.cpp
    src/engine/vk_engine/highway_furniture.cpp
    src/engine/vk_engine/lane_edge.cpp
    src/engine/vk_engine/rock_formations.cpp
    src/engine/vk_engine/rock_formations_gpu.cpp
    src/engine/vk_engine/shop_goods.cpp
    src/engine/vk_engine/garden_world.cpp
    src/engine/vk_engine/airfield.cpp
    src/engine/vk_engine/rock_cliffs.cpp
    src/engine/vk_engine/rock_sandstone.cpp
    src/engine/vk_engine/scree_stream.cpp
    src/engine/vk_engine/rock_bake.cpp
    src/engine/vk_engine/river_stream.cpp
    src/engine/vk_engine/jeep.cpp
    src/engine/vk_engine/car_damage.cpp
    src/engine/vk_engine/car_shot.cpp
    src/engine/vk_engine/car_hits.cpp
    src/engine/vk_engine/car_lamps.cpp
    src/engine/vk_engine/car_entry.cpp
    src/engine/vk_engine/sound_env.cpp
    src/engine/vk_engine/gfx_quality.cpp
    src/engine/vk_engine/tex_stream_gpu.cpp
    src/engine/vk_engine/bridges.cpp
    src/engine/vk_engine/mem_log.cpp
    src/engine/vk_engine/frame.cpp
    src/engine/vk_engine/frame_upload.cpp
    src/engine/frame_pacer.cpp
    src/engine/vk_engine/rr_guides.cpp
    src/engine/vk_engine/loader_screen.cpp
    src/engine/vk_engine/loader_early.cpp
    src/engine/vk_engine/pipelines_setup.cpp
    src/engine/vk_engine/helpers.cpp
    src/engine/vk_engine/settings.cpp
    src/engine/vk_engine/descriptors.cpp
    src/engine/vk_engine/rt.cpp
    src/engine/vk_engine/castle_mesh.cpp
    src/engine/vk_engine/landmarks.cpp
    src/engine/vk_engine/fx.cpp
    src/engine/vk_engine/lens_fx.cpp
    src/engine/vk_engine/weather_shelter.cpp
    src/engine/vk_engine/glass.cpp
    src/engine/vk_engine/skin_blur.cpp
    src/engine/vk_engine/tps.cpp
    src/engine/vk_engine/vegetation.cpp
    src/engine/vk_engine/veg_impostor.cpp
    src/engine/vk_engine/clutter_shadow.cpp
    src/engine/vk_engine/aa.cpp
    src/engine/vk_engine/rocket.cpp
    src/engine/vk_engine/signals.cpp
    src/engine/vk_engine/gates.cpp
    src/engine/vk_engine/sharks.cpp
    src/engine/vk_engine/post.cpp
    src/engine/vk_engine/post_fx.cpp
    src/engine/vk_engine/atmosphere.cpp
    src/engine/vk_engine/radiance_cache.cpp
    src/engine/vk_engine/craters.cpp
    src/engine/vk_engine/security_world.cpp
    src/engine/vk_engine/taxi_world.cpp
    src/engine/vk_engine/blast_dirt.cpp
    src/engine/vk_engine/water_fx.cpp
    src/engine/vk_engine/environment.cpp
    src/engine/vk_engine/sun_horizon.cpp
    src/engine/vk_engine/veg_zones.cpp
    src/engine/vk_engine/veg_stream.cpp
    src/engine/vk_engine/wm_cache.cpp
    src/engine/vk_engine/grass_trail.cpp
    src/engine/vk_engine/wind_fluid.cpp
    src/engine/vk_engine/water_sim.cpp
    src/engine/vk_engine/water_solver.cpp
    src/engine/vk_engine/gpu_particles_gpu.cpp
    src/engine/vk_engine/car_smoke.cpp
    src/engine/vk_engine/smoke_volume.cpp
    src/engine/vk_engine/blood_fluid_gpu.cpp
    src/engine/vk_engine/water_spray.cpp
    src/engine/vk_engine/water_wet.cpp
    src/engine/vk_engine/water_grid.cpp
    src/engine/vk_engine/terrain_water_pass.cpp
    src/engine/vk_engine/ssdm.cpp
    src/engine/vk_engine/flashlight.cpp
    src/engine/vk_engine/player_body.cpp
    src/engine/vk_engine/ragdoll.cpp
    src/engine/vk_engine/body_rt.cpp
    src/engine/net/net.cpp
    src/engine/cluster_lod.cpp
    src/engine/mesh_lod.cpp
    src/engine/vk_engine/cluster_draw.cpp
    src/engine/vk_engine/mesh_part_cull.cpp
    src/engine/vk_engine/gpu_decals.cpp
    src/engine/vk_engine/prim_stats.cpp
    src/engine/vk_engine/part_impostor.cpp
    src/engine/vk_engine/objects.cpp
    src/engine/vk_engine/chr_occl.cpp
    src/engine/vk_engine/plant_gpu.cpp
    src/engine/vk_engine/multiplayer.cpp
    src/engine/vk_engine/net_audit.cpp
    src/engine/vk_engine/server_world.cpp
    src/engine/vk_engine/npc_world.cpp
    src/engine/vk_engine/medic_world.cpp
    src/engine/vk_engine/vehicle_space_world.cpp
    src/engine/vk_engine/quarry.cpp
    src/engine/vk_engine/station_detail.cpp
    src/engine/vk_engine/residential.cpp
    src/engine/vk_engine/npc_hits.cpp
    src/engine/vk_engine/ui_gamehud.cpp
    src/engine/cpu_prof.cpp
    src/engine/jobs.cpp
    src/engine/vk_engine/dlss.cpp
    src/engine/vk_engine/bloom.cpp
    src/engine/vk_engine/taa.cpp
    src/engine/vk_engine/fsr2.cpp
    src/engine/vk_engine/fsr3.cpp
    src/engine/vk_engine/restir.cpp
    src/engine/vk_engine/sun_shadow.cpp
    src/engine/vk_engine/combat.cpp
    src/engine/vk_engine/screenshot.cpp
    src/engine/vk_engine/setup.cpp
    src/engine/vk_engine/svgf.cpp
    src/engine/vk_engine/voxel.cpp
    src/engine/vk_engine/world.cpp
    src/engine/vk_engine/world_render.cpp
    src/engine/vk_engine/world_textures.cpp
    src/engine/vk_engine/terrain_edit.cpp
    src/engine/vk_engine/terrain_shadow_bake.cpp
    src/engine/vk_engine/terrain_textures.cpp
    src/engine/vk_engine/props.cpp
    src/engine/vk_engine/spacejets.cpp
    src/engine/vk_engine/pilot.cpp
    src/engine/vk_engine/deferred_lighting.cpp
    src/engine/voxel/voxel_world.cpp
    src/engine/vk_engine/ui_setup.cpp
    src/engine/vk_engine/ui_hud.cpp
    src/engine/vk_engine/ui_menu.cpp
    src/engine/vk_pipelines.cpp
    src/engine/shader_hot.cpp
    src/engine/mesh.cpp
    src/engine/gltf_loader.cpp
    src/engine/skybox.cpp
    src/engine/texture.cpp
    src/engine/tex_cache.cpp
    src/engine/physics_world.cpp
    src/engine/vma_impl.cpp
    src/engine/log.cpp
    src/engine/crash_handler.cpp
    src/engine/big_alloc_log.cpp
    src/engine/audio.cpp
    src/engine/world_sound.cpp
    src/engine/terrain.cpp
    src/engine/water_course.cpp
    src/engine/terrain_clod.cpp
    src/engine/grass.cpp
    src/engine/scatter.cpp
    src/engine/road.cpp
    src/engine/highway.cpp
    src/engine/eztree.cpp
    src/engine/garden.cpp
    src/engine/world_props.cpp
    src/engine/aa_vehicle.cpp
    src/engine/rocket_sim.cpp
)
target_include_directories(vibe_engine PUBLIC src)
target_include_directories(vibe_engine PRIVATE
    ${tinygltf_SOURCE_DIR}
    ${tinyexr_SOURCE_DIR}
    ${miniaudio_SOURCE_DIR}
    ${fastnoiselite_SOURCE_DIR}/Cpp)
target_link_libraries(vibe_engine PUBLIC
    vibe_core
    vibe_server_core
    vibe_live_engine
    vibe_anim
    Vulkan::Vulkan
    glfw
    vk-bootstrap::vk-bootstrap
    GPUOpen::VulkanMemoryAllocator
    Jolt
    imgui
    tinyexr
    enet
    meshoptimizer
    ws2_32
    winmm
    iphlpapi
)
target_include_directories(vibe_engine PRIVATE ${enet_SOURCE_DIR}/include)
target_include_directories(vibe_engine PRIVATE ${meshoptimizer_SOURCE_DIR}/demo)   # clusterlod.h

# FSR2 — link only if the submodule was processed above.
if(TARGET ffx_fsr2_api_x64)
    target_link_libraries(vibe_engine PUBLIC ffx_fsr2_api_x64)
    target_include_directories(vibe_engine PRIVATE
        ${CMAKE_SOURCE_DIR}/external/FidelityFX-FSR2/src/ffx-fsr2-api)
    target_compile_definitions(vibe_engine PUBLIC VIBE_HAVE_FSR2=1)
endif()
if(TARGET ffx_fsr2_api_vk_x64)
    target_link_libraries(vibe_engine PUBLIC ffx_fsr2_api_vk_x64)
endif()
if(TARGET ffx_sdk_vk)
    # Runtime LoadLibrary path — the SDK's headers hardcode FFX_API_ENTRY
    # as __declspec(dllexport), so static linkage to the import lib
    # produces NULL function pointers in the consumer. AMD's recommended
    # consumer integration is ffx_api_loader.h + GetProcAddress at
    # runtime. So we DON'T link the .lib here, only pull in the headers
    # and rely on the staged DLL alongside the exe.
    target_include_directories(vibe_engine PUBLIC
        $<TARGET_PROPERTY:ffx_sdk_vk,INTERFACE_INCLUDE_DIRECTORIES>)
    target_compile_definitions(vibe_engine PUBLIC VIBE_HAVE_FSR3=1)
    # Compile fsr3.cpp with /EHa so __try/__except can catch hardware
    # AVs (NULL function calls, bad ptr derefs) coming back from the
    # SDK DLL. /EHsc (the project default) only catches synchronous
    # C++ exceptions and would let the SDK's AVs kill the process
    # before our SEH handler can flip the fatal flag.
    set_source_files_properties(src/engine/vk_engine/fsr3.cpp
        PROPERTIES COMPILE_FLAGS "/EHa")
endif()
# NVIDIA Streamline (DLSS SR / DLAA) - downloaded by scripts/fetch_streamline.ps1
# into external/streamline (not committed: ~280 MB). Manual-hooking
# integration: we link sl.interposer.lib only for the sl* API; it comes
# AFTER vulkan-1.lib on the link line, so every vk* call still resolves
# to the regular Vulkan loader.
set(SL_ROOT "${CMAKE_SOURCE_DIR}/external/streamline")
if(WIN32 AND EXISTS "${SL_ROOT}/lib/x64/sl.interposer.lib")
    target_include_directories(vibe_engine PUBLIC "${SL_ROOT}/include")
    target_compile_definitions(vibe_engine PUBLIC VIBE_HAVE_STREAMLINE=1)
    # vulkan-1.lib again right before the interposer: libraries linked
    # after the first vulkan-1.lib (the FSR2 Vulkan backend) would otherwise
    # resolve vk* imports to sl.interposer.dll's stubs, which crash when
    # Streamline is not initialised (non-NVIDIA GPUs).
    # (CMake de-duplicates the same path, hence a renamed copy.)
    configure_file("${Vulkan_LIBRARY}" "${CMAKE_BINARY_DIR}/vulkan-1-before-sl.lib" COPYONLY)
    target_link_libraries(vibe_engine PUBLIC "${CMAKE_BINARY_DIR}/vulkan-1-before-sl.lib" "${SL_ROOT}/lib/x64/sl.interposer.lib")
    set(VIBE_HAVE_SL ON)
    message(STATUS "NVIDIA Streamline SDK found - DLSS available (fsr_backend = 2)")
else()
    message(STATUS "NVIDIA Streamline SDK not present (run scripts/fetch_streamline.ps1) - DLSS disabled")
endif()
if(WIN32)
    target_compile_definitions(vibe_engine PUBLIC VK_USE_PLATFORM_WIN32_KHR)
elseif(APPLE)
    target_compile_definitions(vibe_engine PUBLIC VK_USE_PLATFORM_METAL_EXT)
elseif(UNIX)
    target_compile_definitions(vibe_engine PUBLIC VK_USE_PLATFORM_XLIB_KHR)
endif()

add_executable(vibe src/main.cpp src/cpu_check.cpp)
# cpu_check.cpp runs before anything else and must itself run on any x64 CPU: no AVX2, no whole-program pass.
if(MSVC)
    set_source_files_properties(src/cpu_check.cpp PROPERTIES COMPILE_OPTIONS "/arch:SSE2;/GL-" SKIP_PRECOMPILE_HEADERS ON)
endif()
target_link_libraries(vibe PRIVATE vibe_engine)

# Stage the FSR3 DLL next to vibe.exe so it loads at process start.
# Must be on the exe target (not vibe_engine, which is a static lib —
# its POST_BUILD doesn't carry over to the exe's output dir).
if(TARGET ffx_sdk_vk)
    foreach(dll ${FFX_SDK_DLLS})
        add_custom_command(TARGET vibe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${FFX_SDK_KIT}/signedbin/${dll}" "$<TARGET_FILE_DIR:vibe>/${dll}"
            COMMENT "Staging ${dll} (AMD FSR SDK)")
    endforeach()
endif()
if(VIBE_HAVE_SL)
    foreach(dll sl.interposer.dll sl.common.dll sl.dlss.dll nvngx_dlss.dll sl.dlss_d.dll nvngx_dlssd.dll NvLowLatencyVk.dll
                sl.dlss_g.dll nvngx_dlssg.dll sl.reflex.dll sl.pcl.dll)
        add_custom_command(TARGET vibe POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SL_ROOT}/bin/x64/${dll}" "$<TARGET_FILE_DIR:vibe>/${dll}"
            COMMENT "Staging ${dll} (Streamline / DLSS)")
    endforeach()
endif()
target_compile_definitions(vibe_engine PRIVATE
    VIBE_SHADER_DIR="${CMAKE_BINARY_DIR}/shaders"
)

# --- Reversed depth (shaders/depth_conv.glsl; docs/ARCHITECTURE.md "Reversed depth") ---
# The scene's depth buffer with near = 1 and far = 0. One switch for the C++ (VIBE_REVZ: the projection,
# the depth tests, the clears, what the upscalers are told) and for every shader (-DVIBE_REVZ=1).
# ON since 2026-11-30 (checked by picture against the standard build: forest, station, roadside day and night,
# river, snow, glass, the aircraft; DLSS RR, FSR 2 and 3, no upscaler). -DVIBE_STANDARD_DEPTH=ON builds the old
# way round (a new option name: an existing build folder's cache then takes the new default).
option(VIBE_STANDARD_DEPTH "The scene's depth buffer the old way round: 0 (near) to 1 (far)" OFF)
set(VIBE_REVZ_DEF)
if(NOT VIBE_STANDARD_DEPTH)
    add_compile_definitions(VIBE_REVZ=1)
    set(VIBE_REVZ_DEF -DVIBE_REVZ=1)
endif()

# --- Shader compilation ---
file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/shaders/*.vert"
    "${CMAKE_SOURCE_DIR}/shaders/*.frag"
    "${CMAKE_SOURCE_DIR}/shaders/*.tesc"
    "${CMAKE_SOURCE_DIR}/shaders/*.tese"
    "${CMAKE_SOURCE_DIR}/shaders/*.comp")
# (grass_raymarch.frag picked up by the glob above)
# Shared GLSL headers (#include "xxx.glsl"): every shader depends on all of
# them so editing a header rebuilds its users.
file(GLOB SHADER_INCLUDES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/shaders/*.glsl")

set(SHADER_OUTPUT_DIR "${CMAKE_BINARY_DIR}/shaders")
file(MAKE_DIRECTORY ${SHADER_OUTPUT_DIR})

# How every shader is compiled (glslc = glslang + spirv-opt, from the Vulkan SDK):
#   --target-env=vulkan1.3  SPIR-V 1.6. The game asks for Vulkan 1.4 and runs on 1.3 too (setup.cpp), so the
#                           shaders stay valid for 1.3; `vulkan1.4` gives the same bytes (checked 2026-12-03).
#   -O                      spirv-opt's performance passes (inlining, dead code, scalar replacement, CSE ...).
#                           Not optional: without it the driver needs far more memory and time for the terrain.
#   -MD -MF <out>.d         the files a shader really includes, for Ninja: editing one .glsl rebuilds its
#                           users only (until 2026-12-03 every shader depended on every .glsl).
set(VIBE_GLSLC_FLAGS --target-env=vulkan1.3 -O ${VIBE_REVZ_DEF})

# (terrain_raymarch.frag and its builds: since the terrain was split into passes - hit, ground,
#  water; vk_engine/terrain_water_pass.cpp - each build is small enough for plain glslc -O again.
#  The spirv-opt route with --compact-ids that kept the one large shader under SPIR-V's id limit
#  is gone; the largest id bound is now ~0.93 M of the 4.19 M allowed, 2026-11-27.)
set(COMPILED_SHADERS)
foreach(SHADER ${SHADER_SOURCES})
    get_filename_component(SHADER_NAME ${SHADER} NAME)
    set(SPV_OUT "${SHADER_OUTPUT_DIR}/${SHADER_NAME}.spv")
    # (terrain_raymarch.frag.spv is the terrain's ground pass: no water shading - terrain_water_pass.frag below)
    set(_vibe_def)
    if(SHADER_NAME STREQUAL "terrain_raymarch.frag")
        set(_vibe_def -DVIBE_GROUND=1)
    endif()
    add_custom_command(
        OUTPUT ${SPV_OUT}
        # -O = SPIR-V optimisation (perf preset). Enables dead-code
        # elimination, common-subexpression elim, loop unrolling.
        # Equivalent to running spirv-opt -O on the output.
        COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${SPV_OUT}.d ${_vibe_def} ${SHADER} -o ${SPV_OUT}
        DEPENDS ${SHADER}
        COMMENT "Compiling shader ${SHADER_NAME}"
        DEPFILE ${SPV_OUT}.d
        VERBATIM)
    list(APPEND COMPILED_SHADERS ${SPV_OUT})
endforeach()

# G-buffer-only variant of cube.frag: all forward lighting (RT shadows,
# path-traced GI, AO, fog) compiled out. Used for brushes / props / mesh
# terrain whenever the deferred lighting pass owns their shading — lower
# register pressure, no side-effect stores, far cheaper per fragment.
set(CUBE_GBUF_SPV "${SHADER_OUTPUT_DIR}/cube_gbuf.frag.spv")
add_custom_command(
    OUTPUT ${CUBE_GBUF_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${CUBE_GBUF_SPV}.d
            -DVIBE_GBUFFER_ONLY=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/cube.frag -o ${CUBE_GBUF_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/cube.frag
    COMMENT "Compiling shader cube_gbuf.frag (G-buffer-only variant)"
        DEPFILE ${CUBE_GBUF_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${CUBE_GBUF_SPV})

# Terrain-only G-buffer variant of cube.frag: is_terrain is a compile-time
# constant, so the brush / prop / castle-mesh paths are compiled out of the
# mesh-terrain pipeline (lower register pressure on the biggest raster pass).
set(CUBE_GBUF_TERRAIN_SPV "${SHADER_OUTPUT_DIR}/cube_gbuf_terrain.frag.spv")
add_custom_command(
    OUTPUT ${CUBE_GBUF_TERRAIN_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${CUBE_GBUF_TERRAIN_SPV}.d
            -DVIBE_GBUFFER_ONLY=1 -DVIBE_TERRAIN_ONLY=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/cube.frag -o ${CUBE_GBUF_TERRAIN_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/cube.frag
    COMMENT "Compiling shader cube_gbuf_terrain.frag (terrain-only G-buffer variant)"
        DEPFILE ${CUBE_GBUF_TERRAIN_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${CUBE_GBUF_TERRAIN_SPV})

# The batched mesh-part draws (vk_engine/mesh_part_cull.cpp, shaders/part_batch.glsl): cube.vert and
# cube.frag reading each part's constants from a record by gl_InstanceIndex instead of push constants.
foreach(_pb "cube_batch.vert|cube.vert|vert|" "cube_batch.frag|cube.frag|frag|" "cube_gbuf_batch.frag|cube.frag|frag|-DVIBE_GBUFFER_ONLY=1" "cube_depth_batch.frag|cube_depth.frag|frag|")
    string(REPLACE "|" ";" _pbl "${_pb}")
    list(GET _pbl 0 _pb_out)
    list(GET _pbl 1 _pb_src)
    list(GET _pbl 2 _pb_stage)
    list(LENGTH _pbl _pb_n)
    set(_pb_def)
    if(_pb_n GREATER 3)
        list(GET _pbl 3 _pb_def)
    endif()
    add_custom_command(
        OUTPUT ${SHADER_OUTPUT_DIR}/${_pb_out}.spv
        COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${SHADER_OUTPUT_DIR}/${_pb_out}.spv.d
                -DVIBE_PART_BATCH=1 ${_pb_def} -fshader-stage=${_pb_stage}
                ${CMAKE_SOURCE_DIR}/shaders/${_pb_src} -o ${SHADER_OUTPUT_DIR}/${_pb_out}.spv
        DEPENDS ${CMAKE_SOURCE_DIR}/shaders/${_pb_src}
        COMMENT "Compiling shader ${_pb_out} (batched mesh parts)"
        DEPFILE ${SHADER_OUTPUT_DIR}/${_pb_out}.spv.d
        VERBATIM)
    list(APPEND COMPILED_SHADERS ${SHADER_OUTPUT_DIR}/${_pb_out}.spv)
endforeach()

# Deferred lighting that reads a hit triangle's corners (VK_KHR_ray_tracing_position_fetch): the
# true normal at a bounce / reflection hit (light_port.cpp). Bound when the GPU has it.
set(DEFERRED_PF_SPV "${SHADER_OUTPUT_DIR}/deferred_lighting_pf.frag.spv")
add_custom_command(
    OUTPUT ${DEFERRED_PF_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${DEFERRED_PF_SPV}.d
            -DVIBE_LP_POSFETCH=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/deferred_lighting.frag -o ${DEFERRED_PF_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/deferred_lighting.frag
    COMMENT "Compiling shader deferred_lighting_pf.frag (position-fetch variant)"
        DEPFILE ${DEFERRED_PF_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${DEFERRED_PF_SPV})

# Sun-shaft variant of compose.frag: the light shafts through silhouettes are
# added to the render-resolution scene colour BEFORE the upscaler, so their
# edges are resolved over time with everything else (after the upscaler they
# followed the jittered low-resolution depth: shaking, blocky outlines).
set(SUN_SHAFTS_SPV "${SHADER_OUTPUT_DIR}/sun_shafts.frag.spv")
add_custom_command(
    OUTPUT ${SUN_SHAFTS_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${SUN_SHAFTS_SPV}.d
            -DSUN_SHAFTS=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/compose.frag -o ${SUN_SHAFTS_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/compose.frag
    COMMENT "Compiling shader sun_shafts.frag (compose sun-shaft variant)"
        DEPFILE ${SUN_SHAFTS_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${SUN_SHAFTS_SPV})

# Clouds in front of the land (camera inside or above the cloud layer), also
# before the upscaler: the same clouds, as sharp and steady as against the sky.
set(CLOUDS_OVER_SPV "${SHADER_OUTPUT_DIR}/clouds_over.frag.spv")
add_custom_command(
    OUTPUT ${CLOUDS_OVER_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${CLOUDS_OVER_SPV}.d
            -DCLOUDS_OVER=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/compose.frag -o ${CLOUDS_OVER_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/compose.frag
    COMMENT "Compiling shader clouds_over.frag (compose clouds-over-land variant)"
        DEPFILE ${CLOUDS_OVER_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${CLOUDS_OVER_SPV})

# The sights' lenses drawn after the upscaler, at the output's resolution (glass.cpp
# glass_draw_lenses_hr): glass.frag with the upscaled picture's copy in set 1.
set(GLASS_LENS_HR_SPV "${SHADER_OUTPUT_DIR}/glass_lens_hr.frag.spv")
add_custom_command(
    OUTPUT ${GLASS_LENS_HR_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${GLASS_LENS_HR_SPV}.d
            -DLENS_HR=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/glass.frag -o ${GLASS_LENS_HR_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/glass.frag
    COMMENT "Compiling shader glass_lens_hr.frag (lenses after the upscaler)"
        DEPFILE ${GLASS_LENS_HR_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${GLASS_LENS_HR_SPV})


# Sky-fill variant of compose.frag: writes the real sky into the render-res
# scene colour BEFORE DLSS (exact colour/alpha alignment), so DLSS upscales
# a finished sky instead of compose rebuilding it at silhouettes afterwards.
set(SKY_FILL_SPV "${SHADER_OUTPUT_DIR}/sky_fill.frag.spv")
add_custom_command(
    OUTPUT ${SKY_FILL_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${SKY_FILL_SPV}.d
            -DSKY_FILL=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/compose.frag -o ${SKY_FILL_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/compose.frag
    COMMENT "Compiling shader sky_fill.frag (compose sky-fill variant)"
        DEPFILE ${SKY_FILL_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${SKY_FILL_SPV})

# Ray-marched terrain without the winter code (snow layer, footprints, ice):
# what is bound whenever there is no snow. The same source with VIBE_SUMMER.
set(TR_SUMMER_SPV "${SHADER_OUTPUT_DIR}/terrain_raymarch_summer.frag.spv")
add_custom_command(
    OUTPUT ${TR_SUMMER_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_SUMMER_SPV}.d
            -DVIBE_SUMMER=1 -DVIBE_GROUND=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_SUMMER_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_raymarch_summer.frag (no winter code)"
        DEPFILE ${TR_SUMMER_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_SUMMER_SPV})

# Water surface pass: same source as the ray-marched terrain, water branch.
# The "first start" build of the terrain shader: small, compiled by the driver in a moment; the
# game runs on it while the full shader compiles in the background (see VIBE_LITE in the shader).
set(TR_LITE_SPV "${SHADER_OUTPUT_DIR}/terrain_raymarch_lite.frag.spv")
add_custom_command(
    OUTPUT ${TR_LITE_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_LITE_SPV}.d
            -DVIBE_LITE=1 -DVIBE_LITE_MASK=65023 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_LITE_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_raymarch_lite.frag (first-start variant)"
        DEPFILE ${TR_LITE_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_LITE_SPV})

# The baked ground texture's build of the terrain shader (VIBE_BAKE; shaders/terrain_rm_bake.glsl):
# the material code alone, run over the texels of a picture instead of the pixels of the view.
set(TR_BAKE_SPV "${SHADER_OUTPUT_DIR}/terrain_bake.frag.spv")
add_custom_command(
    OUTPUT ${TR_BAKE_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_BAKE_SPV}.d
            -DVIBE_BAKE=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_BAKE_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_bake.frag (baked ground texture variant)"
        DEPFILE ${TR_BAKE_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_BAKE_SPV})

# The ground's cached sun visibility (VIBE_BAKE + VIBE_SUN_CACHE; shaders/ground_sun_cache.glsl,
# vk_engine/ground_sun.cpp): the bake's texel walk, one shadow ray a texel - nothing of the material.
set(TR_SUNC_SPV "${SHADER_OUTPUT_DIR}/ground_sun_cache.frag.spv")
add_custom_command(
    OUTPUT ${TR_SUNC_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_SUNC_SPV}.d
            -DVIBE_BAKE=1 -DVIBE_SUN_CACHE=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_SUNC_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader ground_sun_cache.frag (the ground's cached sun visibility)"
        DEPFILE ${TR_SUNC_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_SUNC_SPV})

# The low-resolution march of the terrain (VIBE_MARCH_ONLY in the shader): the same source,
# cut down to "how far can a ray go before the ground comes near" - one value per block of pixels.
set(TR_MARCH_SPV "${SHADER_OUTPUT_DIR}/terrain_march_lo.frag.spv")
add_custom_command(
    OUTPUT ${TR_MARCH_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_MARCH_SPV}.d
            -DVIBE_MARCH_ONLY=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_MARCH_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_march_lo.frag (low-resolution march variant)"
        DEPFILE ${TR_MARCH_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_MARCH_SPV})

set(WATER_SPV "${SHADER_OUTPUT_DIR}/water.frag.spv")
add_custom_command(
    OUTPUT ${WATER_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${WATER_SPV}.d
            -DVIBE_WATER=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${WATER_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader water.frag (terrain_raymarch water variant)"
        DEPFILE ${WATER_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${WATER_SPV})

# The water pass of the ray-marched terrain (VIBE_WATER_PASS; vk_engine/terrain_water_pass.cpp):
# the water's shading alone, over the pixels the ground pass (VIBE_GROUND) marked as water.
set(TR_WATER_PASS_SPV "${SHADER_OUTPUT_DIR}/terrain_water_pass.frag.spv")
add_custom_command(
    OUTPUT ${TR_WATER_PASS_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_WATER_PASS_SPV}.d
            -DVIBE_WATER_PASS=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_WATER_PASS_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_water_pass.frag (the terrain's water pass)"
        DEPFILE ${TR_WATER_PASS_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_WATER_PASS_SPV})

# The hit pass of the ray-marched terrain (VIBE_HIT): the march and the water's surface, nothing shaded;
# each pixel's surface into scene binding 64 for the ground and water passes.
set(TR_HIT_SPV "${SHADER_OUTPUT_DIR}/terrain_hit.frag.spv")
add_custom_command(
    OUTPUT ${TR_HIT_SPV}
    COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${VIBE_GLSLC_FLAGS} -MD -MF ${TR_HIT_SPV}.d
            -DVIBE_HIT=1 -fshader-stage=frag
            ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag -o ${TR_HIT_SPV}
    DEPENDS ${CMAKE_SOURCE_DIR}/shaders/terrain_raymarch.frag
    COMMENT "Compiling shader terrain_hit.frag (the terrain's hit pass)"
        DEPFILE ${TR_HIT_SPV}.d
    VERBATIM)
list(APPEND COMPILED_SHADERS ${TR_HIT_SPV})

if(COMPILED_SHADERS)
    add_custom_target(shaders ALL DEPENDS ${COMPILED_SHADERS})
    add_dependencies(vibe shaders)
endif()

enable_testing()
add_subdirectory(tests)

# --- Precompiled headers (option VIBE_PCH; the rules are in src/engine/pch.h) ---
# The engine's .cpp files nearly all start with glm and the same standard headers; read once instead
# of ~170 times. (Not the Vulkan SDK: it brings <windows.h> and its macros - see pch.h.)
if(VIBE_PCH AND MSVC)
    target_precompile_headers(vibe_engine PRIVATE src/engine/pch.h)
    # No precompiled header for a file compiled with other switches than the rest (fsr3: /EHa).
    set(VIBE_NO_PCH src/engine/vk_engine/fsr3.cpp)
    set_source_files_properties(${VIBE_NO_PCH} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
    # The tests: the test framework and the maths, in every one of their files.
    target_precompile_headers(vibe_tests PRIVATE
        <catch2/catch_test_macros.hpp> <catch2/catch_approx.hpp>
        <glm/glm.hpp> <glm/geometric.hpp> <algorithm> <cmath> <cstdio> <string> <vector>)
    target_precompile_headers(vibe_anim_tests PRIVATE
        <catch2/catch_test_macros.hpp> <catch2/catch_approx.hpp>
        <glm/glm.hpp> <glm/geometric.hpp> <algorithm> <cmath> <cstdio> <string> <vector>)
endif()

# --- Profile-guided optimisation of the game's exe (ship builds; the recipe is tools/perf/pgo.sh) ---
#   instrument: the exe counts what it runs and writes build_ship/vibe!<n>.pgc when it exits
#   use:        the whole-program pass reads those counts (vibe.pgd) - hot code laid out together and
#               inlined harder, cold code small and out of the way
if(MSVC AND VIBE_SHIP)
    if(VIBE_PGO STREQUAL "instrument")
        target_link_options(vibe PRIVATE /GENPROFILE:PGD=${CMAKE_BINARY_DIR}/vibe.pgd)
    elseif(VIBE_PGO STREQUAL "use")
        target_link_options(vibe PRIVATE /USEPROFILE:PGD=${CMAKE_BINARY_DIR}/vibe.pgd)
    endif()
endif()

# --- Unity ("jumbo") batches for the engine: OFF, and NOT tried yet (2026-12-03): with several sessions
# adding files every hour, a batch that stops compiling because two files share a static name is
# everybody's broken build. Kept as a switch for a build machine that only ever builds from scratch.
option(VIBE_UNITY "Compile the engine's .cpp files in batches (clean builds only: one changed file rebuilds its batch)" OFF)
if(VIBE_UNITY)
    set_target_properties(vibe_engine PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 6)
    if(VIBE_NO_PCH)
        set_source_files_properties(${VIBE_NO_PCH} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    endif()
endif()
