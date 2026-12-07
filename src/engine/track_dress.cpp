#include "engine/track_dress.h"

#include <algorithm>
#include <cmath>

namespace vibe::track_dress {

namespace {

constexpr float kVergeK = 8.0f;          // (highway.h kVerge: the shelf is level this far, in a road's own measure)
constexpr float kTyreOff = 1.1f;         // (race_track.cpp: a tyre wall's stacks' middles past the firm dirt)

float wrap_d(float a, float b, float L) {
    float d = std::fmod(b - a, L);
    if (d > 0.5f * L) d -= L;
    if (d < -0.5f * L) d += L;
    return d;
}
float seg_dist(glm::vec2 q, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float t = std::clamp(glm::dot(q - a, ab) / std::max(glm::dot(ab, ab), 1e-6f), 0.0f, 1.0f);
    return glm::distance(q, a + ab * t);
}

struct Maker {
    const race_track::Track& T;
    std::vector<Thing> out;
    struct Taken { glm::vec2 p; float r, lift; };
    std::vector<Taken> taken;
    std::vector<race_track::Corner> cs;
    float hw, verge, start;
    bool  in_gore = false;          // (pit_lane: its gores lie beside the lane on purpose)

    explicit Maker(const race_track::Track& t) : T(t), cs(race_track::corners(t, 80.0f)), hw(race_track::half_width(t)), verge(kVergeK * t.width), start(race_track::start_s(t)) {}

    glm::vec2 at(float s, float d, glm::vec2* dir = nullptr) const {
        glm::vec2 f; const glm::vec3 c = race_track::at(T, s, &f);
        if (dir) *dir = f;
        return glm::vec2(c.x, c.z) + glm::vec2(-f.y, f.x) * d;
    }
    void take(glm::vec2 p, float r, float lift = 0.0f) { taken.push_back({ p, r, lift }); }
    // may a thing of round r stand at p?
    bool free_at(glm::vec2 p, float r, float lift, bool on_track) const {
        race_track::Near n;
        if (race_track::nearest(T, p.x, p.y, 40.0f, n)) {
            if (!on_track && std::abs(n.d) < hw + r + 0.25f) return false;                     // (on the firm dirt - of this stretch or another)
            if (!on_track) for (const race_track::Corner& c : cs) {                            // (a tyre wall's line, with the thing's own round)
                if (c.r >= 30.0f) continue;
                const float out_ = c.dir > 0 ? -1.0f : 1.0f;
                const float len = wrap_d(c.s0 - 10.0f, c.s1 + 12.0f, T.length);
                const float x = std::fmod(n.s - (c.s0 - 10.0f) + 2.0f * T.length, T.length);
                if (x <= len && std::abs(n.d * out_ - (hw + kTyreOff)) < 0.75f + r) return false;
            }
        }
        for (size_t i = 0; i + 1 < T.access.size(); ++i)                                       // (the access road's dirt)
            if (seg_dist(p, glm::vec2(T.access[i].x, T.access[i].z), glm::vec2(T.access[i + 1].x, T.access[i + 1].z)) < hw + r + 0.6f) return false;
        if (!in_gore && race_track::pit_distance(T, p.x, p.y) < race_track::pit_half_width() + r + 1.2f) return false;      // (the pit lane's dirt and its wall's line - 2026-12-07)
        for (const Taken& k : taken)
            if (std::abs(k.lift - lift) < 0.05f && glm::distance(k.p, p) < k.r + r) return false;
        return true;
    }
    bool add(const char* piece, What what, glm::vec2 p, glm::vec2 fwd, float r, bool walk, float lift = 0.0f, bool on_track = false) {
        if (!free_at(p, r, lift, on_track)) return false;
        Thing t; t.piece = piece; t.what = what; t.p = p; t.fwd = fwd; t.r = r; t.walk = walk; t.lift = lift; t.on_track = on_track;
        out.push_back(t);
        take(p, r, lift);
        return true;
    }
    // a thing beside the track at (s, d), its face toward the track
    bool beside(const char* piece, What what, float s, float d, float r, bool walk, float lift = 0.0f, bool on_track = false) {
        glm::vec2 f; const glm::vec2 p = at(s, d, &f);
        return add(piece, what, p, d > 0.0f ? f : -f, r, walk, lift, on_track);
    }

    // WHAT THE FIRST KIT PUT THERE (race_track.cpp place_race_track - the same sums): their places are taken
    void first_kit() {
        for (const race_track::Corner& c : cs) {
            const float out_ = c.dir > 0 ? -1.0f : 1.0f;
            if (c.r < 60.0f) for (float back : { 45.0f, 80.0f }) take(at(c.s0 - back, out_ * (verge + 1.5f)), 0.9f);
        }
        for (const race_track::Lip& l : race_track::lips(T))
            for (float ds : { -10.0f, -2.0f, 18.0f, 26.0f }) for (float side : { -1.0f, 1.0f }) take(at(l.s + ds, side * (hw + 4.2f)), 1.0f);
        for (float s = 0.0f; s < T.length; s += 25.0f) for (float side : { -1.0f, 1.0f }) take(at(s, side * (verge + 0.6f)), 0.15f);
        for (float side : { -9.0f, 9.0f }) take(at(start, side), 1.6f);                        // (the gantry's legs)
        for (const race_track::Prop& p : T.props) {
            std::vector<Thing> none;
            const bool small = p.kind == "light" || p.kind == "flag" || p.kind == "toilet" || cluster(p, none);
            take(p.p, small ? 1.6f : p.kind == "catchf" ? 0.4f : 6.5f);
        }
    }

    // a wall of small straw bales along the track's edge from s, `n` in the bottom row, `levels` high
    void bale_wall(float s, float d, int n, int levels) {
        constexpr float pitch = 1.04f, high = 0.36f;
        glm::vec2 f; const glm::vec2 p0 = at(s, d, &f);
        std::vector<char> below(size_t(n), 0);
        for (int lv = 0; lv < levels; ++lv) {
            const int m = n - lv;
            std::vector<char> here(size_t(std::max(m, 0)), 0);
            for (int k = 0; k < m; ++k) {
                if (lv > 0 && !(below[size_t(k)] && below[size_t(k + 1)])) continue;           // (a bale lies on two)
                const glm::vec2 p = p0 + f * ((float(k) + 0.5f * float(lv)) * pitch);
                here[size_t(k)] = add("sbale", What::StrawBale, p, f, 0.5f, lv == 0, float(lv) * high) ? 1 : 0;
            }
            below = here;
        }
    }

    void corners() {
        int hoard = 0, drum = 0;
        const char* drums[3] = { "barrel_b", "barrel_r", "barrel_y" };
        const char* hoards[6] = { "hoard_0", "hoard_1", "hoard_2", "hoard_3", "hoard_4", "hoard_5" };
        for (const race_track::Corner& c : cs) {
            const float out_ = c.dir > 0 ? -1.0f : 1.0f, in_ = -out_;
            const float len = wrap_d(c.s0, c.s1, T.length);
            // a marshal's post before it on the outside, a crate and a drum beside it
            if (c.r < 60.0f) {
                const float d = out_ * (verge + 5.0f);
                if (beside("marshal", What::Stand, c.s0 - 14.0f, d, 1.9f, true)) {
                    beside("crate", What::Crate, c.s0 - 16.9f, d, 0.5f, true);
                    beside(drums[drum++ % 3], What::Barrel, c.s0 - 11.2f, d, 0.32f, true);
                }
            }
            // cones along the inside edge
            const float step = std::max(3.0f, len / 14.0f);
            for (float x = 0.0f; x <= len + 0.01f; x += step) beside("cone", What::Cone, c.s0 + x, in_ * (hw + 0.45f), 0.2f, false);
            // oil drums at its entry and its exit, on the inside
            for (int k = 0; k < 3; ++k) beside(drums[drum++ % 3], What::Barrel, c.s0 - 6.5f + 0.72f * float(k), in_ * (hw + 1.5f), 0.32f, true);
            for (int k = 0; k < 2; ++k) beside(drums[drum++ % 3], What::Barrel, c.s1 + 4.0f + 0.72f * float(k), in_ * (hw + 1.5f), 0.32f, true);
            // a fast bend: walls of straw bales along the outside
            if (c.r >= 30.0f) {
                int g = 0;
                for (float x = -4.0f; x <= len + 4.0f; x += 11.0f, ++g) bale_wall(c.s0 + x, out_ * (hw + 1.5f), 5, g % 3 == 1 ? 3 : 2);
            }
            // a tight bend: distance boards 3 - 2 - 1 before it, where the track is straight enough to read them
            if (c.r < 30.0f) {
                const char* names[3] = { "dist_3", "dist_2", "dist_1" };
                const float back[3] = { 125.0f, 100.0f, 62.0f };
                for (int k = 0; k < 3; ++k) {
                    const float s = c.s0 - back[k];
                    bool in_bend = false;
                    for (const race_track::Corner& o : cs) { const float x = std::fmod(s - (o.s0 - 6.0f) + 2.0f * T.length, T.length); if (x <= wrap_d(o.s0, o.s1, T.length) + 12.0f) in_bend = true; }
                    if (in_bend) continue;
                    glm::vec2 f; const glm::vec2 p = at(s, out_ * (verge + 1.5f), &f);
                    add(names[k], What::DistBoard, p, f, 0.5f, true);
                }
            }
            // hoardings behind its outside (behind the tyre wall or the bales), at most seven, about its middle
            {
                const float d = out_ * (verge + (c.r < 30.0f ? 3.6f : 3.0f));
                std::vector<float> ss;
                glm::vec2 last(1e9f);
                for (float x = 1.0f; x <= len - 1.0f; x += 0.2f) { const glm::vec2 p = at(c.s0 + x, d); if (glm::distance(p, last) >= 3.35f) { last = p; ss.push_back(c.s0 + x); } }
                const size_t n = std::min<size_t>(ss.size(), 7), i0 = (ss.size() - n) / 2;
                for (size_t i = i0; i < i0 + n; ++i) if (beside(hoards[hoard % 6], What::Hoarding, ss[i], d, 0.45f, true)) ++hoard;
            }
        }
    }

    void start_straight() {
        // the pit side (the right, where the access road comes in): a row of straw bales, in fours
        for (float s = start - 34.0f; s <= start + 22.0f; s += 5.4f) bale_wall(s, hw + 1.4f, 4, s > start - 8.0f && s < start + 8.0f ? 2 : 1);
        // flag poles either side
        const char* flags[4] = { "flagpole_r", "flagpole_w", "flagpole_y", "flagpole_b" };
        int k = 0;
        for (float s = start - 36.0f; s <= start + 60.0f; s += 12.0f)
            for (float side : { -1.0f, 1.0f }) { glm::vec2 f; const glm::vec2 p = at(s + 3.0f, side * (verge + 1.4f), &f); add(flags[k++ % 4], What::FlagPole, p, f, 0.12f, false); }
    }

    // THE PIT LANE'S ENTRY AND EXIT (2026-12-07): where the lane parts from the track and where it comes back, the
    // strip between the two (the gore) is marked - cones down its middle every 3 m while it is 0.6 - 3 m wide, and at its
    // nose (where it is 2.6 m wide) three drums across it, red, yellow, red: what a driver reads as "pit lane here".
    void pit_lane() {
        if (T.pit_line.size() < 4) return;
        const float lh = race_track::pit_half_width();
        in_gore = true;
        for (int end = 0; end < 2; ++end) {
            const float s0 = end == 0 ? race_track::pit_entry_s(T) : race_track::pit_exit_s(T);
            const float dir = end == 0 ? 1.0f : -1.0f;              // (from the lane's end toward the pit)
            bool nose = false;
            for (float x = 0.0f; x < 60.0f; x += 0.5f) {
                const float s = s0 + dir * x;
                const float o = race_track::pit_offset(T, std::fmod(s + T.length, T.length));
                const float side = o < 0.0f ? -1.0f : 1.0f;
                const float gap = std::abs(o) - lh - hw;            // (the gore's width)
                if (gap > 3.0f) break;
                if (gap < 0.6f) continue;
                const float mid = side * (hw + 0.5f * gap);
                if (!nose && gap >= 2.6f) {
                    nose = true;
                    const char* drums[3] = { "barrel_r", "barrel_y", "barrel_r" };
                    for (int k = 0; k < 3; ++k) beside(drums[k], What::Barrel, s, mid + side * 0.65f * float(k - 1), 0.32f, true);
                    continue;
                }
                if (std::fmod(x, 3.0f) < 0.25f) beside("cone", What::Cone, s, mid, 0.2f, false);
            }
        }
        in_gore = false;
    }

    void mounds() {
        for (const race_track::Feature& f : T.feats) {
            if (f.kind != race_track::Feature::Mound) continue;
            const float d = float(f.side) * (f.b - 9.6f);                                      // (the bank's foot, toward the track)
            const float a = T.knot[size_t(f.i0)], len = std::fmod(T.knot[size_t(f.i1)] - a + 2.0f * T.length, T.length);
            glm::vec2 last(1e9f);
            for (float x = 0.0f; x <= len; x += 0.1f) {
                const glm::vec2 p = at(a + x, d);
                if (glm::distance(p, last) < 2.4f) continue;
                last = p;
                beside("fence", What::Fence, a + x, d, 0.3f, true);
            }
        }
    }

    void ramps() {
        const char* flags[2] = { "flagpole_y", "flagpole_r" };
        for (const race_track::Ramp& r : race_track::ramps(T)) {
            const float side = float(r.side);
            // cones along its foot on the track: from before its face to its lip
            for (float s = r.s0 - 7.0f; s <= r.s + 0.5f; s += 3.4f) beside("cone", What::Cone, s, side * (race_track::kRampIn - 0.85f), 0.2f, false, 0.0f, true);
            // low red and white boards along its side, from its face to the end of its landing: they rise and fall with it
            for (float s = r.s0 + 0.6f; s <= r.s1; s += 1.2f) beside("kerb", What::DistBoard, s, side * (race_track::kRampIn + 0.2f), 0.3f, false, 0.0f, true);
            int k = 0;
            for (float s : { r.s0, r.s }) { glm::vec2 f; const glm::vec2 p = at(s, side * (hw + 4.1f), &f); add(flags[k++ % 2], What::FlagPole, p, f, 0.12f, false); }
        }
    }

    void light_poles() {
        int k = 0;
        for (float s = 18.0f; s < T.length - 20.0f; s += 55.0f, ++k) {
            const float side = k % 2 ? 1.0f : -1.0f;
            if (!beside("lpole", What::LightPole, s, side * (verge + 2.4f), 0.25f, false)) beside("lpole", What::LightPole, s + 6.0f, -side * (verge + 2.4f), 0.25f, false);
        }
    }
};

}  // namespace

bool cluster(const race_track::Prop& p, std::vector<Thing>& out) {
    const glm::vec2 f(std::sin(p.yaw), -std::cos(p.yaw)), r(-f.y, f.x);
    auto put = [&](const char* piece, What what, float along, float across, float lift, float rr, bool walk, float turn = 0.0f) {
        Thing t; t.piece = piece; t.what = what; t.p = p.p + f * along + r * across; t.lift = lift; t.r = rr; t.walk = walk;
        t.fwd = glm::vec2(f.x * std::cos(turn) - f.y * std::sin(turn), f.x * std::sin(turn) + f.y * std::cos(turn));
        out.push_back(t);
    };
    if (p.kind == "pallets") {            // a stack of five, a crate on it, a second stack of two beside
        for (int k = 0; k < 5; ++k) put("pallet", What::Pallet, 0.0f, 0.0f, 0.125f * float(k), 0.7f, k == 0, 0.04f * float(k % 3 - 1));
        put("crate", What::Crate, 0.0f, 0.0f, 0.625f, 0.5f, false, 0.3f);
        for (int k = 0; k < 2; ++k) put("pallet", What::Pallet, 1.5f, 0.1f, 0.125f * float(k), 0.7f, k == 0, 0.1f * float(k));
        return true;
    }
    if (p.kind == "crates") {             // two and one on top, one apart
        put("crate", What::Crate, 0.0f, 0.0f, 0.0f, 0.5f, true);
        put("crate", What::Crate, 0.0f, 0.68f, 0.0f, 0.5f, true, 0.1f);
        put("crate", What::Crate, 0.0f, 0.34f, 0.60f, 0.5f, false, -0.2f);
        put("crate", What::Crate, 1.3f, 0.2f, 0.0f, 0.5f, true, 0.6f);
        return true;
    }
    if (p.kind == "barrels") {            // four in a square, one on its own
        const char* d[5] = { "barrel_b", "barrel_b", "barrel_r", "barrel_y", "barrel_b" };
        for (int k = 0; k < 4; ++k) put(d[k], What::Barrel, 0.62f * float(k % 2), 0.62f * float(k / 2), 0.0f, 0.32f, true);
        put(d[4], What::Barrel, 1.6f, 0.2f, 0.0f, 0.32f, true);
        return true;
    }
    if (p.kind == "cones") {              // a row of five, 2.2 m apart
        for (int k = 0; k < 5; ++k) put("cone", What::Cone, 2.2f * float(k - 2), 0.0f, 0.0f, 0.2f, false);
        return true;
    }
    if (p.kind == "bales") {              // three and two on top
        for (int k = 0; k < 3; ++k) put("sbale", What::StrawBale, 1.04f * float(k - 1), 0.0f, 0.0f, 0.5f, true);
        for (int k = 0; k < 2; ++k) put("sbale", What::StrawBale, 1.04f * (float(k) - 0.5f), 0.0f, 0.36f, 0.5f, false);
        return true;
    }
    return false;
}

std::vector<Thing> make(const race_track::Track& t) {
    Maker M(t);
    M.first_kit();
    M.ramps();              // (first: nothing else may take their cones' and flags' places)
    M.pit_lane();           // (the pit lane's entry and exit: their gores' cones and drums)
    M.corners();
    M.start_straight();
    M.mounds();
    M.light_poles();
    return std::move(M.out);
}

}  // namespace vibe::track_dress
