// Shader hot reload: see shader_hot.h.
#include "engine/shader_hot.h"

#include "engine/log.h"
#include "engine/vk_pipelines.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <vector>

namespace vibe::hot {

namespace {

// One line of <shaders>/hot_manifest.txt: a compiled shader, its main source, the build's command.
struct Unit {
    std::string name;                 // "cube_gbuf.frag" (the .spv's name without ".spv")
    std::string source;               // the file given to glslc
    std::string command;              // the whole command line, as the build runs it
    std::vector<std::string> deps;    // source + every file it includes (from <name>.spv.d)
    uint64_t stamp = 0;               // the newest write time among deps that was compiled (or seen at start)
};

// A pipeline the engine holds, and how to make it again.
struct Rec {
    bool compute = false;
    vkpipe::GraphicsPipelineConfig cfg;        // graphics (the modules in it are stale: by name below)
    std::string names[4];                      // vert, tesc, tese, frag  /  compute: [0]
    VkPipelineLayout layout = VK_NULL_HANDLE;  // compute
    VkPipelineCreateFlags flags = 0;           // compute
};

std::atomic<bool> g_on{false};
std::atomic<bool> g_quit{false};
std::atomic<bool> g_has_alias{false};
std::atomic<int>  g_swaps{0}, g_failures{0};
VkDevice g_device = VK_NULL_HANDLE;
std::thread g_thread;

std::mutex g_rec_mutex;                                    // g_recs
std::unordered_map<VkPipeline, Rec> g_recs;
std::shared_mutex g_alias_mutex;                           // g_alias, g_garbage
std::unordered_map<VkPipeline, VkPipeline> g_alias;        // the owner's handle -> what is bound instead
std::vector<VkPipeline> g_garbage;                         // replaced replacements: destroyed in stop()

std::mutex g_note_mutex;
std::string g_note;                                        // the message on the screen
bool g_note_error = false;
std::chrono::steady_clock::time_point g_note_at{};

thread_local bool t_internal = false;                      // a rebuild of ours: not a pipeline of the engine's

std::vector<Unit> g_units;
std::string g_dir;                                         // the compiled shaders' folder

void say(bool error, const std::string& text) {
    if (error) log::warnf("[hot] %s", text.c_str()); else log::infof("[hot] %s", text.c_str());
    std::lock_guard<std::mutex> lk(g_note_mutex);
    g_note = text; g_note_error = error; g_note_at = std::chrono::steady_clock::now();
}

// "out.spv: a.frag b.glsl \<newline> c.glsl" -> the files after the colon.
std::vector<std::string> read_depfile(const std::string& path) {
    std::vector<std::string> out;
    std::ifstream f(path);
    if (!f) return out;
    std::stringstream ss; ss << f.rdbuf();
    std::string all = ss.str();
    // (the target's own "C:/..." has a colon too: the separator is the first ": " or ":\n")
    size_t colon = std::string::npos;
    for (size_t i = 1; i + 1 < all.size(); ++i)
        if (all[i] == ':' && (all[i + 1] == ' ' || all[i + 1] == '\n' || all[i + 1] == '\r' || all[i + 1] == '\\')) { colon = i; break; }
    if (colon == std::string::npos) return out;
    std::string cur;
    for (size_t i = colon + 1; i <= all.size(); ++i) {
        const char c = i < all.size() ? all[i] : ' ';
        if (c == '\\' && i + 1 < all.size() && all[i + 1] == ' ') { cur += ' '; ++i; continue; }     // an escaped space
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || (c == '\\' && i + 1 < all.size() && (all[i + 1] == '\n' || all[i + 1] == '\r'))) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            continue;
        }
        cur += c;
    }
    return out;
}

void refresh_deps(Unit& u) {
    u.deps = read_depfile(g_dir + "/" + u.name + ".spv.d");
    if (std::find(u.deps.begin(), u.deps.end(), u.source) == u.deps.end()) u.deps.push_back(u.source);
}

uint64_t newest(const Unit& u) {
    uint64_t s = 0;
    for (const std::string& d : u.deps) s = (std::max)(s, file_stamp(d));
    return s;
}

bool load_manifest() {
    g_dir = vkpipe::shader_dir();
    std::ifstream f(g_dir + "/hot_manifest.txt");
    if (!f) { say(true, "no " + g_dir + "/hot_manifest.txt (made by CMake at configure time): shader hot reload is off"); return false; }
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t a = line.find('\t'), b = a == std::string::npos ? a : line.find('\t', a + 1);
        if (b == std::string::npos) continue;
        Unit u;
        u.name = line.substr(0, a);
        u.source = line.substr(a + 1, b - a - 1);
        u.command = line.substr(b + 1);
        refresh_deps(u);
        u.stamp = newest(u);
        g_units.push_back(std::move(u));
    }
    return !g_units.empty();
}

// Runs the build's own command for one shader. The output goes to a temporary name first, so a
// failed compile never leaves half a .spv where the next start would read it.
bool compile(Unit& u, std::string& err) {
    const std::string out = g_dir + "/" + u.name + ".spv";
    std::string cmd = u.command;
    // (the command names its outputs "<out>" and "<out>.d": both to ".hot" names for this run)
    const std::string tmp = out + ".hot";
    for (size_t p = 0; (p = cmd.find(out, p)) != std::string::npos; p += tmp.size()) cmd.replace(p, out.size(), tmp);
    const std::string full = "\"" + cmd + " 2>&1\"";
#ifdef _WIN32
    FILE* p = _popen(full.c_str(), "r");
#else
    FILE* p = popen((cmd + " 2>&1").c_str(), "r");
#endif
    if (!p) { err = "could not start the shader compiler"; return false; }
    char buf[512];
    while (std::fgets(buf, sizeof(buf), p)) err += buf;
#ifdef _WIN32
    const int rc = _pclose(p);
#else
    const int rc = pclose(p);
#endif
    std::error_code ec;
    if (rc != 0 || !std::filesystem::exists(tmp, ec)) {
        std::filesystem::remove(tmp, ec); std::filesystem::remove(tmp + ".d", ec);
        if (err.empty()) err = "the shader compiler failed (exit " + std::to_string(rc) + ")";
        return false;
    }
    err.clear();
    std::filesystem::rename(tmp, out, ec);
    if (ec) { err = "could not replace " + out; return false; }
    // (the dependency file names the temporary output: written again under the real name, for Ninja and for us)
    {
        std::ifstream d(tmp + ".d"); std::stringstream ss; ss << d.rdbuf(); std::string text = ss.str();
        d.close();
        for (size_t q = 0; (q = text.find(tmp, q)) != std::string::npos; q += out.size()) text.replace(q, tmp.size(), out);
        if (!text.empty()) { std::ofstream o(out + ".d", std::ios::trunc | std::ios::binary); o << text; }
        std::filesystem::remove(tmp + ".d", ec);
    }
    return true;
}

// Builds every pipeline made from one of `names` again and takes the new ones into use.
void rebuild_users(const std::vector<std::string>& names) {
    std::vector<std::pair<VkPipeline, Rec>> todo;
    {
        std::lock_guard<std::mutex> lk(g_rec_mutex);
        for (const auto& [p, r] : g_recs)
            for (const std::string& n : r.names)
                if (!n.empty() && std::find(names.begin(), names.end(), n) != names.end()) { todo.push_back({ p, r }); break; }
    }
    int ok = 0, bad = 0;
    for (auto& [orig, r] : todo) {
        if (g_quit.load()) return;
        VkShaderModule mods[4]{};
        VkPipeline made = VK_NULL_HANDLE;
        std::string why;
        try {
            for (int i = 0; i < 4; ++i)
                if (!r.names[i].empty()) mods[i] = vkpipe::load_shader_module(g_device, g_dir + "/" + r.names[i] + ".spv");
            t_internal = true;
            if (r.compute) {
                VkComputePipelineCreateInfo ci{};
                ci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
                ci.flags = r.flags;
                ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
                ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
                ci.stage.module = mods[0];
                ci.stage.pName = "main";
                ci.layout = r.layout;
                if (vkCreateComputePipelines(g_device, vkpipe::pipeline_cache(), 1, &ci, nullptr, &made) != VK_SUCCESS) { made = VK_NULL_HANDLE; why = "vkCreateComputePipelines failed"; }
            } else {
                vkpipe::GraphicsPipelineConfig cfg = r.cfg;
                cfg.vert = mods[0]; cfg.tesc = mods[1]; cfg.tese = mods[2]; cfg.frag = mods[3];
                made = vkpipe::build_graphics_pipeline(g_device, cfg);
            }
        } catch (const std::exception& e) { why = e.what(); made = VK_NULL_HANDLE; }
        t_internal = false;
        for (VkShaderModule m : mods) if (m) vkDestroyShaderModule(g_device, m, nullptr);
        if (!made) { ++bad; g_failures.fetch_add(1); say(true, "pipeline not rebuilt (" + why + "): the old one stays"); continue; }
        {
            std::unique_lock<std::shared_mutex> lk(g_alias_mutex);
            // (the owner may have destroyed its pipeline while this one compiled)
            bool alive;
            { std::lock_guard<std::mutex> rk(g_rec_mutex); alive = g_recs.count(orig) != 0; }
            if (!alive) { g_garbage.push_back(made); continue; }
            auto it = g_alias.find(orig);
            if (it != g_alias.end()) { g_garbage.push_back(it->second); it->second = made; }
            else g_alias[orig] = made;
            g_has_alias.store(true);
        }
        ++ok; g_swaps.fetch_add(1);
    }
    std::string list;
    for (const std::string& n : names) list += (list.empty() ? "" : ", ") + n;
    if (ok > 0 || bad == 0) say(false, "reloaded " + list + ": " + std::to_string(ok) + " pipeline" + (ok == 1 ? "" : "s") + " in use" + (todo.empty() ? " (no pipeline of this run uses it)" : ""));
}

void watch_loop() {
    using namespace std::chrono_literals;
    std::unordered_map<std::string, uint64_t> pending;          // a change seen once: taken when it is the same at the next look (the editor has finished writing)
    while (!g_quit.load()) {
        for (int i = 0; i < 5 && !g_quit.load(); ++i) std::this_thread::sleep_for(100ms);
        std::vector<Unit*> changed;
        for (Unit& u : g_units) {
            const uint64_t now = newest(u);
            if (now == u.stamp) { pending.erase(u.name); continue; }
            auto it = pending.find(u.name);
            if (it == pending.end() || it->second != now) { pending[u.name] = now; continue; }
            pending.erase(it);
            u.stamp = now;
            changed.push_back(&u);
        }
        if (changed.empty()) continue;
        // A header's change is many shaders: compiled side by side, a few at a time (the game is running).
        std::vector<std::string> done;
        std::mutex done_mutex;
        std::string batch_err;          // (said again after the good ones: an error stays on the screen)
        std::atomic<size_t> next{0};
        auto worker = [&] {
            for (size_t k; (k = next.fetch_add(1)) < changed.size() && !g_quit.load();) {
                Unit& u = *changed[k];
                const auto t0 = std::chrono::steady_clock::now();
                std::string err;
                if (!compile(u, err)) {
                    g_failures.fetch_add(1);
                    while (!err.empty() && (err.back() == '\n' || err.back() == '\r')) err.pop_back();
                    const std::string msg = u.name + " does not compile - the old shader stays in use:\n" + err;
                    say(true, msg);
                    { std::lock_guard<std::mutex> lk(done_mutex); batch_err = msg; }
                    continue;
                }
                refresh_deps(u);
                u.stamp = (std::max)(u.stamp, newest(u));
                log::infof("[hot] compiled %s in %.1f s", u.name.c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
                std::lock_guard<std::mutex> lk(done_mutex);
                done.push_back(u.name);
            }
        };
        std::vector<std::thread> pool;
        const size_t n_threads = (std::min)(changed.size(), size_t(4));
        for (size_t i = 1; i < n_threads; ++i) pool.emplace_back(worker);
        worker();
        for (std::thread& t : pool) t.join();
        if (!done.empty() && !g_quit.load()) rebuild_users(done);
        if (!batch_err.empty()) say(true, batch_err);
    }
}

} // namespace

uint64_t file_stamp(const std::string& path) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(path, ec);
    return ec ? 0 : static_cast<uint64_t>(t.time_since_epoch().count());
}

bool enabled() {
    static const bool on = [] { const char* e = std::getenv("VIBE_HOT"); return e && e[0] && e[0] != '0'; }();
    return on;
}

void start(VkDevice device) {
    if (!enabled() || g_on.load()) return;
    g_device = device;
    if (!load_manifest()) return;
    g_on.store(true);
    g_quit.store(false);
    g_thread = std::thread(watch_loop);
    log::infof("[hot] shader hot reload on: watching the sources of %d shaders (%s)", int(g_units.size()), g_dir.c_str());
}

void quiesce() {
    g_quit.store(true);
    if (g_thread.joinable()) g_thread.join();
}

void stop(VkDevice device) {
    quiesce();
    std::unique_lock<std::shared_mutex> lk(g_alias_mutex);
    for (auto& [o, n] : g_alias) vkDestroyPipeline(device, n, nullptr);
    for (VkPipeline p : g_garbage) vkDestroyPipeline(device, p, nullptr);
    g_alias.clear(); g_garbage.clear();
    g_has_alias.store(false);
    g_on.store(false);
    std::lock_guard<std::mutex> rk(g_rec_mutex);
    g_recs.clear();
}

void note_graphics(VkPipeline p, const vkpipe::GraphicsPipelineConfig& cfg, const std::string names[4]) {
    if (!g_on.load(std::memory_order_relaxed) || t_internal || !p) return;
    Rec r;
    r.cfg = cfg;
    for (int i = 0; i < 4; ++i) r.names[i] = names[i];
    std::lock_guard<std::mutex> lk(g_rec_mutex);
    g_recs[p] = std::move(r);
}

VkResult create_compute_pipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                  const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* alloc,
                                  VkPipeline* out) {
    const VkResult res = vkCreateComputePipelines(device, cache, count, infos, alloc, out);
    if (res != VK_SUCCESS || !g_on.load(std::memory_order_relaxed) || t_internal) return res;
    for (uint32_t i = 0; i < count; ++i) {
        const std::string name = vkpipe::module_name(infos[i].stage.module);
        if (name.empty() || !out[i]) continue;
        // (a stage with specialisation constants or an entry point of its own could not be made again from this record)
        if (infos[i].stage.pSpecializationInfo || infos[i].stage.pNext || infos[i].pNext) continue;
        Rec r;
        r.compute = true;
        r.names[0] = name;
        r.layout = infos[i].layout;
        r.flags = infos[i].flags;
        std::lock_guard<std::mutex> lk(g_rec_mutex);
        g_recs[out[i]] = std::move(r);
    }
    return res;
}

void cmd_bind_pipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (g_has_alias.load(std::memory_order_relaxed)) {
        std::shared_lock<std::shared_mutex> lk(g_alias_mutex);
        auto it = g_alias.find(pipeline);
        if (it != g_alias.end()) pipeline = it->second;
    }
    vkCmdBindPipeline(cmd, point, pipeline);
}

void destroy_pipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks* alloc) {
    if (g_on.load(std::memory_order_relaxed) && pipeline) {
        { std::lock_guard<std::mutex> lk(g_rec_mutex); g_recs.erase(pipeline); }
        std::unique_lock<std::shared_mutex> lk(g_alias_mutex);
        auto it = g_alias.find(pipeline);
        if (it != g_alias.end()) { vkDestroyPipeline(device, it->second, nullptr); g_alias.erase(it); }
    }
    vkDestroyPipeline(device, pipeline, alloc);
}

int swaps() { return g_swaps.load(); }
int failures() { return g_failures.load(); }

void draw_notice() {
    if (!g_on.load(std::memory_order_relaxed)) return;
    std::string text; bool error = false; double age = 0.0;
    {
        std::lock_guard<std::mutex> lk(g_note_mutex);
        if (g_note.empty()) return;
        text = g_note; error = g_note_error;
        age = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_note_at).count();
    }
    if (!error && age > 4.0) return;            // (an error stays until the next good compile)
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const float fs = ImGui::GetFontSize();
    const ImVec2 disp = ImGui::GetIO().DisplaySize;
    const std::string shown = (error ? "Shader hot reload - ERROR\n" : "Shader hot reload\n") + text;
    const float wrap = disp.x * 0.7f;
    const ImVec2 ts = ImGui::CalcTextSize(shown.c_str(), nullptr, false, wrap);
    const float pad = fs * 0.6f;
    const ImVec2 p0(disp.x * 0.5f - ts.x * 0.5f - pad, fs * 2.0f);
    const ImVec2 p1(p0.x + ts.x + pad * 2.0f, p0.y + ts.y + pad * 2.0f);
    dl->AddRectFilled(p0, p1, error ? IM_COL32(60, 10, 10, 225) : IM_COL32(10, 30, 14, 210), fs * 0.3f);
    dl->AddRect(p0, p1, error ? IM_COL32(255, 90, 80, 255) : IM_COL32(110, 220, 130, 255), fs * 0.3f);
    dl->AddText(ImGui::GetFont(), fs, ImVec2(p0.x + pad, p0.y + pad), IM_COL32(240, 240, 240, 255), shown.c_str(), nullptr, wrap);
}

} // namespace vibe::hot
