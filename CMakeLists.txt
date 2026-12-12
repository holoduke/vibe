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

# --- Build speed (docs/ARCHITECTURE.md "Build speed") ---
# The compiler cache: sccache in front of every compile when it is installed (`winget install Mozilla.sccache`).
# A compile whose preprocessed text and switches were seen before - in ANY build folder of this tree - is a
# file copy. Its store is outside the tree (SCCACHE_DIR, default %LOCALAPPDATA%\Mozilla\sccache).
set(VIBE_CCACHE "auto" CACHE STRING "Compiler cache: auto (sccache when installed) | off")
if(NOT VIBE_CCACHE STREQUAL "off" AND NOT CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(VIBE_SCCACHE_EXE sccache)
    if(VIBE_SCCACHE_EXE)
        set(CMAKE_C_COMPILER_LAUNCHER "${VIBE_SCCACHE_EXE}")
        set(CMAKE_CXX_COMPILER_LAUNCHER "${VIBE_SCCACHE_EXE}")
    endif()
endif()
# The dependencies' SOURCES are fetched once, into build/_deps, and every other build folder of this tree
# reads them from there (their objects are each folder's own).
if(NOT FETCHCONTENT_BASE_DIR AND NOT VIBE_OWN_DEPS AND NOT CMAKE_BINARY_DIR STREQUAL "${CMAKE_SOURCE_DIR}/build")
    foreach(_dep glfw glm vk_bootstrap vma catch2 joltphysics imgui tinygltf tinyexr miniaudio fastnoiselite enet meshoptimizer ozz recastnavigation)
        string(TOUPPER ${_dep} _DEP)
        if(NOT FETCHCONTENT_SOURCE_DIR_${_DEP} AND EXISTS "${CMAKE_SOURCE_DIR}/build/_deps/${_dep}-src/.git")
            set(FETCHCONTENT_SOURCE_DIR_${_DEP} "${CMAKE_SOURCE_DIR}/build/_deps/${_dep}-src" CACHE PATH "shared with build/")
        endif()
    endforeach()
endif()

if(MSVC)
    # /Zc:inline  an inline function nobody calls leaves nothing in the object file (smaller objects, faster link)
    add_compile_options(/W4 /permissive- /Zc:inline)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        add_compile_options(/Zc:preprocessor)      # (clang-cl has the conforming preprocessor always, and no such switch)
    endif()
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
# With the compiler cache: the library's objects carry their own debug information (/Z7, as ours do -
# not one shared .pdb, which a cached compile cannot write), and it is built without ITS precompiled
# header (below): a compile with a precompiled header cannot be cached, and these ~300 files never change.
if(CMAKE_CXX_COMPILER_LAUNCHER)
    set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
endif()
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

# Recast & Detour - navigation meshes: voxelised walkable surface, tiles, path queries, moving obstacles (TileCache),
# crowd steering (zlib licence). src/nav builds on it (docs/ARCHITECTURE.md "Navigation"). Only the libraries.
set(RECASTNAVIGATION_DEMO OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_TESTS OFF CACHE BOOL "" FORCE)
set(RECASTNAVIGATION_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(recastnavigation
    GIT_REPOSITORY https://github.com/recastnavigation/recastnavigation.git
    GIT_TAG v1.6.0
    GIT_SHALLOW TRUE)

FetchContent_MakeAvailable(glfw glm vk_bootstrap vma Catch2 JoltPhysics imgui tinygltf tinyexr miniaudio fastnoiselite enet meshoptimizer ozz recastnavigation)
if(MSVC)
    foreach(_t Recast Detour DetourTileCache DetourCrowd DebugUtils)
        if(TARGET ${_t})
            target_compile_options(${_t} PRIVATE /W0)
        endif()
    endforeach()
endif()
# Jolt is built with warnings as errors; at link-time code generation its vehicle sources warn
# that a __forceinline operator delete was not inlined (C4714) - harmless, but it failed the link.
if(TARGET Jolt AND CMAKE_CXX_COMPILER_LAUNCHER)
    set_target_properties(Jolt PROPERTIES DISABLE_PRECOMPILE_HEADERS ON)
endif()
# clang-cl (./build.ps1 -Clang): the animation library asks for every warning there is, as errors.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    foreach(_t ozz_base ozz_animation ozz_animation_offline ozz_geometry ozz_options)
        if(TARGET ${_t})
            target_compile_options(${_t} PRIVATE -Wno-everything -Wno-error)
        endif()
    endforeach()
endif()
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
    src/engine/resource.cpp
    src/engine/place_package.cpp
    src/engine/paint.cpp
    src/engine/place_fetch.cpp
    src/engine/race_track.cpp
    src/engine/track_dress.cpp
    src/npc/npc.cpp
    src/npc/npc_people.cpp
    src/npc/npc_beach.cpp
    src/npc/npc_traffic.cpp
    src/npc/npc_step.cpp
    src/npc/npc_crowd.cpp
    src/npc/commute.cpp
    src/npc/road_graph.cpp
    src/npc/medic.cpp
    src/npc/quarry.cpp
    src/npc/works.cpp
    src/npc/vehicle_space.cpp
    src/npc/traffic_centre.cpp
    src/npc/crossing.cpp
    src/npc/security.cpp
    src/npc/manoeuvre.cpp
    src/npc/taxi.cpp
    src/npc/cost.cpp
    src/npc/brain.cpp
    src/engine/car_damage.cpp
    src/engine/car_deform.cpp
    src/engine/cage_car.cpp
    src/engine/tyre_brush.cpp
    src/engine/car_entry.cpp
    src/engine/flight_model.cpp
    src/engine/air_weapons.cpp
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
    src/engine/tex_format.cpp
    src/engine/tex_stream.cpp
    tools/third_party/bc7enc/bc7enc.cpp
    tools/third_party/bc7enc/bc7decomp.cpp
    tools/third_party/bc7enc/rgbcx.cpp
    src/engine/seg_pack.cpp
    src/engine/face_morph_data.cpp
    src/engine/mh_people.cpp
    src/engine/sway.cpp
    src/engine/build_fit.cpp
    src/engine/frustum.cpp
    src/engine/gpu_particles.cpp
)
target_include_directories(vibe_core PUBLIC src)
target_compile_definitions(vibe_core PRIVATE VIBE_ASSET_ROOT="${CMAKE_SOURCE_DIR}")      # (a last place to look for a level's file: tests and tools run from the build folder)
target_include_directories(vibe_core PUBLIC tools/third_party/bc7enc)   # (BC7 encoder, and rgbcx for BC1 / BC4 / BC5: engine/tex_format.cpp)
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

# vibe_nav: NAVIGATION (src/nav; docs/ARCHITECTURE.md "Navigation") - navmesh tiles from the walkable world on Recast &
# Detour, moving obstacles (TileCache), cover points, its own thread answering the game's requests. No engine headers:
# the tests and the bake tool link it as the game does.
add_library(vibe_nav STATIC
    src/nav/nav_build.cpp
    src/nav/nav_mesh.cpp
    src/nav/nav_file.cpp
    src/nav/nav_world.cpp
    src/nav/nav_crowd.cpp
    src/nav/fastlz_unit.cpp
)
target_include_directories(vibe_nav PUBLIC src)
# (the layers' compressor: FastLZ, MIT, as it comes with Recast's demo)
target_include_directories(vibe_nav PRIVATE ${recastnavigation_SOURCE_DIR}/RecastDemo/Contrib/fastlz)
target_link_libraries(vibe_nav PUBLIC vibe_core PRIVATE Recast Detour DetourTileCache DetourCrowd)
# Bakes a place package's navmesh tiles into the package (src/nav/nav_file.h): vibe_navbake <package folder> | --all
add_executable(vibe_navbake tools/nav/navbake_main.cpp src/engine/log.cpp)
target_link_libraries(vibe_navbake PRIVATE vibe_nav)

# vibe_anim: character animation (skeleton + clip runtime on ozz, motion matching, layers, IK).
# No Vulkan, no engine headers; tests and the cook tool link it directly.
add_library(vibe_anim STATIC
    src/anim/types.cpp
    src/anim/skeleton_def.cpp
    src/anim/asset.cpp
    src/anim/ozz_runtime.cpp
    src/anim/motion_db.cpp
    src/anim/trajectory.cpp
    src/anim/future_path.cpp
    src/anim/motion_matcher.cpp
    src/anim/inertializer.cpp
    src/anim/airborne.cpp
    src/anim/character_animator.cpp
    src/anim/life_layers.cpp
    src/anim/hold_layer.cpp
    src/anim/limb_guard.cpp
    src/anim/clip_audit.cpp
    src/anim/joint_limits.cpp
    src/anim/gait_harness.cpp
)
target_link_libraries(vibe_anim PUBLIC vibe_core PRIVATE ozz_animation ozz_base)

# MotionBricks (docs/animation/motionbricks.md): NVIDIA's released in-between motion model, run through
# motion-bricks.cpp (github.com/localai-org/motion-bricks.cpp, Apache-2.0; licence in third_party/motionbricks_cpp/)
# on the CPU. Pinned: the port at 5d84b64e (2026-11-23) and GGML at 076861cd - the port's own GGML pin (0a249dd)
# is gone from upstream; 076861cd is the last commit before `ggml_mul_mat_set_prec`, which the port uses, was pruned.
# Our one source fix (a missing #include <span> in its src/soma.hpp) is a forced include below, not a patched file.
# CPU only: no second Vulkan device next to the renderer (the test round measured 1 s spikes there).
FetchContent_Declare(mb_ggml
    GIT_REPOSITORY https://github.com/ggml-org/ggml.git
    GIT_TAG 076861cdfcc5b37ffbbcaa392513786bce9d5b70
    SOURCE_SUBDIR do-not-add)          # (only its sources: motion-bricks.cpp adds it itself)
FetchContent_MakeAvailable(mb_ggml)
set(MOTIONBRICKS_GGML_SOURCE_DIR "${mb_ggml_SOURCE_DIR}" CACHE PATH "" FORCE)
set(MOTIONBRICKS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MOTIONBRICKS_ENABLE_VULKAN OFF CACHE BOOL "" FORCE)
set(MOTIONBRICKS_CPU_ALL_VARIANTS OFF CACHE BOOL "" FORCE)
set(MOTIONBRICKS_ENABLE_PHYSICS OFF CACHE BOOL "" FORCE)
set(MOTIONBRICKS_DOWNLOAD_MODELS OFF CACHE BOOL "" FORCE)
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)            # (GGML's own thread pool, at normal priority)
set(GGML_AVX2 ON CACHE BOOL "" FORCE)               # (the game needs AVX2 + FMA anyway: src/cpu_check.cpp)
set(GGML_FMA ON CACHE BOOL "" FORCE)
set(GGML_F16C ON CACHE BOOL "" FORCE)
FetchContent_Declare(motionbricks_cpp
    GIT_REPOSITORY https://github.com/localai-org/motion-bricks.cpp.git
    GIT_TAG 5d84b64e756c5a5241ee419f0afec4c1ad32c541
    GIT_SUBMODULES ""                  # (its ggml submodule points at the vanished commit: mb_ggml above instead)
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(motionbricks_cpp)
if(MSVC)
    target_compile_options(motionbricks_static PRIVATE /FIspan /W0)
    foreach(_t ggml ggml-base ggml-cpu)
        if(TARGET ${_t})
            target_compile_options(${_t} PRIVATE /W0)
        endif()
    endforeach()
endif()
# The game's side: the fixed SOMA <-> canonical table and the base-pose hook live in vibe_anim (no model needed: the
# tests use them); the planner, its worker and the model in vibe_mbricks.
target_sources(vibe_anim PRIVATE src/anim/mbricks_table.cpp src/anim/mbricks_hook.cpp)
add_library(vibe_mbricks STATIC src/anim/mbricks_planner.cpp src/anim/mbricks_model.cpp)
target_link_libraries(vibe_mbricks PUBLIC vibe_anim PRIVATE motionbricks_static)

# Offline half: importers, retargeting, cooking. (2026-12-11) Linked into the game for ONE job: the LaFAN1 cook on the
# player's machine at the first start (src/anim/offline/lafan.h - its licence forbids shipping the cooked result).
add_library(vibe_anim_offline STATIC
    src/anim/offline/bvh.cpp
    src/anim/offline/raw_clip.cpp
    src/anim/offline/retarget.cpp
    src/anim/offline/cook.cpp
    src/anim/offline/motion_build.cpp
    src/anim/offline/beat_loop.cpp
    src/anim/offline/lafan.cpp
    src/anim/offline/bandai.cpp          # (2026-12-12: the clean locomotion backbone, cooked into soldier.qanim by vibe_animcook --backbone)
)
target_link_libraries(vibe_anim_offline PUBLIC vibe_anim PRIVATE ozz_animation_offline ozz_animation ozz_base miniz)

add_executable(vibe_animcook tools/anim/cook_main.cpp)
target_link_libraries(vibe_animcook PRIVATE vibe_anim_offline)

# What animation costs for 1 .. 1000 characters on this machine (docs/animation/performance.md).
add_executable(vibe_animbench tools/anim/bench_main.cpp)
target_link_libraries(vibe_animbench PRIVATE vibe_anim)
target_include_directories(vibe_animbench PRIVATE ${tinygltf_SOURCE_DIR})   # (stb_image_write: the contact sheet)
# Is the gait upright? The capture against its retarget and the controller's posture, in numbers and stick figures
# (tools/anim/gait_main.cpp; docs/animation/lafan.md "Posture").
add_executable(vibe_animgait tools/anim/gait_main.cpp)
target_link_libraries(vibe_animgait PRIVATE vibe_anim_offline)
target_include_directories(vibe_animgait PRIVATE ${tinygltf_SOURCE_DIR})
# The aim pose grid without the game: the skeleton for the Blender script, numbers and stick figures of the nine aims
# (tools/anim/aimgrid_main.cpp; docs/animation/aim_grid.md).
add_executable(vibe_animaimgrid tools/anim/aimgrid_main.cpp)
target_link_libraries(vibe_animaimgrid PRIVATE vibe_anim)
target_include_directories(vibe_animaimgrid PRIVATE ${tinygltf_SOURCE_DIR})
# Are the bones where the body is? Every body against its own skeleton (tools/anim/skel_audit_main.cpp).
add_executable(vibe_skelaudit tools/anim/skel_audit_main.cpp)
target_link_libraries(vibe_skelaudit PRIVATE vibe_anim)
target_include_directories(vibe_skelaudit PRIVATE ${tinygltf_SOURCE_DIR})

# Release packing (tools/release/stage.sh): textures to BC7 .vtex (src/engine/tex_pack.h, the
# encoder is tools/third_party/bc7enc, MIT), .mesh text to .pmesh (src/game/mesh_pack.h).
add_executable(vibe_texpack tools/texpack/texpack_main.cpp)   # (bc7enc comes with vibe_core)
target_include_directories(vibe_texpack PRIVATE tools/third_party/bc7enc ${tinygltf_SOURCE_DIR})
target_link_libraries(vibe_texpack PRIVATE vibe_core)
add_executable(vibe_meshpack tools/texpack/meshpack_main.cpp)
target_link_libraries(vibe_meshpack PRIVATE vibe_core)
# A place package's far stand-in, made when the package is made (engine/far_model.h; docs/ARCHITECTURE.md "Places as
# data"): vibe_placepack <package folder> [--far <metres>].
add_executable(vibe_placepack tools/place_pkg/placepack_main.cpp src/engine/far_model.cpp src/engine/mesh_lod.cpp src/engine/log.cpp)
target_include_directories(vibe_placepack PRIVATE src)
target_link_libraries(vibe_placepack PRIVATE vibe_core meshoptimizer Vulkan::Vulkan GPUOpen::VulkanMemoryAllocator)

# Jets rendered offline through the game's sound chain, to WAVs and numbers (src/engine/jet_synth.h,
# jet_roar.h; docs/ARCHITECTURE.md "Jets heard from afar"): vibe_jetsound <out dir> [<assets/sounds>].
add_executable(vibe_jetsound tools/sound/jetsound_main.cpp)
target_include_directories(vibe_jetsound PRIVATE src ${miniaudio_SOURCE_DIR})
target_link_libraries(vibe_jetsound PRIVATE glm::glm)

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
    src/engine/vk_engine/core/game_loop.cpp
    src/engine/vk_engine/game_loop_test.cpp
    src/engine/vk_engine/core/private_state.cpp
    src/engine/vk_engine/terrain/terrain_patches.cpp
    src/engine/vk_engine/terrain/terrain_bake.cpp
    src/engine/vk_engine/render/ground_sun.cpp
    src/engine/vk_engine/terrain/kit_atlas.cpp
    src/engine/vk_engine/terrain/ground_fx.cpp
    src/engine/vk_engine/terrain/regions.cpp
    src/engine/vk_engine/terrain/ground_shapes.cpp
    src/engine/vk_engine/places/sites.cpp
    src/engine/vk_engine/places/highway_field.cpp
    src/engine/vk_engine/render/light_port.cpp
    src/engine/vk_engine/render/lights.cpp
    src/engine/vk_engine/places/highway_furniture.cpp
    src/engine/vk_engine/render/light_vis.cpp
    src/engine/vk_engine/render/lamp_denoise.cpp
    src/engine/vk_engine/places/roadside_break.cpp
    src/engine/vk_engine/places/tyre_walls.cpp
    src/engine/vk_engine/places/lane_edge.cpp
    src/engine/vk_engine/nature/rock_formations.cpp
    src/engine/vk_engine/nature/rock_formations_gpu.cpp
    src/engine/vk_engine/places/shop_goods.cpp
    src/engine/vk_engine/places/garden_world.cpp
    src/engine/vk_engine/places/airfield.cpp
    src/engine/vk_engine/nature/rock_cliffs.cpp
    src/engine/vk_engine/nature/rock_sandstone.cpp
    src/engine/vk_engine/nature/scree_stream.cpp
    src/engine/vk_engine/nature/rock_bake.cpp
    src/engine/vk_engine/water/river_stream.cpp
    src/engine/vk_engine/jeep.cpp
    src/engine/vk_engine/car_damage.cpp
    src/engine/vk_engine/car_shot.cpp
    src/engine/vk_engine/car_crashfx.cpp
    src/engine/vk_engine/car_hits.cpp
    src/engine/vk_engine/car_lamps.cpp
    src/engine/vk_engine/car_entry.cpp
    src/engine/vk_engine/sound_env.cpp
    src/engine/vk_engine/core/gfx_quality.cpp
    src/engine/vk_engine/core/tex_stream_gpu.cpp
    src/engine/vk_engine/places/bridges.cpp
    src/engine/vk_engine/core/mem_log.cpp
    src/engine/vk_engine/render/frame.cpp
    src/engine/vk_engine/render/frame_upload.cpp
    src/engine/frame_pacer.cpp
    src/engine/vk_engine/render/rr_guides.cpp
    src/engine/vk_engine/loader_screen.cpp
    src/engine/vk_engine/loader_early.cpp
    src/engine/vk_engine/core/pipelines_setup.cpp
    src/engine/vk_engine/core/helpers.cpp
    src/engine/vk_engine/core/settings.cpp
    src/engine/vk_engine/core/descriptors.cpp
    src/engine/vk_engine/render/rt.cpp
    src/engine/vk_engine/places/castle_mesh.cpp
    src/engine/vk_engine/places/landmarks.cpp
    src/engine/vk_engine/fx.cpp
    src/engine/vk_engine/render/lens_fx.cpp
    src/engine/vk_engine/places/weather_shelter.cpp
    src/engine/vk_engine/render/glass.cpp
    src/engine/vk_engine/render/skin_blur.cpp
    src/engine/vk_engine/player/tps.cpp
    src/engine/vk_engine/player/mbricks_player.cpp
    src/engine/vk_engine/player/lafan_prep.cpp
    src/engine/vk_engine/player/seat_body.cpp
    src/engine/vk_engine/player/animlab.cpp
    src/engine/vk_engine/nature/vegetation.cpp
    src/engine/vk_engine/nature/veg_impostor.cpp
    src/engine/vk_engine/render/clutter_shadow.cpp
    src/engine/vk_engine/vehicles/aa.cpp
    src/engine/vk_engine/places/rocket.cpp
    src/engine/vk_engine/places/signals.cpp
    src/engine/vk_engine/places/crossings.cpp
    src/engine/vk_engine/places/gates.cpp
    src/engine/vk_engine/people/sharks.cpp
    src/engine/vk_engine/people/face_morph.cpp
    src/engine/vk_engine/places/doors.cpp
    src/engine/vk_engine/render/post.cpp
    src/engine/vk_engine/render/post_fx.cpp
    src/engine/vk_engine/render/atmosphere.cpp
    src/engine/vk_engine/render/radiance_cache.cpp
    src/engine/vk_engine/terrain/craters.cpp
    src/engine/vk_engine/people/security_world.cpp
    src/engine/vk_engine/people/wanted_world.cpp
    src/engine/vk_engine/people/nav_glue.cpp
    src/engine/vk_engine/people/taxi_world.cpp
    src/engine/vk_engine/terrain/blast_dirt.cpp
    src/engine/vk_engine/water/water_fx.cpp
    src/engine/vk_engine/render/environment.cpp
    src/engine/vk_engine/render/sun_horizon.cpp
    src/engine/vk_engine/nature/veg_zones.cpp
    src/engine/vk_engine/nature/veg_stream.cpp
    src/engine/vk_engine/core/wm_cache.cpp
    src/engine/vk_engine/terrain/grass_trail.cpp
    src/engine/vk_engine/terrain/wind_fluid.cpp
    src/engine/vk_engine/water/water_sim.cpp
    src/engine/vk_engine/water/water_solver.cpp
    src/engine/vk_engine/gpu_particles_gpu.cpp
    src/engine/vk_engine/car_smoke.cpp
    src/engine/vk_engine/places/join_shots.cpp
    src/engine/vk_engine/smoke_volume.cpp
    src/engine/vk_engine/smoke_tracers.cpp
    src/engine/vk_engine/render/blood_fluid_gpu.cpp
    src/engine/vk_engine/water/water_spray.cpp
    src/engine/vk_engine/water/water_wet.cpp
    src/engine/vk_engine/water/water_grid.cpp
    src/engine/vk_engine/water/terrain_water_pass.cpp
    src/engine/vk_engine/render/ssdm.cpp
    src/engine/vk_engine/player/flashlight.cpp
    src/engine/vk_engine/player/sleep.cpp
    src/engine/vk_engine/player/seat.cpp
    src/engine/vk_engine/player/aim_assist.cpp
    src/engine/vk_engine/player_body.cpp
    src/engine/vk_engine/people/ragdoll.cpp
    src/engine/vk_engine/render/body_rt.cpp
    src/engine/net/net.cpp
    src/engine/cluster_lod.cpp
    src/engine/mesh_lod.cpp
    src/engine/far_model.cpp
    src/engine/vk_engine/render/cluster_draw.cpp
    src/engine/vk_engine/render/mesh_part_cull.cpp
    src/engine/vk_engine/render/gpu_decals.cpp
    src/engine/vk_engine/render/paint.cpp
    src/engine/vk_engine/core/prim_stats.cpp
    src/engine/vk_engine/render/part_impostor.cpp
    src/engine/vk_engine/places/objects.cpp
    src/engine/vk_engine/render/chr_occl.cpp
    src/engine/vk_engine/nature/plant_gpu.cpp
    src/engine/vk_engine/net/multiplayer.cpp
    src/engine/vk_engine/net/net_audit.cpp
    src/engine/vk_engine/net/server_world.cpp
    src/engine/vk_engine/npc_world.cpp
    src/engine/vk_engine/people/medic_world.cpp
    src/engine/vk_engine/people/people_caps.cpp
    src/engine/vk_engine/people/limb_guard.cpp
    src/engine/vk_engine/people/sway_people.cpp
    src/engine/vk_engine/people/vehicle_space_world.cpp
    src/engine/vk_engine/places/quarry.cpp
    src/engine/vk_engine/places/works_depot.cpp
    src/engine/vk_engine/places/power_station.cpp
    src/engine/vk_engine/places/power_lines.cpp
    src/engine/vk_engine/places/beach_music.cpp
    src/engine/vk_engine/places/beach.cpp
    src/engine/vk_engine/places/place_packages.cpp
    src/engine/vk_engine/places/race_track.cpp
    src/engine/vk_engine/places/race_game.cpp
    src/engine/vk_engine/places/spotting.cpp
    src/engine/vk_engine/places/tow_yard.cpp
    src/engine/vk_engine/people/talk.cpp
    src/engine/vk_engine/story/story.cpp
    src/engine/vk_engine/story/story_atlas.cpp
    src/engine/vk_engine/people/works_world.cpp
    src/engine/vk_engine/places/station_detail.cpp
    src/engine/vk_engine/places/residential.cpp
    src/engine/vk_engine/places/package_stream.cpp
    src/engine/vk_engine/people/npc_hits.cpp
    src/engine/vk_engine/ui/ui_gamehud.cpp
    src/engine/cpu_prof.cpp
    src/engine/jobs.cpp
    src/engine/thread_prio.cpp
    src/engine/vk_engine/render/dlss.cpp
    src/engine/vk_engine/render/bloom.cpp
    src/engine/vk_engine/render/taa.cpp
    src/engine/vk_engine/render/fsr2.cpp
    src/engine/vk_engine/render/fsr3.cpp
    src/engine/vk_engine/render/restir.cpp
    src/engine/vk_engine/render/sun_shadow.cpp
    src/engine/vk_engine/player/combat.cpp
    src/engine/vk_engine/player/gun_audio.cpp
    src/engine/vk_engine/core/screenshot.cpp
    src/engine/vk_engine/core/setup.cpp
    src/engine/vk_engine/render/svgf.cpp
    src/engine/vk_engine/places/voxel.cpp
    src/engine/vk_engine/places/world.cpp
    src/engine/vk_engine/render/world_render.cpp
    src/engine/vk_engine/places/world_textures.cpp
    src/engine/vk_engine/terrain/terrain_edit.cpp
    src/engine/vk_engine/render/terrain_shadow_bake.cpp
    src/engine/vk_engine/terrain/terrain_textures.cpp
    src/engine/vk_engine/places/props.cpp
    src/engine/vk_engine/vehicles/spacejets.cpp
    src/engine/vk_engine/vehicles/pilot.cpp
    src/engine/vk_engine/vehicles/air_combat.cpp
    src/engine/vk_engine/render/deferred_lighting.cpp
    src/engine/voxel/voxel_world.cpp
    src/engine/vk_engine/ui/ui_setup.cpp
    src/engine/vk_engine/ui/ui_hud.cpp
    src/engine/vk_engine/ui/ui_menu.cpp
    src/engine/vk_engine/ui/ui_pause.cpp
    src/engine/vk_engine/ui/ui_map.cpp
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
    src/engine/road_paint.cpp
    src/engine/junction_check.cpp
    src/engine/road_joins.cpp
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
    vibe_nav
    vibe_server_core
    vibe_live_engine
    vibe_anim
    vibe_mbricks
    vibe_anim_offline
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
    set_source_files_properties(src/engine/vk_engine/render/fsr3.cpp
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
# The road network found once and written as data (engine/highway_bake.h): vibe_roadbake [--check]. It links the
# engine for the game's own builder and the land under it - the same objects the game runs, so its search is the game's.
add_executable(vibe_roadbake tools/roads/roadbake_main.cpp)
target_link_libraries(vibe_roadbake PRIVATE vibe_engine)
target_include_directories(vibe_roadbake PRIVATE ${tinygltf_SOURCE_DIR})      # (stb_image_write: --picture)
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
    VIBE_SHADER_DIR="shaders"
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

# THE SHADER CACHE (tools/cmake/shader_cache.cmake; option VIBE_SHADER_CACHE, on): the nine builds of the
# terrain shader are 30 - 60 s of spirv-opt each, and every build folder (build/, build_ship/, build_<name>/)
# made them again from the same text. A shader is now preprocessed first (glslc -E, a second at most); the
# text + the switches + the compiler's version are the key of the finished .spv in a folder OUTSIDE the
# tree (VIBE_CACHE_DIR, default %LOCALAPPDATA%/vibe_build_cache). A text seen before is a file copy.
option(VIBE_SHADER_CACHE "Keep compiled shaders in a cache outside the tree, shared by all build folders" ON)
if(NOT VIBE_CACHE_DIR)
    if(DEFINED ENV{VIBE_CACHE_DIR})
        file(TO_CMAKE_PATH "$ENV{VIBE_CACHE_DIR}" VIBE_CACHE_DIR)
    elseif(DEFINED ENV{LOCALAPPDATA})
        file(TO_CMAKE_PATH "$ENV{LOCALAPPDATA}/vibe_build_cache" VIBE_CACHE_DIR)
    else()
        set(VIBE_CACHE_DIR "${CMAKE_SOURCE_DIR}/../vibe_build_cache")
    endif()
endif()
set(VIBE_CACHE_DIR "${VIBE_CACHE_DIR}" CACHE PATH "Build caches outside the tree (compiled shaders; sccache has its own setting)")
execute_process(COMMAND ${Vulkan_GLSLC_EXECUTABLE} --version OUTPUT_VARIABLE _vibe_glslc_ver ERROR_QUIET)
string(SHA256 VIBE_GLSLC_ID "${_vibe_glslc_ver}")
string(SUBSTRING "${VIBE_GLSLC_ID}" 0 12 VIBE_GLSLC_ID)

# vibe_shader(<output name> <source in shaders/> [STAGE <stage>] [DEFS -DA=1 ...] [NOTE <words>])
# One compiled shader: build/shaders/<output name>.spv from shaders/<source>. A second BUILD of a source
# (other DEFS, e.g. cube_gbuf.frag from cube.frag) needs STAGE, as its name no longer says what it is.
# Every shader made here is also written to <shaders>/hot_manifest.txt with its plain glslc command:
# the running game compiles a changed shader with exactly that (engine/shader_hot.h, VIBE_HOT=1).
set(COMPILED_SHADERS)
set(VIBE_HOT_MANIFEST "")
function(vibe_shader OUT_NAME SRC_NAME)
    cmake_parse_arguments(S "" "STAGE;NOTE" "DEFS" ${ARGN})
    set(_src "${CMAKE_SOURCE_DIR}/shaders/${SRC_NAME}")
    set(_out "${SHADER_OUTPUT_DIR}/${OUT_NAME}.spv")
    set(_args ${VIBE_GLSLC_FLAGS} ${S_DEFS})
    if(S_STAGE)
        list(APPEND _args -fshader-stage=${S_STAGE})
    endif()
    set(_note "Compiling shader ${OUT_NAME}")
    if(S_NOTE)
        set(_note "Compiling shader ${OUT_NAME} (${S_NOTE})")
    endif()
    if(VIBE_SHADER_CACHE)
        string(REPLACE ";" " " _args_text "${_args}")
        add_custom_command(
            OUTPUT ${_out}
            COMMAND ${CMAKE_COMMAND} "-DGLSLC=${Vulkan_GLSLC_EXECUTABLE}" "-DARGS=${_args_text}" "-DSRC=${_src}" "-DOUT=${_out}"
                    "-DCACHE=${VIBE_CACHE_DIR}/shaders" "-DGLSLC_ID=${VIBE_GLSLC_ID}"
                    -P "${CMAKE_SOURCE_DIR}/tools/cmake/shader_cache.cmake"
            DEPENDS ${_src} "${CMAKE_SOURCE_DIR}/tools/cmake/shader_cache.cmake"
            COMMENT "${_note}"
            DEPFILE ${_out}.d
            VERBATIM)
    else()
        add_custom_command(
            OUTPUT ${_out}
            COMMAND ${Vulkan_GLSLC_EXECUTABLE} ${_args} -MD -MF ${_out}.d ${_src} -o ${_out}
            DEPENDS ${_src}
            COMMENT "${_note}"
            DEPFILE ${_out}.d
            VERBATIM)
    endif()
    list(APPEND COMPILED_SHADERS ${_out})
    set(COMPILED_SHADERS "${COMPILED_SHADERS}" PARENT_SCOPE)
    string(REPLACE ";" " " _plain "\"${Vulkan_GLSLC_EXECUTABLE}\" ${_args} -MD -MF \"${_out}.d\" \"${_src}\" -o \"${_out}\"")
    set(VIBE_HOT_MANIFEST "${VIBE_HOT_MANIFEST}${OUT_NAME}\t${_src}\t${_plain}\n" PARENT_SCOPE)
endfunction()

# Every shader file as it is ...
# (terrain_raymarch.frag.spv is the terrain's ground pass: no water shading - terrain_water_pass.frag below.
#  Since the terrain was split into passes - hit, ground, water; vk_engine/water/terrain_water_pass.cpp - each
#  build is small enough for plain glslc -O: the largest id bound is ~0.93 M of the 4.19 M allowed, 2026-11-27.)
foreach(SHADER ${SHADER_SOURCES})
    get_filename_component(SHADER_NAME ${SHADER} NAME)
    if(SHADER_NAME STREQUAL "terrain_raymarch.frag")
        vibe_shader(${SHADER_NAME} ${SHADER_NAME} DEFS -DVIBE_GROUND=1)
    else()
        vibe_shader(${SHADER_NAME} ${SHADER_NAME})
    endif()
endforeach()

# ... and the other builds of some of them (the same source, other switches):
# G-buffer-only cube.frag: all forward lighting (RT shadows, path-traced GI, AO, fog) compiled out. For
# brushes / props / mesh terrain whenever the deferred lighting pass owns their shading.
vibe_shader(cube_gbuf.frag cube.frag STAGE frag DEFS -DVIBE_GBUFFER_ONLY=1 NOTE "G-buffer-only variant")
# ... with is_terrain a compile-time constant: the brush / prop / castle-mesh paths are compiled out of the
# mesh-terrain pipeline (lower register pressure on the biggest raster pass).
vibe_shader(cube_gbuf_terrain.frag cube.frag STAGE frag DEFS -DVIBE_GBUFFER_ONLY=1 -DVIBE_TERRAIN_ONLY=1 NOTE "terrain-only G-buffer variant")
# The batched mesh-part draws (vk_engine/render/mesh_part_cull.cpp, shaders/part_batch.glsl): cube.vert and
# cube.frag reading each part's constants from a record by gl_InstanceIndex instead of push constants.
vibe_shader(cube_batch.vert cube.vert STAGE vert DEFS -DVIBE_PART_BATCH=1 NOTE "batched mesh parts")
vibe_shader(cube_batch.frag cube.frag STAGE frag DEFS -DVIBE_PART_BATCH=1 NOTE "batched mesh parts")
vibe_shader(cube_gbuf_batch.frag cube.frag STAGE frag DEFS -DVIBE_PART_BATCH=1 -DVIBE_GBUFFER_ONLY=1 NOTE "batched mesh parts")
vibe_shader(cube_depth_batch.frag cube_depth.frag STAGE frag DEFS -DVIBE_PART_BATCH=1 NOTE "batched mesh parts")
# Deferred lighting that reads a hit triangle's corners (VK_KHR_ray_tracing_position_fetch): the true
# normal at a bounce / reflection hit (light_port.cpp). Bound when the GPU has it.
vibe_shader(deferred_lighting_pf.frag deferred_lighting.frag STAGE frag DEFS -DVIBE_LP_POSFETCH=1 NOTE "position-fetch variant")
# compose.frag's sun shafts, added to the render-resolution scene colour BEFORE the upscaler, so their
# edges are resolved over time with everything else.
vibe_shader(sun_shafts.frag compose.frag STAGE frag DEFS -DSUN_SHAFTS=1 NOTE "compose sun-shaft variant")
# Clouds in front of the land (camera inside or above the cloud layer), also before the upscaler.
vibe_shader(clouds_over.frag compose.frag STAGE frag DEFS -DCLOUDS_OVER=1 NOTE "compose clouds-over-land variant")
# The sights' lenses drawn after the upscaler, at the output's resolution (glass.cpp glass_draw_lenses_hr).
vibe_shader(glass_lens_hr.frag glass.frag STAGE frag DEFS -DLENS_HR=1 NOTE "lenses after the upscaler")
# compose.frag's sky written into the render-res scene colour BEFORE DLSS, so DLSS upscales a finished sky.
vibe_shader(sky_fill.frag compose.frag STAGE frag DEFS -DSKY_FILL=1 NOTE "compose sky-fill variant")
# The ray-marched terrain's builds (one source, shaders/terrain_raymarch.frag):
#   summer   no winter code (snow layer, footprints, ice): bound whenever there is no snow
#   lite     the "first start" build: small, compiled by the driver in a moment; the game runs on it while
#            the full shader compiles in the background (VIBE_LITE in the shader)
#   bake     the baked ground texture (VIBE_BAKE; shaders/terrain_rm_bake.glsl): the material code alone
#   sun cache  the ground's cached sun visibility (vk_engine/render/ground_sun.cpp): one shadow ray a texel
#   march lo the low-resolution march: "how far can a ray go before the ground comes near"
#   water    the mesh terrain's water; water pass / hit: the passes of vk_engine/water/terrain_water_pass.cpp
vibe_shader(terrain_raymarch_summer.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_SUMMER=1 -DVIBE_GROUND=1 NOTE "no winter code")
vibe_shader(terrain_raymarch_lite.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_LITE=1 -DVIBE_LITE_MASK=65023 NOTE "first-start variant")
vibe_shader(terrain_bake.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_BAKE=1 NOTE "baked ground texture variant")
vibe_shader(ground_sun_cache.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_BAKE=1 -DVIBE_SUN_CACHE=1 NOTE "the ground's cached sun visibility")
vibe_shader(terrain_march_lo.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_MARCH_ONLY=1 NOTE "low-resolution march variant")
vibe_shader(water.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_WATER=1 NOTE "terrain_raymarch water variant")
vibe_shader(terrain_water_pass.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_WATER_PASS=1 NOTE "the terrain's water pass")
vibe_shader(terrain_hit.frag terrain_raymarch.frag STAGE frag DEFS -DVIBE_HIT=1 NOTE "the terrain's hit pass")

file(GENERATE OUTPUT "${SHADER_OUTPUT_DIR}/hot_manifest.txt" CONTENT "${VIBE_HOT_MANIFEST}")

if(COMPILED_SHADERS)
    add_custom_target(shaders ALL DEPENDS ${COMPILED_SHADERS})
    add_dependencies(vibe shaders)
endif()

enable_testing()
add_subdirectory(tests)

# --- Optimise per module in the dev build (docs/ARCHITECTURE.md "Build speed") ---
# The optimiser is most of what a compile costs (vk_engine/core/settings.cpp: 25 s with it, 3 s without). The
# files of VIBE_ENGINE_COLD run once at start-up or a few times a frame on a handful of items - set-up,
# pipelines, menus, settings, logs - and are compiled WITHOUT the optimiser in the DEV build (VIBE_COLD_FLAGS;
# inlining of `inline` functions stays on, so the maths library's one-liners do not become calls).
# Everything else - and every file not named here - keeps /O2 /Ob3. The SHIP build optimises every file.
#   The list is short on purpose. Measured 2026-12-03: the WHOLE engine cold is a 2.5 times cheaper build
#   (483 against 1186 CPU-seconds) and a ten times slower game (50 ms a frame against 5.3 at the station).
#   A file goes on the list only when it holds no code that runs per vertex / instance / agent / texel or
#   in a per-frame job, and `[cpu] avg frame` (a run with VIBE_PROF_ALWAYS=1) is the same with it there.
option(VIBE_DEV_COLD "Dev build: the engine's set-up files without the optimiser (ship: never)" ON)
set(VIBE_COLD_FLAGS /Od /Ob1 CACHE STRING "How a cold file is compiled in the dev build")
set(VIBE_ENGINE_COLD
    src/engine/vk_engine/core/settings.cpp
    src/engine/vk_engine/core/pipelines_setup.cpp
    src/engine/vk_engine/core/setup.cpp
    src/engine/vk_engine/core/gfx_quality.cpp
    src/engine/vk_engine/core/private_state.cpp
    src/engine/vk_engine/ui/ui_menu.cpp
    src/engine/vk_engine/ui/ui_pause.cpp
    src/engine/vk_engine/ui/ui_setup.cpp
    src/engine/vk_engine/loader_screen.cpp
    src/engine/vk_engine/loader_early.cpp
    src/engine/vk_engine/core/screenshot.cpp
    src/engine/vk_engine/core/mem_log.cpp
    src/engine/vk_engine/game_loop_test.cpp
    src/engine/shader_hot.cpp
    src/engine/vk_pipelines.cpp
    src/engine/crash_handler.cpp
    src/engine/big_alloc_log.cpp
    src/engine/window.cpp
)
set(VIBE_NO_PCH src/engine/vk_engine/render/fsr3.cpp)      # (compiled with other switches than the rest: /EHa)
if(MSVC AND VIBE_DEV_COLD AND NOT VIBE_SHIP AND CMAKE_BUILD_TYPE STREQUAL "Release")
    get_target_property(_vibe_engine_all vibe_engine SOURCES)
    foreach(_f ${VIBE_ENGINE_COLD})
        if(NOT _f IN_LIST _vibe_engine_all)
            message(FATAL_ERROR "VIBE_ENGINE_COLD names ${_f}, which is not a source of vibe_engine")
        endif()
    endforeach()
    set(_vibe_engine_hot ${_vibe_engine_all})
    list(REMOVE_ITEM _vibe_engine_hot ${VIBE_ENGINE_COLD})
    # The cold files are an object library of their own (a precompiled header is only good for files
    # compiled with ITS optimisation switches: MSVC ignores a file's own - warning C4653), with everything
    # vibe_engine was given; their objects go into vibe_engine's library like the rest.
    add_library(vibe_engine_cold OBJECT ${VIBE_ENGINE_COLD})
    set_property(TARGET vibe_engine PROPERTY SOURCES ${_vibe_engine_hot} $<TARGET_OBJECTS:vibe_engine_cold>)
    foreach(_p INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_LIBRARIES)
        get_target_property(_v vibe_engine ${_p})
        if(_v)
            set_property(TARGET vibe_engine_cold PROPERTY ${_p} ${_v})
        endif()
    endforeach()
    target_compile_options(vibe_engine_cold PRIVATE ${VIBE_COLD_FLAGS})
    list(LENGTH VIBE_ENGINE_COLD _n_cold)
    list(LENGTH _vibe_engine_hot _n_hot)
    message(STATUS "Vibe dev build: ${_n_hot} engine files fully optimised, ${_n_cold} cold (${VIBE_COLD_FLAGS})")
endif()

# --- Precompiled headers (option VIBE_PCH; the rules are in src/engine/pch.h) ---
# The engine's .cpp files nearly all start with glm and the same standard headers; read once instead
# of ~170 times. (Not the Vulkan SDK: it brings <windows.h> and its macros - see pch.h.)
if(VIBE_PCH AND MSVC)
    target_precompile_headers(vibe_engine PRIVATE src/engine/pch.h)
    if(TARGET vibe_engine_cold)
        target_precompile_headers(vibe_engine_cold PRIVATE src/engine/pch.h)
    endif()
    # No precompiled header for a file compiled with other switches than the rest (fsr3: /EHa).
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
set(VIBE_UNITY_BATCH 8 CACHE STRING "Files per unity batch")
if(VIBE_UNITY)
    # (not vibe_core / vibe_server_core: the server links a few of their objects only, and a batch drags in
    #  the rest - the engine's log - which the server does not have)
    set(_vibe_unity_targets vibe_engine vibe_anim)
    if(TARGET vibe_engine_cold)
        list(APPEND _vibe_unity_targets vibe_engine_cold)
    endif()
    set_target_properties(${_vibe_unity_targets} PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE ${VIBE_UNITY_BATCH})
    # tools/cmake/unity_alone.txt: the files that do not compile inside a batch (two files with a static
    # function of the same name, ...). tools/cmake/unity_fix.sh builds, reads the errors and adds to it.
    set(VIBE_UNITY_ALONE "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/tools/cmake/unity_alone.txt")
        file(STRINGS "${CMAKE_SOURCE_DIR}/tools/cmake/unity_alone.txt" _alone REGEX "^[^#]")
        foreach(_f ${_alone})
            if(EXISTS "${CMAKE_SOURCE_DIR}/${_f}")
                list(APPEND VIBE_UNITY_ALONE "${_f}")
            endif()
        endforeach()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tools/cmake/unity_alone.txt")
    endif()
    set_source_files_properties(${VIBE_NO_PCH} ${VIBE_UNITY_ALONE} PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    # "Adaptive": a file changed in the working tree (git status) is being worked on - it is compiled on
    # its own, so editing it again rebuilds one file, not its batch. Looked at when CMake configures.
    find_package(Git QUIET)
    if(Git_FOUND)
        execute_process(COMMAND ${GIT_EXECUTABLE} -C ${CMAKE_SOURCE_DIR} status --porcelain --untracked-files=all -- src tools
                        OUTPUT_VARIABLE _vibe_changed ERROR_QUIET)
        string(REPLACE "\n" ";" _vibe_changed "${_vibe_changed}")
        set(_n_alone 0)
        foreach(_line ${_vibe_changed})
            string(SUBSTRING "${_line}" 3 -1 _path)
            if(_path MATCHES "\\.cpp$" AND EXISTS "${CMAKE_SOURCE_DIR}/${_path}")
                set_source_files_properties("${_path}" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
                math(EXPR _n_alone "${_n_alone} + 1")
            endif()
        endforeach()
        message(STATUS "Vibe unity build: batches of ${VIBE_UNITY_BATCH}; ${_n_alone} file(s) changed in the working tree compiled on their own")
    endif()
endif()
