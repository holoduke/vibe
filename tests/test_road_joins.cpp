// The table of road joins and their ruler (engine/road_joins.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include "engine/road_joins.h"

#include <glm/geometric.hpp>

#include <cmath>
#include <set>
#include <vector>

using namespace vibe;
using Catch::Approx;

namespace {
highway::Junction rec(int kind, glm::vec2 j, glm::vec2 w, float k = 1.0f, int tag = 0) {
    highway::Junction J; J.on = true; J.kind = kind; J.j = j; J.w = w; J.k = k; J.tag = tag;
    for (float& h : J.hs) h = 30.0f;
    return J;
}
const road_joins::Join* find(const std::vector<road_joins::Join>& t, const char* name) {
    for (const auto& j : t) if (j.name == name) return &j;
    return nullptr;
}
}  // namespace

TEST_CASE("every junction record gives its joins, at the highway's asphalt edge", "[joins]") {
    using highway::Junction;
    road_joins::Net net;
    net.jn = { rec(Junction::kLane, { 0, 0 }, { -1, 0 }), rec(Junction::kMouth, { 100, 0 }, { -1, 0 }, 1.0f, Junction::kTagAirfield),
               rec(Junction::kMouth, { 200, 0 }, { -1, 0 }, 0.65f, Junction::kTagLaunch), rec(Junction::kGap, { 300, 0 }, { -1, 0 }, 14.0f / 5.5f),
               rec(Junction::kEnd, { 400, 50 }, { 0, 1 }), rec(Junction::kDirtMouth, { 500, 0 }, { 0, -1 }), rec(Junction::kSideMouth, { 600, 0 }, { 1, 0 }),
               rec(Junction::kBay, { 700, 0 }, { 1, 0 }, 3.0f) };
    net.jn[7].hs[0] = 12.0f; net.jn[7].hs[1] = -12.0f;
    net.jn_name = { "", "", "", "", "tower", "", "shoreside", "" };
    const auto t = road_joins::table(net);
    REQUIRE(t.size() == 12);          // (a mouth is two: the highway's edge and the model's road; the station two; a bay two)
    for (const char* n : { "lane_mouth", "airfield_mouth", "airfield_road", "launch_mouth", "launch_road", "station_a", "station_b", "tower_gate", "quarry_mouth", "shoreside_mouth", "bus_bay_a", "bus_bay_b" })
        CHECK(find(t, n) != nullptr);
    const auto* lm = find(t, "lane_mouth");
    REQUIRE(lm);
    CHECK(lm->p.x == Approx(-highway::kPaved)); CHECK(lm->p.z == Approx(0.0f)); CHECK(lm->p.y == Approx(30.0f));
    CHECK(lm->n.x == Approx(-1.0f));
    const auto* sa = find(t, "station_a"); const auto* sb = find(t, "station_b");
    REQUIRE((sa && sb));
    CHECK(sa->p.x == Approx(300.0f - highway::kPaved));
    CHECK(std::abs(sa->p.z - sb->p.z) == Approx(2.0f * 14.0f * 0.55f));      // (either side of the opening's middle, inside it)
    const auto* tg = find(t, "tower_gate");
    REQUIRE(tg);
    CHECK(tg->p.x == Approx(400.0f)); CHECK(tg->p.z == Approx(50.0f)); CHECK(tg->n.y == Approx(1.0f));
    CHECK(tg->b == "mesh");
    const auto* ba = find(t, "bus_bay_a"); const auto* bb = find(t, "bus_bay_b");
    REQUIRE((ba && bb));
    CHECK(ba->p.x == Approx(700.0f + highway::kPaved)); CHECK(bb->p.x == Approx(700.0f - highway::kPaved));
    CHECK(ba->n.x == Approx(1.0f)); CHECK(bb->n.x == Approx(-1.0f));
    CHECK(ba->p.y != ba->p.y);         // (a bay's record holds no height: the caller asks the ground)
    std::set<std::string> names;
    for (const auto& j : t) { CHECK(names.insert(j.name).second); CHECK(glm::length(j.n) == Approx(1.0f)); }
}

TEST_CASE("side roads, ramps and decks: a mouth without a record, an end without one, ends that share a place", "[joins]") {
    using highway::Junction;
    road_joins::Net net;
    road_joins::Road tower; tower.name = "tower"; tower.k = 3.0f / 5.5f;
    tower.first.p = { 7, 60, 0 }; tower.first.dir = { -1, 0 }; tower.last.p = { 100, 66, 0 }; tower.last.dir = { 1, 0 };
    road_joins::Road quarry; quarry.name = "quarry"; quarry.k = highway::kDirtK; quarry.mouth_record = true;
    quarry.first.p = { 0, 20, -7 }; quarry.first.dir = { 0, 1 }; quarry.last.p = { 0, 40, -300 }; quarry.last.dir = { 0, -1 };
    net.side = { tower, quarry };
    net.jn = { rec(Junction::kEnd, { 104, 0 }, { 1, 0 }) }; net.jn_name = { "tower" };
    net.feet = { { "ramp1_foot_a", { 50, 10, 6 }, { 0, 1 }, false } };
    net.spans = { { { 50, 10, 8 }, { 1, 0 }, 3, 4, true }, { { 200, 16, 8 }, { 1, 0 }, 3, 4, false }, { { 201, 16, 8 }, { -1, 0 }, 1, 4, true }, { { 300, 16, 8 }, { 1, 0 }, 1, 4, false },
                  { { 900, 5, 0 }, { -1, 0 }, 0, 0, true }, { { 960, 5, 0 }, { 1, 0 }, 0, 0, false } };
    const auto t = road_joins::table(net);
    const auto* tm = find(t, "tower_mouth");
    REQUIRE(tm);
    CHECK(tm->p.x == Approx(5.5f));    // (the highway's edge: its line begins at 7)
    CHECK(tm->n.x == Approx(1.0f));    // (from the highway into the side road)
    CHECK(find(t, "tower_gate"));
    CHECK(find(t, "tower_end") == nullptr);       // (its end has a record)
    CHECK(find(t, "quarry_mouth") == nullptr);    // (a record's - none in this net - not the line's)
    const auto* qe = find(t, "quarry_end");
    REQUIRE(qe);
    CHECK(qe->a == "dirt");
    CHECK(find(t, "ramp1_foot_a"));
    // the sheet's first end is the ramp's foot; its other end and the flyover's first are one join (sheet | deck)
    int sheets = 0, fly = 0, bridges = 0;
    for (const auto& j : t) { sheets += j.name.rfind("sheet", 0) == 0; fly += j.name.rfind("flyover", 0) == 0; bridges += j.name.rfind("bridge", 0) == 0; }
    CHECK(sheets == 1); CHECK(fly == 1); CHECK(bridges == 2);
    for (const auto& j : t) if (j.name.rfind("sheet", 0) == 0) { CHECK(j.a == "sheet"); CHECK(j.b == "deck"); }
}

TEST_CASE("a join's pictures look at the seam; its patches lie 1 m either side", "[joins]") {
    road_joins::Join j; j.name = "x"; j.p = { 10, 5, 20 }; j.n = { 0, 1 };
    for (int v = 0; v < road_joins::kViews; ++v) {
        const road_joins::Pose P = road_joins::view(j, v, 5.0f);
        const glm::vec3 f(std::sin(P.yaw) * std::cos(P.pitch), std::sin(P.pitch), -std::cos(P.yaw) * std::cos(P.pitch));
        const glm::vec3 to = glm::normalize(j.p - P.eye);
        CHECK(glm::dot(f, to) == Approx(1.0f).margin(1e-4));
        if (v < 4) CHECK(P.eye.y == Approx(5.0f + road_joins::kEyeH)); else CHECK(P.eye.y == Approx(27.0f));
    }
    CHECK(glm::distance(road_joins::view_eye_xz(j, 0), glm::vec2(10, 17)) < 1e-4f);      // across, 3 m, from side A
    CHECK(glm::distance(road_joins::view_eye_xz(j, 3), glm::vec2(18, 20)) < 1e-4f);      // along, 8 m
    glm::vec3 c[8];
    road_joins::patches(j, c);
    glm::vec3 ma(0.0f), mb(0.0f);
    for (int i = 0; i < 4; ++i) { ma += c[i] * 0.25f; mb += c[4 + i] * 0.25f; }
    CHECK(ma.z == Approx(19.0f)); CHECK(mb.z == Approx(21.0f)); CHECK(ma.x == Approx(10.0f));
    for (int i = 0; i < 4; ++i) { CHECK(c[i].z < 20.0f - 0.5f); CHECK(c[4 + i].z > 20.0f + 0.5f); }      // (neither touches the seam)
}

TEST_CASE("the ruler: a patch's colour without its paint, a difference in per cent", "[joins]") {
    const int W = 64, H = 32;
    std::vector<uint8_t> img(size_t(W * H * 3));
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            uint8_t v = x < 32 ? 100 : 110;
            if (x >= 4 && x < 8) v = 255;                // (a painted line through the left patch: a seventh of it)
            for (int k = 0; k < 3; ++k) img[size_t((y * W + x) * 3 + k)] = v;
        }
    const glm::vec2 qa[4] = { { 2, 2 }, { 30, 2 }, { 30, 30 }, { 2, 30 } }, qb[4] = { { 34, 30 }, { 62, 30 }, { 62, 2 }, { 34, 2 } };      // (either winding)
    const road_joins::Stat a = road_joins::patch_stat(img.data(), W, H, qa), b = road_joins::patch_stat(img.data(), W, H, qb);
    CHECK(a.n > 700); CHECK(b.n > 700);
    CHECK(a.rgb[0] == Approx(100.0f).margin(0.6f));      // (the paint does not count)
    CHECK(b.rgb[1] == Approx(110.0f).margin(0.6f));
    const road_joins::Diff d = road_joins::differ(a, b);
    // 100 -> 110 as shown is 0.1274 -> 0.1559 linear: 20 % of their mean
    CHECK(d.lum == Approx(20.1f).margin(0.6f));
    CHECK(d.hue == Approx(0.0f).margin(0.5f));
    CHECK(road_joins::differ(a, a).lum == Approx(0.0f).margin(1e-3));
    road_joins::Stat c = a; c.rgb[2] = 110.0f;           // (bluer, hardly brighter)
    CHECK(road_joins::differ(a, c).hue > 15.0f);
    // a patch outside the picture has no pixels and gives no number
    const glm::vec2 out[4] = { { -50, -50 }, { -40, -50 }, { -40, -40 }, { -50, -40 } };
    CHECK(road_joins::patch_stat(img.data(), W, H, out).n == 0);
}

TEST_CASE("the seam's profile: a step, a dark line, paint left out", "[joins]") {
    using namespace road_joins;
    std::vector<float> g(size_t(kProfNU * kProfNV));
    auto fill = [&](auto f) { for (int iu = 0; iu < kProfNU; ++iu) for (int iv = 0; iv < kProfNV; ++iv) g[size_t(iu * kProfNV + iv)] = f(float(iu - kProfNU / 2) * kProfCell, float(iv - kProfNV / 2) * kProfCell); };
    fill([](float, float) { return 0.10f; });
    Seam s = seam_profile(g.data());
    CHECK(s.n == kProfNU); CHECK(s.step == Approx(0.0f).margin(1e-3)); CHECK(s.line == Approx(0.0f).margin(1e-3));
    // two greys that meet 0.2 m beside where the table has the seam
    fill([](float u, float) { return u < 0.2f ? 0.10f : 0.12f; });
    s = seam_profile(g.data());
    CHECK(s.step == Approx(18.2f).margin(0.5f));        // 200 x 0.02 / 0.22
    CHECK(std::abs(s.line) < 1.0f);                      // (a step is not a line)
    // one grey, a 10 cm stripe in shade on the seam; and dashes of paint across it that must not count
    fill([](float u, float v) { return (u >= 0.0f && u < 0.1f) ? 0.04f : (std::abs(u + 1.0f) < 0.2f && std::fmod(std::abs(v), 0.6f) < 0.25f) ? 0.60f : 0.10f; });
    s = seam_profile(g.data());
    CHECK(s.line == Approx(-60.0f).margin(3.0f));
    CHECK(std::abs(s.step) < 1.0f);
    // a slow change of the road's own (a wheel track's wear over two metres) is neither
    fill([](float u, float) { return 0.10f + 0.005f * u; });
    s = seam_profile(g.data());
    CHECK(std::abs(s.step) < 2.5f); CHECK(std::abs(s.line) < 0.5f);      // (5 % a metre: 2 % over the 40 cm between the two stretches' middles)
    // nothing of the surface in the picture: no number
    fill([](float, float) { return -1.0f; });
    CHECK(seam_profile(g.data()).n == 0);
}

TEST_CASE("a model's paving goes under the ground's road at a fitted join, and only there", "[joins]") {
    using namespace road_joins;
    using highway::Junction;
    Net net;
    net.jn = { rec(Junction::kGap, { 300, 0 }, { -1, 0 }, 14.0f / 5.5f), rec(Junction::kEnd, { 400, 50 }, { 0, 1 }), rec(Junction::kEnd, { 500, 50 }, { 0, 1 }),
               rec(Junction::kMouth, { 100, 0 }, { -1, 0 }, 1.0f, Junction::kTagAirfield), rec(Junction::kMouth, { 200, 0 }, { -1, 0 }, 0.65f, Junction::kTagLaunch) };
    net.jn_name = { "", "shoreside", "depot", "", "" };
    const auto t = table(net);
    // which joins are fitted: a gap, a road's end at a plot, the launch road - not a slab with its own threshold, not the airfield's
    CHECK(find(t, "station_a")->half > 14.0f);
    CHECK(find(t, "shoreside_gate")->half > 0.0f);
    CHECK(find(t, "depot_gate")->half == 0.0f);          // (a concrete yard with its own edge)
    CHECK(find(t, "airfield_mouth")->half == 0.0f);
    CHECK(find(t, "launch_mouth")->half > 0.0f);
    CHECK(find(t, "launch_road")->half == 0.0f);
    const Join& g = *find(t, "shoreside_gate");          // seam at (400, 50), side B toward +z
    CHECK(fit_weight(g, 400.0f, 50.0f) == Approx(1.0f));            // on the seam: all the way down
    CHECK(fit_weight(g, 400.0f, 49.0f) == Approx(1.0f));            // lapping onto the road: the same
    CHECK(fit_weight(g, 400.0f, 50.0f + kFitOut) == Approx(1.0f));
    CHECK(fit_weight(g, 400.0f, 50.0f + kFitIn) == 0.0f);           // a metre inside the model: as it was made
    const float mid = fit_weight(g, 400.0f, 50.0f + 0.5f * (kFitOut + kFitIn));
    CHECK(mid == Approx(0.5f).margin(0.01f));
    float last = 1.0f;                                              // never up again on the way in
    for (float u = 0.0f; u <= 1.2f; u += 0.05f) { const float w = fit_weight(g, 400.0f, 50.0f + u); CHECK(w <= last + 1e-6f); last = w; }
    CHECK(fit_weight(g, 400.0f + g.half + 1.0f, 50.0f) == 0.0f);    // beside the join: not its
    CHECK(fit_weight(g, 400.0f, 44.0f) == 0.0f);                    // far out on the road: somebody else's paving
    CHECK(fit_weight(*find(t, "depot_gate"), 500.0f, 50.0f) == 0.0f);
}

TEST_CASE("a large face is cut where the paving has to bend", "[joins]") {
    using namespace road_joins;
    Join j; j.name = "g"; j.p = { 0, 5, 0 }; j.n = { 1, 0 }; j.half = 10.0f;
    // one quad of a slab from the seam 30 m into the model (two triangles), and one far away that is not this join's
    std::vector<FitVert> v(8);
    const glm::vec3 P[8] = { { -0.3f, 5, -3 }, { 30, 5, -3 }, { 30, 5, 3 }, { -0.3f, 5, 3 }, { 200, 5, -3 }, { 230, 5, -3 }, { 230, 5, 3 }, { 200, 5, 3 } };
    for (int i = 0; i < 8; ++i) { v[size_t(i)].p = P[i]; v[size_t(i)].u = P[i].x; v[size_t(i)].v = P[i].z; }
    std::vector<uint32_t> idx = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
    auto area = [&]() { double a = 0.0; for (size_t i = 0; i + 2 < idx.size(); i += 3) a += 0.5 * glm::length(glm::cross(v[idx[i + 1]].p - v[idx[i]].p, v[idx[i + 2]].p - v[idx[i]].p)); return a; };
    const double a0 = area();
    int cuts = 0;
    for (float c : { kFitIn, 0.5f * (kFitIn + kFitOut), kFitOut }) cuts += fit_cut(j, c, v, idx);
    CHECK(cuts >= 6);
    CHECK(area() == Approx(a0).epsilon(1e-5));                     // nothing lost, nothing added
    int at_in = 0, far_new = 0;
    for (size_t i = 8; i < v.size(); ++i) {
        at_in += std::abs(v[i].p.x - kFitIn) < 1e-4f;
        far_new += v[i].p.x > 100.0f;
        CHECK(v[i].u == Approx(v[i].p.x).margin(1e-3));            // (the attributes carried along the cut edge)
    }
    CHECK(at_in >= 2);
    CHECK(far_new == 0);                                           // (the far quad is whole)
    for (size_t i = 0; i + 2 < idx.size(); i += 3)                 // every face still faces up
        CHECK(glm::cross(v[idx[i + 1]].p - v[idx[i]].p, v[idx[i + 2]].p - v[idx[i]].p).y * glm::cross(P[1] - P[0], P[2] - P[0]).y > 0.0f);
    // no face left that spans the line where the bend ends
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        float lo = 1e9f, hi = -1e9f;
        for (int k = 0; k < 3; ++k) { lo = std::min(lo, v[idx[i + size_t(k)]].p.x); hi = std::max(hi, v[idx[i + size_t(k)]].p.x); }
        if (hi < 100.0f) CHECK(!(lo < kFitIn - 1e-3f && hi > kFitIn + 1e-3f));
    }
}
