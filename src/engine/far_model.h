#pragma once
// A PLACE'S FAR STAND-IN, MADE BY THE PIPELINE (2026-12-07, the engine round; docs/ARCHITECTURE.md "The engine round").
//
// The places with a loader of their own (the airfield, the quarry, the works depot) stream their model in within a few
// kilometres and give it back beyond - and beyond that they were NOTHING: the hangars, the crusher, the depot's sheds
// were gone from the land when seen from the air or across the valley. (The places stream gives every part of the
// level's own places a far version - state/place_stream.h -, Shoreside has its merged far model and the power
// station a far model made by hand.) Here any model gets one by rule: of every group the coarsest of its levels of
// detail (engine/mesh_lod.h) within `max_error` of its surface, only the corners that level uses, and those MERGED
// BY MATERIAL - a place's far stand-in is a handful of parts however many it has close up (the airfield: hundreds of
// groups -> one part a material). Left out: fine detail (a group with show_m: not drawn from far anyway), what sways,
// glass, and what is smaller than `min_size` across (nobody sees a bollard from 2 km). The merged parts get their own
// levels of detail and far cards in make_mesh_part like any part.
// No GPU here: tests/test_far_model.cpp.

#include "game/level.h"

#include <vector>

namespace vibe::far_model {

struct Stats { size_t groups_in = 0, groups_kept = 0, tris_in = 0, tris_out = 0; };

std::vector<game::LevelMesh> build(const std::vector<game::LevelMesh>& parts, float max_error, float min_size, Stats* stats = nullptr);

}  // namespace vibe::far_model
