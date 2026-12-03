// THE NETWORK'S AUDIT (2026-12-03, the owner: "fix all lan things. game state including positions of all
// cars, people, traffic lights should be send").
//
// VIBE_LOG_NET=1: once a second one block of lines "[netaudit] ..." - what THIS machine shows of every
// system that should be the same on every screen, stamped with the session's clock. Run a host and a
// client with it and lay the two logs side by side (docs/ARCHITECTURE.md "The server module": the table
// of what is the same, made from these lines). Also the bytes a second in and out.
//
// The lines:  net     role, players, bytes/s and packets/s out and in, dropped
//             repl    the replication's own counts (server_world.cpp: entities known, sent, in which band)
//             views   the NPC world as drawn: people shown, cars shown, cars that drive; the four driving
//                     cars with the lowest numbers: number, x, z, speed
//             lights  each traffic light: 0 green 1 amber 2 red
//             gates   each boom: its state and how far up
//             sec     the security centre's incidents and the flares on the road
//             taxi    the aircraft that taxi: phase and place
//             sharks  how many, and the first one's place
//             sky     hour of the day, the weather type, the nine weather amounts
//             world   craters, bodies lying, flights (field jets and all), players' cars: place of the first three
#include "engine/vk_engine.h"
#include "engine/vk_engine/internal.h"
#include "engine/vk_engine/state/jeep.h"
#include "engine/vk_engine/state/medic.h"
#include "engine/vk_engine/state/quarry.h"
#include "engine/vk_engine/state/spacejets.h"
#include "engine/net/net.h"
#include "engine/log.h"
#include "npc/medic.h"
#include "npc/npc.h"
#include "npc/quarry.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace vibe {

std::string signals_audit();       // signals.cpp
std::string gates_audit();         // gates.cpp
std::string security_audit();      // security_world.cpp
std::string taxi_audit();          // taxi_world.cpp
std::string sharks_audit();        // sharks.cpp
std::string srv_audit();           // server_world.cpp

bool net_audit_on() { static const bool on = std::getenv("VIBE_LOG_NET") != nullptr; return on; }

void VulkanEngine::net_audit(float dt) {
    // VIBE_SHOT_AT_MS=<ms>: the picture at that moment of the SESSION's clock (the host's, as every machine
    // knows it), once this machine hosts somebody or has joined - a host and a client photograph the same
    // moment (build/trshot/lan_pair.sh). The run ends right after.
    if (static const double shot_at = std::getenv("VIBE_SHOT_AT_MS") ? std::atof(std::getenv("VIBE_SHOT_AT_MS")) : -1.0; shot_at > 0.0 && net_) {
        static bool done = false;
        const net::Role r = net_->role();
        if (!done && (r == net::Role::Host || r == net::Role::Client) && net_->clock_known() && net_->session_ms() >= shot_at) {
            done = true;
            opts_.screenshot_after_frames = int(frame_number_) + 2;
            opts_.max_frames = int(frame_number_) + 40;
            log::infof("[netaudit] the picture at session time %.0f ms", net_->session_ms());
        }
    }
    if (!net_audit_on()) return;
    static float acc = 0.0f;
    static net::Session::Stats last{};
    acc += dt;
    if (acc < 1.0f) return;
    const float secs = acc; acc = 0.0f;
    const uint32_t t = net_ ? net_->render_time_ms() : 0u;
    if (net_) {
        const net::Session::Stats s = net_->stats();
        log::infof("[netaudit] t=%u net role=%s players=%zu tx %.0f B/s %.0f pk/s rx %.0f B/s %.0f pk/s dropped states %u events %u",
                   t, net_->role_name(), net_->players().size() + 1,
                   double(s.tx_bytes - last.tx_bytes) / secs, double(s.tx_packets - last.tx_packets) / secs,
                   double(s.rx_bytes - last.rx_bytes) / secs, double(s.rx_packets - last.rx_packets) / secs, s.dropped_states, s.dropped_events);
        last = s;
    }
    if (const std::string r = srv_audit(); !r.empty()) log::infof("[netaudit] t=%u repl %s", t, r.c_str());
    {
        int people = 0, cars = 0, driving = 0;
        std::string first;
        int listed = 0;
        for (const npc::View& v : npc_views_) {
            if (v.hidden) continue;
            if (v.kind == npc::Kind::Person) { ++people; continue; }
            ++cars;
            if (v.pose != npc::Pose::Drive) continue;
            ++driving;
            if (listed < 4) { char b[96]; std::snprintf(b, sizeof(b), " #%d (%.1f, %.1f) %.1f m/s", int(v.id), double(v.pos.x), double(v.pos.z), double(v.speed)); first += b; ++listed; }
        }
        log::infof("[netaudit] t=%u views %zu: people %d cars %d driving %d;%s", t, npc_views_.size(), people, cars, driving, first.c_str());
        int amb = 0, lor = 0;
        if (medic_) amb = int(medic_->units.size());
        if (quarry_) lor = int(quarry_->units.size());
        std::string u;
        if (medic_ && !medic_->units.empty()) { char b[96]; std::snprintf(b, sizeof(b), " ambulance 0 phase %d (%.1f, %.1f)", int(medic_->units[0].phase), double(medic_->units[0].pos.x), double(medic_->units[0].pos.z)); u += b; }
        if (quarry_ && !quarry_->units.empty()) { char b[96]; std::snprintf(b, sizeof(b), " lorry 0 phase %d (%.1f, %.1f)", int(quarry_->units[0].phase), double(quarry_->units[0].pos.x), double(quarry_->units[0].pos.z)); u += b; }
        log::infof("[netaudit] t=%u fleets ambulances %d lorries %d;%s", t, amb, lor, u.c_str());
    }
    log::infof("[netaudit] t=%u lights %s", t, signals_audit().c_str());
    log::infof("[netaudit] t=%u gates %s", t, gates_audit().c_str());
    log::infof("[netaudit] t=%u sec %s", t, security_audit().c_str());
    log::infof("[netaudit] t=%u taxi %s", t, taxi_audit().c_str());
    log::infof("[netaudit] t=%u sharks %s", t, sharks_audit().c_str());
    {
        const float* c = &wx_cur_.cover;
        log::infof("[netaudit] t=%u sky hour %.3f type %d season %d; %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f", t, double(rt_.time_of_day), rt_.weather_preset, rt_.season,
                   double(c[0]), double(c[1]), double(c[2]), double(c[3]), double(c[4]), double(c[5]), double(c[6]), double(c[7]), double(c[8]));
    }
    {
        int bodies = 0, flights = 0;
        for (const Corpse& c : corpses_) if (c.rag) ++bodies;
        if (spacejet_) for (const auto& f : spacejet_->flights) if (!f.dead) ++flights;
        std::string cars;
        for (size_t i = 0; i < jeep_all_.size() && i < 3; ++i) {
            const JeepState& J = *jeep_all_[i];
            if (!J.loaded || !J.posed) continue;
            char b[64]; std::snprintf(b, sizeof(b), " car %zu (%.1f, %.1f)", i, double(J.st.body[3].x), double(J.st.body[3].z)); cars += b;
        }
        log::infof("[netaudit] t=%u world craters %zu bodies %d flights %d players' cars %zu;%s", t, craters_.size(), bodies, flights, jeep_all_.size(), cars.c_str());
    }
}

}  // namespace vibe
