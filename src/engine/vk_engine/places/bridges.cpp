// Bridges: where the highway crosses water it used to run on fill - a dam across the river's
// mouth. Those stretches (highway::bridge: the line over ground that is under water) are now
// left open - the shelf is not made there, on the CPU or in the shaders - and a bridge stands
// in its place: a concrete box girder on piers, the road's asphalt and markings on its deck,
// a walkway and a steel railing on either side, lamp posts.
//
// Built once when the world is made (few, small, in home's chart: the whole course lies in
// it), as static meshes with the launch site's. Solid for a walker (boxes a metre long: the
// deck and both parapets) and for a vehicle (highway::deck in its ground patch, jeep.cpp).
#include "engine/vk_engine/internal.h"
#include "engine/highway.h"
#include "engine/bridge_deck.h"
#include "engine/cut_track.h"
#include "engine/ramp_wall.h"
#include "engine/ramp_gore.h"
#include "engine/ramp_taper.h"
#include "engine/road_walk.h"
#include "engine/road_signs.h"
#include "engine/vk_engine/road_tone.h"
#include "engine/terrain.h"
#include "engine/resource.h"
#include "engine/ground_cover.h"
#include "game/level.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <functional>
#include <string>

namespace vibe {

// The highway bridges' colliders in world_.aabbs (a metre of deck and parapet each: thousands with the
// interchange's flyovers). They go into the merged compounds with the tree trunks and the stone bridge's
// (world.cpp, veg_zones.cpp): one physics body each, they overran Jolt's 2048 bodies - the terrain's
// heightfield, made after them, failed, and nothing could be shot or stood on (2026-11-30).
size_t g_hw_bridge_col_begin = 0, g_hw_bridge_col_end = 0;
// THE DECKS AS TRIANGLES (2026-12-05; the owner: "the exit highway ramps at intersection are impossible to drive on.
// like invisible walls", "at the bridge near fuel station there is a weird bump. breaking all cars"). The colliders
// were boxes AXIS-ALIGNED round each metre of deck: on a deck that runs across the axes a box was up to five metres
// longer than its metre, and on a deck that climbs its flat top stood over the road behind it - on the lane's bridge
// (6 %, 34 degrees off the axes) steps of 20 cm under every wheel, on a flyover's low end boxes reaching over the
// next ramp at bumper height; a car (the cage car's wheels ray the static world) rode a saw and met walls nobody
// could see. Now the deck is what is drawn: its top (crown, kerbs, walkways) as triangles 2 m apart from the drawn
// deck's own stations - its overrun onto the land too -, its sides and underside, and each parapet a thin closed
// box. They go to the static world with the stone bridge's deck (world.cpp static_set_triangles). Sheets (a ramp's
// slab on the ground) keep none: the car's patch has them (jeep.cpp deck_of).
std::vector<glm::vec3> g_hw_deck_tris;
// THE PAVEMENTS' FLOOR (engine/road_walk.h Floor; filled by place_road_walks): what people_ground, the player's floor and
// his feet ask - and its triangles are in g_hw_deck_tris too, for the physics.
road_walk::Floor g_road_walk_floor;
const road_walk::Floor& road_walk_floor() { return g_road_walk_floor; }

namespace {
// THE GORES (2026-12-11, agent "junctions"; engine/ramp_gore.h - the rule): asphalt in the wedge where a ramp parts from
// or joins a road (or another ramp), at the two surfaces' heights, with the ramps' sheets' tone; a round nose where the
// wedge grows wider than ramp_gore::kGoreW. VIBE_NO_GORE_PAVING=1: none (the wedge is the ground's verge, as before).
void place_ramp_gores(game::LevelMesh& m, float wl) {
    if (std::getenv("VIBE_NO_GORE_PAVING")) return;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    auto xz = [](glm::vec3 p) { return glm::vec2(p.x, p.z); };
    // the roads a ramp may part from: every line within 60 m of the interchange's ramps (their points on the plan)
    std::vector<std::vector<glm::vec2>> plans;
    std::vector<int> plan_line;
    glm::vec2 lo(1e30f), hi(-1e30f);
    for (int r = 0; r < 4; ++r) { const int li = highway::ramp_line(r); if (li < 0) continue; for (const glm::vec3& p : highway::line_points(li)) { lo = glm::min(lo, xz(p)); hi = glm::max(hi, xz(p)); } }
    if (lo.x > hi.x) return;
    lo -= glm::vec2(60.0f); hi += glm::vec2(60.0f);
    for (int li = 0; li < highway::line_count(); ++li) {
        std::vector<glm::vec2> P;
        const std::vector<glm::vec3>& L = highway::line_points(li);
        for (size_t i = 0; i < L.size(); ++i) {
            const glm::vec2 q = xz(L[i]);
            if (q.x > lo.x && q.y > lo.y && q.x < hi.x && q.y < hi.y) {
                if (P.empty() && i > 0) P.push_back(xz(L[i - 1]));
                P.push_back(q);
            } else if (!P.empty() && (P.back() == xz(L[i - 1]))) { P.push_back(q); break; }      // (one stretch: the ramps lie in one box)
        }
        if (P.size() >= 2) { plans.push_back(std::move(P)); plan_line.push_back(li); }
    }
    // the surface on a line at (x, z): its own crown and fall; a ramp's sheet lies 5 cm over it (bridges' slab)
    auto surf = [&](int li, glm::vec2 q, float& h) {
        if (!highway::line_surface(li, q.x, q.y, h)) return false;
        if (highway::line_is_ramp(li)) h += 0.05f;
        else h = highway::ground(world_ground_height_natural(q.x, q.y, wl, 9), q.x, q.y) + 0.01f;      // (the road in the ground: as drawn)
        return true;
    };
    int n_gores = 0; float area = 0.0f;
    for (int r = 0; r < 4; ++r) {
        const int li = highway::ramp_line(r);
        if (li < 0) continue;
        std::vector<glm::vec2> ramp;
        for (const glm::vec3& p : highway::line_points(li)) ramp.push_back(xz(p));
        std::vector<ramp_gore::Other> others;
        for (size_t k = 0; k < plans.size(); ++k) if (plan_line[k] != li) others.push_back({ &plans[k], highway::kPaved * highway::line_width(plan_line[k]), plan_line[k] });
        const float half = highway::kPaved * highway::line_width(li);
        for (const ramp_gore::Gore& G : ramp_gore::find(ramp, half, others)) {
            // (each station at both surfaces' heights; 15 cm under each paving's edge, so no seam shows; not where the two
            //  lie at different levels - a flyover over the road it crosses)
            struct P3 { glm::vec3 a, b; };
            std::vector<P3> st;
            for (const ramp_gore::Station& S : G.st) {
                const glm::vec2 dir = glm::normalize(S.b - S.a);
                const glm::vec2 a = S.a - dir * 0.15f, b = S.b + dir * 0.15f;
                float ya = 0.0f, yb = 0.0f;
                if (!surf(li, a, ya) || !surf(S.other, b, yb) || std::abs(ya - yb) > 0.5f) { st.clear(); continue; }
                st.push_back({ glm::vec3(a.x, ya, a.y), glm::vec3(b.x, yb, b.y) });
            }
            if (st.size() < 2) continue;
            ++n_gores;
            auto tri = [&](glm::vec3 p0, glm::vec3 p1, glm::vec3 p2) {
                glm::vec3 n = glm::cross(p1 - p0, p2 - p0);
                if (glm::dot(n, n) < 1e-10f) return;
                if (n.y < 0.0f) { std::swap(p1, p2); n = -n; }
                n = glm::normalize(n);
                const uint32_t i0 = uint32_t(m.verts.size());
                for (const glm::vec3& p : { p0, p1, p2 }) m.verts.push_back({ p, n, p.x / 3.0f, p.z / 3.0f });      // (world-anchored: no seam to the sheet)
                m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2 });
                area += 0.5f * glm::length(glm::cross(p1 - p0, p2 - p0));
            };
            for (size_t i = 0; i + 1 < st.size(); ++i) { tri(st[i].a, st[i].b, st[i + 1].b); tri(st[i].a, st[i + 1].b, st[i + 1].a); }
            // the nose: half a circle across the wedge's end, bulging the way the wedge widens
            for (int end = 0; end < 2; ++end) {
                if (!(G.nose_at & (end ? 2 : 1))) continue;
                const P3& E = end ? st.front() : st.back();
                const P3& F = end ? st[1] : st[st.size() - 2];
                const glm::vec3 c = 0.5f * (E.a + E.b);
                const glm::vec3 across = 0.5f * (E.b - E.a);
                glm::vec3 fwd = c - 0.5f * (F.a + F.b); fwd.y = 0.0f;
                if (glm::dot(fwd, fwd) < 1e-6f) continue;
                fwd = glm::normalize(fwd) * glm::length(glm::vec2(across.x, across.z));
                constexpr int kN = 10;
                for (int k = 0; k < kN; ++k) {
                    const float t0 = 3.14159265f * float(k) / float(kN), t1 = 3.14159265f * float(k + 1) / float(kN);
                    const glm::vec3 q0 = c + across * std::cos(t0) + fwd * std::sin(t0), q1 = c + across * std::cos(t1) + fwd * std::sin(t1);
                    tri(c, q0, q1);
                }
            }
        }
    }
    log::infof("[gores] %d paved gores along the interchange's ramps, %.0f m2", n_gores, double(area));
}

// THE PAVEMENTS (2026-12-11, agent "junctions"; engine/road_walk.h - the plan): each road whose rule in home.signs has
// `walk <m>` gets a kerb and a footway either side, round its mouth's corners, dropped where the crossing is. At the
// ground's heights: the kerb's foot on the road as drawn (highway::ground), the footway kKerbH over it, a skirt down
// to the land behind. VIBE_NO_ROAD_WALKS=1: none.
void place_road_walks(game::LevelMesh& kerb_m, game::LevelMesh& walk_m, float wl) {
    if (std::getenv("VIBE_NO_ROAD_WALKS")) return;
    std::ifstream f("assets/world/home.signs", std::ios::binary);
    if (!f) return;
    std::stringstream ss; ss << f.rdbuf();
    road_signs::Rules R; std::string err;
    if (!road_signs::parse(ss.str(), R, &err)) return;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    auto ground = [&](glm::vec2 q) { return highway::ground(world_ground_height_natural(q.x, q.y, wl, 9), q.x, q.y); };
    auto quad = [](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 out, float tile) {
        glm::vec3 n = glm::cross(b - a, d - a);
        if (glm::dot(n, n) < 1e-10f) return;
        n = glm::normalize(n);
        if (glm::dot(n, out) < 0.0f) { std::swap(b, d); n = -n; }
        auto uv = [&](glm::vec3 p) { return std::abs(n.y) > 0.6f ? glm::vec2(p.x, p.z) / tile : (std::abs(n.x) > std::abs(n.z) ? glm::vec2(p.z, p.y) : glm::vec2(p.x, p.y)) / tile; };
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) { const glm::vec2 t = uv(p); m.verts.push_back({ p, n, t.x, t.y }); }
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
    };
    g_road_walk_floor.clear();
    std::vector<cover::Strip> strips;      // (no grass through the paving: engine/ground_cover.h)
    int n_roads = 0; float len = 0.0f;
    for (const road_signs::RoadRule& rr : R.roads) {
        if (rr.walk <= 0.0f) continue;
        // (the file's road names: highway_furniture.cpp signs_make - and any road id)
        const int li = rr.name == "tower_road" ? highway::tower_road_line() : rr.name == "hospital_road" ? highway::hospital_road_line()
                     : rr.name == "quarry_road" ? highway::quarry_road_line() : highway::road_line(rr.name);
        if (li < 0) continue;
        std::vector<glm::vec2> road;
        const std::vector<glm::vec3> pts = li == highway::tower_road_line() ? highway::tower_road_to_gate() : highway::line_points(li);      // (the tower's: to its gate)
        for (const glm::vec3& p : pts) road.push_back(glm::vec2(p.x, p.z));
        road_walk::Mouth M;
        for (const highway::Junction& J : highway::junctions())
            if (J.on && J.kind == highway::Junction::kSideMouth && J.line == li) {
                M.on = true; M.j = J.j; M.w = J.w; M.half = highway::kPaved * J.k; M.main_half = highway::kPaved * J.km; M.r = J.flare > 0.0f ? J.flare : highway::kJnFlare;
            }
        M.half = highway::kPaved * highway::line_width(li);
        ++n_roads;
        for (const road_walk::Kerb& K : road_walk::kerbs(road, M.half, M)) {
            // per point: the kerb's foot, the footway's outer edge (away from the asphalt), their heights
            struct Q { glm::vec3 foot, top_in, top_out, base_out; };
            std::vector<Q> q;
            for (size_t i = 0; i < K.p.size(); ++i) {
                const glm::vec2 t = glm::normalize(K.p[std::min(i + 1, K.p.size() - 1)] - K.p[i > 0 ? i - 1 : 0]);
                glm::vec2 o(-t.y, t.x);
                if (highway::distance(K.p[i].x + o.x * 0.6f, K.p[i].y + o.y * 0.6f) < highway::distance(K.p[i].x - o.x * 0.6f, K.p[i].y - o.y * 0.6f)) o = -o;      // (outward: away from the paving)
                const glm::vec2 out = K.p[i] + o * rr.walk;
                const float yf = ground(K.p[i]) + 0.005f;
                const float yt = yf + road_walk::kKerbH + (road_walk::kDropH - road_walk::kKerbH) * K.drop[i];
                const float yo = ground(out);
                q.push_back({ glm::vec3(K.p[i].x, yf - 0.05f, K.p[i].y), glm::vec3(K.p[i].x, yt, K.p[i].y), glm::vec3(out.x, std::max(yt, yo + 0.02f), out.y), glm::vec3(out.x, std::min(yo, yt) - 0.1f, out.y) });
            }
            for (size_t i = 0; i + 1 < q.size(); ++i) {
                const Q& A = q[i]; const Q& B = q[i + 1];
                const glm::vec3 inward = glm::normalize(A.top_in - A.top_out);
                quad(kerb_m, A.foot, B.foot, B.top_in, A.top_in, inward, 1.0f);                       // the kerb's face, to the road
                quad(walk_m, A.top_in, B.top_in, B.top_out, A.top_out, up, 1.8f);                     // the footway
                quad(kerb_m, A.top_out, B.top_out, B.base_out, A.base_out, -inward, 1.0f);            // its back, down to the land
                // SOLID (2026-12-11): the footway's top is a floor (road_walk::Floor) and, with the kerb's face, triangles of the
                // static world (g_hw_deck_tris: a wheel climbs the kerb or is held by it, a bolt strikes it, an NPC's foot ray
                // finds the paving); and no grass grows through it - a strip of the ground-cover registry, its middle line.
                g_road_walk_floor.add_quad(A.top_in, B.top_in, B.top_out, A.top_out);
                const auto solid = [](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 out) {      // (wound to face `out`)
                    if (glm::dot(glm::cross(b - a, c - a), out) < 0.0f) std::swap(b, c);
                    g_hw_deck_tris.push_back(a); g_hw_deck_tris.push_back(b); g_hw_deck_tris.push_back(c);
                };
                solid(A.top_in, B.top_in, B.top_out, up); solid(A.top_in, B.top_out, A.top_out, up);
                solid(A.foot, B.foot, B.top_in, inward); solid(A.foot, B.top_in, A.top_in, inward);
                {
                    cover::Strip st;
                    st.a = 0.5f * glm::vec2(A.top_in.x + A.top_out.x, A.top_in.z + A.top_out.z);
                    st.b = 0.5f * glm::vec2(B.top_in.x + B.top_out.x, B.top_in.z + B.top_out.z);
                    st.half = 0.5f * rr.walk + 0.1f;          // (and the back's skirt)
                    strips.push_back(st);
                }
                len += glm::distance(A.top_in, B.top_in);
            }
        }
    }
    cover::home().set("road_walks", strips);
    if (n_roads) log::infof("[walks] pavements along %d road(s), %.0f m of kerb", n_roads, double(len));
}

// THE INTERCHANGE'S RETAINING WALLS (2026-12-11, terr3; engine/ramp_wall.h - the rule, docs/ARCHITECTURE.md). Along every
// ramp where it lies on the ground (not on a flyover's deck), each side every 2 m: the ground as drawn across it; where
// it falls steeply from the ramp's level to a lower road's shelf, a concrete block from the asphalt's edge out to the
// wall's face, level with the ramp, a parapet on its outer edge, its face down into the lower ground. Built once with
// the bridges (a few hundred metres of wall, in home's chart). Solid: boxes for walkers and bolts, triangles (top and
// face) for the cars (g_hw_deck_tris).
// VIBE_NO_RAMP_WALLS=1: none (the bank as the ground draws it, to compare).
template <class Boxes>
void place_ramp_walls(game::LevelMesh& m, Boxes& boxes, float wl) {
    if (std::getenv("VIBE_NO_RAMP_WALLS")) return;      // VIBE_NO_RAMP_WALLS=1: no retaining walls along the interchange's ramps (the bank the ground draws, to compare)
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 out, float tile, bool solid) {
        glm::vec3 n = glm::cross(b - a, d - a);
        if (glm::dot(n, n) < 1e-10f) return;
        n = glm::normalize(n);
        if (glm::dot(n, out) < 0.0f) { std::swap(b, d); n = -n; }
        // (texture by the metre across the quad's two larger extents: world-anchored, no seams between segments)
        auto uv = [&](glm::vec3 p) { return std::abs(n.y) > 0.6f ? glm::vec2(p.x, p.z) / tile : (std::abs(n.x) > std::abs(n.z) ? glm::vec2(p.z, p.y) : glm::vec2(p.x, p.y)) / tile; };
        const uint32_t i0 = uint32_t(m.verts.size());
        for (const glm::vec3& p : { a, b, c, d }) { const glm::vec2 t = uv(p); m.verts.push_back({ p, n, t.x, t.y }); }
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
        if (solid) for (const glm::vec3& p : { a, b, c, a, c, d }) g_hw_deck_tris.push_back(p);
    };
    const float cf_edge = highway::cross_fall(highway::kPaved);
    int n_walls = 0; float len = 0.0f;
    for (int r = 0; r < 4; ++r) {
        const int li = highway::ramp_line(r);
        if (li < 0) continue;
        const float k = highway::line_width(li), edge = highway::kPaved * k;
        float s_lo = 0.0f, s_hi = 0.0f;
        if (!highway::road_range(highway::road_id(li), s_lo, s_hi)) continue;
        auto on_deck = [&](float s) {
            for (int b = 0; b < highway::span_count(); ++b) {
                int l; float a0, a1; highway::span(b, l, a0, a1);
                if (l == li && highway::span_kind(b) == 1 && s >= a0 - 2.0f && s <= a1 + 2.0f) return true;
            }
            return false;
        };
        struct St { glm::vec3 p; glm::vec3 rr, t; ramp_wall::Wall w; };
        for (float sd : { -1.0f, 1.0f }) {
            std::vector<St> run;
            auto flush = [&]() {
                if (run.size() >= 2) {
                    ++n_walls;
                    for (size_t i = 0; i < run.size(); ++i) {
                        const St& A = run[i];
                        const glm::vec3 in_a = A.p + A.rr * (edge - 0.05f), out_a = A.p + A.rr * A.w.face, par_a = A.p + A.rr * (A.w.face - ramp_wall::kParapetW);
                        if (i == 0 || i + 1 == run.size()) {       // an end: closed across
                            const glm::vec3 o = i == 0 ? -A.t : A.t;
                            quad(glm::vec3(in_a.x, A.w.foot, in_a.z), glm::vec3(out_a.x, A.w.foot, out_a.z), glm::vec3(out_a.x, A.w.top + ramp_wall::kParapet, out_a.z), glm::vec3(in_a.x, A.w.top, in_a.z), o, 4.0f, false);
                        }
                        if (i + 1 == run.size()) break;
                        const St& B = run[i + 1];
                        const glm::vec3 in_b = B.p + B.rr * (edge - 0.05f), out_b = B.p + B.rr * B.w.face, par_b = B.p + B.rr * (B.w.face - ramp_wall::kParapetW);
                        auto at = [](glm::vec3 q, float y) { return glm::vec3(q.x, y, q.z); };
                        quad(at(in_a, A.w.top), at(in_b, B.w.top), at(par_b, B.w.top), at(par_a, A.w.top), up, 4.0f, true);                                  // the top
                        quad(at(par_a, A.w.top), at(par_b, B.w.top), at(par_b, B.w.top + ramp_wall::kParapet), at(par_a, A.w.top + ramp_wall::kParapet), -A.rr, 4.0f, true);      // the parapet's inner face
                        quad(at(par_a, A.w.top + ramp_wall::kParapet), at(par_b, B.w.top + ramp_wall::kParapet), at(out_b, B.w.top + ramp_wall::kParapet), at(out_a, A.w.top + ramp_wall::kParapet), up, 4.0f, false);   // its top
                        quad(at(out_a, A.w.foot), at(out_b, B.w.foot), at(out_b, B.w.top + ramp_wall::kParapet), at(out_a, A.w.top + ramp_wall::kParapet), A.rr, 4.0f, true);    // the face
                        quad(at(in_a, A.w.foot), at(in_b, B.w.foot), at(in_b, B.w.top), at(in_a, A.w.top), -A.rr, 4.0f, false);                          // the inner side, under the sheet's skirt
                        glm::vec3 lo = glm::min(glm::min(in_a, in_b), glm::min(out_a, out_b)), hi = glm::max(glm::max(in_a, in_b), glm::max(out_a, out_b));
                        boxes.push_back({ glm::vec3(lo.x, std::min(A.w.foot, B.w.foot), lo.z), glm::vec3(hi.x, std::min(A.w.top, B.w.top) - 0.03f, hi.z) });
                        // (the parapet: its own thin box, so a walker on the ramp is held by it and not by the whole block's box)
                        const glm::vec3 pl = glm::min(glm::min(par_a, par_b), glm::min(out_a, out_b)), ph = glm::max(glm::max(par_a, par_b), glm::max(out_a, out_b));
                        boxes.push_back({ glm::vec3(pl.x, std::min(A.w.top, B.w.top) - 0.03f, pl.z), glm::vec3(ph.x, std::max(A.w.top, B.w.top) + ramp_wall::kParapet, ph.z) });
                        len += glm::distance(A.p, B.p);
                    }
                }
                run.clear();
            };
            for (float s = s_lo + 1.0f; s <= s_hi - 1.0f; s += 2.0f) {
                glm::vec3 p; glm::vec2 d;
                if (!highway::point_on(li, s, p, d)) { flush(); continue; }
                const bool deck = on_deck(s);
                if (deck && run.empty()) continue;      // (under a deck only as the continuation of a wall begun on the ground)
                const glm::vec3 rr = glm::vec3(-d.y, 0.0f, d.x) * sd, t(d.x, 0.0f, d.y);
                const float o0 = edge + 0.1f;
                // (the face keeps off another road's verge: the first offset where a road that is not a ramp is nearer than kRoadClear)
                float face_at = -1.0f;
                std::vector<float> g;
                for (float o = o0; o <= o0 + 16.0f; o += ramp_wall::kStep) {
                    const glm::vec3 q = p + rr * o;
                    g.push_back(world_drawn_ground_height(q.x, q.z, wl, 9));
                    float dd, hh, ss; int l = -1;
                    if (face_at < 0.0f && highway::nearest(q.x, q.z, 12.0f, dd, hh, ss, l) && l != li && !highway::line_is_ramp(l) &&
                        std::abs(dd) * highway::line_width(l) < ramp_wall::kRoadClear) face_at = o;
                }
                // (under a flyover's first metres the field still holds the ramp's shelf - bridge_deck.h kShelfIn - and the step to
                //  the other road goes on under the deck: the wall follows it there, its top at that ground's level, not the deck's)
                float y = p.y + 0.05f - cf_edge;
                if (deck) y = std::min(y, std::max({ g[0], g[1], g[2] }));
                const ramp_wall::Wall w = ramp_wall::find(g, o0, y, face_at);
                if (!w.on) { flush(); continue; }
                run.push_back({ p, rr, t, w });
            }
            flush();
        }
    }
    log::infof("[ramp walls] %d retaining walls along the interchange's ramps, %.0f m", n_walls, double(len));
}
}  // namespace

void VulkanEngine::place_bridges() {
    g_hw_deck_tris.clear();
    g_hw_bridge_col_begin = g_hw_bridge_col_end = world_.aabbs.size();
    struct ColEnd { decltype(world_.aabbs)* v; ~ColEnd() { g_hw_bridge_col_end = v->size(); } };
    const int nb = highway::span_count();
    if (nb <= 0) return;
    const ColEnd col_end{ &world_.aabbs };
    auto start = [](int tex, glm::vec3 tint, glm::vec4 emissive = glm::vec4(0.0f)) {
        game::LevelMesh m;
        m.tex_albedo = m.tex_normal = tex;
        m.tint = tint; m.fallback = tex >= 0 ? tint * 0.25f : tint;
        m.relief = 0.0f;
        m.emissive = glm::vec3(emissive); m.full_emissive = emissive.a > 0.5f;
        return m;
    };
    game::LevelMesh asphalt = start(kTexAsphalt, kRoadMeshTint);      // (the tone the road in the ground has)
    game::LevelMesh sheet_asphalt = start(kTexAsphalt, kRoadSheetTint);      // (a ramp's sheet: lying in the open it read lighter than the road in the ground beside it)
    game::LevelMesh concrete = start(24, glm::vec3(1.04f, 1.03f, 1.0f));
    game::LevelMesh paint = start(-1, glm::vec3(0.80f, 0.80f, 0.77f));
    game::LevelMesh steel = start(-5, glm::vec3(0.34f, 0.35f, 0.37f));
    game::LevelMesh lamp = start(-1, glm::vec3(1.0f, 0.96f, 0.86f), glm::vec4(2.6f, 2.4f, 2.0f, 1.0f));

    // A quad a-b-c-d whose face looks the way `out` points. uv: (ua, va) .. (ub, vb) over it.
    auto quad = [](game::LevelMesh& m, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d, glm::vec3 out, glm::vec2 uv0, glm::vec2 uv1) {
        glm::vec3 n = glm::cross(b - a, d - a);
        if (glm::dot(n, n) < 1e-10f) n = glm::cross(b - a, c - a);      // (a and d in one point: a deck's tapered end)
        if (glm::dot(n, n) < 1e-10f) return;
        n = glm::normalize(n);
        glm::vec2 ta(uv0.x, uv0.y), tb(uv0.x, uv1.y), tc(uv1.x, uv1.y), td(uv1.x, uv0.y);
        if (glm::dot(n, out) < 0.0f) { std::swap(b, d); std::swap(tb, td); n = -n; }
        const uint32_t i0 = uint32_t(m.verts.size());
        m.verts.push_back({ a, n, ta.x, ta.y }); m.verts.push_back({ b, n, tb.x, tb.y });
        m.verts.push_back({ c, n, tc.x, tc.y }); m.verts.push_back({ d, n, td.x, td.y });
        m.idx.insert(m.idx.end(), { i0, i0 + 1, i0 + 2, i0, i0 + 2, i0 + 3 });
    };
    // A box given by its centre and three half-axes.
    auto obox = [&](game::LevelMesh& m, glm::vec3 c, glm::vec3 ax, glm::vec3 ay, glm::vec3 az, float tile) {
        const glm::vec2 u0(0.0f), u1(glm::length(ax) * 2.0f / tile, glm::length(ay) * 2.0f / tile), u2(glm::length(az) * 2.0f / tile, glm::length(ay) * 2.0f / tile);
        quad(m, c + az - ax - ay, c + az - ax + ay, c + az + ax + ay, c + az + ax - ay, az, u0, glm::vec2(u1.y, u1.x));
        quad(m, c - az - ax - ay, c - az - ax + ay, c - az + ax + ay, c - az + ax - ay, -az, u0, glm::vec2(u1.y, u1.x));
        quad(m, c + ax - az - ay, c + ax - az + ay, c + ax + az + ay, c + ax + az - ay, ax, u0, glm::vec2(u2.y, u2.x));
        quad(m, c - ax - az - ay, c - ax - az + ay, c - ax + az + ay, c - ax + az - ay, -ax, u0, glm::vec2(u2.y, u2.x));
        quad(m, c + ay - ax - az, c + ay - ax + az, c + ay + ax + az, c + ay + ax - az, ay, u0, glm::vec2(u2.x, u1.x));
        quad(m, c - ay - ax - az, c - ay - ax + az, c - ay + ax + az, c - ay + ax - az, -ay, u0, glm::vec2(u2.x, u1.x));
    };
    struct St { glm::vec3 p; glm::vec3 t, r; float s; float w = 1.0f; float f[2] = { 1.0f, 1.0f }; };      // w: a deck's end taper (bridge_deck::end_taper);      // f: a slip lane's taper - the share of its half width paved on the -r / +r side (engine/ramp_taper.h)
    // THE TAPERS (2026-12-12; engine/ramp_taper.h): where a ramp begins or ends as a lane on the course's or the south
    // highway's shoulder its sheet's outer edge runs out from the road's edge line over 50 m (it began square).
    // VIBE_NO_RAMP_TAPER=1: square ends, as before.
    static const bool no_taper = std::getenv("VIBE_NO_RAMP_TAPER") != nullptr;      // VIBE_NO_RAMP_TAPER=1: a slip lane's sheet begins and ends square at full width, as before 2026-12-12 (a before / after picture)
    std::vector<glm::vec2> taper_road_pts[2];
    std::vector<ramp_taper::Road> taper_roads;
    {
        const char* ids[2] = { "course", "south" };
        for (int q = 0; q < 2; ++q) {
            const int rl = highway::road_line(ids[q]);
            if (rl < 0) continue;
            for (const glm::vec3& p : highway::line_points(rl)) taper_road_pts[q].push_back(glm::vec2(p.x, p.z));
            taper_roads.push_back({ &taper_road_pts[q], highway::kPaved * highway::line_width(rl), highway::line_width(rl) });
        }
    }
    const float cf_road = highway::cross_fall(highway::kPaved);       // the asphalt's edge lies this far under the crown
    // THE RAMPS' MARKINGS ARE PAINT (2026-12-11; engine/road_paint.h): their edge lines are in assets/world/home.paint, which
    // vibe_roadbake writes with the gores where they leave and join the course and the south highway; here only the
    // other decks' and sheets' lines are made. With VIBE_NO_PAINT=1, or without the file, the ramps keep their mesh lines.
    const char* no_paint = std::getenv("VIBE_NO_PAINT");
    const bool ramps_painted = !(no_paint && std::atoi(no_paint) != 0) && res::exists("asset:world/home.paint");
    for (int b = 0; b < nb; ++b) {
        float s0 = 0.0f, s1 = 0.0f;
        int line = 0;
        highway::span(b, line, s0, s1);
        // A SLIP LANE or a COVER (highway.cpp Span::kind 2, 3): a sheet of asphalt on the ground - its surface, a
        // skirt down either edge, its paint; no girder, parapet, pier or lamp.
        const int   kind = highway::span_kind(b);
        const bool  slab = kind >= 2;
        // A road's bridge is as wide as the road (highway.h add_line: `width`): the coast
        // road's has 5.5 m of asphalt each side of the crown and a walkway of 1.1 m; a lane's
        // has its 2 m, a kerb to keep a wheel on it, and no walkway, lamps or centre line.
        const float wk = highway::line_width(line);
        const bool  lane = wk < 0.75f;
        const bool  cut = std::abs(wk - highway::kCutK) < 0.005f;      // (the hill track's: a plain concrete deck - no asphalt, no paint)
        const float kPave = highway::kPaved * wk;
        // [roads 2026-12-05] (a cut track's deck falls as its bed does - cut_track::fall, highway::deck: with the highway's 2 %
        //  its edge lay 4 cm under the track's bed where the deck runs onto the land)
        const float cf = cut ? cut_track::fall(kPave, wk) : cf_road;
        const float kHalf = kPave + (lane ? 0.55f : 1.1f);
        const float kWeb0 = kHalf * 0.5f, kWeb1 = kHalf * 0.36f, kDeep = lane ? 1.35f : 2.25f;
        auto point_along = [&](float s, glm::vec3& p, glm::vec2& d) { return highway::point_on(line, s, p, d); };
        std::vector<St> st;
        // (The deck runs 6 m onto the land at either end, a hair above the road there: the
        //  road in the ground fades out over the last metres before the span, and the
        //  two never met - a gap of grass and a dark line across the lanes.)
        const float kOn = slab ? 0.5f : 6.0f;
        for (float s = s0 - kOn; s <= s1 + kOn + 0.01f; s += 2.0f) {
            glm::vec3 p; glm::vec2 d;
            if (!point_along(s, p, d)) continue;
            // (a sheet lies 5 cm over the ground's road - and where it ENDS on a road that was a lip across the lanes, a dark
            //  line with a shadow under it (the south highway's first metres, 2026-12-11): over its last 8 m it comes down to
            //  1 cm, as a deck's overrun does. VIBE_SHEET_LIP=1: the lip as before)
            static const bool sheet_lip = std::getenv("VIBE_SHEET_LIP") != nullptr;      // VIBE_SHEET_LIP=1: a ramp's asphalt sheet ends 5 cm over the road it joins, as before 2026-12-11 (a before / after picture)
            const float to_end = std::min(s - (s0 - kOn), (s1 + kOn) - s);
            p.y += slab ? 0.05f * (sheet_lip ? 1.0f : glm::clamp(to_end / 8.0f, 0.2f, 1.0f)) : 0.03f * glm::clamp(to_end / 2.0f, 0.35f, 1.0f);
            // THE DECK'S ENDS (2026-12-12, terr3; bridge_deck.h end_taper): over its overrun onto the land the walkway narrows to
            // nothing, the kerb sinks into the asphalt and the railing comes down to the deck - the deck was a box cut off
            // square across the road, its walkways, fascias and rails ending in mid-air beside the road in the ground.
            // VIBE_SQUARE_DECK_ENDS=1: as before.
            static const bool square_ends = std::getenv("VIBE_SQUARE_DECK_ENDS") != nullptr;      // VIBE_SQUARE_DECK_ENDS=1: a bridge's or flyover's deck ends square, walkway and railing at full size to its last metre, as before 2026-12-12 (a before / after picture)
            const float w = slab || square_ends ? 1.0f : bridge_deck::end_taper(s0 - kOn, s1 + kOn, kOn, s);
            st.push_back({ p, glm::vec3(d.x, 0.0f, d.y), glm::vec3(-d.y, 0.0f, d.x), s, w });
        }
        if (st.size() < 3) continue;
        if (slab && !no_taper && highway::line_is_ramp(line)) {
            std::vector<glm::vec2> rp;
            for (const glm::vec3& p : highway::line_points(line)) rp.push_back(glm::vec2(p.x, p.z));
            const ramp_taper::Ramp tp = ramp_taper::make(rp, kPave, taper_roads);
            if (tp.end[0].on || tp.end[1].on)
                for (St& S : st) for (int q = 0; q < 2; ++q) S.f[q] = tp.half_at(glm::vec2(S.p.x, S.p.z), q ? 1.0f : -1.0f) / kPave;
        }
        // (a slip lane: the side the road it runs beside is on - the line between the two is a broken one)
        // (per station: +1 / -1 the side a road runs close beside it on, 0 none)
        auto inner_at = [&](const St& M) {
            if (!slab) return 0.0f;
            for (float sd : { -1.0f, 1.0f }) {
                float d1, h1, a1; int l1 = 0;
                const glm::vec3 q = M.p + M.r * (sd * (kPave + 1.2f));
                if (highway::nearest(q.x, q.z, 8.0f, d1, h1, a1, l1) && l1 != line && !highway::line_is_ramp(l1) && std::abs(d1) * highway::line_width(l1) < highway::kPaved - 0.2f) return sd;
            }
            return 0.0f;
        };
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        // -- the deck, station to station: each profile segment a strip --
        struct Seg { float o0, y0, o1, y1; int mat; glm::vec2 out; float tile; };       // (offset across, height from the crown)
        // (per station: `w` 1 the whole section, toward 0 the walkway's width and the kerb's height go to nothing)
        auto prof_at = [&](float w) {
        std::vector<Seg> prof;
        const float kHalf_w = kPave + (kHalf - kPave) * w, kerb_w = 0.15f * w;
        for (float sd : { -1.0f, 1.0f }) {
            prof.push_back({ 0.0f, 0.0f, sd * kPave, -cf, cut ? 1 : 0, { 0.0f, 1.0f }, 3.0f });              // asphalt (a cut track: concrete)
            if (slab) { prof.push_back({ sd * kPave, -cf, sd * kPave, -cf - 0.5f, 0, { sd, 0.0f }, 3.0f }); continue; }
            prof.push_back({ sd * kPave, -cf, sd * kPave, -cf + kerb_w, 1, { -sd, 0.0f }, 4.0f }); // kerb
            prof.push_back({ sd * kPave, -cf + kerb_w, sd * kHalf_w, -cf + kerb_w, 1, { 0.0f, 1.0f }, 4.0f });  // walkway
            prof.push_back({ sd * kHalf_w, -cf + kerb_w, sd * kHalf_w, -0.62f, 1, { sd, 0.0f }, 4.0f });                   // fascia
            prof.push_back({ sd * kHalf_w, -0.62f, sd * kWeb0, -0.86f, 1, { 0.0f, -1.0f }, 4.0f });                     // cantilever soffit
            prof.push_back({ sd * kWeb0, -0.86f, sd * kWeb1, -kDeep, 1, { sd, -0.2f }, 4.0f });                       // the girder's web
            prof.push_back({ sd * kWeb1, -kDeep, 0.0f, -kDeep, 1, { 0.0f, -1.0f }, 4.0f });                           // its bottom
        }
        return prof;
        };
        for (size_t i = 0; i + 1 < st.size(); ++i) {
            const St& A = st[i]; const St& B = st[i + 1];
            const std::vector<Seg> prof = prof_at(std::max(A.w, B.w)), prof_a = prof_at(A.w), prof_b = prof_at(B.w);
            for (size_t gi = 0; gi < prof.size(); ++gi) {
                const Seg& g = prof[gi]; const Seg& ga = prof_a[gi]; const Seg& gb = prof_b[gi];
                game::LevelMesh& m = g.mat == 0 ? (slab ? sheet_asphalt : asphalt) : concrete;
                // (a slip lane's taper: that side's half narrower - its edge and skirt move in, on the same cross fall)
                const int   hs = (g.o1 != 0.0f ? g.o1 : g.o0) > 0.0f ? 1 : 0;
                const float fa = A.f[hs], fb = B.f[hs];
                auto ty = [&](float y, float f) { return y == 0.0f ? 0.0f : y + cf * (1.0f - f); };
                // (... and a deck's end: each station its own section - ga, gb)
                const glm::vec3 a0 = A.p + A.r * (ga.o0 * fa) + up * ty(ga.y0, fa), a1 = A.p + A.r * (ga.o1 * fa) + up * ty(ga.y1, fa);
                const glm::vec3 b0 = B.p + B.r * (gb.o0 * fb) + up * ty(gb.y0, fb), b1 = B.p + B.r * (gb.o1 * fb) + up * ty(gb.y1, fb);
                const float w0 = (std::abs(g.o0) + std::abs(g.y0)) / g.tile, w1 = w0 + glm::distance(a0, a1) / g.tile;
                quad(m, a0, b0, b1, a1, A.r * g.out.x + up * g.out.y, glm::vec2(w0, A.s / g.tile), glm::vec2(w1, B.s / g.tile));
            }
            // markings: the edge lines, and the centre line's dashes (4 m in every 12)
            for (float sd : { -1.0f, 1.0f }) {
                if (cut || (ramps_painted && highway::line_is_ramp(line))) break;
                if (const float inner = inner_at(A); inner != 0.0f && sd == inner && (i % 3) != 0) continue;
                const float o0 = sd * (lane ? kPave - 0.31f : 5.02f), o1 = sd * (lane ? kPave - 0.21f : 5.17f), y = -highway::cross_fall(5.1f) + 0.012f;
                quad(paint, A.p + A.r * o0 + up * y, B.p + B.r * o0 + up * y, B.p + B.r * o1 + up * y, A.p + A.r * o1 + up * y, up, glm::vec2(0.0f), glm::vec2(1.0f));
            }
            if (!lane && std::fmod(std::abs(A.s) + 6000.0f, 12.0f) < 4.0f)
                quad(paint, A.p - A.r * 0.075f + up * 0.012f, B.p - B.r * 0.075f + up * 0.012f, B.p + B.r * 0.075f + up * 0.012f, A.p + A.r * 0.075f + up * 0.012f, up, glm::vec2(0.0f), glm::vec2(1.0f));
            // the railing: a post every 2 m, a hand rail and two below it
            for (float sd : { -1.0f, 1.0f }) {
                if (slab) break;
                // (at a deck's end the railing comes down with the taper: it stands on what is left of the walkway, its height by w)
                auto rail_foot = [&](const St& P) {
                    const float hw = kPave + (kHalf - kPave) * P.w;
                    return P.p + P.r * (sd * (hw - std::min(0.16f, 0.5f * (hw - kPave) + 0.08f))) + up * (-cf + 0.15f * P.w);
                };
                const glm::vec3 a = rail_foot(A), bb = rail_foot(B);
                if (A.w > 0.05f) obox(steel, a + up * (0.55f * A.w), A.r * 0.035f, up * (0.55f * A.w), A.t * 0.035f, 1.0f);
                if (std::max(A.w, B.w) < 0.05f) continue;
                for (const glm::vec2 rl : { glm::vec2(1.10f, 0.04f), glm::vec2(0.72f, 0.02f), glm::vec2(0.36f, 0.02f) }) {
                    const glm::vec3 ra = a + up * (rl.x * A.w), rb = bb + up * (rl.x * B.w);
                    const glm::vec3 mid = 0.5f * (ra + rb), half = 0.5f * (rb - ra);
                    const glm::vec3 across = glm::normalize(glm::cross(up, half));
                    obox(steel, mid, across * rl.y, glm::normalize(glm::cross(half, across)) * rl.y, half, 1.0f);
                }
            }
        }
        // -- the ends of the girder, the abutments, the piers --
        for (const St* e : { &st[std::min<size_t>(3, st.size() - 1)], &st[st.size() - 1 - std::min<size_t>(3, st.size() - 1)] }) {
            if (slab) break;
            const float gn = world_ground_height(e->p.x, e->p.z, rt_.water_level, 9);
            const float top = e->p.y - 0.62f, bot = std::min(gn, rt_.water_level) - 2.5f;
            obox(concrete, e->p + up * (0.5f * (top + bot) - e->p.y), e->r * (kHalf + 0.5f), up * (0.5f * (top - bot)), e->t * 0.9f, 4.0f);
        }
        // A FLYOVER'S ABUTMENT (2026-12-12, terr3; bridge_deck.h square_end, kAbutIn; highway.cpp past_flyover_end). Where a
        // ramp goes up onto its flyover its shelf ends square across the road, and the ground under the deck is the land's or
        // the next road's - metres lower where that road lies in a cut: the shelf's end is a face under the deck's first
        // metres (the field has 4 m texels: a slope of one texel). A block of concrete stands in it, as under any flyover: from
        // a metre before the span's end to kAbutIn under the deck, a little wider than the road's level shelf, its top under
        // the deck's slab, its foot a metre in the lowest ground round it. Only where the ground does fall away (a flyover
        // that leaves a hillside at grade has none). Solid as the deck is: triangles of the static world.
        static const bool no_abut = std::getenv("VIBE_NO_FLYOVER_ABUTMENTS") != nullptr;      // VIBE_NO_FLYOVER_ABUTMENTS=1: no concrete block under a flyover's foot (the bare end of the ramp's shelf, to compare)
        for (int e = 0; kind == 1 && !no_abut && e < 2; ++e) {
            const float s_end = e == 0 ? s0 : s1, into = e == 0 ? 1.0f : -1.0f;
            const float hw = std::max(kHalf + 0.5f, 4.5f + bridge_deck::kAbutSide);      // (a ramp's shelf is level 4.5 m from its line: highway.cpp bake)
            struct Ab { glm::vec3 p, r; float top; };
            std::vector<Ab> ab;
            float g_lo = 1e9f, g_back = -1e9f, g_in = 1e9f;
            for (float a = -bridge_deck::kAbutBack; a <= bridge_deck::kAbutIn + 0.01f; a += 1.0f) {
                glm::vec3 p; glm::vec2 d;
                if (!point_along(s_end + into * a, p, d)) continue;
                const glm::vec3 r(-d.y, 0.0f, d.x);
                for (float o : { -hw, -0.5f * hw, 0.0f, 0.5f * hw, hw }) {
                    const float g = world_drawn_ground_height(p.x + r.x * o, p.z + r.z * o, rt_.water_level, 9);
                    g_lo = std::min(g_lo, g);
                    if (a < 0.0f && std::abs(o) < 0.1f) g_back = std::max(g_back, g);
                    if (a > bridge_deck::kAbutIn - 1.5f) g_in = std::min(g_in, g);
                }
                ab.push_back({ p, r, p.y - 0.64f });
            }
            if (ab.size() < 3 || g_back - g_in < 0.8f) continue;
            const float bot = g_lo - 1.0f;
            auto face = [&](glm::vec3 q0, glm::vec3 q1, glm::vec3 q2, glm::vec3 q3, glm::vec3 out) {
                quad(concrete, q0, q1, q2, q3, out, glm::vec2(0.0f), glm::vec2(glm::distance(q0, q1) / 4.0f, glm::distance(q1, q2) / 4.0f));
                glm::vec3 b1 = q1, d1 = q3;
                if (glm::dot(glm::cross(b1 - q0, q2 - q0), out) < 0.0f) std::swap(b1, d1);
                for (const glm::vec3& v : { q0, b1, q2, q0, q2, d1 }) g_hw_deck_tris.push_back(v);
            };
            auto at = [](const Ab& A, float o, float y) { return glm::vec3(A.p.x + A.r.x * o, y, A.p.z + A.r.z * o); };
            for (size_t k = 0; k + 1 < ab.size(); ++k) {
                const Ab& A = ab[k]; const Ab& B = ab[k + 1];
                face(at(A, -hw, A.top), at(B, -hw, B.top), at(B, hw, B.top), at(A, hw, A.top), up);                  // the top, under the deck
                for (float sd : { -1.0f, 1.0f })
                    face(at(A, sd * hw, bot), at(B, sd * hw, bot), at(B, sd * hw, B.top), at(A, sd * hw, A.top), A.r * sd);      // the sides
            }
            for (const Ab* E : { &ab.front(), &ab.back() }) {
                const glm::vec3 t = glm::normalize(ab.back().p - ab.front().p) * (E == &ab.front() ? -1.0f : 1.0f);
                face(at(*E, -hw, bot), at(*E, hw, bot), at(*E, hw, E->top), at(*E, -hw, E->top), glm::vec3(t.x, 0.0f, t.z));      // the two faces across
            }
            log::infof("[bridge] %d: a flyover's abutment at (%.0f, %.1f, %.0f): %.1f m wide, the ground falls %.1f m under the deck's first %.0f m",
                       b, double(ab.front().p.x), double(ab.front().top), double(ab.front().p.z), double(2.0f * hw), double(g_back - g_in), double(bridge_deck::kAbutIn));
        }
        const float len = st.back().s - st.front().s;
        const int   n_piers = slab ? 0 : std::max(0, int(std::round(len / (lane ? 22.0f : 30.0f))) - 1);
        for (int k = 1; k <= n_piers; ++k) {
            const St& P = st[std::min(st.size() - 1, size_t(std::round(float(k) * float(st.size() - 1) / float(n_piers + 1))))];
            const float gn = world_ground_height(P.p.x, P.p.z, rt_.water_level, 9);
            const float top = P.p.y - kDeep, bot = std::min(gn, rt_.water_level) - 3.0f;
            if (top - bot < 0.3f) continue;
            if (highway::road_under(line, P.p.x, P.p.z, 9.5f)) continue;      // (a flyover: no pier in the road it crosses)
            // (standing in the river: its current foams behind it - water_fx.cpp river_piers)
            if (gn < rt_.water_level + water_level_off(P.p.x, P.p.z) - 0.2f && world_river_distance(P.p.x, P.p.z) < 12.0f) {
                river_pier_add(glm::vec2(P.p.x, P.p.z), lane ? 0.45f : 0.6f);
                log::infof("[bridge] pier in the river at (%.1f, %.1f)", double(P.p.x), double(P.p.z));      // (where to look at its foam lines)
            }
            obox(concrete, P.p + up * (0.5f * (top + bot) - P.p.y), P.r * (lane ? 0.9f : 2.0f), up * (0.5f * (top - bot)), P.t * (lane ? 0.4f : 0.55f), 4.0f);
            obox(concrete, P.p + up * (top - 0.25f - P.p.y), P.r * (lane ? 1.2f : 2.6f), up * 0.25f, P.t * (lane ? 0.55f : 0.75f), 4.0f);             // its head
        }
        // -- lamp posts: every 28 m, on alternate sides, their arm over the road --
        int ln = 0;
        for (size_t i = 3; !lane && i + 3 < st.size(); i += 14, ++ln) {
            const St& P = st[i];
            const float sd = (ln & 1) ? 1.0f : -1.0f;
            const glm::vec3 foot = P.p + P.r * (sd * (kHalf - 0.45f)) + up * (-cf + 0.15f);
            obox(steel, foot + up * 4.0f, P.r * 0.07f, up * 4.0f, P.t * 0.07f, 1.0f);
            obox(steel, foot + up * 8.0f - P.r * (sd * 1.1f), P.r * 1.15f, up * 0.05f, P.t * 0.06f, 1.0f);
            obox(lamp, foot + up * 7.92f - P.r * (sd * 1.9f), P.r * 0.35f, up * 0.035f, P.t * 0.12f, 1.0f);
            lamp_lights_.push_back(foot + up * 7.6f - P.r * (sd * 1.9f));
        }
        // -- solid for a walker, a car, a bolt: the deck as drawn, in triangles (g_hw_deck_tris above) --
        // VIBE_OLD_DECK_BOXES=1: the boxes as before (a box round each metre of deck, a cube for each metre of parapet)
        static const bool old_boxes = std::getenv("VIBE_OLD_DECK_BOXES") != nullptr;
        for (float s = s0; old_boxes && !slab && s <= s1; s += 1.0f) {
            glm::vec3 p; glm::vec2 d;
            if (!point_along(s, p, d)) continue;
            const glm::vec3 r(-d.y, 0.0f, d.x), t(d.x, 0.0f, d.y);
            glm::vec3 lo(1e9f), hi(-1e9f);
            for (float a : { -kHalf, kHalf }) for (float c : { -0.5f, 0.5f }) { const glm::vec3 q = p + r * a + t * c; lo = glm::min(lo, q); hi = glm::max(hi, q); }
            world_.aabbs.push_back({ glm::vec3(lo.x, p.y - 0.9f, lo.z), glm::vec3(hi.x, p.y - cf * 0.5f, hi.z) });
            for (float sd : { -1.0f, 1.0f }) {
                const glm::vec3 q = p + r * (sd * (kHalf - 0.16f));
                world_.aabbs.push_back({ glm::vec3(q.x - 0.5f, p.y, q.z - 0.5f), glm::vec3(q.x + 0.5f, p.y + 1.15f, q.z + 0.5f) });
            }
        }
        if (!slab && !old_boxes) {
            bridge_deck::Section S;
            S.pave = kPave; S.half = kHalf; S.cf = cf;
            std::vector<bridge_deck::Station> ds;
            ds.reserve(st.size());
            for (const St& P : st) ds.push_back({ P.p, P.r, P.w });
            bridge_deck::collider_tris(ds, S, g_hw_deck_tris);
        }
        log::infof("[bridge] %d: %.0f m long, from (%.0f, %.1f, %.0f) to (%.0f, %.1f, %.0f), %d piers", b, double(len),
                   double(st.front().p.x), double(st.front().p.y), double(st.front().p.z), double(st.back().p.x), double(st.back().p.y), double(st.back().p.z), n_piers);
    }
    place_ramp_walls(concrete, world_.aabbs, rt_.water_level);
    place_ramp_gores(sheet_asphalt, rt_.water_level);
    game::LevelMesh paver = start(41, glm::vec3(1.0f));      // (the tower's paving: its package's g_paver)
    place_road_walks(concrete, paver, rt_.water_level);
    for (game::LevelMesh* m : { &asphalt, &sheet_asphalt, &concrete, &paint, &steel, &lamp, &paver }) {
        if (m->idx.empty()) continue;
        m->bmin = glm::vec3(1e9f); m->bmax = glm::vec3(-1e9f);
        for (const auto& v : m->verts) { m->bmin = glm::min(m->bmin, v.p); m->bmax = glm::max(m->bmax, v.p); }
        world_.meshes.push_back(std::move(*m));
    }
}

// (The wall along the castle lane's drops is streamed now: lane_edge.cpp, highway_furniture.cpp.)

// THE ROAD PROBE (VIBE_LOG_ROAD_PROBE=1, once, from hw_objects_poll; 2026-12-05). Walks every road line a metre at a
// time and, across its asphalt, compares
//   * the ground AS DRAWN (`drawn`: the home tile's heights or the formula with the shelves, plus the close relief)
//     with the road's surface (the line's height less the crown's fall; on a bridge or a ramp its deck) - where the
//     land stands through the road ("[probe] ... land over the road"), and
//   * what a car's wheel stands on (`car`: car_ground, and the deck of the line it is on) from one half metre to
//     the next along both wheel tracks - a step, a dip or a ledge ("[probe] ... step").
// Each finding is a stretch of road (merged within 8 m) with its worst value and where that is.
void road_probe_log(const std::function<float(float, float)>& drawn, const std::function<float(float, float)>& car,
                    const std::function<std::string(float, float)>& explain) {
    if (!highway::ready()) return;
    const int loop = highway::road_line("track/loop"), access = highway::road_line("track/access");
    const int n_lines = std::max({ highway::line_count(), loop + 1, access + 1 });
    int total_land = 0, total_step = 0;
    for (int li = 0; li < n_lines; ++li) {
        const std::vector<glm::vec3>& P = highway::line_points(li);
        if (P.size() < 2) continue;
        const float k = highway::line_width(li);
        const bool ramp = highway::line_is_ramp(li);
        struct Run { float s0 = -1e9f, s1 = -1e9f, worst = 0.0f; glm::vec3 at{0.0f}; glm::vec2 from{0.0f}; float hc = 0.0f, surf = 0.0f; };
        std::vector<Run> land, step;
        auto note = [](std::vector<Run>& v, float s, float val, glm::vec3 at, glm::vec2 from = glm::vec2(0.0f), float hc = 0.0f, float surf = 0.0f) {
            if (v.empty() || s - v.back().s1 > 8.0f) v.push_back({ s, s, val, at, from, hc, surf });
            Run& r = v.back(); r.s1 = s;
            if (val > r.worst) { r.worst = val; r.at = at; r.from = from; r.hc = hc; r.surf = surf; }
        };
        float s = 0.0f, prev_c[2] = { 1e30f, 1e30f };
        glm::vec2 prev_q[2] = { glm::vec2(0.0f), glm::vec2(0.0f) };
        for (size_t i = 0; i + 1 < P.size(); ++i) {
            const glm::vec3 a = P[i], b = P[i + 1];
            const glm::vec2 ab(b.x - a.x, b.z - a.z);
            const float len = glm::length(ab);
            if (len < 1e-3f) continue;
            const glm::vec2 t = ab / len, r(-t.y, t.x);
            for (float u = 0.0f; u < len; u += 0.5f, s += 0.5f) {
                const float f = u / len;
                const glm::vec2 c = glm::vec2(a.x, a.z) + ab * f;
                const float hc = glm::mix(a.y, b.y, f);
                // (the land through the road: every 0.5 m across the asphalt, at whole metres along)
                if (std::fmod(u, 1.0f) < 0.25f)
                    for (float o = -highway::kPaved * k + 0.3f; o <= highway::kPaved * k - 0.3f; o += 0.5f) {
                        const glm::vec2 q = c + r * o;
                        // (the road's surface: a deck where there is one; else the line's ground as it is made - from its NEAREST point,
                        //  not the one square across, which on the inside of a bend on a grade lies metres along; and where the
                        //  ground there is another road's - its asphalt, a junction's mouth - that road's: highway.h other_paving)
                        float surf = hc - highway::cross_fall(std::abs(o) / k), dh = 0.0f;
                        if (highway::deck(q.x, q.y, dh)) surf = dh;
                        else if (ramp && highway::deck_of(li, q.x, q.y, dh)) surf = dh;
                        else if (highway::other_paving(li, q.x, q.y, dh)) surf = dh;
                        else if (highway::line_surface(li, q.x, q.y, dh)) surf = dh;
                        const float g = drawn(q.x, q.y);
                        if (g - surf > 0.06f) note(land, s, g - surf, glm::vec3(q.x, g, q.y), q, hc, surf);
                    }
                // (a wheel's ground along both tracks, 0.8 m either side of the line)
                for (int w = 0; w < 2; ++w) {
                    const glm::vec2 q = c + r * (w ? 0.8f : -0.8f);
                    float g = car(q.x, q.y), dh = 0.0f;
                    if (highway::deck_of(li, q.x, q.y, dh) && std::abs(dh - hc) < 1.0f) g = std::max(g, dh);
                    if (std::abs(g - hc) > 3.0f) { prev_c[w] = 1e30f; continue; }      // (not on this road: another level, a gap in the data)
                    if (prev_c[w] < 1e29f && std::abs(g - prev_c[w]) > 0.10f) note(step, s, std::abs(g - prev_c[w]), glm::vec3(q.x, g, q.y), prev_q[w], hc, prev_c[w]);
                    prev_c[w] = g; prev_q[w] = q;
                }
            }
        }
        total_land += int(land.size()); total_step += int(step.size());
        log::infof("[probe] line %d (width %.3f%s, %zu points): %zu stretches with land over the road, %zu with a step under a wheel",
                   li, double(k), ramp ? ", a ramp" : "", P.size(), land.size(), step.size());
        for (const Run& q : land)
            {
            log::infof("[probe]   line %d %6.0f .. %6.0f m: land over the road by %.2f m at (%.1f, %.2f, %.1f)", li, double(q.s0), double(q.s1), double(q.worst), double(q.at.x), double(q.at.y), double(q.at.z));
            if (explain) log::infof("[probe]     the line %.2f, the road's surface %.2f; there: %s", double(q.hc), double(q.surf), explain(q.at.x, q.at.z).c_str());
        }
        for (const Run& q : step)
            {
            log::infof("[probe]   line %d %6.0f .. %6.0f m: step under a wheel %.2f m at (%.1f, %.2f, %.1f)", li, double(q.s0), double(q.s1), double(q.worst), double(q.at.x), double(q.at.y), double(q.at.z));
            if (explain) log::infof("[probe]     the line %.2f; from (%.1f, %.1f) at %.2f: %s; to: %s", double(q.hc), double(q.from.x), double(q.from.y), double(q.surf), explain(q.from.x, q.from.y).c_str(), explain(q.at.x, q.at.z).c_str());
        }
    }
    for (int b = 0; b < highway::span_count(); ++b) {
        int line = 0; float s0 = 0.0f, s1 = 0.0f;
        highway::span(b, line, s0, s1);
        log::infof("[probe] span %d: line %d, kind %d, %.0f .. %.0f m", b, line, highway::span_kind(b), double(s0), double(s1));
    }
    log::infof("[probe] done: %d stretches with land over a road, %d with a step under a wheel", total_land, total_step);
}

}  // namespace vibe
