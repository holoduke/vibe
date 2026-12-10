// A STALE PACKED INDEX IS NOT USED (engine/place_package.h index_fresh, 2026-12-09): the index of a folder of place
// packages is held to the folder before it is believed - the same folders, each manifest's bytes, each places and
// roads file. Anything else and the folders are read one by one, as without an index: an out-of-date index costs
// start-up time, never a level whose ground or roads are an older version's.
#include "engine/place_package.h"

#include <catch2/catch_test_macros.hpp>
#include "test_tmp.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace vibe;

namespace {
namespace fs = std::filesystem;
void put(const fs::path& f, const std::string& text) { std::ofstream(f, std::ios::binary) << text; }
void make_pkg(const fs::path& dir, const std::string& id, int version, const std::string& level, bool roads) {
    fs::create_directories(dir / id);
    put(dir / id / "place.pkg", "vibe-place 2\nid " + id + "\nversion " + std::to_string(version) + "\nplaces a.places\n" + (roads ? "roads a.roads\n" : "") +
                                "stream far f.mesh read 3000 free 3500\nstream main m.mesh read 400 free 500\nlevel near in 300 out 350 draw main:*\nlevel far draw far:*\n");
    put(dir / id / "a.places", "place " + id + "\n  shape rect 0 0 50 50\n  ground flat " + level + " blend 5\n");
    if (roads) put(dir / id / "a.roads", "road access\n  leave 1 2\n  arrive 3 4 5\n");
    put(dir / id / "f.mesh", "\n"); put(dir / id / "m.mesh", "\n");
}
}  // namespace

TEST_CASE("place index: an index that no longer says what its folder holds is not used", "[package][placeindex][packed]") {
    const fs::path dir = vibe::test::tmp_path("stale_index");      // (this process's own: test_tmp.h)
    std::error_code ec;
    fs::remove_all(dir, ec);
    make_pkg(dir, "pa", 1, "7", false);
    make_pkg(dir, "pb", 1, "8", true);
    const std::string d = dir.generic_string(), file = (dir / place_package::kIndexFile).generic_string();
    std::string err;
    std::vector<place_package::Record> recs;
    auto write = [&] { size_t n = 0; REQUIRE(place_package::write_index(d, &n, &err)); REQUIRE(n == 2); };
    auto fresh = [&] { recs.clear(); err.clear(); REQUIRE(place_package::read_index(file, d, recs, &err)); return place_package::index_fresh(d, recs, &err); };
    write();
    REQUIRE(fresh());
    REQUIRE(recs[0].places_file == "a.places"); REQUIRE(recs[0].roads_file.empty()); REQUIRE(recs[1].roads_file == "a.roads");
    REQUIRE(recs[0].sig != 0); REQUIRE(recs[0].sig != recs[1].sig);
    // (the same folder given with the other slashes)
    { std::string back = d; for (char& ch : back) if (ch == '/') ch = '\\'; REQUIRE(place_package::index_fresh(back, recs, &err)); }

    // the ground of a place edited, in as many bytes as before (no size and no version tells): not used
    put(dir / "pa" / "a.places", "place pa\n  shape rect 0 0 50 50\n  ground flat 9 blend 5\n");
    REQUIRE_FALSE(fresh());
    REQUIRE(err.find("pa") != std::string::npos); REQUIRE(err.find("a.places") != std::string::npos);
    write(); REQUIRE(fresh());
    // a road changed
    put(dir / "pb" / "a.roads", "road access\n  leave 1 2\n  arrive 3 4 6\n");
    REQUIRE_FALSE(fresh());
    REQUIRE(err.find("a.roads") != std::string::npos);
    write(); REQUIRE(fresh());
    // a manifest changed (a new version; a sealed package's manifest changes with any of its files - their checksums)
    make_pkg(dir, "pb", 2, "8", true);
    REQUIRE_FALSE(fresh());
    REQUIRE(err.find("manifest") != std::string::npos);
    write(); REQUIRE(fresh());
    // a package came
    make_pkg(dir, "pc", 1, "5", false);
    REQUIRE_FALSE(fresh());
    REQUIRE(err.find("pc") != std::string::npos);
    // ... and went again; then one of the index's own is gone
    fs::remove_all(dir / "pc", ec);
    REQUIRE(fresh());
    fs::remove_all(dir / "pa", ec);
    REQUIRE_FALSE(fresh());
    REQUIRE(err.find("gone") != std::string::npos);
    // an index of the format before (no signatures) is not read at all
    put(dir / "old.index", "vibe-place-index 1\npackage pb 2 pb 3500.000 0 0 0 0 0 0 0 0\n\n\n");
    REQUIRE_FALSE(place_package::read_index((dir / "old.index").generic_string(), d, recs, &err));
    fs::remove_all(dir, ec);
}
