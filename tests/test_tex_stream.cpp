#include "engine/tex_stream.h"
#include "engine/tex_pack.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using namespace vibe::texstream;

namespace {
Item make(uint32_t side, int resident, float want, bool pinned = false) {
    Item it;
    it.w = it.h = side;
    it.mips = vibe::texpack::full_mip_count(side, side);
    it.format = vibe::texpack::kFormatBC7;
    it.tail = tail_level(side, side, it.mips, 256);
    it.resident = resident < 0 ? it.tail : resident;
    it.want = want;
    it.pinned = pinned;
    return it;
}
// the engine's part: every load handed out is in at once
void land(std::vector<Item>& items, const std::vector<Action>& acts) {
    for (const Action& a : acts) { items[size_t(a.item)].resident = a.level; items[size_t(a.item)].target = -1; }
}
uint64_t mb(uint64_t n) { return n << 20; }
}  // namespace

TEST_CASE("texstream: sizes and the tail level", "[texstream]") {
    Item it = make(4096, 0, 0.0f);
    REQUIRE(it.mips == 13);
    REQUIRE(it.tail == 4);                                  // 256 a side
    REQUIRE(bytes_from(it, 0) > bytes_from(it, 1) * 3);     // a level is four times the next
    REQUIRE(bytes_from(it, it.tail) < 100000);              // the tail: under 100 kB
    REQUIRE(bytes_from(it, int(it.mips)) == 0);
    REQUIRE(tail_level(128, 128, 8, 256) == 0);             // a small texture is never cut
}

TEST_CASE("texstream: the level a surface asks for", "[texstream]") {
    // 1 mrad a pixel, one repeat per metre, 1024 texels: a texel per pixel at about a metre
    REQUIRE(lod_for(1.0f, 1.0f / 1024.0f, 1.0f, 1024, 0.0f, 0.0f) == 0.0f);
    REQUIRE(lod_for(4.0f, 1.0f / 1024.0f, 1.0f, 1024, 0.0f, 0.0f) == 2.0f);       // four times as far: two levels coarser
    REQUIRE(lod_for(4.0f, 1.0f / 1024.0f, 1.0f, 1024, -1.0f, 2.0f) == -1.0f);     // the sampler's bias and anisotropy ask for finer
    REQUIRE(lod_for(4.0f, 1.0f / 1024.0f, 0.25f, 4096, 0.0f, 0.0f) == 2.0f);      // a 4 m tile of 4096 = a 1 m tile of 1024
}

TEST_CASE("texstream: raises go by need, most missing levels first", "[texstream]") {
    Planner p;
    p.cfg.max_jobs = 1;
    std::vector<Item> items = { make(4096, -1, 3.2f), make(4096, -1, 0.3f), make(4096, -1, 2.0f), make(4096, -1, kNobody) };
    std::vector<Action> a = p.plan(items, 0.0, 0);
    REQUIRE(a.size() == 1);
    REQUIRE(a[0].item == 1);            // tail 4 -> 0: four levels missing
    REQUIRE(a[0].level == 0);
    REQUIRE(a[0].raise);
    REQUIRE(items[1].target == 0);
    REQUIRE(p.plan(items, 0.1, 1).empty());     // the one job is busy
    land(items, a);
    a = p.plan(items, 0.2, 0);
    REQUIRE(a.size() == 1);
    REQUIRE(a[0].item == 2);            // then 4 -> 2
    land(items, a);
    a = p.plan(items, 0.3, 0);
    REQUIRE(a.size() == 1);
    REQUIRE(a[0].item == 0);            // then 4 -> 3
    REQUIRE(a[0].level == 3);
    land(items, a);
    REQUIRE(p.plan(items, 0.4, 0).empty());     // nobody asked for the fourth: it stays at its tail
    REQUIRE(items[3].resident == items[3].tail);
}

TEST_CASE("texstream: a pinned texture is wanted whole, whoever asks", "[texstream]") {
    Planner p;
    std::vector<Item> items = { make(2048, -1, kNobody, true) };
    land(items, p.plan(items, 0.0, 0));
    REQUIRE(items[0].resident == 0);
    for (int i = 1; i < 100; ++i) REQUIRE(p.plan(items, double(i), 0).empty());
}

TEST_CASE("texstream: the budget is never passed, everything gives up the same levels", "[texstream]") {
    Planner p;
    p.cfg.max_jobs = 64;
    p.cfg.budget_bytes = mb(100);       // six 4096 textures whole would be 128 MB
    std::vector<Item> items;
    for (int i = 0; i < 6; ++i) items.push_back(make(4096, -1, 0.0f));
    for (int t = 0; t < 10; ++t) {
        land(items, p.plan(items, double(t), 0));
        REQUIRE(Planner::resident_bytes(items) <= p.cfg.budget_bytes);
    }
    REQUIRE(p.pressure == 1);
    for (const Item& it : items) REQUIRE(it.resident == 1);     // all at 2048, none whole and none at its tail
}

TEST_CASE("texstream: walking to and fro past a boundary loads once", "[texstream]") {
    Planner p;
    std::vector<Item> items = { make(4096, -1, 2.1f) };
    int loads = 0;
    for (int t = 0; t < 600; ++t) {
        items[0].want = (t / 20) % 2 ? 1.9f : 2.1f;          // a level boundary crossed every 20 ticks
        const std::vector<Action> a = p.plan(items, t * 0.1, 0);
        loads += int(a.size());
        land(items, a);
    }
    REQUIRE(items[0].resident == 1);
    REQUIRE(loads == 2);                                    // 4 -> 2, then 2 -> 1; never dropped again
}

TEST_CASE("texstream: a level is let go only after it was not needed for a while", "[texstream]") {
    Planner p;
    p.cfg.drop_after_s = 6.0f;
    std::vector<Item> items = { make(4096, 0, 0.0f) };
    REQUIRE(p.plan(items, 0.0, 0).empty());
    items[0].want = 3.7f;                                   // walked away
    for (double t = 0.5; t < 6.0; t += 0.5) REQUIRE(p.plan(items, t, 0).empty());
    items[0].want = 0.2f;                                   // and back in time: nothing happened
    REQUIRE(p.plan(items, 6.2, 0).empty());
    items[0].want = 3.7f;
    for (double t = 6.5; t < 12.0; t += 0.5) REQUIRE(p.plan(items, t, 0).empty());
    items[0].want = 5.5f;                                   // still further: the drop goes to the finest level needed in the wait
    REQUIRE(p.plan(items, 12.0, 0).empty());
    const std::vector<Action> a = p.plan(items, 12.8, 0);
    REQUIRE(a.size() == 1);
    REQUIRE_FALSE(a[0].raise);
    REQUIRE(a[0].level == 3);                               // floor(3.7 - margin)
}

TEST_CASE("texstream: room for a raise is made at once from what is not needed", "[texstream]") {
    Planner p;
    p.cfg.budget_bytes = mb(24);
    p.cfg.max_jobs = 4;
    std::vector<Item> items = { make(4096, 0, kNobody), make(4096, -1, 0.0f) };       // the first is whole and nobody needs it
    std::vector<Action> a = p.plan(items, 0.0, 0);
    REQUIRE(a.size() == 1);
    REQUIRE(a[0].item == 0);
    REQUIRE_FALSE(a[0].raise);                              // dropped without its delay
    REQUIRE(Planner::resident_bytes(items) <= p.cfg.budget_bytes);
    land(items, a);
    a = p.plan(items, 0.1, 0);
    REQUIRE(a.size() == 1);
    REQUIRE(a[0].item == 1);
    REQUIRE(a[0].raise);
    land(items, a);
    REQUIRE(items[1].resident == 0);
    REQUIRE(Planner::resident_bytes(items) <= p.cfg.budget_bytes);
}

TEST_CASE("texstream: the pressure comes down only when there is clear room", "[texstream]") {
    Planner p;
    p.cfg.max_jobs = 64;
    p.cfg.drop_after_s = 0.0f;
    std::vector<Item> items;
    for (int i = 0; i < 4; ++i) items.push_back(make(4096, 0, 0.0f));
    const uint64_t whole = Planner::resident_bytes(items);  // ~85 MB
    p.cfg.budget_bytes = whole / 2;                         // another program took video memory
    for (int t = 0; t < 4; ++t) land(items, p.plan(items, double(t), 0));
    REQUIRE(p.pressure == 1);
    REQUIRE(Planner::resident_bytes(items) <= p.cfg.budget_bytes);
    p.cfg.budget_bytes = whole + whole / 20;                // room for all again, but only just: stays
    int loads = 0;
    for (int t = 4; t < 40; ++t) { const auto a = p.plan(items, double(t), 0); loads += int(a.size()); land(items, a); }
    REQUIRE(p.pressure == 1);
    REQUIRE(loads == 0);
    p.cfg.budget_bytes = whole * 2;                         // clear room: sharp again
    for (int t = 40; t < 44; ++t) land(items, p.plan(items, double(t), 0));
    REQUIRE(p.pressure == 0);
    for (const Item& it : items) REQUIRE(it.resident == 0);
}

TEST_CASE("texstream: a budget swinging round the limit does not thrash", "[texstream]") {
    Planner p;
    p.cfg.max_jobs = 64;
    std::vector<Item> items;
    for (int i = 0; i < 8; ++i) items.push_back(make(2048, -1, 0.0f));
    const uint64_t whole = bytes_from(items[0], 0) * 8;
    int loads = 0;
    for (int t = 0; t < 400; ++t) {
        p.cfg.budget_bytes = (t % 2) ? whole - mb(1) : whole + mb(1);       // the driver's budget wobbles each tick
        const auto a = p.plan(items, t * 0.1, 0);
        loads += int(a.size());
        land(items, a);
        REQUIRE(Planner::resident_bytes(items) <= p.cfg.budget_bytes);
    }
    REQUIRE(loads <= 16);               // each texture loaded once or twice, not 400 times
}
