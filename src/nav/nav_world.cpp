// NAVIGATION FOR EVERYBODY ON FOOT: nav_world.h says what and why.
#include "nav/nav_world.h"

#include "nav/nav_file.h"

#include <DetourNavMeshQuery.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace vibe::nav {

namespace {
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
float rect_dist(glm::vec4 r, float x, float z) {
    const float dx = std::max({ r.x - x, x - r.z, 0.0f }), dz = std::max({ r.y - z, z - r.w, 0.0f });
    return std::sqrt(dx * dx + dz * dz);
}
bool in_rect(glm::vec4 r, glm::vec3 p, float m) { return p.x >= r.x - m && p.x <= r.z + m && p.z >= r.y - m && p.z <= r.w + m; }
float wrap(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
}  // namespace

struct NavWorld::Pkg {
    std::string id, file;
    glm::mat4 to{1.0f}, inv{1.0f};
    float yaw = 0.0f;                          // the frame's turn: chart yaw = package yaw + this
    glm::vec4 rect{0.0f}, plot{0.0f};
    NavMesh mesh;
    bool ok = false;
    ::dtNavMeshQuery* gq = nullptr;            // the game thread's query object on it
    ~Pkg() { NavMesh::free_query(gq); }
    glm::vec3 local(glm::vec3 p) const { return glm::vec3(inv * glm::vec4(p, 1.0f)); }
    glm::vec3 chart(glm::vec3 p) const { return glm::vec3(to * glm::vec4(p, 1.0f)); }
    void set_frame(const glm::dmat4& f) {
        to = glm::mat4(f); inv = glm::inverse(to);
        const glm::vec3 ax = glm::vec3(to * glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
        yaw = std::atan2(ax.x, -ax.z) - 1.5707963f;
    }
};

NavWorld::NavWorld() : world_(std::make_unique<NavMesh>()) {
    world_->init(2048, kMaxObstacles + 16);
    world_gq_ = world_->new_query();
}
NavWorld::~NavWorld() { stop(); NavMesh::free_query(world_gq_); }

void NavWorld::start() {
    if (th_.joinable()) return;
    quit_ = false;
    th_ = std::thread([this] { run(); });
}
void NavWorld::stop() {
    if (!th_.joinable()) return;
    { std::lock_guard<std::mutex> lk(inbox_m_); quit_ = true; }
    wake_.notify_all();
    th_.join();
}

// ================================================================== the game thread's side
void NavWorld::set_centres(const std::vector<glm::vec3>& c, float want, float keep) {
    std::lock_guard<std::mutex> lk(inbox_m_);
    in_centres_ = c; in_want_ = want; in_keep_ = keep;
}

bool NavWorld::tile_wanted(int& tx, int& tz) {
    std::lock_guard<std::mutex> lk(out_m_);
    // (what was handed out and is now built, or no longer wanted, is forgotten)
    for (auto it = handed_game_.begin(); it != handed_game_.end();) {
        bool still = false;
        for (const auto& w : wanted_) still = still || tile_key(w.first, w.second) == *it;
        it = still ? std::next(it) : handed_game_.erase(it);
    }
    for (const auto& w : wanted_) {
        const int64_t k = tile_key(w.first, w.second);
        if (handed_game_.count(k)) continue;
        handed_game_.insert(k);
        tx = w.first; tz = w.second;
        return true;
    }
    return false;
}

void NavWorld::give_tile(TileInput&& in) {
    { std::lock_guard<std::mutex> lk(inbox_m_); in_tiles_.push_back(std::move(in)); }
    wake_.notify_one();
}

void NavWorld::drop_world() {
    { std::lock_guard<std::mutex> lk(inbox_m_); in_drop_ = true; }
    { std::lock_guard<std::mutex> lk(out_m_); handed_game_.clear(); wanted_.clear(); world_keys_.clear(); }
    wake_.notify_one();
}

void NavWorld::invalidate_tiles(const std::vector<std::pair<int, int>>& tiles) {
    if (tiles.empty()) return;
    std::unordered_set<int64_t> keys;
    for (const auto& t : tiles) keys.insert(tile_key(t.first, t.second));
    {
        std::lock_guard<std::mutex> lk(inbox_m_);
        in_stale_.insert(in_stale_.end(), keys.begin(), keys.end());
        in_tiles_.erase(std::remove_if(in_tiles_.begin(), in_tiles_.end(), [&](const TileInput& in) { return keys.count(tile_key(in.tx, in.tz)) > 0; }), in_tiles_.end());
    }
    { std::lock_guard<std::mutex> lk(out_m_); for (int64_t k : keys) handed_game_.erase(k); }      // (handed out, thrown away above: asked for again)
    wake_.notify_one();
}

std::vector<std::string> NavWorld::take_failed_packages() {
    std::lock_guard<std::mutex> lk(out_m_);
    std::vector<std::string> out;
    out.swap(failed_pkgs_);
    return out;
}

void NavWorld::add_package(const std::string& id, const std::string& file, const glm::dmat4& f, glm::vec4 plot) {
    { std::lock_guard<std::mutex> lk(inbox_m_); in_pkg_.push_back({ 0, id, file, f, plot }); }
    wake_.notify_one();
}
void NavWorld::move_package(const std::string& id, const glm::dmat4& f) {
    { std::lock_guard<std::mutex> lk(inbox_m_); in_pkg_.push_back({ 1, id, {}, f, glm::vec4(0.0f) }); }
    wake_.notify_one();
}
void NavWorld::remove_package(const std::string& id) {
    { std::lock_guard<std::mutex> lk(inbox_m_); in_pkg_.push_back({ 2, id, {}, glm::dmat4(1.0), glm::vec4(0.0f) }); }
    wake_.notify_one();
}

void NavWorld::set_obstacles(const std::vector<Obstacle>& obs) {
    last_obs_ = obs;
    std::lock_guard<std::mutex> lk(inbox_m_);
    in_obs_ = obs; in_obs_new_ = true;
}

uint32_t NavWorld::request_path(glm::vec3 from, glm::vec3 to, float agent_radius) {
    const uint32_t id = next_id_++;
    if (next_id_ == 0) next_id_ = 1;
    { std::lock_guard<std::mutex> lk(inbox_m_); in_reqs_.push_back({ id, from, to, agent_radius, false }); }
    wake_.notify_one();
    return id;
}
uint32_t NavWorld::request_path_strict(glm::vec3 from, glm::vec3 to, float agent_radius) {
    const uint32_t id = next_id_++;
    if (next_id_ == 0) next_id_ = 1;
    { std::lock_guard<std::mutex> lk(inbox_m_); in_reqs_.push_back({ id, from, to, agent_radius, true }); }
    wake_.notify_one();
    return id;
}

bool NavWorld::path_ready(uint32_t id, std::vector<glm::vec3>& out) {
    if (const auto f = to_fallback_.find(id); f != to_fallback_.end()) {
        if (!fallback_->path_ready(f->second, out)) return false;
        to_fallback_.erase(f);
        return true;
    }
    Answer a;
    {
        std::lock_guard<std::mutex> lk(out_m_);
        const auto it = answers_.find(id);
        if (it == answers_.end()) return false;
        a = std::move(it->second);
        answers_.erase(it);
    }
    if (a.unmeshed && a.strict) { out.clear(); return true; }
    if (a.unmeshed) {
        // (no tile there: the fallback's way, asked now and picked up as it answers)
        if (fallback_) {
            // (those never asked for again - the asker asked anew or is gone - go by their age in numbers)
            if (to_fallback_.size() > 256)
                for (auto it = to_fallback_.begin(); it != to_fallback_.end();) it = uint32_t(id - it->first) > 4096u ? to_fallback_.erase(it) : std::next(it);
            to_fallback_[id] = fallback_->request_path(a.a, a.b, a.r);
            return false;
        }
        out = { a.a, a.b };
        return true;
    }
    out = std::move(a.pts);
    return true;
}

bool NavWorld::raycast_walkable(glm::vec3 a, glm::vec3 b) {
    std::shared_lock<std::shared_mutex> lk(mesh_m_, std::try_to_lock);
    if (lk.owns_lock()) {
        for (const auto& P : pkgs_) {
            if (!P->ok || !P->gq) continue;
            const glm::vec3 la = P->local(a), lb = P->local(b);
            if (in_rect(P->rect, la, 0.0f) && in_rect(P->rect, lb, 0.0f) && P->mesh.on_mesh(la, 1.0f, P->gq)) return P->mesh.raycast(la, lb, P->gq);
        }
        if (world_->has_tile(tile_of(a.x), tile_of(a.z)) && world_->has_tile(tile_of(b.x), tile_of(b.z)) && world_->on_mesh(a, 1.0f, world_gq_))
            return world_->raycast(a, b, world_gq_);
    }
    return fallback_ ? fallback_->raycast_walkable(a, b) : true;
}

bool NavWorld::nearest_on_package(const std::string& id, glm::vec3 p, glm::vec3& out, float reach) {
    std::shared_lock<std::shared_mutex> lk(mesh_m_, std::try_to_lock);
    if (!lk.owns_lock()) return false;
    for (const auto& P : pkgs_) {
        if (P->id != id || !P->ok || !P->gq) continue;
        glm::vec3 o;
        if (!P->mesh.nearest(P->local(p), o, reach, P->gq)) return false;
        out = P->chart(o);
        return true;
    }
    return false;
}

bool NavWorld::line_clear(glm::vec3 a, glm::vec3 b) {
    if (fallback_) return fallback_->line_clear(a, b);
    return line_clear_fn ? line_clear_fn(a, b) : true;
}

void NavWorld::cover_candidates(glm::vec3 c, float radius, std::vector<npc::CoverPoint>& out) {
    if (!has_mesh_at(c)) { ++cover_fb_n_; if (fallback_) fallback_->cover_candidates(c, radius, out); return; }
    std::shared_ptr<const std::vector<npc::CoverPoint>> cv;
    { std::lock_guard<std::mutex> lk(out_m_); cv = cover_; }
    const size_t n0 = out.size();
    const float r2 = radius * radius;
    if (cv)
        for (const npc::CoverPoint& p : *cv) {
            const float dx = p.pos.x - c.x, dz = p.pos.z - c.z;
            if (dx * dx + dz * dz <= r2 && std::abs(p.pos.y - c.y) < 3.0f) out.push_back(p);
        }
    // what stands: a car's four sides are low cover (its body), as the simple query had them
    for (const Obstacle& o : last_obs_) {
        if (o.moving) continue;
        const float dx = o.pos.x - c.x, dz = o.pos.z - c.z;
        if (dx * dx + dz * dz > r2) continue;
        const glm::vec3 f(std::sin(o.yaw), 0.0f, -std::cos(o.yaw)), r(std::cos(o.yaw), 0.0f, std::sin(o.yaw));
        const glm::vec3 axis[4] = { f, -f, r, -r };
        const float half[4] = { o.half.z, o.half.z, o.half.x, o.half.x };
        for (int k = 0; k < 4; ++k) {
            npc::CoverPoint p;
            p.pos = glm::vec3(o.pos.x, o.pos.y - o.half.y, o.pos.z) + axis[k] * (half[k] + 0.7f);
            p.normal = -axis[k];
            p.low = o.half.y * 2.0f < kCoverLow1 + 0.3f;
            out.push_back(p);
        }
    }
    if (out.size() == n0) ++cover_fb_n_; else ++cover_mesh_n_;
    if (out.size() == n0 && fallback_) fallback_->cover_candidates(c, radius, out);
}

bool NavWorld::has_mesh_at(glm::vec3 p) const {
    std::lock_guard<std::mutex> lk(out_m_);
    if (world_keys_.count(tile_key(tile_of(p.x), tile_of(p.z)))) return true;
    for (const PkgPub& q : pkg_pub_) if (in_rect(q.rect, glm::vec3(q.inv * glm::vec4(p, 1.0f)), 0.0f)) return true;
    return false;
}

Stats NavWorld::stats() const { std::lock_guard<std::mutex> lk(out_m_); Stats s = stats_; s.cover_mesh = cover_mesh_n_; s.cover_fallback = cover_fb_n_; return s; }
std::vector<std::string> NavWorld::take_log() { std::lock_guard<std::mutex> lk(out_m_); std::vector<std::string> v; v.swap(log_); return v; }
void NavWorld::set_debug(bool on, glm::vec3 eye, float radius) { std::lock_guard<std::mutex> lk(inbox_m_); dbg_on_ = on; dbg_eye_ = eye; dbg_r_ = radius; }
bool NavWorld::debug(DebugView& out) const {
    std::shared_ptr<const DebugView> d;
    { std::lock_guard<std::mutex> lk(out_m_); d = dbg_; }
    if (!d) return false;
    out = *d;
    return true;
}

bool NavWorld::wait_idle(int timeout_ms) {
    const double t_end = now_s() + timeout_ms * 1e-3;
    while (now_s() < t_end) {
        const int seq = work_seq_.load();
        bool empty;
        { std::lock_guard<std::mutex> lk(inbox_m_); empty = in_reqs_.empty() && in_tiles_.empty() && in_pkg_.empty() && !in_obs_new_ && !in_drop_; }
        if (empty && idle_.load() && work_seq_.load() == seq) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            if (idle_.load() && work_seq_.load() == seq) return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// ================================================================== the nav thread
void NavWorld::run() {
    busy_window_t_ = now_s();
    while (!quit_) {
        const double t0 = now_s();
        step_round();
        const double t1 = now_s();
        busy_s_ += t1 - t0;
        if (t1 - busy_window_t_ >= 1.0) {
            std::lock_guard<std::mutex> lk(out_m_);
            stats_.busy = float(busy_s_ / (t1 - busy_window_t_));
            busy_s_ = 0.0; busy_window_t_ = t1;
        }
        std::unique_lock<std::mutex> lk(inbox_m_);
        const bool more = !idle_.load();
        wake_.wait_for(lk, std::chrono::milliseconds(more ? 1 : 10), [this] {
            return quit_ || !in_reqs_.empty() || !in_tiles_.empty() || !in_pkg_.empty() || in_drop_ || !in_stale_.empty();
        });
    }
}

void NavWorld::step_round() {
    bool busy = false;
    {
        std::lock_guard<std::mutex> lk(inbox_m_);
        centres_ = in_centres_; want_ = in_want_; keep_ = in_keep_;
        if (in_obs_new_) { obs_list_ = std::move(in_obs_); in_obs_.clear(); in_obs_new_ = false; busy = true; }
        if (in_drop_) {
            in_drop_ = false;
            std::unique_lock<std::shared_mutex> ml(mesh_m_);
            std::vector<int64_t> keys;
            world_->each_tile([&](int x, int z) { keys.push_back(tile_key(x, z)); });
            for (int64_t k : keys) world_->remove_tile(key_tx(k), key_tz(k));
            // (Detour queues at most 64 obstacle requests between updates and refuses the rest: the queue is emptied as it
            // fills, or the boxes past the 64th would stay in the pool for good and no car would cut the mesh any more)
            world_->update(50.0f);
            int queued = 0;
            for (auto& kv : obs_) if (kv.second.world_ref) {
                if (queued >= kObstacleQueue) { world_->update(50.0f); queued = 0; }
                world_->remove_obstacle(kv.second.world_ref); ++queued;
                kv.second.world_ref = 0; kv.second.live = kv.second.pkg_ref != 0;
            }
            world_->update(50.0f);
            in_tiles_.clear();
            in_stale_.clear(); stale_.clear();
            cover_dirty_ = true; busy = true;
        }
        if (!in_stale_.empty()) {      // (only a tile that is built can be stale: one not built yet is built from what stands there then)
            for (int64_t k : in_stale_) if (world_->has_tile(key_tx(k), key_tz(k))) stale_.insert(k);
            in_stale_.clear();
            busy = true;
        }
    }
    const int seq0 = work_seq_.load();
    do_packages();
    do_tiles();
    do_streaming();
    if (!cache_behind_) do_obstacles();        // (a round's requests fit Detour's queue of 64 only when the last round's are worked off)
    // the TileCache's work: one tile at a time, the lock taken for each (the game's raycast waits for none)
    {
        const double t0 = now_s();
        bool done = false;
        while (!done && now_s() - t0 < 0.003) {
            std::unique_lock<std::shared_mutex> ml(mesh_m_);
            done = world_->update(0.0f);
            for (auto& P : pkgs_) if (P->ok) done = P->mesh.update(0.0f) && done;
        }
        if (!done) busy = true;
        cache_behind_ = !done;
    }
    do_paths();
    publish();
    if (work_seq_.load() != seq0) busy = true;
    idle_ = !busy;
}

void NavWorld::do_packages() {
    std::vector<PkgOp> ops;
    { std::lock_guard<std::mutex> lk(inbox_m_); ops.swap(in_pkg_); }
    for (PkgOp& op : ops) {
        ++work_seq_;
        int at = -1;
        for (size_t i = 0; i < pkgs_.size(); ++i) if (pkgs_[i]->id == op.id) at = int(i);
        if (op.kind == 0) {
            if (at >= 0) continue;                                  // (it is there)
            auto P = std::make_unique<Pkg>();
            P->id = op.id; P->file = op.file; P->set_frame(op.frame); P->plot = op.plot;
            Baked bk; std::string why;
            const double t0 = now_s();
            if (!read_baked_file(op.file, bk, &why)) { std::lock_guard<std::mutex> lk(out_m_); log_.push_back("[nav] the package " + op.id + "'s navmesh (" + op.file + ") not used: " + why); failed_pkgs_.push_back(op.id); continue; }
            // (2048 is the most a mesh takes - nav_mesh.cpp, the bits of a poly ref; a bake past it is refused, not crashed on)
            if (!P->mesh.init(int(std::min<size_t>(2048, std::max<size_t>(64, bk.tiles.size() * 4))), 128)) { std::lock_guard<std::mutex> lk(out_m_); log_.push_back("[nav] the package " + op.id + "'s navmesh not used: its mesh could not be made"); continue; }
            for (const TileLayers& t : bk.tiles) P->mesh.add_tile(t);
            P->rect = op.plot != glm::vec4(0.0f) ? op.plot : bk.rect;
            P->gq = P->mesh.new_query();
            P->ok = true;
            char b[200];
            std::snprintf(b, sizeof(b), "[nav] the package %s's navmesh: %zu tiles, %.1f KB, in %.1f ms", op.id.c_str(), bk.tiles.size(), double(P->mesh.memory_bytes()) / 1024.0, (now_s() - t0) * 1e3);
            { std::unique_lock<std::shared_mutex> ml(mesh_m_); pkgs_.push_back(std::move(P)); }
            for (auto& kv : obs_) kv.second.t = -1e9;               // (obstacles there are put in it too)
            std::lock_guard<std::mutex> lk(out_m_); log_.push_back(b);
        } else if (at >= 0 && op.kind == 1) {
            std::unique_lock<std::shared_mutex> ml(mesh_m_);
            pkgs_[size_t(at)]->set_frame(op.frame);
        } else if (at >= 0 && op.kind == 2) {
            std::unique_lock<std::shared_mutex> ml(mesh_m_);
            for (auto& kv : obs_) { if (kv.second.pkg == at) { kv.second.pkg = -1; kv.second.pkg_ref = 0; } else if (kv.second.pkg > at) --kv.second.pkg; }
            pkgs_.erase(pkgs_.begin() + at);
        }
        cover_dirty_ = true;
    }
}

void NavWorld::do_tiles() {
    std::vector<TileInput> ins;
    { std::lock_guard<std::mutex> lk(inbox_m_); ins.swap(in_tiles_); }
    for (TileInput& in : ins) {
        ++work_seq_;
        // (no longer wanted by the time it came: not built)
        const glm::vec4 r = tile_rect(in.tx, in.tz);
        bool wanted = centres_.empty();
        for (const glm::vec3& c : centres_) wanted = wanted || rect_dist(r, c.x, c.z) <= keep_;
        if (!wanted) continue;
        TileLayers t; std::string why;
        if (!build_tile(in, t, &why)) { std::lock_guard<std::mutex> lk(out_m_); log_.push_back("[nav] tile " + std::to_string(in.tx) + "," + std::to_string(in.tz) + " not built: " + why); continue; }
        { std::unique_lock<std::shared_mutex> ml(mesh_m_); world_->add_tile(t); }
        stale_.erase(tile_key(in.tx, in.tz));
        // (the obstacles on it: TileCache applies one only to the tiles that were there when it came)
        for (auto& kv : obs_) if (in_rect(r, kv.second.at.pos, 6.0f)) kv.second.t = -1e9;
        cover_dirty_ = true;
        tile_ms_sum_ += t.build_ms; ++tile_n_; tile_ms_max_ = std::max(tile_ms_max_, t.build_ms);
        char b[200];
        std::snprintf(b, sizeof(b), "[nav] tile %d,%d: %zu layers, %d triangles, %zu cover points, %.2f ms", in.tx, in.tz, t.layers.size(), t.tris, t.cover.size(), double(t.build_ms));
        std::lock_guard<std::mutex> lk(out_m_); log_.push_back(b);
        if (log_.size() > 400) log_.erase(log_.begin(), log_.begin() + 200);
    }
}

void NavWorld::do_streaming() {
    // tiles beyond `keep` of every centre go
    std::vector<int64_t> drop;
    world_->each_tile([&](int x, int z) {
        const glm::vec4 r = tile_rect(x, z);
        bool keep = false;
        for (const glm::vec3& c : centres_) keep = keep || rect_dist(r, c.x, c.z) <= keep_;
        if (!keep) drop.push_back(tile_key(x, z));
    });
    if (!drop.empty()) {
        ++work_seq_;
        std::unique_lock<std::shared_mutex> ml(mesh_m_);
        for (int64_t k : drop) { world_->remove_tile(key_tx(k), key_tz(k)); stale_.erase(k); }
        cover_dirty_ = true;
    }
    // tiles within `want` of a centre and not built: nearest first
    std::vector<std::pair<float, int64_t>> miss;
    for (const glm::vec3& c : centres_) {
        const int n = int(std::ceil(want_ / kTile)) + 1;
        const int cx = tile_of(c.x), cz = tile_of(c.z);
        for (int z = cz - n; z <= cz + n; ++z)
            for (int x = cx - n; x <= cx + n; ++x) {
                const float d = rect_dist(tile_rect(x, z), c.x, c.z);
                const int64_t k = tile_key(x, z);
                if (d > want_ || (world_->has_tile(x, z) && !stale_.count(k))) continue;      // (a stale one: built anew in its place)
                bool seen = false;
                for (auto& m : miss) if (m.second == k) { m.first = std::min(m.first, d); seen = true; }
                if (!seen) miss.push_back({ d, k });
            }
    }
    std::sort(miss.begin(), miss.end());
    std::lock_guard<std::mutex> lk(out_m_);
    wanted_.clear();
    for (size_t i = 0; i < miss.size() && i < 12; ++i) wanted_.push_back({ key_tx(miss[i].second), key_tz(miss[i].second) });
}

void NavWorld::obstacle_apply(ObsTrack& t, bool remove_only) {
    std::unique_lock<std::shared_mutex> ml(mesh_m_);
    if (t.world_ref) { world_->remove_obstacle(t.world_ref); t.world_ref = 0; }
    if (t.pkg >= 0 && t.pkg_ref && t.pkg < int(pkgs_.size())) pkgs_[size_t(t.pkg)]->mesh.remove_obstacle(t.pkg_ref);
    t.pkg = -1; t.pkg_ref = 0; t.live = false;
    if (remove_only) return;
    const Obstacle& o = t.at;
    if (world_->has_tile(tile_of(o.pos.x), tile_of(o.pos.z))) t.world_ref = world_->add_box(o.pos, o.half, o.yaw);
    for (size_t i = 0; i < pkgs_.size(); ++i) {
        const Pkg& P = *pkgs_[i];
        if (!P.ok) continue;
        const glm::vec3 l = P.local(o.pos);
        if (!in_rect(P.rect, l, 3.0f)) continue;
        t.pkg = int(i);
        t.pkg_ref = pkgs_[i]->mesh.add_box(l, o.half, o.yaw - P.yaw);
        break;
    }
    t.live = true;
}

void NavWorld::do_obstacles() {
    const double now = now_s();
    // the list, nearest to a player first, at most kMaxObstacles
    std::vector<std::pair<float, const Obstacle*>> by;
    for (const Obstacle& o : obs_list_) {
        float d = centres_.empty() ? 0.0f : 1e30f;
        for (const glm::vec3& c : centres_) d = std::min(d, glm::distance(glm::vec2(c.x, c.z), glm::vec2(o.pos.x, o.pos.z)));
        if (o.moving && d > 60.0f) continue;                       // (a car driving far off is nobody's business here)
        by.push_back({ d, &o });
    }
    std::sort(by.begin(), by.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (by.size() > size_t(kMaxObstacles)) by.resize(size_t(kMaxObstacles));
    std::unordered_set<uint32_t> keep;
    for (const auto& b : by) keep.insert(b.second->id);
    int ops = 0;
    for (auto it = obs_.begin(); it != obs_.end() && ops < kObstacleOps;) {
        if (keep.count(it->first)) { ++it; continue; }
        obstacle_apply(it->second, true); ++ops; ++work_seq_;
        it = obs_.erase(it);
    }
    for (const auto& b : by) {
        if (ops >= kObstacleOps) break;
        const Obstacle& o = *b.second;
        ObsTrack& t = obs_[o.id];
        bool go = !t.live || t.t < -1e8;
        if (!go) {
            const bool moved = glm::distance(t.at.pos, o.pos) > 0.5f || std::abs(wrap(t.at.yaw - o.yaw)) > 0.17f || glm::distance(t.at.half, o.half) > 0.1f;
            go = moved && now - t.t >= (o.moving ? 1.0 : 0.25);
        }
        if (!go) continue;
        t.at = o; t.t = now;
        obstacle_apply(t, false); ++ops; ++work_seq_;
    }
}

int NavWorld::pkg_at(glm::vec3 p, float margin) const {
    for (size_t i = 0; i < pkgs_.size(); ++i) {
        const Pkg& P = *pkgs_[i];
        if (!P.ok) continue;
        const glm::vec3 l = P.local(p);
        if (in_rect(P.rect, l, margin) && P.mesh.on_mesh(l, 3.0f)) return int(i);
    }
    return -1;
}

NavWorld::Answer NavWorld::solve(glm::vec3 a, glm::vec3 b) {
    Answer A; A.a = a; A.b = b;
    const int pa = pkg_at(a), pb = pkg_at(b);
    PathStatus last = PathStatus::Ok;
    auto pkg_leg = [&](int k, glm::vec3 from, glm::vec3 to, std::vector<glm::vec3>& out) {
        const Pkg& P = *pkgs_[size_t(k)];
        std::vector<glm::vec3> l;
        const PathStatus s = P.mesh.find_path(P.local(from), P.local(to), l);
        last = s;
        for (const glm::vec3& q : l) out.push_back(P.chart(q));
        return s == PathStatus::Ok || s == PathStatus::Partial;
    };
    // THE WORLD'S MESH WHOLE (2026-12-10, round 2): its tiles hold the packages' colliders too, so where it has tiles at both
    // ends one path of it crosses a package's edge cleanly - and joins a package's islands (a bar's deck on the sand: the
    // bake has the deck, not the sand round it). Asked when the two ends are not on one package's mesh, or that mesh has no
    // whole way between them.
    auto world_whole = [&]() {
        if (!world_->has_tile(tile_of(a.x), tile_of(a.z)) || !world_->has_tile(tile_of(b.x), tile_of(b.z))) return false;
        std::vector<glm::vec3> w;
        if (world_->find_path(a, b, w) != PathStatus::Ok || w.size() < 2) return false;
        A.pts = std::move(w);
        return true;
    };
    if (pa >= 0 && pa == pb) {
        if (pkg_leg(pa, a, b, A.pts) && last == PathStatus::Ok) return A;
        std::vector<glm::vec3> part; part.swap(A.pts);
        if (world_whole()) return A;
        if (last == PathStatus::Partial) { ++path_partial_; A.pts = std::move(part); }
        return A;
    }
    if (pa != pb) ++cross_n_;                                                 // (a package's edge between the two ends)
    if (world_whole()) { if (pa != pb) ++cross_whole_n_; return A; }
    glm::vec3 cur = a;
    if (pa >= 0) {
        // out of the package toward b: as far as its mesh goes that way
        const Pkg& P = *pkgs_[size_t(pa)];
        glm::vec3 lb = P.local(b);
        lb.x = std::clamp(lb.x, P.rect.x + 0.5f, P.rect.z - 0.5f); lb.z = std::clamp(lb.z, P.rect.y + 0.5f, P.rect.w - 0.5f);
        if (!pkg_leg(pa, a, P.chart(lb), A.pts) || A.pts.empty()) { A.pts.clear(); return A; }
        if (last == PathStatus::Partial) ++path_partial_;
        cur = A.pts.back();
    }
    glm::vec3 target = b;
    if (pb >= 0) {
        const Pkg& P = *pkgs_[size_t(pb)];
        glm::vec3 lc = P.local(cur);
        lc.x = std::clamp(lc.x, P.rect.x + 0.5f, P.rect.z - 0.5f); lc.z = std::clamp(lc.z, P.rect.y + 0.5f, P.rect.w - 0.5f);
        glm::vec3 near;
        target = P.mesh.nearest(lc, near, 8.0f) ? P.chart(near) : P.chart(lc);
    }
    if (glm::distance(cur, target) > 0.5f) {
        std::vector<glm::vec3> w;
        const PathStatus s = world_->find_path(cur, target, w);
        if (s == PathStatus::NoStart || s == PathStatus::NoEnd) {
            if (glm::distance(cur, target) > 4.0f) { A.pts.clear(); A.unmeshed = true; return A; }
            w = { cur, target };                                    // (a step across the seam between two meshes)
        } else if (s == PathStatus::Failed) { A.pts.clear(); return A; }
        if (s == PathStatus::Partial) ++path_partial_;
        for (const glm::vec3& q : w) if (A.pts.empty() || glm::distance(A.pts.back(), q) > 0.05f) A.pts.push_back(q);
    }
    if (pb >= 0) {
        std::vector<glm::vec3> l;
        if (pkg_leg(pb, target, b, l) && last == PathStatus::Partial) ++path_partial_;
        if (!l.empty()) for (const glm::vec3& q : l) if (A.pts.empty() || glm::distance(A.pts.back(), q) > 0.05f) A.pts.push_back(q);
    }
    return A;
}

void NavWorld::do_paths() {
    std::vector<Req> reqs;
    {
        std::lock_guard<std::mutex> lk(inbox_m_);
        const size_t n = std::min<size_t>(in_reqs_.size(), 96);
        reqs.assign(in_reqs_.begin(), in_reqs_.begin() + long(n));
        in_reqs_.erase(in_reqs_.begin(), in_reqs_.begin() + long(n));
    }
    if (reqs.empty()) return;
    ++work_seq_;
    std::vector<std::pair<uint32_t, Answer>> done;
    for (const Req& r : reqs) {
        const double t0 = now_s();
        Answer A = solve(r.a, r.b);
        A.r = r.r; A.strict = r.strict;
        path_us_sum_ += (now_s() - t0) * 1e6; ++path_n_;
        if (A.unmeshed) ++path_unmeshed_;
        if (A.pts.size() > 1) { recent_paths_.push_back(A.pts); if (recent_paths_.size() > 24) recent_paths_.erase(recent_paths_.begin()); }
        done.push_back({ r.id, std::move(A) });
    }
    std::lock_guard<std::mutex> lk(out_m_);
    uint32_t newest = 0;
    for (auto& d : done) { newest = d.first; answers_[d.first] = std::move(d.second); }
    // (nobody picks them up - an asker who asked again, or is gone: the OLD ones go, by their numbers, which only
    //  grow. Everything went at once before, the answers a walker was about to pick up with it: he stood, or walked
    //  straight on, until his goal moved.)
    if (answers_.size() > 4096)
        for (auto it = answers_.begin(); it != answers_.end();) it = uint32_t(newest - it->first) > 2048u ? answers_.erase(it) : std::next(it);
}

void NavWorld::publish() {
    std::shared_ptr<std::vector<npc::CoverPoint>> cv;
    if (cover_dirty_) {
        cover_dirty_ = false;
        cv = std::make_shared<std::vector<npc::CoverPoint>>();
        world_->each_tile([&](int x, int z) { if (const auto* c = world_->cover(x, z)) cv->insert(cv->end(), c->begin(), c->end()); });
        for (const auto& P : pkgs_) {
            if (!P->ok) continue;
            const glm::mat3 R(P->to);
            P->mesh.each_tile([&](int x, int z) {
                if (const auto* c = P->mesh.cover(x, z))
                    for (npc::CoverPoint p : *c) { p.pos = P->chart(p.pos); p.normal = glm::normalize(R * p.normal); cv->push_back(p); }
            });
        }
    }
    std::shared_ptr<DebugView> dv;
    bool dbg; glm::vec3 eye; float rad;
    { std::lock_guard<std::mutex> lk(inbox_m_); dbg = dbg_on_; eye = dbg_eye_; rad = dbg_r_; }
    const double now = now_s();
    if (dbg && now - dbg_t_ > 0.3) {
        dbg_t_ = now;
        dv = std::make_shared<DebugView>();
        world_->edges(eye, rad, dv->border, dv->inner);
        for (const auto& P : pkgs_) {
            if (!P->ok) continue;
            const size_t b0 = dv->border.size(), i0 = dv->inner.size();
            P->mesh.edges(P->local(eye), rad, dv->border, dv->inner);
            for (size_t i = b0; i < dv->border.size(); ++i) dv->border[i] = P->chart(dv->border[i]);
            for (size_t i = i0; i < dv->inner.size(); ++i) dv->inner[i] = P->chart(dv->inner[i]);
        }
        dv->paths = recent_paths_;
        for (const auto& kv : obs_) if (kv.second.live) dv->obstacles.push_back(kv.second.at);
    }
    std::lock_guard<std::mutex> lk(out_m_);
    if (cv) cover_ = cv;
    if (dv) {
        auto all = cover_;
        if (all) for (const npc::CoverPoint& p : *all) if (glm::distance(p.pos, eye) < rad) dv->cover.push_back(p);
        dbg_ = dv;
    }
    world_keys_.clear();
    world_->each_tile([&](int x, int z) { world_keys_.insert(tile_key(x, z)); });
    pkg_pub_.clear();
    int ptiles = 0, pm = 0;
    size_t bytes = world_->memory_bytes();
    for (const auto& P : pkgs_) if (P->ok) { pkg_pub_.push_back({ P->inv, P->rect }); ptiles += P->mesh.tile_count(); ++pm; bytes += P->mesh.memory_bytes(); }
    stats_.world_tiles = world_->tile_count();
    stats_.package_meshes = pm; stats_.package_tiles = ptiles;
    int no = 0; for (const auto& kv : obs_) no += kv.second.live;
    stats_.obstacles = no;
    stats_.wanted = int(wanted_.size());
    stats_.tiles_built = tile_n_;
    stats_.tile_ms_mean = tile_n_ ? tile_ms_sum_ / float(tile_n_) : 0.0f;
    stats_.tile_ms_max = tile_ms_max_;
    stats_.paths = path_n_; stats_.paths_unmeshed = path_unmeshed_; stats_.paths_partial = path_partial_; stats_.crossings = cross_n_; stats_.crossings_whole = cross_whole_n_;
    stats_.path_us_mean = path_n_ ? float(path_us_sum_ / path_n_) : 0.0f;
    stats_.bytes = bytes;
}

}  // namespace vibe::nav
