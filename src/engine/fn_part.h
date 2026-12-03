#pragma once
// fn_part: a part of a long function compiled as a function of its own.
//
//     vibe::fn_part([&] {
//         ... a stretch of the long function, unchanged; it sees the function's locals ...
//     });
//
// Why: the optimiser's time grows much faster than a function's length. VulkanEngine::render_fx as ONE
// function of 1040 lines made vk_engine/fx.cpp a 39 s compile; in five parts the file takes 4 s
// (2026-12-03, docs/ARCHITECTURE.md "Build speed"). The cost at run time is one call for each part.
// Rules: a part may not `return`, `break` or `continue` out of itself (inside a lambda they mean the
// lambda), and a local that later code needs is declared BEFORE the part, not in it. A function past
// ~300 lines that is slow to compile wants parts - or, better, to be several real functions.
namespace vibe {
template <class F>
__declspec(noinline) void fn_part(F&& f) { f(); }
}  // namespace vibe
