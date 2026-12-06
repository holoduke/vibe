#pragma once
// The bodies' ray-tracing copies come in KINDS (body_rt.cpp, 2026-12-06). Until then everybody's
// copy was the soldier in his kit, skinned with that person's bones: a slender woman, the slim
// man, anybody bare-armed stood INSIDE a copy broader than the skin that was drawn, and the
// sun's rays from her skin met it - shade in ragged blotches that changed with every frame.
// A kind is a body of that build at its barest (what every outfit of the build lies on or
// outside of) plus a head, level of detail 2: a range of body_rt_rest_ / body_rt_skin_ and of
// body_rt_idx_ (indices count from the kind's first vertex).
//   kind 0            the soldier in his kit (players, and build 0 in the kit)
//   kind 1 + build    that build: 0 the soldier's body in a T-shirt, 1 2 6 the men's in swim
//                     shorts, 3 4 5 the women's in a bikini
// A kind whose files are missing has no vertices: kind 0 is used.

#include <cstdint>
#include <vector>

namespace vibe {

struct RtBodyKind { uint32_t vfirst = 0, vcount = 0, ifirst = 0, icount = 0; };
std::vector<RtBodyKind>& rt_body_kinds();      // (body_rt.cpp; filled by player_body.cpp as the meshes are read)

}  // namespace vibe
