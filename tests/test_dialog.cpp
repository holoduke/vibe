// Dialogue with the world's people (src/game/dialog.h) and the film camera of a talk (src/game/film_shot.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "game/dialog.h"
#include "game/film_shot.h"

#include <glm/gtc/matrix_transform.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>

using namespace vibe::game;
using Catch::Matchers::WithinAbs;

namespace {
const char* kSmall = R"(
dialog test
who someone
name Ana
node a
  say Hello there.
  mood happy
  choice Bye -> z
  choice Drink | $5 -> buy
node buy
  pay 5 else poor
  say Here.
  serve Water
  next a
node poor
  say No money, no water.
  next a
node z
  say Bye.
  end
)";
std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
}  // namespace

TEST_CASE("dialog: a file is read into nodes, choices, notes and actions", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    REQUIRE(dialog::parse(kSmall, ds, err));
    REQUIRE(ds.size() == 1);
    const dialog::Dialog& d = ds[0];
    CHECK(d.who == "someone");
    CHECK(d.start == "a");
    REQUIRE(d.find("a") == 0);
    const dialog::Node& a = d.nodes[0];
    CHECK(a.say == "Hello there.");
    CHECK(a.mood == "happy");
    REQUIRE(a.choices.size() == 2);
    CHECK(a.choices[1].text == "Drink");
    CHECK(a.choices[1].note == "$5");
    CHECK(a.choices[1].next == "buy");
    const dialog::Node& b = d.nodes[size_t(d.find("buy"))];
    CHECK(b.pay == 5);
    CHECK(b.pay_else == "poor");
    CHECK(b.serve == "Water");
}

TEST_CASE("dialog: what does not hold together is refused, with the line", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    CHECK_FALSE(dialog::parse("dialog x\nwho y\nnode a\n  say hi\n  next nowhere\n", ds, err));
    CHECK(err.find("nowhere") != std::string::npos);
    ds.clear();
    CHECK_FALSE(dialog::parse("dialog x\nwho y\nnode a\n  say hi\n  mood giddy\n  end\n", ds, err));
    CHECK(err.find("line 5") != std::string::npos);
    ds.clear();
    CHECK_FALSE(dialog::parse("dialog x\nwho y\nnode a\n  say hi\n  next a\n", ds, err));      // (no way out)
    CHECK(err.find("no end") != std::string::npos);
}

TEST_CASE("dialog: the runner goes line -> choices -> answer -> the chosen node, and pays", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    REQUIRE(dialog::parse(kSmall, ds, err));
    long long cash = 7;
    dialog::Runner r;
    r.start(ds[0], cash);
    CHECK(r.phase == dialog::Phase::Line);
    CHECK(r.at().id == "a");
    r.line_done(cash);
    CHECK(r.phase == dialog::Phase::Choices);
    CHECK_FALSE(r.choose(5));
    REQUIRE(r.choose(1));
    CHECK(r.phase == dialog::Phase::Answer);
    r.answer_done(cash);
    CHECK(r.at().id == "buy");
    CHECK(cash == 2);
    CHECK(r.paid == 5);
    r.line_done(cash);
    CHECK(r.phase == dialog::Phase::Serve);
    r.serve_done(cash);
    CHECK(r.at().id == "a");
    // not enough cash now: the else node, nothing taken
    r.line_done(cash); r.choose(1); r.answer_done(cash);
    CHECK(r.at().id == "poor");
    CHECK(cash == 2);
    r.line_done(cash);                    // (next a)
    r.line_done(cash); r.choose(0); r.answer_done(cash);
    CHECK(r.at().id == "z");
    r.line_done(cash);
    CHECK(r.phase == dialog::Phase::Done);
}

TEST_CASE("dialog: every dialogue of assets/world reads and holds together", "[dialog]") {
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(VIBE_SOURCE_DIR "/assets/world")) {
        if (e.path().extension() != ".dialog") continue;
        std::vector<dialog::Dialog> ds; std::string err;
        INFO(e.path().string() << ": " << err);
        REQUIRE(dialog::parse(read_all(e.path().string()), ds, err));
        for (const auto& d : ds) {
            ++n;
            CHECK_FALSE(d.name.empty());
            for (const auto& nd : d.nodes) for (const auto& c : nd.choices) CHECK(c.text.size() < 48);      // (one line on the choice panel)
        }
    }
    CHECK(n >= 1);
}

TEST_CASE("dialog: the barkeeper asks how she can help - drinks, the place, her number, or leave", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    REQUIRE(dialog::parse(read_all(VIBE_SOURCE_DIR "/assets/world/tideline.dialog"), ds, err));
    const dialog::Dialog& d = ds[0];
    CHECK(d.who == "beach_bartender");
    const dialog::Node& h = d.nodes[size_t(d.find(d.start))];
    CHECK(h.say == "How can I help?");
    REQUIRE(h.choices.size() == 4);
    CHECK(h.choices[0].text == "Drinks");
    CHECK(h.choices[1].text == "Tell me more about this place");
    CHECK(h.choices[2].text == "Can you give me your number?");
    CHECK(h.choices[3].next == "bye");
    // the place: the beachfront and the neighbourhood, and a way back
    const dialog::Node& p = d.nodes[size_t(d.find(h.choices[1].next))];
    REQUIRE(p.choices.size() == 3);
    CHECK(p.choices[0].text == "What about the beachfront?");
    CHECK(p.choices[1].text == "What can we do here in the neighbourhood?");
    const std::string front = d.nodes[size_t(d.find(p.choices[0].next))].say;
    for (const char* w : { "bar", "sea", "lounge music", "boardwalk" }) { INFO(w); CHECK(front.find(w) != std::string::npos); }
    const dialog::Node& ar = d.nodes[size_t(d.find(p.choices[1].next))];
    const std::string around = ar.say + " " + d.nodes[size_t(d.find(ar.next))].say;
    for (const char* w : { "dirt racing", "rocket", "launch site", "shopping centre", "castle" }) { INFO(w); CHECK(around.find(w) != std::string::npos); }
    CHECK(d.nodes[size_t(d.find(p.choices[2].next))].id == "again");
    // her number: no, with a smile - and it leads back to the bar
    const dialog::Node& nb = d.nodes[size_t(d.find(h.choices[2].next))];
    CHECK(nb.say.find("number") != std::string::npos);
    REQUIRE(nb.choices.size() == 2);
    CHECK(nb.choices[0].next == "menu");
    // every line of hers is short: two sentences or so
    for (const auto& nd : d.nodes) { INFO(nd.id); CHECK(nd.say.size() < 140); }
    // the drinks are on the bar's boards
    const std::string boards = read_all(VIBE_SOURCE_DIR "/tools/beach/make_beach.py");
    for (const auto& nd : d.nodes) if (!nd.serve.empty()) { INFO(nd.serve); CHECK(boards.find("'" + nd.serve + "'") != std::string::npos); }
    // leaving ends it; a drink with $20 is served and paid
    long long cash = 20;
    dialog::Runner r; r.start(d, cash);
    r.line_done(cash); r.choose(0); r.answer_done(cash);
    r.line_done(cash); r.choose(0); r.answer_done(cash);
    CHECK(r.at().serve == "Salt & Lime");
    CHECK(cash == 13);
    r.start(d, cash); r.line_done(cash); r.choose(3); r.answer_done(cash); r.line_done(cash);
    CHECK(r.phase == dialog::Phase::Done);
}

TEST_CASE("dialog: a choice has the line the player says and its recording", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    REQUIRE(dialog::parse("dialog x\nwho y\nnode a\n  say Yes?\n  choice Drinks | $5 -> a\n    line I could use a drink.\n    voice voice/hero/ask.ogg\n  choice Bye -> z\nnode z\n  say Bye.\n  end\n", ds, err));
    const dialog::Node& a = ds[0].nodes[0];
    REQUIRE(a.choices.size() == 2);
    CHECK(a.choices[0].text == "Drinks");
    CHECK(a.choices[0].note == "$5");
    CHECK(a.choices[0].said() == "I could use a drink.");
    CHECK(a.choices[0].voice == "voice/hero/ask.ogg");
    CHECK(a.choices[1].said() == "Bye");                    // (no line: the entry's own words)
    CHECK(a.choices[1].voice.empty());
    // the woman's body: the same name in the folder beside it
    CHECK(dialog::player_voice_file(a.choices[0], false) == "voice/hero/ask.ogg");
    CHECK(dialog::player_voice_file(a.choices[0], true) == "voice/heroine/ask.ogg");
    CHECK(dialog::player_voice_file(a.choices[1], true).empty());
    // a line or a voice before any choice is refused
    std::vector<dialog::Dialog> bad;
    CHECK_FALSE(dialog::parse("dialog x\nwho y\nnode a\n  say hi\n  line Hello.\n  end\n", bad, err));
    CHECK(err.find("line 5") != std::string::npos);
    // HOW LONG HE SPEAKS: his recording and a short breath; unvoiced, a reading time by the words
    CHECK_THAT(dialog::answer_hold(a.choices[0], 2.0f), WithinAbs(2.0f + dialog::kAnswerAfter, 1e-5));
    CHECK(dialog::answer_hold(a.choices[1], 0.0f) == 1.5f);
    CHECK(dialog::answer_hold(a.choices[0], 0.0f) > 1.5f);
    CHECK(dialog::answer_hold(a.choices[0], 0.0f) < 3.0f);
    // his subtitle is typed within the recording
    const std::string& s = a.choices[0].said();
    CHECK(dialog::chars_shown(s, dialog::text_clock(s, 0.0f, 2.0f)) == 0);
    CHECK(dialog::chars_shown(s, dialog::text_clock(s, dialog::kVoiceTypeShare * 2.0f + 0.01f, 2.0f)) == s.size());
    CHECK(dialog::text_clock(s, 1.0f, 0.0f) == 1.0f);
}

TEST_CASE("dialog: the mouth follows the text - open on vowels, shut on m b p and in pauses, quiet after", "[dialog]") {
    const std::string s = "Ma, mama.";
    CHECK(dialog::speak_length(s) > 0.5f);
    const float t_a = dialog::char_start(s, 1) + 0.9f * dialog::char_time('a');
    const float t_m = dialog::char_start(s, 4) + 0.9f * dialog::char_time('m');
    CHECK(dialog::mouth_at(s, t_a).open > 0.8f);
    CHECK(dialog::mouth_at(s, t_m).open < 0.1f);
    CHECK(dialog::mouth_at(s, dialog::speak_length(s) + 0.1f).open == 0.0f);
    // the typewriter is on the same clock
    CHECK(dialog::chars_shown(s, 0.0f) == 0);
    CHECK(dialog::chars_shown(s, t_a) == 1);
    CHECK(dialog::chars_shown(s, 100.0f) == s.size());
    // a pause after a comma is longer than a letter
    CHECK(dialog::char_time(',') > 2.0f * dialog::char_time('a'));
}

TEST_CASE("dialog: a recorded line lasts as long as its recording, the subtitle is typed within it", "[dialog]") {
    dialog::Node n; n.say = "Hello stranger, how can I help you?";
    const float text = dialog::speak_length(n.say);
    // no recording: the text's own rhythm
    CHECK(dialog::said_length(n, 0.0f) == text);
    CHECK(dialog::line_hold(n, 0.0f) == dialog::line_hold(n));
    CHECK(dialog::text_clock(n, 1.0f, 0.0f) == 1.0f);
    // a 3.1 s recording: the line is 3.1 s and a breath, the typing done before the voice is
    const float v = 3.1f;
    CHECK(dialog::said_length(n, v) == v);
    CHECK_THAT(dialog::line_hold(n, v), WithinAbs(v + dialog::kVoiceAfter, 1e-5));
    CHECK(dialog::chars_shown(n.say, dialog::text_clock(n, 0.0f, v)) == 0);
    CHECK(dialog::chars_shown(n.say, dialog::text_clock(n, dialog::kVoiceTypeShare * v + 0.01f, v)) == n.say.size());
    CHECK(dialog::chars_shown(n.say, dialog::text_clock(n, 0.5f * v, v)) < n.say.size());
    n.hold = 0.2f;
    CHECK_THAT(dialog::line_hold(n, v), WithinAbs(v + 0.2f, 1e-5));
}

TEST_CASE("dialog: every line of the talk is spoken - hers, and the player's for the man's and the woman's body", "[dialog]") {
    std::vector<dialog::Dialog> ds; std::string err;
    REQUIRE(dialog::parse(read_all(VIBE_SOURCE_DIR "/assets/world/tideline.dialog"), ds, err));
    auto both = [](const std::string& sound) {      // the recording and its face's curve
        CHECK(std::filesystem::exists(VIBE_SOURCE_DIR "/assets/" + sound));
        CHECK(std::filesystem::exists(VIBE_SOURCE_DIR "/assets/" + sound.substr(0, sound.rfind('.')) + ".face"));
    };
    int n = 0, mine = 0;
    for (const auto& nd : ds[0].nodes) {
        if (nd.say.empty()) continue;
        INFO(nd.id);
        REQUIRE_FALSE(nd.sound.empty());
        both(nd.sound);
        ++n;
        for (const auto& c : nd.choices) {
            INFO(c.text);
            REQUIRE_FALSE(c.voice.empty());
            CHECK(c.voice.rfind("voice/hero/", 0) == 0);
            both(dialog::player_voice_file(c, false));
            both(dialog::player_voice_file(c, true));
            ++mine;
        }
    }
    CHECK(n == 15);
    CHECK(mine >= 20);
}

TEST_CASE("dialog film: every shot stands on the same side of the line, the two face each other across the screen", "[dialog]") {
    const glm::vec3 N(2.0f, 1.6f, -1.4f), P(0.2f, 1.65f, 0.3f);
    for (float side : { 1.0f, -1.0f }) {
        const glm::vec3 a = film::axis(N, P), S = film::side_vec(a, side);
        for (dialog::Shot s : { dialog::Shot::Ots, dialog::Shot::Close, dialog::Shot::Reverse, dialog::Shot::Two, dialog::Shot::Wide }) {
            const film::Pose p = film::shot(s, N, P, side, 16.0f / 9.0f);
            INFO("shot " << int(s) << " side " << side);
            CHECK(glm::dot(p.eye - P, S) > 0.0f);                 // (the line's side)
            CHECK(std::abs(glm::length(p.fwd) - 1.0f) < 1e-3f);
            // N is always on the same side of the picture, P on the other
            if (s == dialog::Shot::Two || s == dialog::Shot::Wide) CHECK(film::screen_side(p, N) == -film::screen_side(p, P));
            CHECK(film::screen_side(p, N) == film::screen_side(film::shot(dialog::Shot::Ots, N, P, side, 16.0f / 9.0f), N));
        }
    }
}

TEST_CASE("dialog film: the subject lands on the thirds the shot asks for", "[dialog]") {
    const glm::vec3 eye(0.0f, 1.6f, 0.0f), subj(0.6f, 1.75f, -2.0f);
    const float fov = 36.0f, aspect = 16.0f / 9.0f;
    const glm::vec3 f = film::frame_dir(eye, subj, fov, aspect, 0.33f, 0.33f);
    const glm::mat4 V = glm::lookAt(eye, eye + f, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 Pm = glm::perspective(glm::radians(fov), aspect, 0.05f, 100.0f);
    const glm::vec4 c = Pm * V * glm::vec4(subj, 1.0f);
    CHECK_THAT(c.x / c.w, WithinAbs(0.33, 0.04));
    CHECK_THAT(c.y / c.w, WithinAbs(0.33, 0.04));
    // the close-up puts N's eye in the upper third
    const glm::vec3 N(2.0f, 1.6f, -1.4f), P(0.2f, 1.65f, 0.3f);
    const film::Pose p = film::shot(dialog::Shot::Close, N, P, 1.0f, aspect);
    const glm::mat4 V2 = glm::lookAt(p.eye, p.eye + p.fwd, glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::vec4 c2 = glm::perspective(glm::radians(p.fov), aspect, 0.05f, 100.0f) * V2 * glm::vec4(N, 1.0f);
    CHECK(c2.y / c2.w > 0.2f);
    CHECK(c2.y / c2.w < 0.45f);
}

TEST_CASE("dialog film: a close-up blocked by a thing on the counter moves to the nearest clear view, on its side", "[dialog]") {
    CHECK(film::segment_hits_tri({ 0, 0, -1 }, { 0, 0, 1 }, { -1, -1, 0 }, { 1, -1, 0 }, { 0, 1, 0 }));
    CHECK_FALSE(film::segment_hits_tri({ 0, 0, 0.5f }, { 0, 0, 1 }, { -1, -1, 0 }, { 1, -1, 0 }, { 0, 1, 0 }));
    CHECK_FALSE(film::segment_hits_tri({ 2, 0, -1 }, { 2, 0, 1 }, { -1, -1, 0 }, { 1, -1, 0 }, { 0, 1, 0 }));
    const glm::vec3 N(2.0f, 1.6f, -1.4f), P(0.2f, 1.65f, 0.3f);
    const float aspect = 16.0f / 9.0f;
    const glm::vec3 S = film::side_vec(film::axis(N, P), 1.0f);
    const film::Pose plain = film::shot(dialog::Shot::Close, N, P, 1.0f, aspect);
    // a 30 cm square card half way between the lens and her face, facing the lens: blocks the plain shot
    const glm::vec3 m = 0.5f * (plain.eye + N), d = glm::normalize(N - plain.eye);
    const glm::vec3 r = glm::normalize(glm::cross(d, glm::vec3(0, 1, 0))) * 0.15f, u(0, 0.15f, 0);
    const glm::vec3 q0 = m - r - u, q1 = m + r - u, q2 = m + r + u, q3 = m - r + u;
    auto clear = [&](const film::Pose& p) {
        return !film::segment_hits_tri(p.eye, N, q0, q1, q2) && !film::segment_hits_tri(p.eye, N, q0, q2, q3);
    };
    REQUIRE_FALSE(clear(plain));
    const std::vector<film::Fix> c = film::fix_candidates();
    REQUIRE(film::fix_cost(c.front()) == 0.0f);
    bool found = false;
    for (const film::Fix& f : c) {
        const film::Pose p = film::fix_apply(plain, f, aspect);
        if (!film::fix_keeps_side(plain, p, S) || !clear(p)) continue;
        found = true;
        CHECK(glm::dot(p.eye - N, S) >= 0.08f);                          // (never across the 180-degree line)
        CHECK(film::screen_side(p, N) == film::screen_side(plain, N));    // (she stays where the shot keeps her)
        CHECK(fix_cost(f) < 6.0f);                                       // (a small move, not the far end of the list)
        break;
    }
    CHECK(found);
}
