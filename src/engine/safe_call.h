#pragma once
#include <cstdint>
#include <cstdlib>
// A CALL THAT MAY FAULT (2026-12-03). Third-party decoders (tinyexr) do not check every allocation: with the
// machine short of memory the skybox decode wrote through a null image and the game died at start-up. A decode
// that cannot be trusted is run through safe_call: an access violation inside it ends the call, not the game,
// and the caller takes its fallback. Whatever the call had allocated is lost (a leak, once, of a failed load).
// Rule: only for a self-contained piece of foreign code with a fallback; never to hide a fault of our own.
#ifdef _MSC_VER
#include <excpt.h>
#endif

namespace vibe {

// Runs fn(ctx). False when it faulted (access violation); the function it ran did not finish.
// No C++ objects with destructors in here: a function with __try may not need unwinding.
inline bool safe_call(void (*fn)(void*), void* ctx) noexcept {
#ifdef _MSC_VER
    __try { fn(ctx); return true; }
    __except (GetExceptionCode() == 0xC0000005u ? 1 : 0) { return false; }
#else
    fn(ctx); return true;
#endif
}

// Whether a block of this many bytes can be had right now (taken and given back). A decode that needs it is
// not started when it cannot.
inline bool memory_to_spare(unsigned long long bytes) noexcept {
    if (bytes == 0) return true;
    if (bytes > static_cast<unsigned long long>(SIZE_MAX / 2)) return false;
    void* p = std::malloc(static_cast<size_t>(bytes));
    if (!p) return false;
    std::free(p);
    return true;
}

} // namespace vibe
