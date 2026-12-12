// Story scenes: the sequencer's file and timeline (src/game/story_seq.h) and the lizard (src/game/story_lizard.h).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "game/story_lizard.h"
#include "game/story_seq.h"

#include <fstream>
#include <sstream>

using namespace vibe::game::story;
using Catch::Matchers::WithinAbs;

namespace {
std::string read(const char* p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}
const char* kSmall = R"(
scene test
length 10
anchor 100 200 90          # looking along +x
env hour 7 sun 4 -10 clouds 0.1 haze 2 dry
look motion_blur 1.5 grain 0.2
letterbox 0 2.39
letterbox 8 off 1
fade 0 1 black in
fade 9 1 white out
card 1 5 1 A title card
shot 0
  key 0 pos 0 1 0  look 0 1 10  mm 50 focus 4 fstop 2
  key 4 pos 0 2 0  look 0 1 10  mm 100
shot 5 smooth handheld 0.5 back 0.8 -80 9 key 0.3 fill 2.5
  key 5 pos @car 0 3 -10  look @car 0 1 0  mm 35 focus @car
  key 9 pos @car 0 6 -20  look @car 0 1 0
actor car bus path 0 0 0  0 0 100 speed 10 start 2
actor liz lizard at 1 0 1 yaw 0
  act 1 head 30 0.5
  act 2 walk 0.1 1
music 3 assets/story/x.ogg vol 0.5 fade 2
sound 4 tyre_roll follow @car vol 0.8 ref 24 loop until 9
)";
}  // namespace

TEST_CASE("story: a scene file is read; its words and errors", "[story]") {
    const Seq S = parse(kSmall);
    INFO((S.errors.empty() ? std::string() : S.errors.front()));
    CHECK(S.errors.empty());
    CHECK(S.name == "test");
    CHECK_THAT(S.length, WithinAbs(10.0, 1e-6));
    CHECK_THAT(S.heading, WithinAbs(90.0, 1e-6));
    CHECK(S.env.dry);
    CHECK_THAT(S.env.sun_az, WithinAbs(-10.0, 1e-6));
    CHECK_THAT(S.look_v("motion_blur", 0.0f), WithinAbs(1.5, 1e-6));
    REQUIRE(S.shots.size() == 2);
    CHECK(S.shots[1].smooth);
    CHECK_THAT(S.shots[1].handheld, WithinAbs(0.5, 1e-6));
    CHECK_THAT(S.shots[1].back, WithinAbs(0.8, 1e-6));              // (the shot's own back light: strength, azimuth, elevation)
    CHECK_THAT(S.shots[1].back_az, WithinAbs(-80.0, 1e-6));
    CHECK_THAT(S.shots[1].back_el, WithinAbs(9.0, 1e-6));
    CHECK(S.shots[0].back == 0.0f);
    CHECK_THAT(S.shots[1].key, WithinAbs(0.3, 1e-6));               // (the key's strength in this shot)
    CHECK(S.shots[0].key < 0.0f);
    CHECK_THAT(S.shots[1].fill, WithinAbs(2.5, 1e-6));              // (and the fill's)
    CHECK(S.shots[0].fill < 0.0f);
    REQUIRE(S.actors.size() == 2);
    CHECK(S.shots[1].keys[0].pos.actor == 0);           // @car resolved to its index
    CHECK(S.shots[1].keys[0].focus_actor == 0);
    CHECK(S.actors[1].acts.size() == 2);
    CHECK(S.cards.size() == 1);
    CHECK(S.cards[0].text == "A title card");
    REQUIRE(S.cues.size() == 2);
    CHECK(S.cues[1].follow == 0);
    CHECK(S.cues[1].loop);
    CHECK_THAT(S.cues[1].ref, WithinAbs(24.0, 1e-6));               // (a placed sound's own reference distance)
    // mistakes are named with their line
    const Seq bad = parse("scene x\nlength 3\nshot 0\n  key 0 pos 1 2\nfrobnicate 3\nactor a bus\n  act 1 walk 1 1\nkey 2 pos @nobody 0 0 0 look 0 0 1\n");
    CHECK(bad.errors.size() >= 3);
}

TEST_CASE("story: the intro's file is read without an error", "[story]") {
    const std::string text = read("assets/story/intro.seq");
    REQUIRE_FALSE(text.empty());
    const Seq S = parse(text);
    for (const auto& e : S.errors) WARN(e);
    CHECK(S.errors.empty());
    CHECK(S.shots.size() >= 3);
    CHECK(S.actor("bus") >= 0);
    CHECK(S.actor("lizard") >= 0);
    CHECK(S.cards.size() == 1);
    CHECK(S.length > 20.0f);
}

TEST_CASE("story: letterbox, fades and cards over time", "[story]") {
    const Seq S = parse(kSmall);
    const float sa = 16.0f / 9.0f;
    CHECK_THAT(letterbox_aspect(S, 1.0f, sa), WithinAbs(2.39, 1e-4));
    CHECK_THAT(bar_share(2.39f, sa), WithinAbs(0.5 * (1.0 - sa / 2.39), 1e-5));
    CHECK(letterbox_aspect(S, 9.5f, sa) == 0.0f);                       // off after its fade
    glm::vec3 c;
    CHECK_THAT(fade_level(S, 0.0f, c), WithinAbs(1.0, 1e-5));           // black at the start ...
    CHECK_THAT(fade_level(S, 1.5f, c), WithinAbs(0.0, 1e-5));           // ... gone after a second
    CHECK(fade_level(S, 9.5f, c) > 0.3f);
    CHECK(c.x > 0.9f);                                                   // to white at the end
    CHECK(card_alpha(S.cards[0], 0.5f) == 0.0f);
    CHECK_THAT(card_alpha(S.cards[0], 3.0f), WithinAbs(1.0, 1e-5));
    CHECK(card_alpha(S.cards[0], 4.6f) < 0.5f);
}

TEST_CASE("story: a typed card - its letters' times, the pauses, how many show", "[story]") {
    const Seq S = parse("scene t\nlength 12\ncard 2 10 1.3 typed 15 December 2026 - North West Island\ncard 1 3 1 typed sideways\n");
    REQUIRE(S.errors.empty());
    REQUIRE(S.cards.size() == 2);
    const Card& C = S.cards[0];
    CHECK(C.text == "December 2026 - North West Island");
    CHECK_THAT(C.cps, WithinAbs(15.0, 1e-5));
    CHECK(S.cards[1].cps == 0.0f);                                   // ("typed" without a number is the text)
    CHECK(S.cards[1].text == "typed sideways");
    const std::vector<float> T = typed_times(C);
    REQUIRE(T.size() == C.text.size());
    CHECK_THAT(T[0], WithinAbs(kTypedLead, 1e-5));
    float most = 0.0f;
    for (size_t i = 1; i < T.size(); ++i) {
        const float dt = T[i] - T[i - 1];
        CHECK(dt >= 0.6f / 15.0f - 1e-4f);                           // an uneven hand, never faster than 1.4 x the beat
        if (C.text[i - 1] != '6' && C.text[i - 1] != '-') most = std::max(most, dt);
    }
    CHECK(most < 1.7f / 15.0f);
    const size_t after_year = C.text.find("2026") + 4, after_dash = C.text.find('-') + 1;
    CHECK(T[after_year] - T[after_year - 1] > kTypedNumberPause);    // a breath after the year ...
    CHECK(T[after_dash] - T[after_dash - 1] > kTypedDashPause);      // ... and after the dash
    // the rate: ~12 - 18 keys a second over the plain letters; all of it there well before the fade begins
    const float plain = T.back() - T.front() - kTypedNumberPause - kTypedDashPause;
    const float cps = float(T.size() - 1) / plain;
    CHECK(cps > 12.0f); CHECK(cps < 18.0f);
    CHECK(C.t0 + T.back() < C.t1 - C.fade - 1.5f);
    CHECK(typed_count(C, 2.0f + kTypedLead - 0.01f) == 0);
    CHECK(typed_count(C, 2.0f + kTypedLead + 0.001f) == 1);
    CHECK(typed_count(C, 9.0f) == C.text.size());
    CHECK(typed_count(S.cards[1], 1.5f) == S.cards[1].text.size());      // (an untyped card: all of it)
    CHECK(card_alpha(C, 2.25f) > 0.5f);                                  // (a typed card is there at once - its cursor)
}

TEST_CASE("story: the camera between keys; a cut; an actor's frame; the lens", "[story]") {
    const Seq S = parse(kSmall);
    // (the scene's places on flat ground at height 0; the car's frame at its rail position)
    auto car_at = [&](float t) {
        std::vector<glm::vec3> pts{ scene_point(S, glm::vec3(0, 0, 0), {}), scene_point(S, glm::vec3(0, 0, 100), {}) };
        return rail_at(pts, (t - 2.0f) * 10.0f);
    };
    float now = 0.0f;
    auto resolve = [&](const Place& p) {
        if (p.actor == 0) { const RailPose r = car_at(now); Frame f; f.o = r.p; f.yaw = r.yaw; return f.at(p.p); }
        return scene_point(S, p.p, {});
    };
    now = 2.0f;
    CamOut a = camera_at(S, now, resolve);
    REQUIRE(a.valid);
    CHECK(a.shot == 0);
    CHECK_THAT(a.eye.y, WithinAbs(1.5, 0.05));                          // half way up
    CHECK_THAT(a.eye.x, WithinAbs(100.0, 1e-3));                         // (the anchor)
    CHECK_THAT(a.mm, WithinAbs(75.0, 2.0));
    CHECK_THAT(a.focus, WithinAbs(7.02, 0.05));                         // (4 m eased to the second key's, the distance to its look: 10.05)
    // the anchor's heading 90: forward is +x
    CHECK(a.target.x > a.eye.x + 9.0f);
    now = 7.0f;
    const CamOut b = camera_at(S, now, resolve);
    CHECK(b.shot == 1);
    const RailPose r = car_at(now);
    CHECK(glm::length(b.eye - (r.p + glm::vec3(0, 4.5f, 0) - glm::vec3(1, 0, 0) * 15.0f)) < 2.0f);    // behind the car, eased
    CHECK(b.target.x > b.eye.x);
    // a focal length on a 36 mm wide picture: 90 mm sees 22.6 degrees across
    const float v = fov_of_mm(90.0f, 16.0f / 9.0f);
    CHECK_THAT(2.0 * std::atan(std::tan(glm::radians(v) * 0.5) * 16.0 / 9.0), WithinAbs(glm::radians(22.62), 1e-3));
    CHECK(coc_inf_share(90.0f, 2.0f, 1.5f) > coc_inf_share(90.0f, 4.0f, 1.5f));
    CHECK(coc_inf_share(35.0f, 2.0f, 1.5f) < coc_inf_share(90.0f, 2.0f, 1.5f));
    CHECK(coc_inf_share(90.0f, 0.0f, 1.5f) == 0.0f);
}

TEST_CASE("story: the lizard's tongue leaves the mouth downward at every head pitch", "[story]") {
    for (float deg = -30.0f; deg <= 45.0f; deg += 5.0f) {
        const glm::mat4 H = glm::rotate(glm::mat4(1.0f), 0.7f, glm::vec3(0, 1, 0)) * glm::rotate(glm::mat4(1.0f), glm::radians(deg), glm::vec3(1, 0, 0));
        const float rel = liz_tongue_pitch(H);
        CHECK(rel <= 0.0f);                                              // never over the head's own axis
        CHECK(rel >= glm::radians(-40.0f) - 1e-4f);
        // the tongue's own forward in the world: under the level while the head is raised less than 33 degrees
        const glm::vec3 f = glm::vec3(H * glm::rotate(glm::mat4(1.0f), rel, glm::vec3(1, 0, 0)) * glm::vec4(0, 0, -1, 0));
        if (deg <= 32.0f) CHECK(f.y < -0.10f);
        else CHECK(f.y < std::sin(glm::radians(deg - 39.0f)));       // (past that: 40 degrees under the head)
    }
    // in a pose: the tip (2.2 cm out) is never higher than the snout while the lizard peeks with its head raised
    Lizard L; L.peek = true; L.tongue_t = 0.10f;
    const LizardPose P = lizard_pose(L);
    const glm::vec3 root = glm::vec3(P.part[liz::kTongue] * glm::vec4(0, 0, 0, 1));
    const glm::vec3 tip = glm::vec3(P.part[liz::kTongue] * glm::vec4(0, 0, -0.0223f * liz::kS, 1));
    CHECK(P.tongue > 0.9f);
    CHECK(tip.y < root.y);
}

TEST_CASE("story: the lizard walks the distance asked, darts, flicks its tongue", "[story]") {
    std::vector<LizardAct> acts;
    auto act = [&](float t, const char* w, float a, float b) { LizardAct x; x.t = t; x.what = w; x.a = a; x.b = b; acts.push_back(x); };
    act(0.5f, "tongue", 0, 0);
    act(1.0f, "walk", 0.05f, 1.5f);
    act(4.0f, "head", 30.0f, 0.5f);
    act(5.0f, "dart", 90.0f, 0.8f);
    Lizard L; L.yaw = 0.0f;
    auto flat = [](float, float) { return 0.0f; };
    bool tongue_out = false;
    float t = 0.0f;
    for (; t < 3.9f; t += 1.0f / 120.0f) {
        lizard_step(L, acts, 1.0f / 120.0f, flat);
        if (lizard_pose(L).tongue > 0.5f) tongue_out = true;
    }
    CHECK(tongue_out);
    CHECK_THAT(-L.pos.z, WithinAbs(0.05, 0.01));                        // 5 cm forward (yaw 0 looks along -z)
    CHECK(L.speed < 0.01f);
    for (; t < 5.0f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);
    // the head turned to its right: the head part's forward has turned toward +x
    const LizardPose P = lizard_pose(L);
    const glm::vec3 hf = -glm::vec3(P.part[liz::kHead][2]);
    CHECK(hf.x > 0.3f);
    for (; t < 6.5f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);
    CHECK(L.pos.x > 0.6f);                                               // darted off to its right, 0.8 m
    CHECK_THAT(L.yaw, WithinAbs(glm::radians(90.0f), 1e-3));
}

TEST_CASE("story: the lizard's push-up lifts its chest; its tail swings after a turn and comes round", "[story]") {
    std::vector<LizardAct> acts;
    auto act = [&](float t, const char* w, float a, float b) { LizardAct x; x.t = t; x.what = w; x.a = a; x.b = b; acts.push_back(x); };
    act(0.5f, "bob", 1.0f, 0.6f);
    act(2.0f, "dart", 120.0f, 0.3f);
    Lizard L; L.yaw = 0.0f;
    auto flat = [](float, float) { return 0.0f; };
    float t = 0.0f;
    for (; t < 0.4f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);
    const float head_rest = glm::vec3(lizard_pose(L).part[liz::kHead][3]).y;
    for (; t < 0.8f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);      // (the middle of the push-up)
    CHECK(glm::vec3(lizard_pose(L).part[liz::kHead][3]).y > head_rest + 0.004f);
    for (; t < 2.12f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);     // (just after the dart's turn)
    CHECK(std::abs(L.tail_yaw[liz::kTails - 1] - L.yaw) > glm::radians(20.0f));          // the tip still points the old way
    for (; t < 3.5f; t += 1.0f / 120.0f) lizard_step(L, acts, 1.0f / 120.0f, flat);
    CHECK(std::abs(L.tail_yaw[liz::kTails - 1] - L.yaw) < glm::radians(2.0f));           // and has come round
}

TEST_CASE("story: the lizard lies on the surface - pitched up a slope, its tail down a dome's side", "[story]") {
    // a slope rising forward (yaw 0 looks along -z): 0.3 m a metre
    Lizard L; L.yaw = 0.0f;
    auto slope = [](float, float z) { return -0.3f * z; };
    std::vector<LizardAct> none;
    lizard_step(L, none, 1.0f / 60.0f, slope);
    const LizardPose P = lizard_pose(L, slope);
    const glm::vec3 head = glm::vec3(P.part[liz::kHead][3]), body = glm::vec3(P.part[liz::kBody][3]);
    CHECK(head.y > body.y + 0.012f);                                    // the trunk follows the slope (flat: +0.019 m at most)
    CHECK(head.y - slope(head.x, head.z) < 0.03f);                      // ... and the head is not in the air over it
    // a dome (the stone's top) - the body on its crown, the tail's tip on its falling side, not in the air past it
    auto dome = [](float x, float z) { return 0.10f - 3.0f * (x * x + z * z); };
    Lizard D; D.yaw = 0.0f;
    lizard_step(D, none, 1.0f / 60.0f, dome);
    const LizardPose Q = lizard_pose(D, dome);
    const glm::vec3 tip = glm::vec3(Q.part[liz::kTail1 + liz::kTails - 1] * glm::vec4(0.0f, 0.0f, 0.03f, 1.0f));
    CHECK(tip.y - dome(tip.x, tip.z) < 0.012f);                         // (level, it hung 4 cm over the dome)
    CHECK(tip.y - dome(tip.x, tip.z) > -0.006f);
    // flat ground: as before
    auto flat = [](float, float) { return 0.0f; };
    Lizard F; lizard_step(F, none, 1.0f / 60.0f, flat);
    CHECK_THAT(glm::vec3(lizard_pose(F, flat).part[liz::kBody][3]).y, WithinAbs(glm::vec3(lizard_pose(F).part[liz::kBody][3]).y, 1e-4));
}

TEST_CASE("story: seated people - a passenger's look, the player's seat", "[story]") {
    const Seq S = parse("scene t\nlength 5\nactor bus bus path 0 0 0  0 0 100 speed 10\nactor r player at @bus 0.85 1.06 0.6 yaw 12\n"
                        "actor p passenger at @bus -0.4 1.06 2.2 look 37\nshot 0\n  key 0 pos @bus 0 1.7 0 look @bus 0.8 1.5 1.5 focus @r\n");
    for (const auto& e : S.errors) WARN(e);
    CHECK(S.errors.empty());
    REQUIRE(S.actors.size() == 3);
    CHECK(S.actors[1].kind == "player");
    CHECK(S.actors[1].at.actor == 0);
    CHECK(S.actors[2].look == 37);
    CHECK(S.actors[1].look == -1);
    CHECK_FALSE(parse("scene t\nlength 5\nactor p passenger at 0 0 0 look 300\nshot 0\n key 0 pos 0 1 0 look 0 1 1\n").errors.empty());
}

TEST_CASE("story: the player's outfit and his held look (gaze) - the keys, the acts, the look over time", "[story]") {
    const Seq S = parse("scene t\nlength 30\nactor bus bus path 0 0 0  0 0 100 speed 10\n"
                        "actor r player at @bus 0.85 1.06 0.6 yaw 12 outfit uniform gaze 60 -10\n"
                        "  act 10 gaze 70 -14 2\n  act 20 gaze off\n  act 25 gaze -30 5 0\n"
                        "shot 0\n  key 0 pos @bus 0 1.7 0 look @bus 0.8 1.5 1.5 focus @r\n");
    for (const auto& e : S.errors) WARN(e);
    CHECK(S.errors.empty());
    REQUIRE(S.actors.size() == 2);
    const Actor& A = S.actors[1];
    CHECK(A.outfit == "uniform");
    CHECK(A.has_gaze);
    CHECK_THAT(A.gaze_yaw, WithinAbs(60.0, 1e-6));
    CHECK_THAT(A.gaze_pitch, WithinAbs(-10.0, 1e-6));
    REQUIRE(A.acts.size() == 3);
    CHECK(A.acts[1].off);
    CHECK_THAT(A.acts[2].c, WithinAbs(0.0, 1e-6));
    // held from the start
    Gaze g = gaze_at(A, 0.0f);
    CHECK_THAT(g.w, WithinAbs(1.0, 1e-6));
    CHECK_THAT(g.yaw, WithinAbs(60.0, 1e-6));
    // a turn on cue: eased over its 2 s, half way at the middle, there at the end, held after
    CHECK_THAT(gaze_at(A, 9.99f).yaw, WithinAbs(60.0, 1e-6));
    CHECK_THAT(gaze_at(A, 11.0f).yaw, WithinAbs(65.0, 1e-4));
    CHECK_THAT(gaze_at(A, 11.0f).pitch, WithinAbs(-12.0, 1e-4));
    CHECK(gaze_at(A, 10.5f).yaw < 65.0f);
    CHECK_THAT(gaze_at(A, 15.0f).yaw, WithinAbs(70.0, 1e-6));
    // let go over kGazeBlend: the weight goes, the way stays where it was
    g = gaze_at(A, 20.0f + kGazeBlend * 0.5f);
    CHECK_THAT(g.w, WithinAbs(0.5, 1e-4));
    CHECK_THAT(g.yaw, WithinAbs(70.0, 1e-6));
    CHECK_THAT(gaze_at(A, 24.0f).w, WithinAbs(0.0, 1e-6));
    // from nothing, at once (0 s): only the weight comes in, the way is the new one
    g = gaze_at(A, 25.0f);
    CHECK_THAT(g.w, WithinAbs(1.0, 1e-6));
    CHECK_THAT(g.yaw, WithinAbs(-30.0, 1e-6));
    CHECK_THAT(g.pitch, WithinAbs(5.0, 1e-6));
    // an actor without any: no look
    CHECK_THAT(gaze_at(S.actors[0], 5.0f).w, WithinAbs(0.0, 1e-6));
    // mistakes are errors with their line
    CHECK_FALSE(parse("scene t\nlength 5\nactor r player at 0 0 0 gaze 60\nshot 0\n key 0 pos 0 1 0 look 0 1 1\n").errors.empty());
    CHECK_FALSE(parse("scene t\nlength 5\nactor r player at 0 0 0\n act 1 gaze 60\nshot 0\n key 0 pos 0 1 0 look 0 1 1\n").errors.empty());
    CHECK_FALSE(parse("scene t\nlength 5\nactor r player at 0 0 0\n act 1 gaze off -1\nshot 0\n key 0 pos 0 1 0 look 0 1 1\n").errors.empty());
    // the intro: Ritler in his uniform, looking out of the window
    const Seq I = parse(read("assets/story/intro.seq"));
    REQUIRE(I.actor("ritler") >= 0);
    const Actor& R = I.actors[size_t(I.actor("ritler"))];
    CHECK(R.outfit == "uniform");
    const Gaze rg = gaze_at(R, 18.0f);
    CHECK(rg.w > 0.99f);
    CHECK((rg.yaw >= 50.0f && rg.yaw <= 70.0f));
    CHECK(rg.pitch < 0.0f);
}

TEST_CASE("story: a focus pull from one actor to another between two keys", "[story]") {
    using namespace vibe::game::story;
    const Seq S = parse("scene t\nlength 6\nactor a stone at 0 0 1\nactor b bus at 0 0 100\n"
                        "shot 0\n key 0 pos 0 1 0 look 0 1 10 focus @a\n key 2 pos 0 1 0 look 0 1 10 focus @a\n"
                        " key 4 pos 0 1 0 look 0 1 10 focus @b\n key 6 pos 0 1 0 look 0 1 10 focus @b\n");
    REQUIRE(S.errors.empty());
    auto resolve = [&](const Place& p) { return scene_point(S, p.p, {}); };
    auto dist = [](int a) { return a == 0 ? 1.0f : 100.0f; };
    CHECK_THAT(camera_at(S, 1.0f, resolve, dist).focus, Catch::Matchers::WithinAbs(1.0, 1e-4));      // (held on the first)
    const float mid = camera_at(S, 3.0f, resolve, dist).focus;                                         // (half way through the pull)
    CHECK_THAT(mid, Catch::Matchers::WithinAbs(1.0 / (0.5 * (1.0 + 0.01)), 1e-3));                     // (even in 1 / distance: 1.98 m, not 50)
    CHECK(camera_at(S, 2.5f, resolve, dist).focus < mid);
    CHECK_THAT(camera_at(S, 5.0f, resolve, dist).focus, Catch::Matchers::WithinAbs(100.0, 1e-2));    // (held on the second)
}
