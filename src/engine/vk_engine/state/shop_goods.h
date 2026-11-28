#pragma once
// The mart's goods (vk_engine/shop_goods.cpp): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (shop_). Created on first use and freed by shop_destroy().

#include "engine/vk_engine.h"
#include "game/level.h"

#include <glm/glm.hpp>

#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::ShopState {
    bool tried = false, ok = false;
    // The goods kit (assets/shop/goods.kit): per product its three levels, in its own axes
    // (x its width, y up from what it stands on, z toward its front).
    struct Sku { std::string name, cat; glm::vec3 size{0.0f}; game::LevelMesh lod[3]; };
    std::vector<Sku> kit;
    // Every product on every shelf, once (the fill is deterministic): station-local place.
    struct Item {
        int       sku = 0;
        glm::mat4 m{1.0f};       // its axes and place in the station's coordinates (scale included)
        uint8_t   row = 0;       // 0 the front row, 1, 2 ... behind it
        bool      hidden = false;    // behind others: dropped from the far level
        int       bin = 0;       // which merged part it goes into
    };
    std::vector<Item> items;
    int bins = 0;
    glm::vec3 lo{1e9f}, hi{-1e9f};   // the goods' box in the world
    // A LEVEL PER BIN (3 m of the mart, merged): each bin's level by the eye's distance from its
    // box; a bin's level is merged and put on the GPU when first wanted (one a frame, nearest
    // first) and given back when it has not been drawn for a while. `parts` is what is drawn now:
    // copies of the bins' level parts (they share their buffers and own nothing).
    struct Level { CastleMeshGpu part; bool made = false, empty = false; uint32_t tris = 0, last_used = 0; };
    struct Bin { glm::vec3 lo{1e9f}, hi{-1e9f}; int level = -1; Level lv[3]; };
    std::vector<Bin> bin;
    std::vector<CastleMeshGpu> parts;
    uint32_t tris = 0;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
};

} // namespace vibe
