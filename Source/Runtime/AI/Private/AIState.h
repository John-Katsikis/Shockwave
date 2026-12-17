#pragma once

// AIWorld's insides, shared by its .cpp files.

#include <AI/AIWorld.h>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace shockwave {

struct AIWorld::State {
    explicit State(World& w) : world(w) {}
    World& world;
    NavigationWorld* navigation = nullptr;
    AISettings settings;
    Raycast raycast;

    // Up to eight remembered entities per agent; AIMemory shows the top one.
    struct Memory {
        Entity entity;   // none: a noise whose source isn't known
        glm::vec3 lastKnown{0.0f};
        float awareness = 0;
        float sinceSeen = 0;
        bool visible = false;
        bool alerted = false;   // reached 1: stays at least Suspicious until forgotten
        bool updated = false, heardThisTick = false;   // this tick's scratch
    };
    struct Agent {
        Entity entity;
        std::vector<Memory> memory;
        uint32_t rng = 0;
        int rays = 0;   // last tick
        AIAwareness lastState = AIAwareness::Unaware;
        bool lastVisible = false;
        Memory& remember(Entity e, bool& added);
        uint32_t next() {
            rng = rng * 747796405u + 2891336453u;
            return rng >> 16;
        }
    };
    std::unordered_map<uint32_t, Agent> agents;   // by entity index
    Agent& agentFor(Entity e);

    // An (agent, other) pair's last sight ray.
    struct PairState {
        Entity agent, other;
        bool visible = false;
        bool toggle = false;   // the next ray aims at 0.9 of the height (else 0.5)
        uint64_t seenTick = 0;
    };
    std::unordered_map<uint64_t, PairState> pairs;   // (agent index << 32) | other index
    uint64_t cursor = 0;   // the last pair tested: the next tick starts after it

    struct Noise {
        glm::vec3 position;
        float radius;
        Entity source;
        int team;
    };
    std::vector<Noise> noises;   // reported since the last tick

    std::vector<AIEvent> events;
    Stats stats;
    std::array<double, 120> tickMs{};
    size_t tickMsNext = 0, tickMsCount = 0;
};

using AIState = AIWorld::State;

}   // namespace shockwave
