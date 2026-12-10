#pragma once
// DIALOGUE WITH PEOPLE OF THE WORLD (2026-12-07, the owner: "walk up to the barkeeper at the beach bar, press E, she
// says 'Hello stranger, how can I help you?', then 3 options ... like a big story RPG"). The rules only - no engine
// types: the text format, a dialogue's runner (which line, which choices, what happens), and the mouth's motion from
// a line's text. The engine's side (the prompt, the film camera, the subtitles, the person's face and body, the
// drink served) is vk_engine/people/talk.cpp; the camera's rules are game/film_shot.h. Tests: tests/test_dialog.cpp [dialog].
//
// THE FILE (assets/world/<place>.dialog; every *.dialog of assets/world is read). Lines; '#' starts a comment;
// indentation is free. A file holds one or more dialogues:
//
//   dialog <id>                  a new dialogue
//   who <selector>               whom it belongs to: a kind of person the engine can tell (beach_bartender)
//   name <text>                  the speaker's name in the subtitles ("Nadia")
//   role <text>                  a small line under the name ("The Tideline")
//   start <node>                 the first node (default: the first one written)
//   node <id>                    a node: one line said and what follows it
//     say <text>                 the line ("Hello stranger, how can I help you?"); none: a node that only leads on
//     mood <emotion>             the face while saying it (kMoods below; default content)
//     gesture <g>                none | nod | talk | shrug | point | wave | laugh (at the line's start; default nod)
//     shot <s>                   auto | close | ots | reverse | two | wide (the camera on this line; auto: close)
//     sound <file>               the line as recorded, under assets/ (voice/nadia/hello.ogg): played from the speaker's
//                                mouth; its length is the line's (the subtitle typed to it), the face follows the curve
//                                baked from it (the same name, .face: engine/face_curve.h). None: the mouth follows the text
//     hold <seconds>             how long the line stays after it is all said (default by its length)
//     choice <text> [| <note>] -> <node>     an answer the player can give (at most kMaxChoices); the note stands
//                                at the right of the entry ("$7")
//       line <text>              (after a choice) what the player SAYS when he takes it - it may be a fuller
//                                sentence than the menu's entry ("I could use a drink."); none: the entry's text
//       voice <file>             (after a choice) that line as recorded for the man's body, under assets/
//                                (voice/hero/ask_drinks.ogg; its face's curve beside it, .face): played from the
//                                player's mouth with the camera on him. The woman's body has the same name under
//                                voice/heroine/ (player_voice_file). None: the words only, a short pause
//     next <node>                where it goes on when there are no choices
//     pay <n> [else <node>]      the price of what this node gives: taken from the player's cash when the node is
//                                entered; not enough cash: the dialogue goes to the else node instead (nothing taken)
//     cash <+n|-n>               cash given (+) or taken (-) without a question
//     serve <what>               after the line: the person makes the drink and puts it on the counter (the engine's
//                                serve; <what> is its name: "Salt & Lime")
//     end                        after this line the talk is over
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

namespace vibe::game::dialog {

constexpr int kMaxChoices = 4;

// The faces a line can be said with: the names of the NPC faces' expressions (npc_world.cpp kEmotions).
inline const char* const kMoods[] = { "neutral", "content", "happy", "laughing", "amused", "sad", "grieving", "angry", "furious",
                                      "surprised", "afraid", "disgusted", "scornful", "bored", "tired", "focused", "worried",
                                      "in pain", "suspicious", "proud", "pensive", "shouting" };
constexpr int kMoodN = int(sizeof(kMoods) / sizeof(kMoods[0]));
inline int mood_index(const std::string& m) {
    for (int i = 0; i < kMoodN; ++i) if (m == kMoods[i]) return i;
    return -1;
}

enum class Shot : uint8_t { Auto, Close, Ots, Reverse, Two, Wide };
enum class Gesture : uint8_t { None, Nod, Talk, Shrug, Point, Wave, Laugh };

struct Choice {
    std::string text, note, next;
    std::string line;              // what the player says (empty: `text`)
    std::string voice;             // its recording for the man's body (empty: unvoiced)
    const std::string& said() const { return line.empty() ? text : line; }
};

struct Node {
    std::string id, say, mood = "content", sound, next, serve, pay_else;
    Gesture gesture = Gesture::Nod;
    Shot shot = Shot::Auto;
    float hold = -1.0f;            // < 0: by the line's length
    long long pay = 0, cash = 0;
    bool end = false;
    std::vector<Choice> choices;
};
struct Dialog {
    std::string id, who, name, role, start;
    std::vector<Node> nodes;
    int find(const std::string& node) const {
        for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].id == node) return int(i);
        return -1;
    }
};

namespace detail {
inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
inline bool word(const std::string& line, const char* key, std::string& rest) {
    const size_t n = std::char_traits<char>::length(key);
    if (line.compare(0, n, key) != 0) return false;
    if (line.size() > n && !std::isspace(static_cast<unsigned char>(line[n]))) return false;
    rest = trim(line.substr(n));
    return true;
}
}  // namespace detail

// Every dialogue of a file's text. False (and `err` says the line and why) on the first thing it cannot read or a
// dialogue that does not hold together (check below).
inline bool check(const Dialog& d, std::string& err);
inline bool parse(const std::string& text, std::vector<Dialog>& out, std::string& err) {
    using detail::trim; using detail::word;
    std::istringstream in(text);
    std::string raw;
    int ln = 0;
    Dialog* d = nullptr;
    Node* n = nullptr;
    const size_t first = out.size();
    auto fail = [&](const std::string& why) { err = "line " + std::to_string(ln) + ": " + why; return false; };
    while (std::getline(in, raw)) {
        ++ln;
        if (const size_t h = raw.find('#'); h != std::string::npos) raw = raw.substr(0, h);
        const std::string line = trim(raw);
        if (line.empty()) continue;
        std::string r;
        if (word(line, "dialog", r)) {
            if (r.empty()) return fail("a dialog needs an id");
            out.push_back(Dialog{}); d = &out.back(); d->id = r; n = nullptr;
            continue;
        }
        if (!d) return fail("'dialog <id>' must come first");
        if (word(line, "node", r)) {
            if (r.empty()) return fail("a node needs an id");
            if (d->find(r) >= 0) return fail("node '" + r + "' twice");
            d->nodes.push_back(Node{}); n = &d->nodes.back(); n->id = r;
            continue;
        }
        if (!n) {
            if (word(line, "who", r)) d->who = r;
            else if (word(line, "name", r)) d->name = r;
            else if (word(line, "role", r)) d->role = r;
            else if (word(line, "start", r)) d->start = r;
            else return fail("unknown: '" + line + "'");
            continue;
        }
        if (word(line, "say", r)) n->say = r;
        else if (word(line, "mood", r)) { if (mood_index(r) < 0) return fail("unknown mood '" + r + "'"); n->mood = r; }
        else if (word(line, "sound", r)) n->sound = r;
        else if (word(line, "next", r)) n->next = r;
        else if (word(line, "serve", r)) { if (r.empty()) return fail("serve what?"); n->serve = r; }
        else if (word(line, "end", r)) n->end = true;
        else if (word(line, "hold", r)) n->hold = float(std::atof(r.c_str()));
        else if (word(line, "cash", r)) n->cash = std::atoll(r.c_str());
        else if (word(line, "pay", r)) {
            n->pay = std::atoll(r.c_str());
            if (n->pay <= 0) return fail("pay needs a price");
            if (const size_t e = r.find(" else "); e != std::string::npos) n->pay_else = trim(r.substr(e + 6));
        } else if (word(line, "gesture", r)) {
            static const char* g[] = { "none", "nod", "talk", "shrug", "point", "wave", "laugh" };
            int k = -1;
            for (int i = 0; i < 7; ++i) if (r == g[i]) k = i;
            if (k < 0) return fail("unknown gesture '" + r + "'");
            n->gesture = Gesture(k);
        } else if (word(line, "shot", r)) {
            static const char* s[] = { "auto", "close", "ots", "reverse", "two", "wide" };
            int k = -1;
            for (int i = 0; i < 6; ++i) if (r == s[i]) k = i;
            if (k < 0) return fail("unknown shot '" + r + "'");
            n->shot = Shot(k);
        } else if (word(line, "choice", r)) {
            const size_t arrow = r.rfind("->");
            if (arrow == std::string::npos) return fail("a choice needs '-> <node>'");
            Choice c;
            c.next = trim(r.substr(arrow + 2));
            std::string t = trim(r.substr(0, arrow));
            if (const size_t bar = t.find('|'); bar != std::string::npos) { c.note = trim(t.substr(bar + 1)); t = trim(t.substr(0, bar)); }
            c.text = t;
            if (c.text.empty() || c.next.empty()) return fail("a choice needs a text and a node");
            if (int(n->choices.size()) >= kMaxChoices) return fail("more than " + std::to_string(kMaxChoices) + " choices");
            n->choices.push_back(c);
        } else if (word(line, "line", r) || word(line, "voice", r)) {
            if (n->choices.empty()) return fail("'line' / 'voice' come after a choice");
            if (r.empty()) return fail("an empty 'line' / 'voice'");
            (line[0] == 'l' ? n->choices.back().line : n->choices.back().voice) = r;
        } else return fail("unknown: '" + line + "'");
    }
    for (size_t i = first; i < out.size(); ++i) {
        Dialog& x = out[i];
        if (x.start.empty() && !x.nodes.empty()) x.start = x.nodes.front().id;
        std::string e;
        if (!check(x, e)) { err = "dialog " + x.id + ": " + e; return false; }
    }
    return true;
}

// A dialogue holds together: a start that exists, every next / choice / else that exists, a way out (an end or
// a choice) reachable from the start, no node that says nothing and leads nowhere.
inline bool check(const Dialog& d, std::string& err) {
    if (d.nodes.empty()) { err = "no nodes"; return false; }
    if (d.who.empty()) { err = "no 'who'"; return false; }
    if (d.find(d.start) < 0) { err = "start '" + d.start + "' is not a node"; return false; }
    for (const Node& n : d.nodes) {
        auto known = [&](const std::string& id, const char* what) {
            if (!id.empty() && d.find(id) < 0) { err = "node " + n.id + ": " + what + " '" + id + "' is not a node"; return false; }
            return true;
        };
        if (!known(n.next, "next") || !known(n.pay_else, "else")) return false;
        for (const Choice& c : n.choices) if (!known(c.next, "choice")) return false;
        if (n.next.empty() && n.choices.empty() && !n.end) { err = "node " + n.id + " leads nowhere (no next, no choice, no end)"; return false; }
        if (n.say.empty() && n.next.empty()) { err = "node " + n.id + " says nothing and has no next"; return false; }
    }
    // (an end reachable from the start)
    std::vector<int> seen(d.nodes.size(), 0), todo{ d.find(d.start) };
    bool end = false;
    while (!todo.empty()) {
        const int i = todo.back(); todo.pop_back();
        if (i < 0 || seen[size_t(i)]) continue;
        seen[size_t(i)] = 1;
        const Node& n = d.nodes[size_t(i)];
        if (n.end) end = true;
        todo.push_back(d.find(n.next)); todo.push_back(d.find(n.pay_else));
        for (const Choice& c : n.choices) todo.push_back(d.find(c.next));
    }
    if (!end) { err = "no end can be reached from the start"; return false; }
    return true;
}

// THE RUNNER: where a talk is. The engine shows what `phase` says and tells it when that is done.
//   Line        the node's line is being said (the engine: subtitles, mouth, camera on the speaker); line_done()
//   Serve       after the line, the person serves (the engine plays it); serve_done()
//   Choices     the node's choices are on screen; choose(i)
//   Answer      the player's chosen words are shown (the reverse shot); answer_done()
//   Done        it is over
// Cash: pay / cash are applied to the wallet given when a node is entered (a refused pay goes to its else node).
enum class Phase : uint8_t { Line, Serve, Choices, Answer, Done };
struct Runner {
    const Dialog* d = nullptr;
    int node = -1, answer = -1;
    Phase phase = Phase::Done;
    long long paid = 0;            // what the last entered node took (+) or gave (-): the engine shows it
    int entered = 0;               // nodes entered so far (a change = a new line: the engine restarts its timers)
    const Node& at() const { return d->nodes[size_t(node)]; }
    bool active() const { return d && phase != Phase::Done; }

    void start(const Dialog& dlg, long long& cash) { d = &dlg; enter(d->find(d->start), cash); }
    void enter(int i, long long& cash) {
        paid = 0;
        for (int guard = 0; guard < 8 && i >= 0; ++guard) {
            const Node& n = d->nodes[size_t(i)];
            if (n.pay > 0 && cash < n.pay) {
                if (n.pay_else.empty()) { phase = Phase::Done; return; }
                i = d->find(n.pay_else);
                continue;
            }
            if (n.pay > 0) { cash -= n.pay; paid += n.pay; }
            if (n.cash != 0) { cash += n.cash; paid -= n.cash; }
            node = i; ++entered;
            if (n.say.empty()) { i = d->find(n.next); continue; }      // (a node that only leads on)
            phase = Phase::Line;
            return;
        }
        phase = Phase::Done;
    }
    // What follows the line (or the serve): the choices, the next node, the end.
    void after(long long& cash) {
        const Node& n = at();
        if (!n.choices.empty()) { phase = Phase::Choices; return; }
        if (n.end || n.next.empty()) { phase = Phase::Done; return; }
        enter(d->find(n.next), cash);
    }
    void line_done(long long& cash) {
        if (phase != Phase::Line) return;
        if (!at().serve.empty()) { phase = Phase::Serve; return; }
        after(cash);
    }
    void serve_done(long long& cash) { if (phase == Phase::Serve) after(cash); }
    bool choose(int i) {
        if (phase != Phase::Choices || i < 0 || i >= int(at().choices.size())) return false;
        answer = i; phase = Phase::Answer;
        return true;
    }
    void answer_done(long long& cash) {
        if (phase != Phase::Answer) return;
        const int to = d->find(at().choices[size_t(answer)].next);
        answer = -1;
        enter(to, cash);
    }
    void stop() { phase = Phase::Done; }
};

// HOW A LINE IS SAID without a recording: every character has its moment - letters at the speaking rate, a space a
// little, a comma a breath, a full stop a pause. The subtitle's typewriter shows a character at its moment and the
// mouth follows the same clock: open on vowels (wide on e / i, rounded on o / u), shut on m / b / p, half on the
// other consonants, closed in the pauses.
constexpr float kCharsPerSecond = 15.0f;
inline float char_time(char c) {
    switch (c) {
    case ' ': return 0.45f / kCharsPerSecond;
    case ',': case ';': case ':': return 0.20f;
    case '.': case '!': case '?': return 0.34f;
    case '-': return 0.14f;
    default: return 1.0f / kCharsPerSecond;
    }
}
// When character i begins (seconds from the line's start), and the whole line's length.
inline float char_start(const std::string& s, size_t i) {
    float t = 0.0f;
    for (size_t k = 0; k < i && k < s.size(); ++k) t += char_time(s[k]);
    return t;
}
inline float speak_length(const std::string& s) { return char_start(s, s.size()); }
// How many characters are shown at t.
inline size_t chars_shown(const std::string& s, float t) {
    float a = 0.0f;
    for (size_t k = 0; k < s.size(); ++k) { a += char_time(s[k]); if (a > t) return k; }
    return s.size();
}
struct Mouth { float open = 0.0f, wide = 0.0f; };       // open 0..1, wide -1 (rounded) .. 1 (stretched)
inline Mouth mouth_shape(char c) {
    switch (std::tolower(static_cast<unsigned char>(c))) {
    case 'a': return { 1.00f, 0.15f };
    case 'e': return { 0.70f, 0.60f };
    case 'i': case 'y': return { 0.45f, 0.75f };
    case 'o': return { 0.80f, -0.55f };
    case 'u': case 'w': return { 0.40f, -0.80f };
    case 'm': case 'b': case 'p': return { 0.0f, 0.0f };
    case 'f': case 'v': return { 0.12f, 0.20f };
    case ' ': case ',': case '.': case '!': case '?': case ';': case ':': case '-': case '\'': return { 0.0f, 0.0f };
    default: return std::isalpha(static_cast<unsigned char>(c)) ? Mouth{ 0.30f, 0.10f } : Mouth{ 0.0f, 0.0f };
    }
}
// The mouth at t: the shape of the character being said, eased across the character's moment (a short blend in
// from the last one, so the jaw does not jump - the animator's jaw spring smooths the rest). After the line: shut.
inline Mouth mouth_at(const std::string& s, float t) {
    if (t < 0.0f) return {};
    float a = 0.0f;
    Mouth prev{};
    for (size_t k = 0; k < s.size(); ++k) {
        const float dt = char_time(s[k]);
        const Mouth m = mouth_shape(s[k]);
        if (t < a + dt) {
            const float x = std::clamp((t - a) / std::max(dt * 0.55f, 1e-3f), 0.0f, 1.0f);
            const float e = x * x * (3.0f - 2.0f * x);
            return { prev.open + (m.open - prev.open) * e, prev.wide + (m.wide - prev.wide) * e };
        }
        a += dt; prev = m;
    }
    return {};
}
// A RECORDED LINE (2026-12-07, `sound`): `voice_s` is the recording's length (0: none - the text's own rhythm, above).
// The subtitle is typed on the text's rhythm stretched over most of the recording (it leads the voice a little);
// the line stays until the recording is over and a breath more (`hold` when the node gives one).
constexpr float kVoiceTypeShare = 0.9f;      // the typing ends at this share of the recording
constexpr float kVoiceAfter = 0.7f;          // seconds the line stays after the recording (no `hold`)
inline float said_length(const Node& n, float voice_s) { return voice_s > 0.0f ? voice_s : speak_length(n.say); }
// The text's own clock at t seconds into a line (chars_shown / char_start read it).
inline float text_clock(const Node& n, float t, float voice_s) {
    if (voice_s <= 0.0f) return t;
    return t * speak_length(n.say) / std::max(kVoiceTypeShare * voice_s, 1e-3f);
}
// How long a line stays: said, then a reading time (at least 1.4 s after, and the whole at least 2.2 s).
inline float line_hold(const Node& n) {
    const float said = speak_length(n.say);
    if (n.hold >= 0.0f) return said + n.hold;
    return std::max(said + std::max(1.4f, 0.35f * said), 2.2f);
}
inline float line_hold(const Node& n, float voice_s) {
    if (voice_s <= 0.0f) return line_hold(n);
    return voice_s + (n.hold >= 0.0f ? n.hold : kVoiceAfter);
}

// THE PLAYER'S OWN LINE (2026-12-10, the owner: "this time I also want that our player speaks"): a choice taken is
// SAID (Phase::Answer) - Choice::said(), recorded per body (Choice::voice is the man's; the woman's has the same file
// name in the folder beside it). It lasts its recording and a short breath; without one (no file, VIBE_NO_VOICE) the
// words stand for a reading time.
constexpr float kAnswerAfter = 0.35f;        // seconds after the player's recording before she answers
inline float answer_hold(const Choice& c, float voice_s) {
    if (voice_s > 0.0f) return voice_s + kAnswerAfter;
    return std::max(1.5f, speak_length(c.said()) + 0.6f);
}
// The typewriter's clock for any text said over `voice_s` seconds (text_clock for a string).
inline float text_clock(const std::string& say, float t, float voice_s) {
    if (voice_s <= 0.0f) return t;
    return t * speak_length(say) / std::max(kVoiceTypeShare * voice_s, 1e-3f);
}
// The recording of a player's line for his body: the man's as written ("voice/hero/x.ogg"), the woman's the same
// name under the folder "<the man's folder>ine" ("voice/heroine/x.ogg").
inline std::string player_voice_file(const Choice& c, bool woman) {
    if (c.voice.empty() || !woman) return c.voice;
    const size_t s = c.voice.rfind('/');
    return s == std::string::npos ? c.voice : c.voice.substr(0, s) + "ine" + c.voice.substr(s);
}

}  // namespace vibe::game::dialog
