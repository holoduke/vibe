// Place packages fetched on demand, hardened (engine/place_fetch.h; 2026-12-10): the retry rule, the cache's bound, the
// two steps of a package (its stand-in, then the rest), a newer version replacing a cached folder - and the http path,
// run against a server of this test's own on 127.0.0.1 (started and stopped here; nothing leaves the machine).
#include "engine/place_fetch.h"
#include "engine/place_package.h"
#include "engine/resource.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#endif

using namespace vibe;
namespace fs = std::filesystem;

namespace {
void write_file(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << text;
}
std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
std::string box_mesh(const char* group, float s) {
    char b[400];
    std::snprintf(b, sizeof(b), "mesh %s 2\n0 0 0 0 1 0 0 0\n%.1f 0 0 0 1 0 1 0\n%.1f 0 %.1f 0 1 0 1 1\n0 0 0 0 1 0 0 0\n%.1f 0 %.1f 0 1 0 1 1\n0 0 %.1f 0 1 0 0 1\n", group, s, s, s, s, s, s);
    return b;
}
// A package of two levels in a remote folder: a far stand-in of its own file, a near model (padded to `near_kb`).
void make_package(const fs::path& remote, const std::string& id, int version, size_t near_kb = 4) {
    const fs::path d = remote / id;
    write_file(d / "place.pkg", "vibe-place 2\nid " + id + "\nversion " + std::to_string(version) + "\nplaces p.places\ncol p.col\n"
               "stream far far.mesh read 2500 free 3000\nstream main main.mesh read 400 free 520\n"
               "level near in 300 out 360 draw main:*\nlevel far draw far:*\nmaterial m -1 0.5 0.5 0.5\n");
    write_file(d / "p.places", "place " + id + "\n  shape rect 90000 90000 90060 90060\n  at 90030 300 90030\n");
    write_file(d / "p.col", "box -5 0 -5 5 3 5\n");
    write_file(d / "far.mesh", box_mesh("far.m", 10.0f) + "# version " + std::to_string(version) + "\n");
    write_file(d / "main.mesh", box_mesh("s.m", 10.0f) + std::string(near_kb * 1024, '#') + "\n");
}
// The roots of this test: a remote folder, and the cache pointed at a folder of its own (put back when it ends).
struct Roots {
    fs::path remote, cache;
    explicit Roots(const char* name) {
        remote = vibe::test::tmp_path(std::string(name) + "_remote");
        cache = vibe::test::tmp_path(std::string(name) + "_cache");
        std::error_code ec;
        fs::remove_all(remote, ec); fs::remove_all(cache, ec);
        fs::create_directories(remote); fs::create_directories(cache / "places");
        res::set_root("cache", cache.generic_string());
        place_fetch::set_cache_limit(uint64_t(1) << 40);
    }
    ~Roots() {
        place_fetch::set_base("");
        res::set_root("cache", "");
        place_fetch::set_cache_limit(uint64_t(4096) << 20);
        std::error_code ec;
        fs::remove_all(remote, ec); fs::remove_all(cache, ec);
    }
    std::string root(const std::string& id) const { return res::where("cache:places") + "/" + id; }
};

#ifdef _WIN32
// A SERVER OF THIS TEST'S OWN on 127.0.0.1 (a port the system picks): GET <path> gives the file under `dir`, 404 when
// there is none; a path in `fail` answers 503 that many times first. Stopped - and its thread joined - when the object goes.
struct LocalServer {
    SOCKET ls = INVALID_SOCKET;
    int port = 0;
    fs::path dir;
    std::thread th;
    std::atomic<bool> stop{ false };
    std::mutex m;
    std::map<std::string, int> fail, asked;
    explicit LocalServer(const fs::path& d) : dir(d) {
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w);
        ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = 0; inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        listen(ls, 16);
        int len = sizeof(a);
        getsockname(ls, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        th = std::thread([this] { run(); });
    }
    ~LocalServer() { close(); }
    void close() {
        if (stop.exchange(true)) return;
        closesocket(ls);
        if (th.joinable()) th.join();
        WSACleanup();
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port); }
    int count(const std::string& path) { std::lock_guard<std::mutex> lk(m); return asked[path]; }
    void run() {
        while (!stop.load()) {
            fd_set fds; FD_ZERO(&fds); FD_SET(ls, &fds);
            timeval tv{ 0, 50000 };
            if (select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            const SOCKET c = accept(ls, nullptr, nullptr);
            if (c == INVALID_SOCKET) continue;
            std::string req; char buf[2048];
            DWORD to = 2000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
            while (req.find("\r\n\r\n") == std::string::npos) { const int n = recv(c, buf, sizeof(buf), 0); if (n <= 0) break; req.append(buf, size_t(n)); }
            std::string path;
            if (req.rfind("GET ", 0) == 0) path = req.substr(4, req.find(' ', 4) - 4);
            bool refuse = false;
            { std::lock_guard<std::mutex> lk(m); ++asked[path]; auto it = fail.find(path); if (it != fail.end() && it->second > 0) { --it->second; refuse = true; } }
            std::string body, head;
            std::error_code ec;
            const fs::path f = dir / fs::u8path(path.empty() ? std::string() : path.substr(1));
            if (refuse) head = "HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            else if (path.find("..") != std::string::npos || !fs::is_regular_file(f, ec)) head = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            else { body = read_file(f); head = "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n"; }
            const std::string out = head + body;
            for (size_t at = 0; at < out.size();) { const int n = send(c, out.data() + at, int(out.size() - at), 0); if (n <= 0) break; at += size_t(n); }
            shutdown(c, SD_SEND);
            closesocket(c);
        }
    }
};
#endif
}  // namespace

TEST_CASE("fetch: a failed fetch is tried again after a wait that grows, a hopeless one rarely", "[fetch][retry]") {
    CHECK(place_fetch::retry_delay(1, false) == 2.0);
    CHECK(place_fetch::retry_delay(2, false) == 4.0);
    CHECK(place_fetch::retry_delay(5, false) == 32.0);
    CHECK(place_fetch::retry_delay(6, false) == 60.0);          // the cap
    CHECK(place_fetch::retry_delay(40, false) == 60.0);
    CHECK(place_fetch::retry_delay(1, true) == 300.0);           // not on the server, a checksum that does not match
    CHECK(place_fetch::permanent(place_fetch::kNotThere));
    CHECK(place_fetch::permanent(place_fetch::kMismatch));
    CHECK_FALSE(place_fetch::permanent(place_fetch::kNoAnswer));
    CHECK_FALSE(place_fetch::permanent(place_fetch::kHttp));
    place_fetch::Retry r;
    CHECK(r.due(0.0));                                           // never failed: at once
    r.failed(100.0, false);
    CHECK_FALSE(r.due(101.9));
    CHECK(r.due(102.0));
    r.failed(102.0, false);
    CHECK_FALSE(r.due(105.9));
    CHECK(r.due(106.0));
    double t = 106.0;
    for (int i = 0; i < 20; ++i) { r.failed(t, false); CHECK(r.next_s - t <= 60.0); t = r.next_s; }      // never further off than the cap
    r.ok();
    CHECK(r.tries == 0);
    CHECK(r.due(t));
    r.failed(t, true);
    CHECK_FALSE(r.due(t + 299.0));
    CHECK(r.due(t + 300.0));
}

TEST_CASE("fetch: the cache's bound deletes the folders used longest ago, never one in use", "[fetch][cache]") {
    using E = place_fetch::CacheEntry;
    const std::vector<E> e = { { "a", 400, 10, false }, { "b", 300, 30, false }, { "c", 200, 20, false }, { "d", 500, 5, true }, { "e", 100, 40, false } };
    CHECK(place_fetch::pick_evictions(e, 1500).empty());                                   // it fits (1500)
    CHECK(place_fetch::pick_evictions(e, 1499) == std::vector<std::string>{ "a" });        // the oldest that is not in use (d is, though older)
    CHECK(place_fetch::pick_evictions(e, 1000) == std::vector<std::string>{ "a", "c" });
    CHECK(place_fetch::pick_evictions(e, 600) == std::vector<std::string>{ "a", "c", "b" });
    CHECK(place_fetch::pick_evictions(e, 0) == std::vector<std::string>{ "a", "c", "b", "e" });      // what is in use stays, whatever the bound
    // the same age: the same answer every time (by name)
    const std::vector<E> same = { { "x", 10, 7, false }, { "y", 10, 7, false }, { "z", 10, 7, false } };
    CHECK(place_fetch::pick_evictions(same, 15) == std::vector<std::string>{ "z", "y" });
    CHECK(place_fetch::pick_evictions({}, 0).empty());
}

TEST_CASE("fetch: a package comes in two steps - its stand-in, then the rest - and the index names the stand-in", "[fetch]") {
    Roots R("vibe_t_fetch2");
    make_package(R.remote, "two_step", 1);
    // the index names the stand-in's file
    std::string err; size_t n = 0;
    REQUIRE(place_package::write_index(R.remote.generic_string(), &n, &err));
    REQUIRE(n == 1);
    CHECK(read_file(R.remote / place_package::kIndexFile).find(" far far.mesh") != std::string::npos);
    std::vector<place_package::Record> recs;
    REQUIRE(place_package::read_index((R.remote / place_package::kIndexFile).generic_string(), R.remote.generic_string(), recs, &err));
    REQUIRE(recs.size() == 1);
    REQUIRE(recs[0].far_files == std::vector<std::string>{ "far.mesh" });
    CHECK(recs[0].version == 1);

    place_fetch::set_base("file:///" + R.remote.generic_string());
    const std::string root = R.root("two_step");
    REQUIRE(place_fetch::remote_package(root));
    CHECK(place_fetch::have(root) == place_fetch::kNothing);
    uint64_t bytes = 0; int why = 0;
    REQUIRE(place_fetch::ensure_standin("two_step", root, 1, recs[0].far_files, &err, &bytes, &why));
    CHECK(place_fetch::have(root, 1) == place_fetch::kStandin);
    CHECK(fs::exists(fs::u8path(root + "/far.mesh")));
    CHECK(fs::exists(fs::u8path(root + "/p.col")));
    CHECK_FALSE(fs::exists(fs::u8path(root + "/main.mesh")));          // the megabytes are not here yet
    CHECK(bytes < 2048);                                              // one small step
    CHECK_FALSE(fs::exists(fs::u8path(root + ".new")));                // (built beside, put in place whole)
    // ... and that is a package the loader can open: its near model is fetched when it is wanted
    place_package::Package p;
    REQUIRE(place_package::load(root, p, &err, false));
    CHECK(p.id == "two_step");
    // again: nothing is fetched
    bytes = 77;
    REQUIRE(place_fetch::ensure_standin("two_step", root, 1, recs[0].far_files, &err, &bytes, &why));
    CHECK(bytes == 77);
    // step 2
    REQUIRE(place_fetch::ensure_package("two_step", root, &err, &bytes, 1, &why));
    CHECK(place_fetch::complete(root, 1));
    CHECK(fs::exists(fs::u8path(root + "/main.mesh")));
    CHECK(bytes > 4000);
    REQUIRE(place_package::load(root, p, &err, true));

    // A NEWER VERSION IN THE INDEX replaces the cached folder; until it is all here the old one stands
    make_package(R.remote, "two_step", 2);
    CHECK(place_fetch::have(root, 2) == place_fetch::kNothing);       // (what is here is version 1)
    CHECK(place_fetch::have(root, 1) == place_fetch::kComplete);
    CHECK_FALSE(place_fetch::ensure_standin("two_step", root, 3, {}, &err, &bytes, &why));      // the remote has no version 3
    CHECK(why == place_fetch::kMismatch);
    CHECK(place_fetch::have(root, 1) == place_fetch::kComplete);      // ... and the old folder is untouched
    REQUIRE(place_fetch::ensure_standin("two_step", root, 2, {}, &err, &bytes, &why));      // (no names from the index: the manifest's last level)
    CHECK(place_fetch::have(root, 2) == place_fetch::kStandin);
    CHECK(read_file(fs::u8path(root + "/far.mesh")).find("# version 2") != std::string::npos);
    CHECK_FALSE(fs::exists(fs::u8path(root + "/main.mesh")));          // (version 1's near model went with its folder)
    REQUIRE(place_fetch::ensure_package("two_step", root, &err, &bytes, 2, &why));
    CHECK(place_fetch::complete(root, 2));

    // a package the remote does not have: refused whole, and that does not mend by waiting
    CHECK_FALSE(place_fetch::ensure_standin("no_such_place", R.root("no_such_place"), 1, {}, &err, &bytes, &why));
    CHECK(why == place_fetch::kNotThere);
    CHECK_FALSE(fs::exists(fs::u8path(R.root("no_such_place"))));
    // an index line is not trusted with paths: only files the manifest names are fetched
    make_package(R.remote, "odd", 1);
    write_file(R.remote / "odd" / "secret.txt", "not a file of the package");
    REQUIRE(place_fetch::ensure_standin("odd", R.root("odd"), 1, { "secret.txt", "../two_step/place.pkg", "far.mesh" }, &err, &bytes, &why));
    CHECK_FALSE(fs::exists(fs::u8path(R.root("odd") + "/secret.txt")));
    CHECK(fs::exists(fs::u8path(R.root("odd") + "/far.mesh")));
}

TEST_CASE("fetch: the cache is kept under its bound - the folders used longest ago go, what this run used stays", "[fetch][cache]") {
    Roots R("vibe_t_fetchc");
    for (const char* id : { "old_a", "old_b", "old_c" }) make_package(R.remote, id, 1, 64);
    make_package(R.remote, "now_d", 1, 64);
    place_fetch::set_base("file:///" + R.remote.generic_string());
    std::string err;
    for (const char* id : { "old_a", "old_b", "old_c" }) REQUIRE(place_fetch::ensure_package(id, R.root(id), &err));
    // (an earlier run fetched those three: their `.used` is old - a, the oldest, then b, then c)
    const auto now = fs::file_time_type::clock::now();
    fs::last_write_time(fs::u8path(R.root("old_a") + "/.used"), now - std::chrono::hours(72));
    fs::last_write_time(fs::u8path(R.root("old_b") + "/.used"), now - std::chrono::hours(48));
    fs::last_write_time(fs::u8path(R.root("old_c") + "/.used"), now - std::chrono::hours(24));
    place_fetch::set_cache_limit(200 * 1024);        // (a new run: nothing measured, nothing in use; room for three of the four 66 KB folders)
    REQUIRE(place_fetch::ensure_package("now_d", R.root("now_d"), &err));
    uint64_t freed = 0;
    CHECK(place_fetch::evict(&freed) == 1);
    CHECK(freed > 60 * 1024);
    CHECK_FALSE(fs::exists(fs::u8path(R.root("old_a"))));        // the one used longest ago
    CHECK(fs::exists(fs::u8path(R.root("old_b"))));
    CHECK(fs::exists(fs::u8path(R.root("now_d"))));
    CHECK(place_fetch::cache_bytes() <= 200 * 1024);
    CHECK(place_fetch::evict(&freed) == 0);                      // it fits: nothing more
    // a bound smaller than what is in use: everything else goes, what this run used stays
    place_fetch::touch(R.root("old_c"));
    place_fetch::set_cache_limit(1024);
    place_fetch::touch(R.root("old_c")); place_fetch::touch(R.root("now_d"));      // (in use in this "run")
    CHECK(place_fetch::evict(&freed) == 1);
    CHECK_FALSE(fs::exists(fs::u8path(R.root("old_b"))));
    CHECK(fs::exists(fs::u8path(R.root("old_c"))));
    CHECK(fs::exists(fs::u8path(R.root("now_d"))));
    // what was deleted comes again when it is wanted
    REQUIRE(place_fetch::ensure_package("old_a", R.root("old_a"), &err));
    CHECK(place_fetch::complete(R.root("old_a")));
}

#ifdef _WIN32
TEST_CASE("fetch: http against a server on 127.0.0.1 - a file, a 404, a 503 that mends, a server that is gone", "[fetch][http]") {
    Roots R("vibe_t_fetchh");
    make_package(R.remote, "over_http", 1, 200);
    std::string err; size_t n = 0;
    REQUIRE(place_package::write_index(R.remote.generic_string(), &n, &err));
    uint64_t bytes = 0; int why = 0;
    {
        LocalServer S(R.remote);
        REQUIRE(S.port >= 1024);      // (a port the system picked for this test: high, never 80)
        place_fetch::set_base(S.url() + "/");
        CHECK(place_fetch::base() == S.url());
        // the index, as start-up fetches it
        REQUIRE(place_fetch::fetch_index(&err));
        CHECK(read_file(fs::u8path(res::where("cache:places") + "/" + place_package::kIndexFile)) == read_file(R.remote / place_package::kIndexFile));
        // one file, byte for byte (200 KB: several reads)
        const std::string dest = (R.cache / "one.mesh").generic_string();
        REQUIRE(place_fetch::get("over_http/main.mesh", dest, &err, &bytes, &why));
        CHECK(bytes == fs::file_size(R.remote / "over_http" / "main.mesh"));
        CHECK(read_file(fs::u8path(dest)) == read_file(R.remote / "over_http" / "main.mesh"));
        CHECK_FALSE(fs::exists(fs::u8path(dest + ".part")));
        // not on the server: said so, nothing written
        CHECK_FALSE(place_fetch::get("over_http/none.mesh", (R.cache / "none.mesh").generic_string(), &err, &bytes, &why));
        CHECK(why == place_fetch::kNotThere);
        CHECK_FALSE(fs::exists(R.cache / "none.mesh"));
        // A SERVER THAT FAILS AND MENDS: the whole package's first step fails twice (503 on its sidecar), and the retry
        // rule - driven here by a clock of the test's - brings it in at the third try; nothing half made is left between
        { std::lock_guard<std::mutex> lk(S.m); S.fail["/over_http/p.col"] = 2; }
        const std::string root = R.root("over_http");
        place_fetch::Retry retry;
        double clock = 1000.0; int tries = 0; bool in = false;
        for (int step = 0; step < 100 && !in; ++step, clock += 1.0) {
            if (!retry.due(clock)) continue;
            ++tries;
            if (place_fetch::ensure_standin("over_http", root, 1, { "far.mesh" }, &err, &bytes, &why)) { retry.ok(); in = true; break; }
            CHECK(why == place_fetch::kHttp);
            CHECK_FALSE(place_fetch::permanent(why));
            CHECK(place_fetch::have(root) == place_fetch::kNothing);
            CHECK_FALSE(fs::exists(fs::u8path(root)));
            retry.failed(clock, place_fetch::permanent(why));
        }
        CHECK(in);
        CHECK(tries == 3);
        CHECK(clock == 1006.0);                                   // failed at 1000 and 1002, in at 1006: 2 s, then 4 s
        CHECK(place_fetch::have(root, 1) == place_fetch::kStandin);
        CHECK(S.count("/over_http/main.mesh") == 1);              // (the near model was not asked for by the stand-in's step: once, by the test above)
        REQUIRE(place_fetch::ensure_package("over_http", root, &err, &bytes, 1, &why));
        CHECK(place_fetch::complete(root, 1));
        CHECK(S.count("/over_http/main.mesh") == 2);
        CHECK(read_file(fs::u8path(root + "/main.mesh")) == read_file(R.remote / "over_http" / "main.mesh"));
        S.close();
        // THE SERVER IS GONE: a fetch says so within the timeouts, as a failure that may mend
        const auto t0 = std::chrono::steady_clock::now();
        CHECK_FALSE(place_fetch::get("over_http/far.mesh", (R.cache / "gone.mesh").generic_string(), &err, &bytes, &why));
        CHECK(why == place_fetch::kNoAnswer);
        CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 0.001 * (place_fetch::kTimeoutMs[0] + place_fetch::kTimeoutMs[1]) + 2.0);
        // ... and what the cache holds is still the whole package
        CHECK(place_fetch::complete(root, 1));
    }
    // AN HTTP REMOTE WITHOUT A PORT IS REFUSED - nothing ever connects to port 80 by default (a machine may forward it)
    place_fetch::set_base("http://127.0.0.1");
    CHECK_FALSE(place_fetch::get("a", (R.cache / "a").generic_string(), &err, &bytes, &why));
    CHECK(why == place_fetch::kBadUrl);
    place_fetch::set_base("http://127.0.0.1/some/path");
    CHECK_FALSE(place_fetch::get("a", (R.cache / "a").generic_string(), &err, &bytes, &why));
    CHECK(why == place_fetch::kBadUrl);
    place_fetch::set_base("http://127.0.0.1:0");
    CHECK_FALSE(place_fetch::get("a", (R.cache / "a").generic_string(), &err, &bytes, &why));
    CHECK(why == place_fetch::kBadUrl);
    // a URL of no kind this reads
    place_fetch::set_base("ftp://127.0.0.1/x");
    CHECK_FALSE(place_fetch::get("a", (R.cache / "a").generic_string(), &err, &bytes, &why));
    CHECK(why == place_fetch::kBadUrl);
}
#endif
