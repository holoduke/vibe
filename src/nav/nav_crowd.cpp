// CROWD STEERING ON A NAVMESH: nav_crowd.h says what and why.
#include "nav/nav_crowd.h"

#include "nav/nav_mesh.h"

#include <DetourCrowd.h>
#include <DetourNavMeshQuery.h>

#include <cstring>

namespace vibe::nav {

NavCrowd::NavCrowd(NavMesh& mesh, int max_agents) : mesh_(mesh) {
    crowd_ = dtAllocCrowd();
    if (crowd_ && !crowd_->init(max_agents, 1.0f, mesh.detour())) { dtFreeCrowd(crowd_); crowd_ = nullptr; }
    if (!crowd_) return;
    dtQueryFilter* f = crowd_->getEditableFilter(0);
    f->setIncludeFlags(kFlagWalk);
    for (int a = 0; a < 5; ++a) f->setAreaCost(a, kAreaCost[a]);
    // (the avoidance's quality: the demo's "high" - 7 x 2 rings of samples, adaptive)
    dtObstacleAvoidanceParams p;
    std::memcpy(&p, crowd_->getObstacleAvoidanceParams(0), sizeof(p));
    p.velBias = 0.5f; p.adaptiveDivs = 7; p.adaptiveRings = 3; p.adaptiveDepth = 3;
    crowd_->setObstacleAvoidanceParams(0, &p);
}
NavCrowd::~NavCrowd() { dtFreeCrowd(crowd_); }

int NavCrowd::add(glm::vec3 pos, float radius, float speed) {
    if (!crowd_) return -1;
    dtCrowdAgentParams ap{};
    ap.radius = radius; ap.height = kAgentHeight;
    ap.maxAcceleration = 8.0f; ap.maxSpeed = speed;
    ap.collisionQueryRange = radius * 12.0f; ap.pathOptimizationRange = radius * 30.0f;
    ap.separationWeight = 2.0f;
    ap.updateFlags = DT_CROWD_ANTICIPATE_TURNS | DT_CROWD_OBSTACLE_AVOIDANCE | DT_CROWD_SEPARATION | DT_CROWD_OPTIMIZE_VIS | DT_CROWD_OPTIMIZE_TOPO;
    ap.obstacleAvoidanceType = 0; ap.queryFilterType = 0;
    const float p[3] = { pos.x, pos.y, pos.z };
    return crowd_->addAgent(p, &ap);
}
void NavCrowd::remove(int id) { if (crowd_ && id >= 0) crowd_->removeAgent(id); }

bool NavCrowd::move_to(int id, glm::vec3 t) {
    if (!crowd_ || id < 0) return false;
    const float p[3] = { t.x, t.y, t.z };
    dtPolyRef ref = 0; float np[3];
    crowd_->getNavMeshQuery()->findNearestPoly(p, crowd_->getQueryExtents(), crowd_->getFilter(0), &ref, np);
    return ref && crowd_->requestMoveTarget(id, ref, np);
}

void NavCrowd::update(float dt) { if (crowd_) crowd_->update(dt, nullptr); }

glm::vec3 NavCrowd::pos(int id) const {
    if (!crowd_) return glm::vec3(0.0f);
    const dtCrowdAgent* a = crowd_->getAgent(id);
    return a && a->active ? glm::vec3(a->npos[0], a->npos[1], a->npos[2]) : glm::vec3(0.0f);
}
glm::vec3 NavCrowd::vel(int id) const {
    if (!crowd_) return glm::vec3(0.0f);
    const dtCrowdAgent* a = crowd_->getAgent(id);
    return a && a->active ? glm::vec3(a->vel[0], a->vel[1], a->vel[2]) : glm::vec3(0.0f);
}
int NavCrowd::count() const {
    int n = 0;
    if (crowd_) for (int i = 0; i < crowd_->getAgentCount(); ++i) n += crowd_->getAgent(i)->active ? 1 : 0;
    return n;
}

}  // namespace vibe::nav
