#pragma once

// Animation graphs: a .swanim text file of parameters, states and transitions. Game code
// sets the parameters (speed, grounded, jump...) through game.animation() and the graph
// picks and blends the clips. An entity plays one with the AnimationGraph component next
// to its ModelRenderer. Format and rules: docs/Animation.md, "Animation graphs".
//
//     swanim 1
//     model models/Fox.glb
//     param speed float 0
//     state Idle clip "Survey" loop
//     state Move blend speed
//       point 0 "Survey"
//       point 1.6 "Walk"
//     start Idle
//     transition Idle Move when speed > 0.1 blend 0.2

#include <Animation/Animation.h>
#include <Projects/Diagnostic.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace shockwave {

struct ModelData;

// Plays a .swanim graph on this entity's model instead of the Animator's single clip.
struct AnimationGraph {
    std::string graph;   // Content path of a .swanim; empty: the Animator plays as before
    bool enabled = true;   // off: the Animator plays as before
    // With a root_motion line in the graph: the game tick moves the entity by the root's
    // movement (its CharacterController's desired velocity, or else its Transform).
    bool applyRootMotion = false;
};

enum class GraphParamType { Float, Bool, Trigger };

struct GraphParam {
    std::string name;
    GraphParamType type = GraphParamType::Float;
    float defaultFloat = 0;
    bool defaultBool = false;
    int line = 0;
};

enum class GraphOp { True, False, Greater, Less, GreaterEqual, LessEqual };

struct GraphCondition {
    int param = -1;   // index into AnimationGraphData::params
    GraphOp op = GraphOp::True;
    float value = 0;   // for the comparisons
};

struct GraphBlendPoint {
    float value = 0;
    std::string clip;
};

struct GraphState {
    std::string name;
    std::string clip;   // a clip state's clip; empty for a blend state
    bool loop = true;
    float speed = 1;
    int blendParam = -1;   // a blend state's float parameter; -1 for a clip state
    std::vector<GraphBlendPoint> points;   // two to eight, values strictly increasing
    // In an additive layer: the clip whose first frame its clips are differences from.
    // Empty: each clip's own first frame.
    std::string reference;
    int line = 0;
};

struct GraphTransition {
    int from = -1;   // a state index, or -1 for "any"
    int to = -1;
    bool atEnd = false;   // fires when a "once" clip reaches its end, instead of conditions
    std::vector<GraphCondition> conditions;   // all must hold (at most four)
    float blend = 0;   // seconds
    int line = 0;
};

inline constexpr size_t kMaxGraphParams = 32;
inline constexpr size_t kMaxGraphStates = 64;
inline constexpr size_t kMaxGraphTransitions = 256;
inline constexpr size_t kMaxGraphConditions = 4;
inline constexpr size_t kMaxGraphLayers = 4;   // besides the base layer
inline constexpr size_t kMaxGraphEvents = 256;

// A set of joints with weights, for a layer that moves only part of the body (AN2).
struct GraphMaskEntry {
    std::string joint;
    float weight = 1;
    bool descendants = true;   // "from": the joint and everything below it; "also": the joint alone
    int line = 0;
};
struct GraphMask {
    std::string name;
    std::vector<GraphMaskEntry> entries;
    int line = 0;
};

// A layer on top of the base: its own states and transitions, blended over the base
// (override) or added to it (additive), through an optional mask.
struct GraphLayer {
    std::string name;
    int mask = -1;   // index into masks; -1: the whole body
    bool additive = false;
    int weightParam = -1;   // a float parameter giving the weight; -1: `weight` below
    float weight = 1;
    std::vector<GraphState> states;
    int start = -1;
    std::vector<GraphTransition> transitions;
    int line = 0;
};

struct AnimationGraphData {
    std::string model;   // the model it was written for; checked against the ModelRenderer's
    int modelLine = 0;
    std::vector<GraphParam> params;
    std::vector<GraphState> states;
    int start = -1;
    std::vector<GraphTransition> transitions;
    std::vector<GraphMask> masks;
    std::vector<GraphLayer> layers;   // over the base layer, in file order
    std::vector<AnimationEvent> events;   // in file order
    std::string rootMotion;   // the joint whose movement drives the entity; empty: none
    int rootMotionLine = 0;

    int param(std::string_view name) const;
    int state(std::string_view name) const;   // a base layer state
    int mask(std::string_view name) const;
};

// Reads a .swanim. False with error set (code "AnimationGraphSyntax", the line, the word)
// on anything it doesn't understand. `shown` is the name used in messages.
bool parseAnimationGraph(const std::string& text, const std::string& shown, AnimationGraphData& out, Diagnostic& error);
bool readAnimationGraph(
    const std::filesystem::path& path, const std::string& shown, AnimationGraphData& out, Diagnostic& error);
// What doesn't fit the model: clips it doesn't have (listing the ones it has), states no
// transition reaches and "once" states with no way out (warnings).
std::vector<AnimationProblem> validateAnimationGraph(const AnimationGraphData& graph, const ModelData& model);

// A mask's weight for each model node (= skeleton joint), in node order: lines apply in file
// order, a "from" line to its joint and everything below it, an "also" line to its joint
// alone, a later line replacing an earlier one's weight. Joints the model lacks are skipped.
std::vector<float> maskWeights(const GraphMask& mask, const ModelData& model);

// The graph at path, read once and shared, read again when the file changes (checked at
// most every half second). Null with error set when it's missing or doesn't parse.
// Thread-safe.
std::shared_ptr<const AnimationGraphData> loadAnimationGraph(const std::filesystem::path& path, std::string* error);

// What's wrong with the AnimationGraph on e: no ModelRenderer, a missing or broken file, a
// model other than the one the file names, and validateAnimationGraph's findings.
std::vector<AnimationProblem> validateAnimationGraphComponent(const World& world, Entity e, const Assets& assets);

}   // namespace shockwave
