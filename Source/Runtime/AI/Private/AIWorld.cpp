// AIWorld: perception and memory on the fixed tick (AI1). See AIWorld.h and docs/AI.md.
#include <AI/AIWorld.h>

#include "AIState.h"

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <map>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace shockwave {

AISettings& aiDefaults() {
    static AISettings settings;
    return settings;
}

const char* aiEventKindName(AIEventKind kind) {
    switch (kind) {
    case AIEventKind::Noticed: return "noticed";
    case AIEventKind::Alerted: return "alerted";
    case AIEventKind::LostSight: return "lost_sight";
    case AIEventKind::Forgot: return "forgot";
    case AIEventKind::HeardNoise: return "heard_noise";
    case AIEventKind::Custom: return "custom";
    }
    return "?";
}

const char* aiAwarenessName(AIAwareness state) {
    switch (state) {
    case AIAwareness::Unaware: return "unaware";
    case AIAwareness::Suspicious: return "suspicious";
    case AIAwareness::Alerted: return "alerted";
    }
    return "?";
}

namespace {

constexpr size_t kMaxMemories = 8;
constexpr float kCell = 8.0f;   // the candidate grid's cell, metres
constexpr size_t kGridAbove = 256;   // perceivables before a grid is worth building

uint64_t pairKey(uint32_t agent, uint32_t other) { return (uint64_t(agent) << 32) | other; }

AIAwareness stateOf(const AIState::Memory& m) {
    if (m.awareness >= 1.0f) return AIAwareness::Alerted;
    if (m.awareness >= 0.3f || m.alerted) return AIAwareness::Suspicious;
    return AIAwareness::Unaware;
}

glm::vec3 worldPosition(const World& world, Entity e) { return glm::vec3(worldMatrix(world, e)[3]); }

}   // namespace

namespace ai {
void trackWorld(AIWorld::State* state, bool live);   // AIBrains.cpp
}

AIWorld::AIWorld(World& world, NavigationWorld* navigation, AISettings settings) : m(std::make_unique<State>(world)) {
    m->navigation = navigation;
    m->settings = settings;
    m->applyDifficulty(m->settings.difficulty);
    m->owner = this;
    ai::trackWorld(m.get(), true);
}

AIWorld::~AIWorld() {
    ai::trackWorld(m.get(), false);
    m->brains.clear();   // registered brains' instances go while their code is loaded
}

void AIWorld::setRaycast(Raycast raycast) { m->raycast = std::move(raycast); }
std::span<const AIEvent> AIWorld::events() const { return m->events; }
const AISettings& AIWorld::settings() const { return m->settings; }
void AIWorld::setSettings(const AISettings& settings) {
    m->settings = settings;
    m->pendingDifficulty = settings.difficulty;
    m->difficultyPending = true;
}
const AIWorld::Stats& AIWorld::stats() const { return m->stats; }

int AIWorld::raysUsed(Entity agent) const {
    const auto it = m->agents.find(agent.index);
    return it == m->agents.end() || it->second.entity != agent ? 0 : it->second.rays;
}

bool AIWorld::sees(Entity agent, Entity other) const {
    const auto it = m->pairs.find(pairKey(agent.index, other.index));
    return it != m->pairs.end() && it->second.visible && it->second.agent == agent && it->second.other == other;
}

uint32_t AIWorld::random(Entity agent) { return m->agentFor(agent).next(); }

void AIWorld::reportNoise(const glm::vec3& position, float radius, Entity source, int team) {
    m->noises.push_back({position, radius, source, team});
}

void AIWorld::afterLoad() {
    // Brains restart from the root with AIBrain.values; registered brains start afresh.
    m->brains.clear();
    m->agents.clear();
    m->pairs.clear();
    m->cursor = 0;
    m->noises.clear();
    m->claims.clear();
    m->aims.clear();
    m->tokens.clear();
    m->squads.clear();
    m->bots.clear();
}

AIState::Agent& AIState::agentFor(Entity e) {
    Agent& a = agents[e.index];
    if (a.entity != e) {
        a = Agent{};
        a.entity = e;
        a.rng = e.index + settings.seed;
        // Pick up what the agent knew from its component (a load, or an authored scene).
        if (const AIMemory* saved = world.get<AIMemory>(e); saved && (saved->target.valid() || saved->awareness > 0)) {
            Memory m;
            m.entity = saved->target;
            m.lastKnown = saved->lastKnown;
            m.awareness = saved->awareness;
            m.sinceSeen = saved->secondsSinceSeen;
            m.alerted = saved->state == AIAwareness::Alerted;
            a.memory.push_back(m);
            a.lastState = saved->state;
        }
    }
    return a;
}

AIState::Memory& AIState::Agent::remember(Entity e, bool& added) {
    added = false;
    for (Memory& m : memory)
        if (m.entity == e) return m;
    added = true;
    if (memory.size() >= kMaxMemories) {
        // Forget the least aware (the oldest of equals) to make room.
        auto weakest = std::min_element(
            memory.begin(), memory.end(), [](const Memory& a, const Memory& b) { return a.awareness < b.awareness; });
        *weakest = Memory{};
        weakest->entity = e;
        return *weakest;
    }
    memory.push_back(Memory{});
    memory.back().entity = e;
    return memory.back();
}

void AIWorld::fixedTick(double dt, uint64_t tick) {
    (void)tick;
    m->events.clear();
    m->stats.agents = 0;
    m->stats.rays = 0;
    m->stats.noises = 0;
    m->stats.raysBudget = m->settings.raysPerTick;
    m->stats.queries = 0;
    m->stats.queriesBudget = m->settings.queriesPerTick;
    if (m->difficultyPending) {
        m->applyDifficulty(m->pendingDifficulty);
        m->difficultyPending = false;
    }
    m->dt = dt;
    if (!m->settings.enabled) {
        m->noises.clear();
        return;
    }
    const auto started = std::chrono::steady_clock::now();
    World& world = m->world;
    const float step = float(dt);

    // ---- Agents, in ascending entity index ----
    struct AgentView {
        Entity e;
        AISenses senses;   // a copy: adding AIMemory below moves components
        glm::vec3 feet, eye, forward;
        AIState::Agent* state;
    };
    std::vector<AgentView> agents;
    world.each<const AISenses, const Transform>([&](Entity e, const AISenses& s, const Transform&) {
        if (s.enabled) agents.push_back({e, s, {}, {}, {}, nullptr});
        if (s.enabled) agents.back().senses.noticeTime *= m->current.notice;   // the difficulty (AI4)
    });
    std::sort(
        agents.begin(), agents.end(), [](const AgentView& a, const AgentView& b) { return a.e.index < b.e.index; });
    for (AgentView& a : agents) {
        const glm::mat4 matrix = worldMatrix(world, a.e);
        a.feet = glm::vec3(matrix[3]);
        a.eye = a.feet + glm::vec3(0, a.senses.eyeHeight, 0);
        const glm::vec3 forward(matrix * glm::vec4(0, 0, -1, 0));
        const float length = glm::length(forward);
        a.forward = length > 1e-6f ? forward / length : glm::vec3(0, 0, -1);
        a.state = &m->agentFor(a.e);
        a.state->rays = 0;
        for (AIState::Memory& mem : a.state->memory) mem.visible = false;
        if (!world.has<AIMemory>(a.e)) world.add<AIMemory>(a.e);
    }
    // Agents that are gone, or lost their senses, forget; brains keep their random state.
    std::erase_if(m->agents, [&](const auto& entry) {
        const Entity e = entry.second.entity;
        return !world.alive(e) || (!world.has<AISenses>(e) && !world.has<AIBrain>(e) && !world.has<AIAim>(e));
    });
    for (auto& [index, a] : m->agents)
        if (!world.has<AISenses>(a.entity)) a.memory.clear();
    m->stats.agents = int(agents.size());

    // ---- What can be noticed ----
    struct Target {
        Entity e;
        glm::vec3 feet;
        float height, visibility;
        int team;
    };
    std::vector<Target> targets;
    world.each<const AIPerceivable, const Transform>([&](Entity e, const AIPerceivable& p, const Transform&) {
        if (p.enabled && p.visibility > 0)
            targets.push_back({e, worldPosition(world, e), p.height, p.visibility, p.team});
    });
    std::sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) { return a.e.index < b.e.index; });
    std::unordered_map<int64_t, std::vector<uint32_t>> grid;
    const bool useGrid = targets.size() > kGridAbove;
    auto cellOf = [](float v) { return int32_t(std::floor(v / kCell)); };
    auto cellKey = [](int32_t x, int32_t z) { return (int64_t(x) << 32) ^ int64_t(uint32_t(z)); };
    if (useGrid)
        for (uint32_t i = 0; i < targets.size(); ++i)
            grid[cellKey(cellOf(targets[i].feet.x), cellOf(targets[i].feet.z))].push_back(i);

    // ---- Noises, in the order reported ----
    for (const AIState::Noise& noise : m->noises) {
        ++m->stats.noises;
        for (AgentView& a : agents) {
            if (a.senses.team == noise.team || a.e == noise.source) continue;
            const float reach = noise.radius * a.senses.hearingRange / 20.0f;
            if (glm::length(noise.position - a.feet) > reach) continue;
            bool added = false;
            AIState::Memory& mem = a.state->remember(
                noise.source.valid() && world.alive(noise.source) ? noise.source : kNullEntity, added);
            mem.awareness = std::max(mem.awareness, 0.5f);
            mem.lastKnown = noise.position;
            mem.sinceSeen = 0;
            mem.heardThisTick = true;
            m->events.push_back({a.e, AIEventKind::HeardNoise, noise.source, noise.position, {}});
        }
    }
    m->noises.clear();

    // ---- Sight: which pairs need a ray, then the budget ----
    struct Pair {
        uint64_t key;
        size_t agent, target;
    };
    std::vector<Pair> pairs;
    std::vector<uint32_t> nearby;
    for (size_t ai = 0; ai < agents.size(); ++ai) {
        const AgentView& a = agents[ai];
        const AISenses& s = a.senses;
        const float range2 = s.sightRange * s.sightRange;
        const float cosHalf = std::cos(glm::radians(std::clamp(s.sightAngle, 0.0f, 360.0f) * 0.5f));
        nearby.clear();
        if (useGrid) {
            const int32_t x0 = cellOf(a.eye.x - s.sightRange), x1 = cellOf(a.eye.x + s.sightRange);
            const int32_t z0 = cellOf(a.eye.z - s.sightRange), z1 = cellOf(a.eye.z + s.sightRange);
            for (int32_t x = x0; x <= x1; ++x)
                for (int32_t z = z0; z <= z1; ++z)
                    if (const auto it = grid.find(cellKey(x, z)); it != grid.end())
                        nearby.insert(nearby.end(), it->second.begin(), it->second.end());
            std::sort(nearby.begin(), nearby.end());
        } else {
            for (uint32_t i = 0; i < targets.size(); ++i) nearby.push_back(i);
        }
        for (const uint32_t ti : nearby) {
            const Target& t = targets[ti];
            if (t.team == s.team || t.e == a.e) continue;
            const glm::vec3 centre = t.feet + glm::vec3(0, t.height * 0.7f, 0);
            const glm::vec3 to = centre - a.eye;
            const float d2 = glm::dot(to, to);
            if (d2 > range2) continue;
            const float d = std::sqrt(d2);
            const bool near = d <= s.nearRange;
            if (!near && s.sightAngle < 360.0f && d > 1e-5f && glm::dot(to / d, a.forward) < cosHalf) continue;
            pairs.push_back({pairKey(a.e.index, t.e.index), ai, ti});
        }
    }
    // Round robin: start after the last pair tested, so a short budget reaches every pair.
    const size_t budget = size_t(std::max(m->settings.raysPerTick, 0));
    size_t first = 0;
    while (first < pairs.size() && pairs[first].key <= m->cursor) ++first;
    if (first == pairs.size()) first = 0;
    std::vector<bool> tested(pairs.size(), false);
    const size_t count = std::min(budget, pairs.size());
    for (size_t n = 0; n < count; ++n) {
        const Pair& p = pairs[(first + n) % pairs.size()];
        tested[(first + n) % pairs.size()] = true;
        AgentView& a = agents[p.agent];
        const Target& t = targets[p.target];
        AIState::PairState& ps = m->pairs[p.key];
        if (ps.agent != a.e || ps.other != t.e) ps = AIState::PairState{a.e, t.e};
        const float fraction = ps.toggle ? 0.9f : 0.5f;
        ps.toggle = !ps.toggle;
        const glm::vec3 aim = t.feet + glm::vec3(0, t.height * fraction, 0);
        const glm::vec3 to = aim - a.eye;
        const float distance = glm::length(to);
        bool visible = true;
        if (distance > 1e-5f && m->raycast) {
            const auto hit = m->raycast(a.eye, to / distance, distance, a.e);
            visible = !hit || hit->entity == t.e || isAncestor(world, t.e, hit->entity);
        }
        ps.visible = visible;
        ps.seenTick = m->stats.ticks;
        ++a.state->rays;
        ++m->stats.rays;
        m->cursor = p.key;
    }
    // Pairs no longer in range or in the cone are no longer seen.
    std::unordered_map<uint64_t, AIState::PairState> kept;
    kept.reserve(pairs.size());
    for (const Pair& p : pairs) {
        auto it = m->pairs.find(p.key);
        if (it != m->pairs.end() && it->second.agent == agents[p.agent].e && it->second.other == targets[p.target].e)
            kept.emplace(p.key, it->second);
    }
    m->pairs = std::move(kept);

    // ---- Memory ----
    for (size_t pi = 0; pi < pairs.size(); ++pi) {
        const Pair& p = pairs[pi];
        const auto it = m->pairs.find(p.key);
        if (it == m->pairs.end() || !it->second.visible) continue;
        AgentView& a = agents[p.agent];
        const Target& t = targets[p.target];
        const AISenses& s = a.senses;
        bool added = false;
        AIState::Memory& mem = a.state->remember(t.e, added);
        const float distance = glm::length(t.feet + glm::vec3(0, t.height * 0.7f, 0) - a.eye);
        mem.visible = true;
        mem.lastKnown = t.feet;
        mem.sinceSeen = 0;
        if (distance <= s.nearRange)
            mem.awareness = 1.0f;
        else
            mem.awareness +=
                step * t.visibility * (0.5f * s.sightRange / std::max(distance, 1.0f)) / std::max(s.noticeTime, 1e-3f);
        if (mem.awareness >= 1.0f - 1e-4f) mem.awareness = 1.0f;
        mem.updated = true;
    }
    // ---- Squads (AI4): what one member sees, every other member at least suspects ----
    {
        std::map<std::string, std::vector<size_t>> squads;
        for (size_t i = 0; i < agents.size(); ++i)
            if (const AISquad* sq = world.get<AISquad>(agents[i].e); sq && !sq->id.empty()) squads[sq->id].push_back(i);
        for (const auto& [id, members] : squads) {
            for (size_t seer : members) {
                for (const AIState::Memory& seen : agents[seer].state->memory) {
                    if (!seen.updated || !seen.visible || !seen.entity.valid() || seen.awareness < 0.3f) continue;
                    const Entity target = seen.entity;
                    const glm::vec3 at = seen.lastKnown;
                    for (size_t other : members) {
                        if (other == seer) continue;
                        bool added = false;
                        AIState::Memory& mem = agents[other].state->remember(target, added);
                        if (mem.updated) continue;   // it sees it itself
                        mem.awareness = std::max(mem.awareness, 0.5f);
                        mem.lastKnown = at;
                        mem.sinceSeen = 0;
                        mem.heardThisTick = true;
                    }
                }
            }
        }
    }
    for (AgentView& a : agents) {
        AIState::Agent& st = *a.state;
        const AISenses& s = a.senses;
        for (AIState::Memory& mem : st.memory) {
            if (!mem.updated && !mem.heardThisTick) {
                mem.awareness = std::max(0.0f, mem.awareness - step / std::max(s.forgetTime, 1e-3f));
                mem.sinceSeen += step;
            }
            if (mem.awareness >= 1.0f) mem.alerted = true;
        }
        for (size_t i = 0; i < st.memory.size();) {
            AIState::Memory& mem = st.memory[i];
            const bool forgotten =
                !mem.updated && !mem.heardThisTick &&
                (mem.sinceSeen >= s.forgetTime - 1e-5f || (mem.entity.valid() && !world.alive(mem.entity)));
            mem.updated = mem.heardThisTick = false;
            if (forgotten) {
                m->events.push_back({a.e, AIEventKind::Forgot, mem.entity, mem.lastKnown, {}});
                st.memory.erase(st.memory.begin() + std::ptrdiff_t(i));
            } else {
                ++i;
            }
        }
        // The target: the most aware, then the nearest, then the lowest index.
        const AIState::Memory* top = nullptr;
        float topDistance = 0;
        for (const AIState::Memory& mem : st.memory) {
            const float d = glm::length(mem.lastKnown - a.feet);
            const uint32_t index = mem.entity.valid() ? mem.entity.index : UINT32_MAX;
            const uint32_t topIndex = top && top->entity.valid() ? top->entity.index : UINT32_MAX;
            if (!top || mem.awareness > top->awareness ||
                (mem.awareness == top->awareness && (d < topDistance || (d == topDistance && index < topIndex)))) {
                top = &mem;
                topDistance = d;
            }
        }
        AIMemory& out = *world.get<AIMemory>(a.e);
        const AIAwareness before = st.lastState;
        const bool wasVisible = st.lastVisible;
        const Entity wasTarget = out.target;
        if (top) {
            out.target = top->entity;
            out.lastKnown = top->lastKnown;
            out.secondsSinceSeen = top->sinceSeen;
            out.awareness = top->awareness;
            out.state = stateOf(*top);
            out.visible = top->visible;
        } else {
            out.target = kNullEntity;
            out.awareness = 0;
            out.state = AIAwareness::Unaware;
            out.visible = false;
        }
        if (before == AIAwareness::Unaware && out.state != AIAwareness::Unaware)
            m->events.push_back({a.e, AIEventKind::Noticed, out.target, out.lastKnown, {}});
        if (before != AIAwareness::Alerted && out.state == AIAwareness::Alerted)
            m->events.push_back({a.e, AIEventKind::Alerted, out.target, out.lastKnown, {}});
        if (wasVisible && (!out.visible || out.target != wasTarget))
            m->events.push_back({a.e, AIEventKind::LostSight, wasTarget, out.lastKnown, {}});
        st.lastState = out.state;
        st.lastVisible = out.visible;
    }

    // ---- Cover claims (AI3), then brains: behaviour trees and registered brains ----
    m->tickCover(dt);
    m->tickCombat(dt);
    m->tickBrains(*this, dt);
    m->tickBots(dt);   // AI5: what each bot's brain asked for, as a walk and a look

    m->stats.raysTotal += uint64_t(m->stats.rays);
    ++m->stats.ticks;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    m->stats.lastTickMs = ms;
    m->tickMs[m->tickMsNext] = ms;
    m->tickMsNext = (m->tickMsNext + 1) % m->tickMs.size();
    m->tickMsCount = std::min(m->tickMsCount + 1, m->tickMs.size());
    double sum = 0;
    for (size_t i = 0; i < m->tickMsCount; ++i) sum += m->tickMs[i];
    m->stats.averageTickMs = sum / double(m->tickMsCount);
}

}   // namespace shockwave
