#pragma once

// Behaviour trees in text (AI2, docs/AI.md#behaviour-trees). A tree is a .swbt file in
// Content; an agent runs one through its AIBrain component, every fixed tick, from the
// root. Leaves are conditions and actions: the built-in ones (alerted, move_to, wait...)
// and any a game registers with registerAIAction / registerAICondition.
//
//     swbt 1
//     value shots int 0
//     root selector
//       sequence "fight"
//         condition alerted
//         action face_target
//       action patrol
//
// The parsed tree is a flat array in depth-first order; running it is a loop with a small
// explicit stack, without recursion or a virtual call per node.

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class AIWorld;

enum class AIStatus : uint8_t { Success, Failure, Running };

// What an action's or condition's argument may be.
enum class AIArgumentKind : uint8_t {
    Number,   // a number, or an int/float/bool value
    Text,   // a quoted string or a bare word
    Position,   // a vec3 or entity value, or target, last_known, self
    Value,   // the name of one of the tree's values (written to)
    Any,   // any of the above (set's second argument)
};
const char* aiArgumentKindName(AIArgumentKind kind);

enum class AIValueType : uint8_t { Int, Float, Bool, Vec3, Entity };
const char* aiValueTypeName(AIValueType type);

// One per-agent variable of a tree (a `value` line).
struct AIValue {
    AIValueType type = AIValueType::Float;
    glm::vec3 vector{0.0f};   // Vec3
    double number = 0;   // Int, Float, Bool
    Entity entity;   // Entity
    bool set = false;   // has been given a value (value_set): a default, `set` or `store`
};

// An argument as written.
struct AIArgument {
    enum class Builtin : uint8_t { None, Target, LastKnown, Self };
    AIArgumentKind kind = AIArgumentKind::Text;   // what was written: Number, Text or Value
    double number = 0;
    std::string text;   // Text; the value's name for Value
    int value = -1;   // index into the tree's values when it names one
    Builtin builtin = Builtin::None;
};

// What an action or condition is given each time it runs.
struct AIActionCall {
    World& world;
    Entity agent;
    AIWorld& ai;
    double dt;
    std::span<const AIArgument> args;
    uint32_t& state;   // one word the node keeps while Running; 0 when it starts
    bool aborting = false;   // true for the one call made when a Running node is cut off
    std::span<AIValue> values;   // the agent's values
    int store = -1;   // the value named by a trailing `store <value>`, or -1

    // Arguments, resolved for this agent. A number argument naming a value reads it; a
    // position argument is the value, or where the target / last known position / the
    // agent itself is. Empty when it can't be resolved (no target, say).
    double number(size_t i) const;
    std::string_view text(size_t i) const;
    std::optional<glm::vec3> position(size_t i) const;
    AIValue* value(size_t i) const;   // the value an argument names, or null
    // Writes the `store` value, when there is one (Vec3 or Entity values).
    void storePosition(const glm::vec3& p) const;
};

using AIActionFn = AIStatus (*)(AIActionCall&);
using AIConditionFn = bool (*)(AIActionCall&);

// Registers an action or condition, replacing one with the same name. The token
// unregisters it: a hot-reloaded game module registers again before the old copy goes,
// so the old copy's unregister does nothing.
uint64_t registerAIAction(std::string name, std::vector<AIArgumentKind> args, AIActionFn fn);
uint64_t registerAICondition(std::string name, std::vector<AIArgumentKind> args, AIConditionFn fn);
void unregisterAIAction(std::string_view name, uint64_t token);
void unregisterAICondition(std::string_view name, uint64_t token);
// Changes whenever actions or conditions are registered or removed.
uint64_t aiRegistryVersion();

struct AILeafInfo {
    std::string name;
    std::vector<AIArgumentKind> args;
    bool condition = false;
    bool builtin = false;
};
// Every action and condition, sorted by name (conditions first).
std::vector<AILeafInfo> aiLeaves();

// A tree as parsed.
enum class AINodeKind : uint8_t { Selector, Sequence, Parallel, Invert, Cooldown, Repeat, Timeout, Condition, Action };
const char* aiNodeKindName(AINodeKind kind);

struct AINode {
    AINodeKind kind = AINodeKind::Action;
    std::string label;   // composites' optional label; leaves' name
    bool negate = false;   // condition not ...
    double param = 0;   // cooldown/timeout seconds; repeat count (0: for ever)
    std::vector<AIArgument> args;
    int store = -1;   // action ... store <value>
    int line = 0;
    int depth = 0;
    int parent = -1;
    int next = -1;   // next sibling, or -1
    int children = 0;
    // Resolved against the registry when the tree is prepared:
    AIActionFn action = nullptr;
    AIConditionFn condition = nullptr;
};

struct AIValueDecl {
    std::string name;
    AIValue initial;
    int line = 0;
};

struct AITree {
    std::string path;
    std::vector<AIValueDecl> values;
    std::vector<AINode> nodes;   // depth-first; nodes[0] is the root
    uint64_t registryVersion = 0;   // when the leaves were resolved
};

inline constexpr size_t kAITreeMaxNodes = 512;
inline constexpr int kAITreeMaxDepth = 32;
inline constexpr size_t kAITreeMaxValues = 32;

// Parses a .swbt. Problems are AITree... diagnostics with line numbers; false when the text
// isn't a tree at all. Leaves are then checked against the registry (resolveAITree).
bool parseAITree(std::string_view text, const std::string& path, AITree& tree, std::vector<Diagnostic>& problems);
// Looks up every leaf: unknown names and wrong arguments are problems. Returns false then.
bool resolveAITree(AITree& tree, std::vector<Diagnostic>& problems);
// Reads, parses and resolves a file.
bool loadAITree(
    const std::filesystem::path& file, const std::string& path, AITree& tree, std::vector<Diagnostic>& problems);
// The tree as indented lines, the way player --ai-tree prints it.
std::string describeAITree(const AITree& tree);
// One node's line as written ("action move_to cover", "sequence \"fight\"").
std::string describeAINode(const AITree& tree, const AINode& node);
// Whether the tree (or what it uses) needs a NavAgent: move_to, patrol, stop.
bool aiTreeNeedsNavAgent(const AITree& tree);

namespace detail {
// One per SW_AI_ACTION / SW_AI_CONDITION: registers when a game module loads,
// unregisters when it unloads.
struct AutoAIAction {
    std::string name;
    uint64_t token = 0;
    AutoAIAction(std::string n, std::vector<AIArgumentKind> args, AIActionFn fn)
        : name(n), token(registerAIAction(std::move(n), std::move(args), fn)) {}
    ~AutoAIAction() { unregisterAIAction(name, token); }
    AutoAIAction(const AutoAIAction&) = delete;
    AutoAIAction& operator=(const AutoAIAction&) = delete;
};
struct AutoAICondition {
    std::string name;
    uint64_t token = 0;
    AutoAICondition(std::string n, std::vector<AIArgumentKind> args, AIConditionFn fn)
        : name(n), token(registerAICondition(std::move(n), std::move(args), fn)) {}
    ~AutoAICondition() { unregisterAICondition(name, token); }
    AutoAICondition(const AutoAICondition&) = delete;
    AutoAICondition& operator=(const AutoAICondition&) = delete;
};
}   // namespace detail

}   // namespace shockwave
