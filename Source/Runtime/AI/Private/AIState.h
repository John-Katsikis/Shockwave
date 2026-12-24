#pragma once

// AIWorld's insides, shared by its .cpp files.

#include <AI/AIBrain.h>
#include <AI/AIWorld.h>
#include <AI/BehaviorTree.h>

#include <glm/vec2.hpp>

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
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

    // ---- Brains (AI2) ----
    std::filesystem::path contentRoot;
    std::map<std::string, std::string> treeSources;   // trees given as text (tests, tools)
    struct CachedTree {
        std::shared_ptr<const AITree> tree;   // null when it didn't load
        std::vector<Diagnostic> problems;
        std::filesystem::file_time_type modified{};
        uint64_t registryVersion = 0;
    };
    std::map<std::string, CachedTree> trees;
    double pollTimer = 0;
    static constexpr uint8_t kNotReached = 3;
    struct BrainRun {
        Entity entity;
        std::string treePath;
        std::shared_ptr<const AITree> tree;
        std::vector<AIValue> values, savedValues;
        std::vector<uint8_t> status, last;   // AIStatus, or kNotReached
        std::vector<uint32_t> actionState;
        std::vector<uint64_t> word;   // composites' and decorators' own state
        std::string customName;
        uint64_t customGeneration = 0;
        std::unique_ptr<AICustomBrain> custom;
        std::string problem;   // why it does nothing, when it doesn't
        std::string runningPath;
        bool valuesRead = false;
    };
    std::unordered_map<uint32_t, BrainRun> brains;   // by entity index
    std::shared_ptr<const AITree> treeFor(const std::string& path, std::string& problem);
    // The agent's run, ready to tick: its tree loaded with its values, or its registered brain
    // made. Problems go to run.problem; the run then has neither.
    BrainRun& prepareBrain(AIWorld& self, Entity e, const AIBrain& brain);
    void storeValues(BrainRun& run);   // into AIBrain.values, when they changed
    void tickBrains(AIWorld& self, double dt);
    void restart(AIWorld& self, BrainRun& run, bool callAborts);
    void stopCustom(AIWorld& self, BrainRun& run);
    void dropCustomBrains(AIWorld& self, std::string_view name);
    AIWorld* owner = nullptr;

    // ---- Cover and positions (AI3, AITactics.cpp) ----
    std::shared_ptr<const std::vector<AICover>> baked;   // the mesh's .swcover, or setCover's
    bool bakedSet = false;   // setCover was called: don't look the mesh's up
    uint64_t bakedFor = 0;   // the mesh hash `baked` was looked up for
    // A cover point's identity: baked index, or (1 << 63) | the CoverPoint entity.
    struct Claim {
        Entity agent;
        uint64_t point = 0;
        glm::vec3 position{0.0f};
        float away = 0;   // seconds more than 3 m from it
    };
    std::unordered_map<uint32_t, Claim> claims;   // by agent index
    void tickCover(double dt);
    void resolveBaked();
    bool spendQuery();

    // ---- Combat (AI4, AICombat.cpp) ----
    AIDifficulty current{"", -1, 1, -1, 1};   // reaction -1: AIAim's; tokens -1: ai_attack_tokens
    std::string pendingDifficulty;
    bool difficultyPending = false;
    void applyDifficulty(const std::string& name);
    double dt = 1.0 / 60.0;
    double time = 0;   // seconds of fixed ticks
    struct Aim {
        Entity entity, target;
        float seen = 0;   // seconds of unbroken sight
        float spread = 0;   // degrees, this tick
        float baseYaw = 0, basePitch = 0;   // turned toward the target, before the error
        glm::vec2 from{0.0f}, to{0.0f};   // unit-disc error draws, blended from -> to
        int window = 0;   // ticks into the current draw
        glm::vec3 lastTarget{0.0f};
        bool hasLast = false, started = false;
    };
    std::unordered_map<uint32_t, Aim> aims;
    struct Token {
        Entity agent, target;
        double coolUntil = -1;   // -1 while held
    };
    std::vector<Token> tokens;   // in the order given
    struct Squad {
        std::vector<Entity> members;   // when roles were dealt
        std::map<uint32_t, std::string> roles;   // by agent index
        bool dealt = false;
    };
    std::map<std::string, Squad> squads;
    void tickCombat(double dt);
    int tokensPerTarget() const;

    // ---- Bots (AI5, AIBots.cpp) ----
    struct Bot {
        Entity entity;
        std::vector<glm::vec3> path;   // corners still ahead, from findPath
        glm::vec3 pathGoal{0.0f};   // the goal the path was found for
        double repathAt = -1;   // time of the next findPath
        AIBotIntent intent;
        float headingYaw = 0;   // where it last walked, for its aim with no target
        bool hasHeading = false;
    };
    std::unordered_map<uint32_t, Bot> bots;   // by entity index
    void tickBots(double dt);

    std::vector<AIEvent> events;
    Stats stats;
    std::array<double, 120> tickMs{};
    size_t tickMsNext = 0, tickMsCount = 0;
};

using AIState = AIWorld::State;

}   // namespace shockwave
