// Start-up check of the processor. The game is compiled for AVX2 + FMA (/arch:AVX2; the physics
// library also uses F16C, LZCNT and BMI1): on a processor without them it would stop at the first
// such instruction with "illegal instruction" and no word of explanation. This file says it in words.
//
// It is compiled WITHOUT /arch:AVX2 and without the whole-program pass (CMakeLists.txt), includes
// nothing of the game, and runs before every other static initialiser of the exe (init_seg(compiler)):
// nothing built for AVX2 has run when the question is asked.
// VIBE_TEST_CPU_CHECK=1 shows the message on any machine (to see it once).

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>
#include <immintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

struct CpuNeeds { bool avx, avx2, fma, f16c, lzcnt, bmi1, os_ymm; };

CpuNeeds cpu_query() {
    CpuNeeds c{};
    int r[4] = {};
    __cpuid(r, 0);
    const int max_leaf = r[0];
    __cpuid(r, 1);
    const bool osxsave = (r[2] & (1 << 27)) != 0;
    c.avx  = (r[2] & (1 << 28)) != 0;
    c.fma  = (r[2] & (1 << 12)) != 0;
    c.f16c = (r[2] & (1 << 29)) != 0;
    if (max_leaf >= 7) {
        __cpuidex(r, 7, 0);
        c.avx2 = (r[1] & (1 << 5)) != 0;
        c.bmi1 = (r[1] & (1 << 3)) != 0;
    }
    __cpuid(r, static_cast<int>(0x80000000u));
    if (static_cast<unsigned>(r[0]) >= 0x80000001u) {
        __cpuid(r, static_cast<int>(0x80000001u));
        c.lzcnt = (r[2] & (1 << 5)) != 0;
    }
    // (the operating system must save the 256-bit registers too: XCR0 bits 1 and 2)
    c.os_ymm = osxsave && ((_xgetbv(0) & 0x6) == 0x6);
    return c;
}

struct CpuCheck {
    CpuCheck() {
        const CpuNeeds c = cpu_query();
        char env[8] = {};
        const bool test = GetEnvironmentVariableA("VIBE_TEST_CPU_CHECK", env, sizeof(env)) > 0;
        if (c.avx && c.avx2 && c.fma && c.f16c && c.lzcnt && c.bmi1 && c.os_ymm && !test) return;
        char missing[160] = {};
        auto add = [&](bool have, const char* name) {
            if (have) return;
            if (missing[0]) strcat_s(missing, ", ");
            strcat_s(missing, name);
        };
        add(c.avx, "AVX"); add(c.avx2, "AVX2"); add(c.fma, "FMA"); add(c.f16c, "F16C");
        add(c.lzcnt, "LZCNT"); add(c.bmi1, "BMI1"); add(c.os_ymm, "256-bit registers enabled by the operating system");
        if (!missing[0]) strcat_s(missing, "nothing - this is the test of the message (VIBE_TEST_CPU_CHECK)");
        char brand[64] = "unknown processor";
        int r[4] = {};
        __cpuid(r, static_cast<int>(0x80000000u));
        if (static_cast<unsigned>(r[0]) >= 0x80000004u) {
            __cpuid(reinterpret_cast<int*>(brand), static_cast<int>(0x80000002u));
            __cpuid(reinterpret_cast<int*>(brand + 16), static_cast<int>(0x80000003u));
            __cpuid(reinterpret_cast<int*>(brand + 32), static_cast<int>(0x80000004u));
            brand[48] = 0;
        }
        char msg[640];
        sprintf_s(msg,
                  "Vibe cannot run on this processor.\n\n"
                  "Processor: %s\nMissing: %s\n\n"
                  "The game needs a processor with AVX2 and FMA: Intel Core 4th generation (2013) or newer, "
                  "AMD Ryzen or newer. Every processor that is sold with a ray-tracing graphics card has them.",
                  brand, missing);
        fprintf(stderr, "%s\n", msg);
        char quiet[8] = {};
        if (GetEnvironmentVariableA("VIBE_TEST_CPU_CHECK_QUIET", quiet, sizeof(quiet)) == 0)
            MessageBoxA(nullptr, msg, "Vibe", MB_OK | MB_ICONERROR);
        ExitProcess(3);
    }
};

#pragma warning(push)
#pragma warning(disable : 4074)   // "initializers put in compiler reserved initialization area": meant
#pragma init_seg(compiler)
CpuCheck g_cpu_check;
#pragma warning(pop)

}  // namespace
#endif
