#pragma once

// Your own AI in place of the behaviour tree (docs/AI.md#plug-in-your-own-ai).
//
// A brain is what decides for an agent each fixed tick. The built-in one runs the agent's
// behaviour tree (AIBrain.tree). Any other is registered by name, by a game module or a
// library, and picked by an agent's AIBrain.brain:
//
//     class Policy final : public AICustomBrain {
//         void tick(AIBrainContext& c) override {
//             const AIMemory* seen = c.world.get<AIMemory>(c.agent);   // perception, if wanted
//             ... decide ...
//             c.ai.navigation()->setDestination(c.agent, where);   // or write any component
//         }
//     };
//     SW_AI_BRAIN("my_policy", [](World&, Entity) -> std::unique_ptr<AICustomBrain> {
//         return std::make_unique<Policy>();
//     });
//
// A brain gets the same inputs a tree does (AIMemory from perception, game.ai() queries)
// and writes the same outputs (NavAgent goals, components the game reads; from AI5 an
// input command). It runs on the fixed tick, in ascending entity order, only where the game
// has authority, and should be deterministic: use AIWorld::random(agent) for chance.

#include <AI/BehaviorTree.h>

#include <Engine/World.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class AIWorld;

struct AIBrainContext {
    World& world;
    Entity agent;
    AIWorld& ai;
    double dt;
    uint64_t tick;   // AIWorld's fixed tick count
};

class AICustomBrain {
public:
    virtual ~AICustomBrain() = default;
    // Once per fixed tick while the agent's AIBrain is enabled and names this brain.
    virtual void tick(AIBrainContext& context) = 0;
    // When the agent stops using it (disabled, another brain picked, removed, a load): undo
    // anything that would carry on by itself, such as a navigation goal.
    virtual void stop(AIBrainContext&) {}
    // Named values other code reads and writes (AIWorld::brainValue and setBrainValue, the AI.Set
    // and AI.Get circuit nodes): what a tree's `value` lines are. False: no value of that
    // name and type. May be called before the first tick.
    virtual bool value(std::string_view name, AIValue& out) const {
        (void)name;
        (void)out;
        return false;
    }
    virtual bool setValue(std::string_view name, const AIValue& value) {
        (void)name;
        (void)value;
        return false;
    }
    // One line for the AI panel and player --ai-report: what it's doing now.
    virtual std::string describe() const { return {}; }
};

// Makes the brain one agent uses. Called the first tick the agent picks it.
using AIBrainFactory = std::unique_ptr<AICustomBrain> (*)(World& world, Entity agent);

// Registers a brain, replacing one with the same name; agents using the old one get a new
// instance on their next tick (so a hot-reloaded module's code is never called after it
// goes). The token unregisters it. "tree" is the behaviour tree's own name and can't be used.
uint64_t registerAIBrain(std::string name, AIBrainFactory factory);
void unregisterAIBrain(std::string_view name, uint64_t token);
// The registered brains' names, sorted.
std::vector<std::string> aiBrainNames();
bool aiBrainRegistered(std::string_view name);

namespace detail {
struct AutoAIBrain {
    std::string name;
    uint64_t token = 0;
    AutoAIBrain(std::string n, AIBrainFactory factory) : name(n), token(registerAIBrain(std::move(n), factory)) {}
    ~AutoAIBrain() { unregisterAIBrain(name, token); }
    AutoAIBrain(const AutoAIBrain&) = delete;
    AutoAIBrain& operator=(const AutoAIBrain&) = delete;
};
}   // namespace detail

}   // namespace shockwave

#define SW_AI_CONCAT_INNER(a, b) a##b
#define SW_AI_CONCAT(a, b) SW_AI_CONCAT_INNER(a, b)
// Registers a brain while the module that holds this line is loaded.
#define SW_AI_BRAIN(name, factory)                                                                                     \
    static const ::shockwave::detail::AutoAIBrain SW_AI_CONCAT(swAIBrain_, __LINE__)(name, factory)
// Registers a behaviour tree action or condition while the module is loaded; the argument
// kinds follow the function: SW_AI_ACTION("aim", aim, AIArgumentKind::Position).
#define SW_AI_ACTION(name, fn, ...)                                                                                    \
    static const ::shockwave::detail::AutoAIAction SW_AI_CONCAT(swAIAction_, __LINE__)(name, {__VA_ARGS__}, fn)
#define SW_AI_CONDITION(name, fn, ...)                                                                                 \
    static const ::shockwave::detail::AutoAICondition SW_AI_CONCAT(swAICondition_, __LINE__)(name, {__VA_ARGS__}, fn)
