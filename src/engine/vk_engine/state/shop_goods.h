#pragma once
// The mart's goods (vk_engine/shop_goods.cpp): what the engine holds of them.
//
// Private to the files that implement it - vk_engine.h only knows the name of this struct and
// holds a pointer to it (shop_). Created on first use and freed by shop_destroy().

#include "engine/vk_engine.h"
#include "game/level.h"
#include "engine/mesh_lod.h"

#include <glm/glm.hpp>

#include <future>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

struct VulkanEngine::ShopState {
    bool tried = false, ok = false;
    // The goods kit (assets/shop/goods.kit): per product its three levels, in its own axes
    // (x its width, y up from what it stands on, z toward its front).
    // (`tex`: the atlas it is printed from - kTexGoods for the mart's kit, kTexMall + 1 for the shopping centre's own,
    //  assets/places/mall/mall.kit)
    struct Sku { std::string name, cat; glm::vec3 size{0.0f}; game::LevelMesh lod[3]; int tex = 0; };
    std::vector<Sku> kit;
    // THE SITES (2026-12-10, agent mall2): each a shelf file at its place - the service station's mart, the shopping
    // centre (pkg:mall/mall.shelf at the place `mall`). `reach`: nothing of the site within this of its box -> none of it;
    // `bin_far`: a bin beyond this from the eye is not drawn at all (0: every bin while the site is in reach) - the
    // shopping centre's products are fine detail, drawn within 30 m (struct Site: below).
    // Every product on every shelf, once (the fill is deterministic): its place in the world.
    struct Item {
        int       sku = 0;
        glm::mat4 m{1.0f};       // its axes and place in the world (scale included)
        uint8_t   row = 0;       // 0 the front row, 1, 2 ... behind it
        bool      hidden = false;    // behind others: dropped from the far level
        int       bin = 0;       // which merged part it goes into
    };
    std::vector<Item> items;
    int bins = 0;
    // A LEVEL PER BIN (3 m of the mart, merged): each bin's level by the eye's distance from its
    // box; a bin's level is merged and put on the GPU when first wanted (one a frame, nearest
    // first) and given back when it has not been drawn for a while. `parts` is what is drawn now:
    // copies of the bins' level parts (they share their buffers and own nothing).
    struct Level { CastleMeshGpu part; bool made = false, empty = false; uint32_t tris = 0, last_used = 0; };
    struct Bin { glm::vec3 lo{1e9f}, hi{-1e9f}; int level = -1; Level lv[3]; int site = 0, tex = 0; std::vector<uint32_t> its; };
    std::vector<Bin> bin;
    // A SITE'S FILL is made on a worker (the shopping centre's 112 000 products took 0.75 s on the frame thread): its
    // products and bins (bin numbers its own), and what the log says of it.
    struct Fill { std::vector<Item> items; std::vector<Bin> bins; glm::vec3 lo{1e9f}, hi{-1e9f}; size_t shelves = 0; std::map<std::string, int> per_kind; };
    struct Site {
        std::string name; glm::vec3 origin{0.0f}, lo{1e9f}, hi{-1e9f}; float reach = 400.0f, bin_far = 0.0f, bin_m = 3.0f;
        int state = 0;                  // 0 not filled, 1 its fill is being made, 2 filled (or found empty)
        std::future<Fill> job;
    };
    std::vector<Site> sites;
    // A BIN'S LEVEL, merged on a worker (shop_poll): the mesh, and its coarser index levels when they were made there.
    struct Built { int bin = -1, lv = -1; game::LevelMesh lm; MeshLods lods; bool has_lods = false; };
    std::future<Built> build;        // (one at a time: the nearest bin that wants a level)
    std::vector<CastleMeshGpu> parts;
    uint32_t tris = 0;
    std::vector<std::pair<int, std::vector<CastleMeshGpu>>> retired;
};

} // namespace vibe
