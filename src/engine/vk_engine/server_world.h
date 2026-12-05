// THE GAME'S SIDE OF THE SERVER MODULE (src/server; server_world.cpp). The one server::World of this
// process, the server::Server that decides it (the host's, or a machine alone), a client's Replica, and the
// packets between them.
#pragma once

#include "server/server.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace vibe {

namespace net { class Session; }

server::World&  srv_world();       // what the presentation reads (lights, booms, flares, sharks)
server::Server& srv();             // who decides it on this machine (a client's is never stepped)
std::string     srv_audit();       // (net_audit.cpp) the replication's counts

// HOST, every frame: the clients' acknowledgements in, and ten times a second each client's own packet out
// (what is near it, under the budget). `clients`: id and where each is.
void srv_host_send(net::Session& net, const std::vector<std::pair<uint32_t, glm::vec3>>& clients, npc::World* npc, float dt);
// CLIENT, every frame: the host's packets in, acknowledged; the world as it is shown now: `views` for
// npc::World::show, and srv_world() filled (server::show).
void srv_client_take(net::Session& net, float dt, std::vector<npc::View>& views);
void srv_host_gone();              // a client no more (the host left)
// HOST: a fleet's own bytes (0 the ambulances, 1 the lorries, 2 the aircraft that taxi) to every client that is
// within `near_r` of one of `where` - and once a second to the others.
void srv_send_fleet(net::Session& net, int fleet, const std::vector<uint8_t>& bytes, const std::vector<glm::vec3>& where, float near_r);

// (sharks.cpp) HOST: a client's shot struck shark `id` - hurt here, where the sharks are decided.
// The diner's jukebox (station_detail.cpp): which record began when, by the session's clock.
void juke_told(uint32_t start_ms, int rec);
void juke_now(uint32_t& start_ms, int& rec);
void sharks_hit_told(uint32_t id, glm::vec3 from, float damage);

// THE CRATERS (home's): every machine digs a hole only near its own eye, so the list is the session's.
bool srv_crater_made(glm::vec3 pos, float size);       // (make_crater) dug here. True: nobody has heard of it yet - tell the others
void srv_crater_filled(glm::vec3 pos);                 // (works_world.cpp) made good by the road works: forgotten
void srv_crater_told(glm::vec3 pos, float size);       // another machine dug one: to be dug here when the eye comes near
bool srv_crater_due(glm::vec3 eye, glm::vec3& pos, float& size);      // one that was told and is near now (it counts as dug)
// What somebody who joins late has missed (host: the bytes for him; client: taken in).
void srv_join_bytes(std::vector<uint8_t>& out);
size_t srv_join_take(const uint8_t* data, size_t n);      // the bytes it read (the craters); what follows is the engine's (engine/net/join_state.h)

}  // namespace vibe
