// vibe_server: THE SERVER MODULE WITHOUT A GAME ROUND IT (src/server/server.h). No window, no Vulkan, no
// sound, no socket: it links vibe_server_core alone - the proof that the world can be decided in a process
// of its own, and the place where a backend's transport is to be put in.
//
//   vibe_server [level file] [seconds=60] [clients=2] [realtime]
//
// WITH A LEVEL FILE (assets/world/home.server.level, written by the game with VIBE_DUMP_LEVEL - server/level.h;
// run from the game's folder, the nav files are read from assets/): THE GAME'S OWN coast road, service
// station, pavilion, launch pad, gates' guards, airfield, quarry and quarter with their people, the junction's
// lights and the seven booms, populated with the game's seed. Each pretended client stands at one of the places.
// WITHOUT:
// It builds a SMALL WORLD OF ITS OWN (a ring road, a service station's people and cars, one junction with
// lights, one gate), steps it twenty times a second and makes every pretended client - each walks its own
// circle - its packets exactly as the game's host does (ClientRep), takes them in on a Replica and prints
// once a simulated second what each was told and the bytes. `realtime`: a second takes a second.
// NOT YET IN THE LEVEL FILE (docs/ARCHITECTURE.md "The server module" says what each needs): the commuters'
// lanes, the open land for the hikers, the ambulances', the lorries' and the aircraft's ways, the security
// centre's roads, what people hear. They are still put together by the engine at start-up.
#include "server/level.h"
#include "server/server.h"
#include "npc/cost.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using namespace vibe;
using namespace vibe::server;

namespace {
npc::Road ring_road() {
    npc::Road r;
    r.length = 2000.0f;
    r.at = [](float s, glm::vec3& pos, glm::vec2& dir) {
        const float R = 2000.0f / 6.2831853f;
        const float a = s / R;
        pos = glm::vec3(40.0f + R - R * std::cos(a), 0.0f, R * std::sin(a));
        dir = glm::vec2(std::sin(a), std::cos(a));
        return true;
    };
    return r;
}
const char* kSite =
    "node w_a -6 0 0\nnode w_b -6 0 10\nnode shop -12 0 10\nnode till -14 0 6\nnode fc 3 0 0\nnode pump13a 10 0 -3\nnode pump13b 10 0 2\n"
    "link w_a w_b\nlink w_b shop\nlink shop till\nlink w_a fc\nlink fc pump13a\nlink fc pump13b\n"
    "seat booth -13 0.5 12 0\nseat booth -13 0.5 13 3.1416\nseat stool -15 0.8 11 1.57\nseat picnic -8 0.5 -6 0\nseat bench -7 0.5 -8 0\nseat chair -14 0.5 14 0\n"
    "spot browse -12 0 8 0\nspot browse -11 0 8 0\nspot pay -14 0 6 1.57\nspot cashier -16 0 6 -1.57\nspot cook -18 0 12 0\nspot serve -16 0 12 0\n"
    "bay -1.25 0 -4 -1.5708\nbay -1.25 0 0 -1.5708\nbay -1.25 0 4 -1.5708\n"
    "stop pump13a 13 0 -2.4 3.1416\nstop pump13b 13 0 2.4 3.1416\n"
    "path in13 38.1 0 -16\npath in13 30 0 -6\npath in13 22 0 -8\npath in13 14 0 -8\npath in13 13 0 -2.4\n"
    "path mid13 13 0 -2.4\npath mid13 13 0 2.4\n"
    "path out13 13 0 2.4\npath out13 14 0 9\npath out13 24 0 8\npath out13 30 0 6\npath out13 38.1 0 17\n"
    "path inpark 38.1 0 -16\npath inpark 30 0 -6\npath inpark 20 0 -12\npath inpark 4 0 -12\npath inpark 3.3 0 -9\n"
    "path aisle 3.3 0 -9\npath aisle 3.3 0 9\n"
    "path outpark 3.3 0 9\npath outpark 8 0 12\npath outpark 24 0 9\npath outpark 30 0 6\npath outpark 38.1 0 17\n";

struct Client {
    uint32_t  id = 0;
    ClientRep rep;
    Replica   rx;
    size_t    bytes = 0, packets = 0;
    glm::vec3 eye{0.0f};
};
}  // namespace

int main(int argc, char** argv) {
    // (a first argument that names a level file: the game's own level - server/level.h)
    const char* level_path = argc > 1 && std::strstr(argv[1], ".level") ? argv[1] : nullptr;
    const int a0 = level_path ? 2 : 1;
    const double seconds = argc > a0 ? std::atof(argv[a0]) : 60.0;
    const int n_clients = argc > a0 + 1 ? std::max(1, std::min(std::atoi(argv[a0 + 1]), 64)) : 2;
    const bool realtime = argc > a0 + 2 && std::strcmp(argv[a0 + 2], "realtime") == 0;

    npc::World npcw;
    World w;
    Server srv(w);
    std::vector<glm::vec3> spots;          // where the pretended clients are: the station, a junction, a gate ...
    if (level_path) {
        Level l; std::string why;
        if (!load_level(l, level_path)) { std::printf("%s is not a level of this version (write it again: VIBE_DUMP_LEVEL=%s with the game)\n", level_path, level_path); return 1; }
        if (!build_level(l, npcw, w, &why)) { std::printf("the level could not be built: %s (run from the game's folder)\n", why.c_str()); return 1; }
        npcw.populate(20261124u);          // (the game's own seed)
        for (const auto& s : l.sites) spots.push_back(s.second);
        for (const LightHead& h : l.lights) spots.push_back(h.foot);
        for (const GateBar& g : l.gates) spots.push_back(g.bar);
        std::printf("vibe_server: the level %s - the course %.0f m, %zu sites, %zu junctions, %zu lights, %zu booms\n", level_path,
                    double(l.road_step) * double(l.road.size()), l.sites.size(), l.junctions.size(), l.lights.size(), l.gates.size());
        if (spots.empty() || w.lights.size() < 2 || w.gates.empty()) { std::printf("the level has no site, lights or gate\n"); return 1; }
    } else {
    if (!npcw.load_site_text(kSite, glm::vec3(0.0f))) { std::printf("the built-in site did not load\n"); return 1; }
    npcw.set_road(ring_road());
    npcw.populate(7);
    npc::TcJunction J; J.name = "junction"; J.centre = glm::vec2(500.0f, 500.0f); J.n_phase = 2;
    { npc::TcApproach a; a.name = "main"; a.stop = glm::vec2(502.0f, 482.0f); a.dir = glm::vec2(0.0f, 1.0f); a.phase = 0; J.app.push_back(a); }
    { npc::TcApproach a; a.name = "side"; a.stop = glm::vec2(482.0f, 498.0f); a.dir = glm::vec2(1.0f, 0.0f); a.phase = 1; J.app.push_back(a); }
    const int ji = w.centre.add(J);
    for (int a = 0; a < 2; ++a) {
        LightHead h; h.junction = ji; h.approach = a;
        h.bar = a == 0 ? glm::vec3(502.0f, 0.0f, 484.0f) : glm::vec3(484.0f, 0.0f, 498.0f);
        h.yaw = a == 0 ? 3.14159265f : 1.5707963f; h.foot = h.bar;
        w.lights.push_back(h);
    }
    { GateBar g; g.name = "gate"; g.g.at = glm::vec2(700.0f, 700.0f); g.g.dir = glm::vec2(0.0f, 1.0f); g.g.check_s = 1.0f; g.bar = glm::vec3(700.0f, 0.0f, 700.0f); g.yaw = 3.14159265f; w.gates.push_back(g); }
    }
    srv.attach(&npcw);

    std::vector<Client> clients(static_cast<size_t>(n_clients));
    for (int i = 0; i < n_clients; ++i) clients[size_t(i)].id = uint32_t(i + 1);
    std::printf("vibe_server: the server module alone - %d agents, %zu lights, %zu gates, %d clients, %.0f s%s\n",
                npcw.agent_count(), w.lights.size(), w.gates.size(), n_clients, seconds, realtime ? " in real time" : "");

    const float dt = 0.05f;
    std::vector<Ent> ents;
    std::vector<uint8_t> pk, ack;
    double t = 0.0, next_line = 1.0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int step = 0; t < seconds; ++step, t += double(dt)) {
        // (VIBE_LOG_NPC_COST=1: every ten simulated seconds what each NPC system cost a step and the agents per level of
        //  simulation - npc/cost.h, npc/brain.h; the levels follow the pretended clients)
        {
            static const bool cost_on = [] { const bool e = std::getenv("VIBE_LOG_NPC_COST") != nullptr; npc::cost::enable(e); return e; }();
            std::string line;
            if (cost_on && npc::cost::end_frame(line, 200)) std::printf("%s\n", line.c_str());
        }
        // the clients: the first stands by the station, the others walk circles further and further out
        std::vector<PlayerIn> players;
        for (int i = 0; i < n_clients; ++i) {
            Client& c = clients[size_t(i)];
            const float r = 30.0f + 150.0f * float(i), a = float(t) * 0.05f + float(i);
            c.eye = glm::vec3(r * std::cos(a), 1.7f, r * std::sin(a));
            // (the game's level: each client walks a 30 m circle round its own spot - the station, the pavilion, ...)
            if (!spots.empty()) c.eye = spots[size_t(i) % spots.size()] + glm::vec3(30.0f * std::cos(a), 1.7f, 30.0f * std::sin(a));
            PlayerIn p; p.id = c.id; p.eye = c.eye; p.on_foot = true; p.feet = c.eye - glm::vec3(0.0f, 1.7f, 0.0f);
            p.look = glm::vec2(-std::sin(a), std::cos(a));
            players.push_back(p);
        }
        srv.set_players(players);
        srv.set_time_of_day(8.0f + float(t) / 3600.0f);
        srv.step(dt);
        const std::string log = srv.take_log();
        if (!log.empty()) std::printf("%s", log.c_str());
        if (step % 2 == 0) {                              // (ten packets a second, as the game's host)
            const uint32_t now = uint32_t(t * 1000.0);
            ents.clear();
            srv.entities(ents, now);
            const uint32_t stamp = srv.stamp_ms(now);
            for (Client& c : clients) {
                pk.clear(); ack.clear();
                if (!c.rep.build(ents, c.eye, stamp, double(now), pk) || pk.empty()) continue;
                c.bytes += pk.size(); ++c.packets;
                if (c.rx.receive(pk.data(), pk.size(), ack) && !ack.empty()) c.rep.ack(ack.data(), ack.size());
            }
        }
        if (t >= next_line) {
            next_line += 1.0;
            std::printf("t %5.0f s  %zu entities; lights %d %d; gate %d;", t, ents.size(), w.light(w.lights[0]), w.light(w.lights[1]), int(w.gates[0].g.st));
            for (Client& c : clients) {
                const ClientRep::Stats& s = c.rep.stats();
                std::printf("  client %u: told %u (near %u mid %u far %u) %zu B/s", c.id, s.relevant, s.band[0], s.band[1], s.band[2], c.bytes);
                c.bytes = 0; c.packets = 0;
            }
            std::printf("\n");
        }
        if (realtime) std::this_thread::sleep_until(t0 + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(t + double(dt))));
    }
    std::printf("vibe_server: done; the NPC world took %d steps and is %s\n", npcw.step_count(), npcw.sane() ? "sane" : "NOT sane");
    return npcw.sane() ? 0 : 1;
}
