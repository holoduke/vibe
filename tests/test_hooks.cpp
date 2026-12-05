// docs/HOOKS.md is the one table of the game's VIBE_* environment hooks (written by tools/dev/hooks.pl).
// This test holds it true: every hook the code reads is in the table, and the table names no hook that is gone.
// When it fails: `perl tools/dev/hooks.pl`, and commit docs/HOOKS.md with your change.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace {
std::string slurp(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s; s << f.rdbuf();
    return s.str();
}
bool hook_char(char c) { return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
// Every `open`VIBE_<CAPITALS, DIGITS, _>`close` in the text (the rule of tools/dev/hooks.pl).
void names_in(const std::string& text, char open, char close, std::set<std::string>& out) {
    const std::string key = std::string(1, open) + "VIBE_";
    for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + 1)) {
        size_t e = at + key.size();
        while (e < text.size() && hook_char(text[e])) ++e;
        if (e > at + key.size() && e < text.size() && text[e] == close) out.insert(text.substr(at + 1, e - at - 1));
    }
}
std::string list(const std::set<std::string>& a, const std::set<std::string>& b) {   // what a has and b lacks
    std::string s;
    for (const std::string& n : a) if (!b.count(n)) s += " " + n;
    return s;
}
}  // namespace

TEST_CASE("hooks: docs/HOOKS.md names every VIBE_* hook the code reads, and no other", "[hooks]") {
    const std::filesystem::path root = VIBE_SOURCE_DIR;
    std::set<std::string> in_code, in_table, pending;
    for (const auto& e : std::filesystem::recursive_directory_iterator(root / "src")) {
        if (!e.is_regular_file()) continue;
        const std::string ext = e.path().extension().string();
        if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl") continue;
        names_in(slurp(e.path()), '"', '"', in_code);
    }
    REQUIRE(in_code.size() > 100);      // (the tree was found)
    // The table's first column: | `VIBE_X` | ...
    {
        std::istringstream rows(slurp(root / "docs" / "HOOKS.md"));
        std::string row;
        while (std::getline(rows, row)) if (row.rfind("| `VIBE_", 0) == 0) {
            names_in(row.substr(0, row.find('`', 3) + 1), '`', '`', in_table);
            // (a row hooks.pl wrote for a hook only another session's uncommitted code reads: not "read nowhere" in a clean checkout)
            if (row.find("| (not committed yet) ") != std::string::npos) names_in(row.substr(0, row.find('`', 3) + 1), '`', '`', pending);
        }
    }
    // (as two short lists, so a failure names the hooks and nothing else; both: `perl tools/dev/hooks.pl`)
    const std::string read_in_the_code_but_not_in_the_table = list(in_code, in_table);
    std::set<std::string> committed_rows;
    for (const std::string& n : in_table) if (!pending.count(n)) committed_rows.insert(n);
    const std::string in_the_table_but_read_nowhere = list(committed_rows, in_code);
    INFO("THE FIX: run `perl tools/dev/hooks.pl` in the project root and commit docs/HOOKS.md with your change");
    CHECK(read_in_the_code_but_not_in_the_table == "");
    CHECK(in_the_table_but_read_nowhere == "");
}

TEST_CASE("hooks: what counts as a hook's name", "[hooks]") {
    std::set<std::string> n;
    names_in("getenv(\"VIBE_A1_B\") \"VIBE_\" \"VIBE_x\" \"VIBE_PART_\" + s; \"VIBE_C\"", '"', '"', n);
    CHECK(n == std::set<std::string>{ "VIBE_A1_B", "VIBE_PART_", "VIBE_C" });
}
