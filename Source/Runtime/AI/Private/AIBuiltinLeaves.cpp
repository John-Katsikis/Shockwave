// The behaviour tree's built-in conditions and actions. Each reads the agent's components
// (AIMemory, NavAgent, AIPatrol, Transform) and AIWorld; none moves a body itself except
// face, face_target and look_around, which turn the agent's Transform.
#include "AIBuiltinLeaves.h"

#include <AI/AIComponents.h>
#include <AI/AIWorld.h>

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Navigation/NavComponents.h>
#include <Navigation/Navigation.h>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave::ai {

namespace {

using Kind = AIArgumentKind;

constexpr float kTurnSpeed = glm::two_pi<float>();   // radians per second (360 degrees)
constexpr float kFacedWithin = glm::radians(3.0f);
constexpr float kLookAround = glm::radians(60.0f);
constexpr float kRetarget = 0.5f;   // metres a moving goal drifts before move_to sets it again

const AIMemory* memoryOf(const AIActionCall& c) { return c.world.get<AIMemory>(c.agent); }

glm::vec3 positionOf(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

float wrap(float a) {
    while (a > glm::pi<float>()) a -= glm::two_pi<float>();
    while (a < -glm::pi<float>()) a += glm::two_pi<float>();
    return a;
}

// Yaw of the entity's forward (-Z), around +Y.
float yawOf(const Transform& t) {
    const glm::vec3 f = t.rotation * glm::vec3(0, 0, -1);
    return std::atan2(-f.x, -f.z);
}

void setYaw(Transform& t, float yaw) { t.rotation = glm::quat(glm::vec3(0, yaw, 0)); }

// Turns toward `yaw` at kTurnSpeed; true once within kFacedWithin.
bool turnTowards(AIActionCall& c, float yaw) {
    Transform* t = c.world.get<Transform>(c.agent);
    if (!t) return false;
    const float now = yawOf(*t);
    const float diff = wrap(yaw - now);
    const float step = kTurnSpeed * float(c.dt);
    setYaw(*t, std::abs(diff) <= step ? yaw : now + std::copysign(step, diff));
    return std::abs(diff) <= step + kFacedWithin;
}

AIStatus face(AIActionCall& c, const std::optional<glm::vec3>& at) {
    if (c.aborting) return AIStatus::Failure;
    if (!at || !c.world.has<Transform>(c.agent)) return AIStatus::Failure;
    const glm::vec3 to = *at - positionOf(c.world, c.agent);
    if (to.x * to.x + to.z * to.z < 1e-8f) return AIStatus::Success;
    return turnTowards(c, std::atan2(-to.x, -to.z)) ? AIStatus::Success : AIStatus::Running;
}

Entity named(const World& world, std::string_view name) {
    Entity found;
    world.forEachEntity([&](Entity e) {
        if (found.valid()) return;
        if (const Name* n = world.get<Name>(e); n && n->value == name) found = e;
    });
    return found;
}

std::vector<std::string> splitPoints(const std::string& points) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= points.size()) {
        size_t end = points.find(',', start);
        if (end == std::string::npos) end = points.size();
        std::string name = points.substr(start, end - start);
        const size_t a = name.find_first_not_of(" \t"), b = name.find_last_not_of(" \t");
        if (a != std::string::npos) out.push_back(name.substr(a, b - a + 1));
        start = end + 1;
    }
    return out;
}

// A bot (AIBot, AI5) without a NavAgent: its brain sets AIBot.goal, and AIWorld finds the
// path and the game moves the body from the bot's command. Null for a NavAgent agent.
AIBot* botOf(AIActionCall& c) {
    if (c.world.has<NavAgent>(c.agent)) return nullptr;
    AIBot* bot = c.world.get<AIBot>(c.agent);
    return bot && bot->enabled ? bot : nullptr;
}

void setBotGoal(AIBot& bot, const glm::vec3& goal) {
    if (bot.hasGoal && glm::length(bot.goal - goal) <= kRetarget) return;
    bot.goal = goal;
    bot.hasGoal = true;
    bot.arrived = false;   // worked out again on this tick's bot step
}

void stopBot(AIBot& bot) {
    bot.hasGoal = false;
    bot.arrived = false;
}

// Where a goal lands on the mesh, if the agent can walk there. Without a mesh, the goal.
std::optional<glm::vec3> walkableGoal(AIActionCall& c, const glm::vec3& goal) {
    NavigationWorld* nav = c.ai.navigation();
    if (!nav || !nav->navMesh()) return goal;
    const auto onMesh = nav->nearestPoint(goal);
    if (!onMesh || !nav->reachable(positionOf(c.world, c.agent), *onMesh)) return std::nullopt;
    return onMesh;
}

// Sets the agent's goal unless it already heads there.
bool goTo(AIActionCall& c, NavAgent& agent, const glm::vec3& goal) {
    NavigationWorld* nav = c.ai.navigation();
    if (!nav) return false;
    if (agent.hasDestination && !agent.target.valid() && glm::length(agent.destination - goal) <= kRetarget)
        return true;
    return nav->setDestination(c.agent, goal);
}

// ---- Conditions ----

bool alerted(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    return m && m->state == AIAwareness::Alerted;
}
bool suspicious(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    return m && m->state == AIAwareness::Suspicious;
}
bool unaware(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    return !m || m->state == AIAwareness::Unaware;
}
bool hasTarget(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    return m && m->target.valid() && c.world.alive(m->target);
}
bool targetVisible(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    return m && m->visible && m->target.valid() && c.world.alive(m->target);
}
bool targetWithin(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    if (!m || !m->target.valid() || !c.world.alive(m->target)) return false;
    return glm::length(positionOf(c.world, m->target) - positionOf(c.world, c.agent)) <= c.number(0);
}
bool arrived(AIActionCall& c) {
    if (const AIBot* bot = botOf(c)) return bot->hasGoal && bot->arrived;
    const NavAgent* a = c.world.get<NavAgent>(c.agent);
    return a && a->arrived;
}
bool valueSet(AIActionCall& c) {
    const AIValue* v = c.value(0);
    return v && v->set;
}
bool chance(AIActionCall& c) { return double(c.ai.random(c.agent)) / 65536.0 < c.number(0); }

// ---- Actions ----

AIStatus moveBot(AIActionCall& c, AIBot& bot) {
    if (c.aborting) {
        stopBot(bot);
        return AIStatus::Failure;
    }
    const std::optional<glm::vec3> goal = c.position(0);
    if (!goal) return AIStatus::Failure;
    if (c.state == 0) {
        const auto walkable = walkableGoal(c, *goal);
        if (!walkable) return AIStatus::Failure;
        bot.hasGoal = false;   // a fresh move: never "arrived" from the last one
        setBotGoal(bot, *walkable);
        c.state = 1;
        return AIStatus::Running;
    }
    if (glm::length(bot.goal - *goal) > kRetarget)
        if (const auto walkable = walkableGoal(c, *goal)) setBotGoal(bot, *walkable);
    return bot.arrived ? AIStatus::Success : AIStatus::Running;
}

AIStatus moveTo(AIActionCall& c) {
    if (AIBot* bot = botOf(c)) return moveBot(c, *bot);
    NavigationWorld* nav = c.ai.navigation();
    if (c.aborting) {
        if (nav) nav->stop(c.agent);
        return AIStatus::Failure;
    }
    NavAgent* agent = c.world.get<NavAgent>(c.agent);
    const std::optional<glm::vec3> goal = c.position(0);
    if (!agent || !nav || !goal) return AIStatus::Failure;
    if (c.state == 0) {
        // Off the mesh, or a goal no path reaches: fail now rather than walk at it.
        const auto onMesh = nav->nearestPoint(*goal);
        if (!onMesh || !nav->reachable(positionOf(c.world, c.agent), *onMesh)) return AIStatus::Failure;
        nav->setDestination(c.agent, *onMesh);
        c.state = 1;
        return AIStatus::Running;
    }
    if (!agent->onNavMesh) return AIStatus::Failure;
    if (glm::length(agent->destination - *goal) > kRetarget) {
        if (const auto onMesh = nav->nearestPoint(*goal);
            onMesh && glm::length(agent->destination - *onMesh) > kRetarget)
            nav->setDestination(c.agent, *onMesh);
    }
    return agent->arrived ? AIStatus::Success : AIStatus::Running;
}

AIStatus stop(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    if (AIBot* bot = botOf(c)) {
        stopBot(*bot);
        return AIStatus::Success;
    }
    if (NavigationWorld* nav = c.ai.navigation()) nav->stop(c.agent);
    return AIStatus::Success;
}

AIStatus wait(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    ++c.state;
    return double(c.state) * c.dt >= c.number(0) - 1e-9 ? AIStatus::Success : AIStatus::Running;
}

AIStatus faceTarget(AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    std::optional<glm::vec3> at;
    if (m && m->target.valid() && c.world.alive(m->target)) at = positionOf(c.world, m->target);
    return face(c, at);
}

AIStatus facePosition(AIActionCall& c) { return face(c, c.position(0)); }

// state: the starting yaw in the high 16 bits, ticks so far in the low 16.
AIStatus lookAround(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    Transform* t = c.world.get<Transform>(c.agent);
    if (!t) return AIStatus::Failure;
    if (c.state == 0) {
        const float yaw = yawOf(*t);
        c.state = uint32_t(std::lround((wrap(yaw) + glm::pi<float>()) / glm::two_pi<float>() * 65535.0f)) << 16;
    }
    const float start = float(c.state >> 16) / 65535.0f * glm::two_pi<float>() - glm::pi<float>();
    const uint32_t ticks = std::min<uint32_t>((c.state & 0xffffu) + 1, 0xffffu);
    c.state = (c.state & 0xffff0000u) | ticks;
    const double seconds = std::max(c.number(0), 1e-3);
    const double t01 = std::min(1.0, double(ticks) * c.dt / seconds);
    // Left to +60 degrees, right to -60, back to the start.
    setYaw(*t, start + kLookAround * float(std::sin(glm::two_pi<double>() * t01)));
    return t01 >= 1.0 - 1e-9 ? AIStatus::Success : AIStatus::Running;
}

// state: the point walked to (low 16 bits) and ticks waited there (high 16).
AIStatus patrol(AIActionCall& c) {
    NavigationWorld* nav = c.ai.navigation();
    AIBot* bot = botOf(c);
    if (c.aborting) {
        if (bot)
            stopBot(*bot);
        else if (nav)
            nav->stop(c.agent);
        return AIStatus::Failure;
    }
    const AIPatrol* route = c.world.get<AIPatrol>(c.agent);
    NavAgent* agent = c.world.get<NavAgent>(c.agent);
    if (!route || !route->enabled || (!bot && (!agent || !nav))) return AIStatus::Failure;
    const std::vector<std::string> names = splitPoints(route->points);
    if (names.empty()) return AIStatus::Failure;
    uint32_t index = (c.state & 0xffffu) % uint32_t(names.size());
    uint32_t waited = c.state >> 16;
    const Entity point = named(c.world, names[index]);
    if (!point.valid()) return AIStatus::Failure;
    const glm::vec3 goal = positionOf(c.world, point);
    const bool there =
        bot ? bot->arrived && bot->hasGoal && glm::length(bot->goal - goal) <= kRetarget
            : agent->arrived && agent->hasDestination && glm::length(agent->destination - goal) <= kRetarget;
    auto walk = [&](const glm::vec3& to) {
        if (bot)
            setBotGoal(*bot, to);
        else
            goTo(c, *agent, to);
    };
    if (there) {
        ++waited;
        if (double(waited) * c.dt >= double(route->wait) - 1e-9) {
            index = (index + 1) % uint32_t(names.size());
            waited = 0;
            const Entity next = named(c.world, names[index]);
            if (!next.valid()) return AIStatus::Failure;
            walk(positionOf(c.world, next));
        }
    } else {
        waited = 0;
        walk(goal);
    }
    c.state = (std::min<uint32_t>(waited, 0xffffu) << 16) | index;
    return AIStatus::Running;
}

AIStatus set(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    AIValue* to = c.value(0);
    if (!to || c.args.size() < 2) return AIStatus::Failure;
    const AIArgument& from = c.args[1];
    switch (to->type) {
    case AIValueType::Int:
    case AIValueType::Float:
    case AIValueType::Bool: {
        double v = 0;
        if (from.kind == AIArgumentKind::Number) {
            v = from.number;
        } else if (const AIValue* source = c.value(1);
                   source && source->type != AIValueType::Vec3 && source->type != AIValueType::Entity) {
            if (!source->set) return AIStatus::Failure;
            v = source->number;
        } else if (from.text == "true" || from.text == "false") {
            v = from.text == "true" ? 1 : 0;
        } else {
            return AIStatus::Failure;
        }
        to->number = to->type == AIValueType::Int ? std::round(v) : to->type == AIValueType::Bool ? (v != 0) : v;
        break;
    }
    case AIValueType::Vec3: {
        const auto p = c.position(1);
        if (!p) return AIStatus::Failure;
        to->vector = *p;
        break;
    }
    case AIValueType::Entity: {
        Entity e;
        if (from.builtin == AIArgument::Builtin::Self)
            e = c.agent;
        else if (from.builtin == AIArgument::Builtin::Target) {
            if (const AIMemory* m = memoryOf(c)) e = m->target;
        } else if (const AIValue* source = c.value(1); source && source->type == AIValueType::Entity && source->set) {
            e = source->entity;
        }
        if (!e.valid()) return AIStatus::Failure;
        to->entity = e;
        break;
    }
    }
    to->set = true;
    return AIStatus::Success;
}

// ---- Cover and positions (AI3) ----

// Where the threat is: the target while it's alive, else where it was last known.
std::optional<glm::vec3> threatOf(const AIActionCall& c) {
    const AIMemory* m = memoryOf(c);
    if (!m || !m->target.valid()) return std::nullopt;
    if (c.world.alive(m->target) && c.world.has<Transform>(m->target)) return positionOf(c.world, m->target);
    return m->lastKnown;
}

bool inCover(AIActionCall& c) {
    const auto at = c.ai.claimedCover(c.agent);
    return at && c.world.has<Transform>(c.agent) && glm::length(positionOf(c.world, c.agent) - *at) <= 0.6f;
}

AIStatus findCover(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    if (!c.ai.queryBudgetLeft()) return AIStatus::Running;   // the tick's searches are spent: next tick
    const auto threat = threatOf(c);
    if (!threat) return AIStatus::Failure;
    const auto spot = c.ai.findCover(c.agent, *threat, float(c.number(0)));
    if (!spot) return AIStatus::Failure;
    c.storePosition(*spot);
    return AIStatus::Success;
}

// find_position's presets. Each row: where the points are, their shape, and how they score.
enum class Around { Threat, Agent };
struct PositionScore {
    AIPositionScorer::Kind kind;
    Around from;
    float preferred, weight;
};
struct PositionPreset {
    const char* name;
    Around around;
    AIPositionQuery::Shape shape;
    float extent;   // ring radius or grid size
    std::vector<PositionScore> scores;
};
const std::vector<PositionPreset>& positionPresets() {
    using K = AIPositionScorer::Kind;
    static const std::vector<PositionPreset> presets = {
        // flank: a ring 10 m round the threat; somewhere that sees it, about 10 m from where
        // the agent stands (so off to the side rather than straight in), not a long walk.
        {"flank",
         Around::Threat,
         AIPositionQuery::Shape::Ring,
         10.0f,
         {{K::VisibleFrom, Around::Threat, 0.0f, 1.0f},
          {K::DistanceTo, Around::Agent, 10.0f, 0.5f},
          {K::PathLength, Around::Agent, 0.0f, 0.5f}}},
        // retreat: a ring 12 m round the agent; out of the threat's sight first, then about
        // 20 m from it, then a short walk.
        {"retreat",
         Around::Agent,
         AIPositionQuery::Shape::Ring,
         12.0f,
         {{K::HiddenFrom, Around::Threat, 0.0f, 1.0f},
          {K::DistanceTo, Around::Threat, 20.0f, 0.5f},
          {K::PathLength, Around::Agent, 0.0f, 0.3f}}},
        // search: a 12 m grid round where the threat was last known; about 3 m from that
        // spot, a short walk.
        {"search",
         Around::Threat,
         AIPositionQuery::Shape::Grid,
         12.0f,
         {{K::DistanceTo, Around::Threat, 3.0f, 1.0f}, {K::PathLength, Around::Agent, 0.0f, 0.3f}}},
    };
    return presets;
}

AIStatus findPosition(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    const PositionPreset* preset = nullptr;
    for (const PositionPreset& p : positionPresets())
        if (c.text(0) == p.name) preset = &p;
    if (!preset || !c.world.has<Transform>(c.agent)) return AIStatus::Failure;
    if (!c.ai.queryBudgetLeft()) return AIStatus::Running;
    const auto threat = threatOf(c);
    if (!threat) return AIStatus::Failure;
    const glm::vec3 self = positionOf(c.world, c.agent);
    AIPositionQuery q;
    q.agent = c.agent;
    q.centre = preset->around == Around::Threat ? *threat : self;
    q.shape = preset->shape;
    q.radius = preset->extent;
    q.size = preset->extent;
    for (const PositionScore& s : preset->scores)
        q.scorers.push_back({s.kind, s.from == Around::Threat ? *threat : self, s.preferred, s.weight});
    const auto spot = c.ai.findPosition(q);
    if (!spot) return AIStatus::Failure;
    c.storePosition(*spot);
    return AIStatus::Success;
}

// ---- Combat (AI4) ----

bool roleIs(AIActionCall& c) { return c.ai.role(c.agent) == c.text(0); }

// fire burst <n>: asks for an attack token on the visible target, waits out the reaction
// time, then holds AIFire.wantsFire until the game has fired the burst (burstLeft 0).
AIStatus fire(AIActionCall& c) {
    auto stopFiring = [&](AIStatus status) {
        if (AIFire* f = c.world.get<AIFire>(c.agent)) *f = AIFire{};
        if (c.state != 0) c.ai.releaseAttackToken(c.agent);
        return status;
    };
    if (c.aborting) return stopFiring(AIStatus::Failure);
    const AIMemory* m = memoryOf(c);
    if (!m || !m->visible || !m->target.valid() || !c.world.alive(m->target)) return stopFiring(AIStatus::Failure);
    if (c.state == 0) {
        if (!c.ai.requestAttackToken(c.agent, m->target)) return AIStatus::Failure;
        c.state = 1;
        AIFire start;
        start.burstLeft = std::max(1, static_cast<int>(std::lround(c.number(1))));
        if (AIFire* f = c.world.get<AIFire>(c.agent))
            *f = start;
        else
            c.world.add<AIFire>(c.agent, start);
    }
    AIFire* f = c.world.get<AIFire>(c.agent);
    if (!f) return stopFiring(AIStatus::Failure);
    if (f->burstLeft <= 0) return stopFiring(AIStatus::Success);
    const AIAim* aim = c.world.get<AIAim>(c.agent);
    const float difficulty = c.ai.difficultyValues().reaction;
    const float reaction = !aim ? 0.0f : difficulty >= 0 ? difficulty : aim->reactionTime;
    f->wantsFire = c.ai.aimSeenSeconds(c.agent) >= reaction - 1e-5f || !aim;
    return AIStatus::Running;
}

AIStatus emit(AIActionCall& c) {
    if (c.aborting) return AIStatus::Failure;
    c.ai.emit(c.agent, std::string(c.text(0)));
    return AIStatus::Success;
}

}   // namespace

void forEachBuiltinLeaf(
    const std::function<void(const char*, std::vector<AIArgumentKind>, AIActionFn, AIConditionFn)>& add) {
    add("alerted", {}, nullptr, alerted);
    add("suspicious", {}, nullptr, suspicious);
    add("unaware", {}, nullptr, unaware);
    add("has_target", {}, nullptr, hasTarget);
    add("target_visible", {}, nullptr, targetVisible);
    add("target_within", {Kind::Number}, nullptr, targetWithin);
    add("arrived", {}, nullptr, arrived);
    add("value_set", {Kind::Value}, nullptr, valueSet);
    add("chance", {Kind::Number}, nullptr, chance);
    add("move_to", {Kind::Position}, moveTo, nullptr);
    add("stop", {}, stop, nullptr);
    add("wait", {Kind::Number}, wait, nullptr);
    add("face_target", {}, faceTarget, nullptr);
    add("face", {Kind::Position}, facePosition, nullptr);
    add("look_around", {Kind::Number}, lookAround, nullptr);
    add("patrol", {}, patrol, nullptr);
    add("set", {Kind::Value, Kind::Any}, set, nullptr);
    add("emit", {Kind::Text}, emit, nullptr);
    add("in_cover", {}, nullptr, inCover);
    add("role", {Kind::Text}, nullptr, roleIs);
    add("fire", {Kind::Text, Kind::Number}, fire, nullptr);
    add("find_cover", {Kind::Number}, findCover, nullptr);
    add("find_position", {Kind::Text}, findPosition, nullptr);
}

}   // namespace shockwave::ai
