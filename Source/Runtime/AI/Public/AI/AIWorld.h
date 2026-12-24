#pragma once

// AIWorld: the AI of one Play session, as a subsystem of it (game.ai()). Each fixed tick,
// before navigation steers, it lets every agent (an entity with AISenses) see and hear
// what it can notice (AIPerceivable), and keeps what it knows in AIMemory. docs/AI.md.
//
//     game.ai().reportNoise(muzzle, 40.0f, shooter, team);
//     if (const AIMemory* m = game.world.get<AIMemory>(guard); m && m->state == AIAwareness::Alerted) ...
//     for (const AIEvent& e : game.ai().events()) if (e.kind == AIEventKind::Alerted) bark(e.agent);
//
// Rules (every batch): it runs on the fixed tick and is deterministic (agents in ascending
// entity index; no rand(), see random()); it runs only where the game has authority
// (PlaySession doesn't tick it on a network client); it decides and never moves or shoots:
// it writes components the game reads. Line-of-sight rays are capped per tick
// (AISettings::raysPerTick) and spread over ticks.
//
// It reaches physics only through the ray callback PlaySession sets (setRaycast), so a
// different "brain" (a learned one, say) can replace any part of it without touching
// physics or navigation.

#include <AI/AICombat.h>
#include <AI/AIComponents.h>
#include <AI/AITactics.h>
#include <AI/BehaviorTree.h>

#include <Engine/Subsystem.h>
#include <Engine/World.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class NavigationWorld;

// The project's AI settings (.swproject keys, docs/Projects.md).
struct AISettings {
    bool enabled = true;   // ai_enabled; player --no-ai turns it off for a run
    int raysPerTick = 64;   // ai_rays_per_tick, 0..4096: sight rays the whole world casts in a tick
    int queriesPerTick = 4;   // ai_queries_per_tick, 0..256: cover and position searches in a tick (AI3)
    int attackTokens = 2;   // ai_attack_tokens, 0..64: agents that may shoot at one target at once (AI4)
    std::vector<AIDifficulty> difficulties;   // the project's Config/AI.swai
    std::string difficulty;   // the one in force ("" none: every multiplier 1)
    uint32_t seed = 0;   // the session's seed for agents' random choices
};
// What the next Play session uses. The player and the editor set it from the project.
AISettings& aiDefaults();

enum class AIEventKind : int {
    Noticed,   // the agent's state rose out of Unaware
    Alerted,   // ...to Alerted
    LostSight,   // its target stopped being visible
    Forgot,   // a memory was dropped
    HeardNoise,   // a reported noise reached it
    Custom,   // a behaviour tree's emit (AI2): name says which
};
const char* aiEventKindName(AIEventKind kind);
const char* aiAwarenessName(AIAwareness state);

// What a bot (AIBot) wants this tick, worked out by AIWorld after its brain ran: the game
// turns it into the same input command a person's controller makes (aiBotCommand in
// GameFramework/AIController.h), so one movement and one weapon code path serve both.
struct AIBotIntent {
    glm::vec3 move{0.0f};   // where to walk: across the floor, length 0 (stand) or 1
    float yaw = 0, pitch = 0;   // radians, where to look: AIAim's when it has one, else where it walks
    bool fire = false;   // AIFire.wants_fire
    bool sprint = false;   // the path ahead is longer than AIBot.sprint_distance
    float pathLength = 0;   // metres of path ahead, 0 standing
};

struct AIEvent {
    Entity agent;
    AIEventKind kind = AIEventKind::Noticed;
    Entity subject;   // what it noticed, lost or heard (may be none for an unseen noise)
    glm::vec3 position{0.0f};
    std::string name;   // Custom only
};

class AIWorld final : public Subsystem {
public:
    AIWorld(World& world, NavigationWorld* navigation = nullptr, AISettings settings = aiDefaults());
    ~AIWorld() override;
    AIWorld(const AIWorld&) = delete;
    AIWorld& operator=(const AIWorld&) = delete;

    // How sight rays reach the physics world: the first thing hit from origin along a
    // unit direction within distance, not counting `ignore`. Without one nothing blocks.
    using Raycast = AIRaycast;
    void setRaycast(Raycast raycast);

    // One fixed tick: noises, sight, memory. tick: the session's fixed tick count.
    void fixedTick(double dt, uint64_t tick);

    // A noise at `position` that carries `radius` metres for an agent with hearing_range 20.
    // Agents of another team than `team` that hear it remember it (awareness at least 0.5)
    // without line of sight. Processed on the next tick, in the order reported.
    void reportNoise(const glm::vec3& position, float radius, Entity source, int team);

    // What happened during the last fixedTick, in agent order.
    std::span<const AIEvent> events() const;

    // Whether agent sees `other` as of the last tick (its last sight ray to it got through).
    bool sees(Entity agent, Entity other) const;

    // An agent's deterministic random state: (state >> 16) after one step, 0..65535. The
    // seed is the entity index plus AISettings::seed.
    uint32_t random(Entity agent);

    // ---- Brains (AI2): behaviour trees, or registered brains (AIBrain.h) ----

    // Where AIBrain.tree paths are read from (PlaySession sets the project's Content).
    void setContentRoot(std::filesystem::path root);
    // A tree given as text, in place of the file at `path` (tests and tools).
    void addTreeSource(std::string path, std::string text);
    // Reads every tree again; agents restart from the root. Trees are also re-read when
    // their file changes (checked every 0.5 s of play).
    void reloadTrees();
    // Problems loading the trees used so far.
    std::vector<Diagnostic> treeProblems() const;

    // What an agent's brain is doing, for the AI panel and --ai-report.
    struct BrainView {
        std::shared_ptr<const AITree> tree;   // null for a registered brain or a tree that didn't load
        std::vector<uint8_t> status;   // per node: AIStatus, or 3 when not reached last tick
        std::vector<AIValue> values;
        std::string brain;   // "tree" or the registered brain's name
        std::string running;   // the Running path ("root > fight > shoot > fire"), or what the brain says
        std::string problem;   // why it does nothing, when it doesn't
    };
    bool brainView(Entity agent, BrainView& out) const;

    // An agent's named values: its tree's `value` lines, or what a registered brain answers to
    // (AICustomBrain::value). They work before the agent's first tick, and while its brain
    // is off (then the values wait in AIBrain.values, which can't hold an entity).
    // brainValue: false when there's no value of that name; out.set says whether it was
    // given one. setBrainValue: false when there's none of that name and type; Int and
    // Float take either (Int rounds). An unset value given clears it.
    bool brainValue(Entity agent, std::string_view name, AIValue& out) const;
    bool setBrainValue(Entity agent, std::string_view name, const AIValue& value);

    // A behaviour tree's emit: an AIEvent of kind Custom with that name.
    void emit(Entity agent, std::string name);
    NavigationWorld* navigation() const;
    uint64_t tick() const;   // fixed ticks so far

    // ---- Cover and positions (AI3, AITactics.h) ----

    // Every cover point an agent may use: the baked ones (the .swcover of this mesh, or
    // setCover's) and each enabled CoverPoint entity, in world space.
    std::vector<AICover> coverPoints() const;
    // Replaces the baked cover points (tests and tools; Play reads the scene's .swcover).
    void setCover(std::vector<AICover> points);
    // The best cover within radius of agent from threat (a position), claimed for agent
    // until it claims another, dies, or stays 3 m from it for 5 s. Looks at the 12 nearest
    // unclaimed points: the threat must be beyond the cover (dot(normal, to threat) <= -0.3)
    // and at least 4 m off; score = 1 - path length / (2 radius), + 0.3 when the cover
    // blocks a ray toward the threat's chest. Empty when nothing fits, or when
    // ai_queries_per_tick searches already ran this tick (see queryBudgetLeft).
    std::optional<glm::vec3> findCover(Entity agent, const glm::vec3& threat, float radius = 15.0f);
    // The best scoring reachable point of the query; empty when none, or out of budget.
    std::optional<glm::vec3> findPosition(const AIPositionQuery& query);
    // Whether another cover or position search may run this tick.
    bool queryBudgetLeft() const;
    // The cover point the agent holds, if it holds one.
    std::optional<glm::vec3> claimedCover(Entity agent) const;
    void releaseCover(Entity agent);

    // ---- Combat (AI4, AICombat.h) ----

    // Picks a difficulty from AISettings::difficulties, from the next tick. False when
    // there's none of that name ("" turns difficulty off).
    bool setDifficulty(std::string_view name);
    const std::string& difficulty() const;
    // The multipliers in force (all 1 with no difficulty).
    const AIDifficulty& difficultyValues() const;
    // Attack tokens: at most ai_attack_tokens (or the difficulty's tokens) agents hold one
    // for the same target. Given to whoever asks first; an agent holding one keeps it.
    bool requestAttackToken(Entity agent, Entity target);
    // Gives it back after a 0.5 s cool-off.
    void releaseAttackToken(Entity agent);
    bool holdsAttackToken(Entity agent) const;
    int attackTokensTaken(Entity target) const;   // held or cooling off
    // Seconds the agent's target has been in its sight without a break (AIAim agents).
    float aimSeenSeconds(Entity agent) const;
    // The current spread cone of an AIAim agent, in degrees (radius).
    float aimSpread(Entity agent) const;
    // The agent's squad role: "assault", "flank", "cover", or "" when it has none.
    std::string_view role(Entity agent) const;

    // ---- Bots (AI5, docs/AI.md#bots) ----

    // What a bot wants this tick (see AIBotIntent). False for an entity without an enabled
    // AIBot, or before its first tick.
    bool botIntent(Entity agent, AIBotIntent& out) const;
    // The corners a bot still walks to, nearest first (the AI view draws them).
    bool botPath(Entity agent, std::vector<glm::vec3>& points) const;

    const AISettings& settings() const;
    void setSettings(const AISettings& settings);   // from the next tick

    struct Stats {
        int agents = 0;   // with AISenses, last tick
        int rays = 0;   // cast last tick
        int raysBudget = 0;
        uint64_t raysTotal = 0;
        int noises = 0;   // processed last tick
        int queries = 0;   // cover and position searches last tick
        int queriesBudget = 0;
        double lastTickMs = 0;
        double averageTickMs = 0;   // over the last 120 ticks
        uint64_t ticks = 0;
    };
    const Stats& stats() const;
    // Rays an agent cast last tick.
    int raysUsed(Entity agent) const;

    // The world was replaced (a save was loaded): what agents remember besides AIMemory's
    // target is gone; each agent picks up from AIMemory. Trees restart from the root, with
    // their values from AIBrain.values.
    void afterLoad();

    struct State;

private:
    std::unique_ptr<State> m;
};

}   // namespace shockwave
