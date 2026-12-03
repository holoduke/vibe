// The engine's precompiled header (CMake: target_precompile_headers(vibe_engine ...), option VIBE_PCH).
// The compiler reads these once and every .cpp of vibe_engine starts from that state.
//
// Rules:
//   * Only headers that do not change from day to day: the standard library and glm.
//     NEVER one of the game's own headers - editing it would rebuild everything.
//   * Nothing that brings <windows.h> (so not <vulkan/vulkan.h>, not <vk_mem_alloc.h>): its macros
//     (`near`, `far`, `small`, `min`, `max`) would land in files that never asked for Windows and
//     break names that are fine today. Tried 2026-12-03: it broke a new file within the hour.
//   * No .cpp may rely on it: each file still includes what it uses (the build with -DVIBE_PCH=OFF
//     must work).
//   * A .cpp compiled with other switches than the rest (fsr3.cpp: /EHa) goes on the VIBE_NO_PCH
//     list in CMakeLists.txt.
#pragma once

// <windows.h> (through <vulkan/vulkan.h>) makes `min` and `max` macros. Until now glm cleaned them up
// again, because it came after Windows in every file (glm/detail/_fixes.hpp). Here glm comes first, so
// the macros are switched off at the source instead - the engine only uses std::min / std::max.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <glm/glm.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
