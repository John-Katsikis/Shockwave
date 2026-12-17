// Bots (AI5, docs/AI.md#bots): an agent with an AIBot has no NavAgent steering its body.
// Each tick, after its brain has set AIBot.goal, the AI finds the path itself (findPath,
// again every 0.5 s or when the goal moves more than 2 m), drops the corners it has
// reached, and works out where the bot walks and looks. The game turns that into the same
// input command a person's controller makes, so its own character code moves the body.
#include "AIState.h"

#include <AI/AIComponents.h>
#include <AI/AIWorld.h>

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Navigation/Navigation.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

namespace {

constexpr double kRepathSeconds = 0.5;   // a path is found again this often
constexpr float kRepathMove = 2.0f;   // ...or when the goal has moved this far
constexpr float kCornerReached = 0.35f;   // metres across the floor from a corner that count as there
constexpr float kArriveHeight = 2.0f;   // the goal is reached only on about the same floor

glm::vec3 feetOf(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

float flatDistance(const glm::vec3& a, const glm::vec3& b) { return glm::length(glm::vec2(a.x - b.x, a.z - b.z)); }

}   // namespace

void AIState::tickBots(double step) {
    for (auto it = bots.begin(); it != bots.end();) {
        const AIBot* bot = world.alive(it->second.entity) ? world.get<AIBot>(it->second.entity) : nullptr;
        it = bot && bot->enabled ? std::next(it) : bots.erase(it);
    }
    std::vector<Entity> order;
    world.each<AIBot, const Transform>([&](Entity e, AIBot& bot, const Transform&) {
        if (bot.enabled) order.push_back(e);
    });
    std::sort(order.begin(), order.end(), [](Entity a, Entity b) { return a.index < b.index; });
    for (Entity e : order) {
        AIBot& bot = *world.get<AIBot>(e);
        Bot& st = bots[e.index];
        if (st.entity != e) st = Bot{e};
        const glm::vec3 feet = feetOf(world, e);
        AIBotIntent intent;
        if (!bot.hasGoal) {
            bot.arrived = false;
            st.path.clear();
        } else if (flatDistance(feet, bot.goal) <= bot.arriveRadius && std::abs(feet.y - bot.goal.y) <= kArriveHeight) {
            bot.arrived = true;
            st.path.clear();
        } else {
            bot.arrived = false;
            const bool moved = glm::length(bot.goal - st.pathGoal) > kRepathMove;
            if (st.path.empty() || moved || time >= st.repathAt - 1e-9) {
                st.path.clear();
                st.pathGoal = bot.goal;
                st.repathAt = time + kRepathSeconds;
                // Without navigation, straight at the goal; with it, along the mesh (a goal
                // no path reaches leaves the bot standing until the next try).
                if (!navigation || !navigation->navMesh())
                    st.path.push_back(bot.goal);
                else
                    navigation->findPath(feet, bot.goal, st.path);
            }
            while (!st.path.empty() && flatDistance(feet, st.path.front()) <= kCornerReached) {
                if (st.path.size() == 1) break;   // the last corner is the goal: arrival decides
                st.path.erase(st.path.begin());
            }
            if (!st.path.empty()) {
                glm::vec3 to = st.path.front() - feet;
                to.y = 0;
                const float d = glm::length(to);
                if (d > 1e-4f) {
                    intent.move = to / d;
                    intent.pathLength = d;
                    for (size_t i = 1; i < st.path.size(); ++i)
                        intent.pathLength += flatDistance(st.path[i - 1], st.path[i]);
                    intent.sprint = intent.pathLength > bot.sprintDistance;
                    st.headingYaw = std::atan2(-intent.move.x, -intent.move.z);
                    st.hasHeading = true;
                }
            }
        }
        // Where it looks: its aim, which with no target turns toward where it walks
        // (AICombat.cpp), else straight where it walks.
        if (const AIAim* aim = world.get<AIAim>(e)) {
            intent.yaw = aim->yaw;
            intent.pitch = aim->pitch;
        } else if (st.hasHeading) {
            intent.yaw = st.headingYaw;
        } else if (const Transform* t = world.get<Transform>(e)) {
            const glm::vec3 f = t->rotation * glm::vec3(0, 0, -1);
            intent.yaw = std::atan2(-f.x, -f.z);
        }
        const AIFire* fire = world.get<AIFire>(e);
        intent.fire = fire && fire->wantsFire;
        st.intent = intent;
    }
    (void)step;
}

bool AIWorld::botIntent(Entity agent, AIBotIntent& out) const {
    const auto it = m->bots.find(agent.index);
    if (it == m->bots.end() || it->second.entity != agent) return false;
    out = it->second.intent;
    return true;
}

bool AIWorld::botPath(Entity agent, std::vector<glm::vec3>& points) const {
    points.clear();
    const auto it = m->bots.find(agent.index);
    if (it == m->bots.end() || it->second.entity != agent || it->second.path.empty()) return false;
    points = it->second.path;
    return true;
}

}   // namespace shockwave
