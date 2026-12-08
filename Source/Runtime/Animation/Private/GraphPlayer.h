#pragma once

// Plays an AnimationGraphData on one entity: its parameter values and, per layer, the
// current state and the pose it is fading out of. AnimationWorld owns one per entity with
// an AnimationGraph. Parameters are written on the main thread between updates;
// evaluateGraph runs on a job worker and touches nothing but the instance.

#include "Rig.h"

#include <Animation/AnimationGraph.h>

#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/base/containers/vector.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>

#include <glm/vec3.hpp>

#include <array>
#include <memory>
#include <vector>

namespace shockwave::animation {

// One layer's player: the base layer (layer 0) or one of the graph's layers.
struct LayerInstance {
    const std::vector<GraphState>* states = nullptr;
    const std::vector<GraphTransition>* transitions = nullptr;
    int start = 0;
    bool additive = false;
    int weightParam = -1;
    float weight = 1;
    // Per state, the clips it samples: one for a clip state, one per point for a blend.
    // Additive layers sample the additive versions (difference from the reference pose).
    std::vector<std::vector<const ozz::animation::Animation*>> clips;
    std::vector<std::vector<float>> durations;
    std::vector<std::shared_ptr<const ozz::animation::Animation>> keep;   // holds the additive clips
    ozz::vector<ozz::math::SimdFloat4> jointWeights;   // the mask, per SoA joint; empty: whole body
    // Per state and clip, the graph's events on that clip (indices, by time). Empty without events.
    std::vector<std::vector<std::vector<int>>> events;

    int state = 0;
    float stateTime = 0;   // seconds in the current state
    float phase = 0;   // 0..1 through a blend state's clips, so the feet stay in step
    float fade = 1, fadeDuration = 0;   // cross-fade from `outgoing`, 0..1
    bool fired = false;   // a transition fired in the last evaluation
    bool skipped = false;   // weight 0 last evaluation: nothing sampled, `pose` is stale
    uint32_t sampled = 0;   // clips sampled in the last evaluation

    ozz::vector<ozz::math::SoaTransform> outgoing, current, a, b, blended;
    std::array<std::unique_ptr<ozz::animation::SamplingJob::Context>, 2> contexts;
};

// The root_motion joint's local translation and yaw (radians about +Y) at one moment.
struct RootKey {
    glm::vec3 t{0.0f};
    float yaw = 0;
};

struct GraphInstance {
    std::shared_ptr<const AnimationGraphData> graph;
    std::shared_ptr<const Rig> rig;
    std::shared_ptr<const ModelAsset> model;
    std::vector<float> values;   // per parameter: the float, or 0/1 for bools and triggers
    std::vector<LayerInstance> layers;   // 0: the base layer; then the graph's layers in order
    // Per layer, a weight the editor's slider set in place of the file's (negative: none).
    std::vector<float> weightOverride;
    uint32_t sampled = 0;   // clips sampled in the last evaluation, all layers
    std::vector<int> fired;   // events crossed in the last evaluation, in order (indices)

    // Root motion (a root_motion line), from the base layer. -1: none.
    int rootJoint = -1;
    // The root's keys in each base clip (null: the clip doesn't move it), read straight from
    // the model: ozz stores translations at 16 bits, too coarse to add up metres exactly.
    std::vector<std::vector<const ModelChannel*>> rootChannels;
    RootKey rootRest;   // the root's local translation and yaw in the model's rest pose
    std::vector<std::vector<RootKey>> rootStart, rootEnd, rootLast;   // per base state and clip
    std::vector<std::vector<uint8_t>> rootValid;   // rootLast holds last evaluation's value
    RootKey rootFirst;   // where the pose keeps the root: the current clips' first frame
    RootKey rootDelta;   // the root's movement in the last evaluation (root's parent space)
    ozz::vector<ozz::math::SoaTransform> mixed, scratch;
    ozz::vector<ozz::math::SimdFloat4> below, above;   // per-joint weights of a masked blend
};

// Makes instance play graph on rig's model, from each layer's start state with every
// parameter at its default. Allocates everything evaluation needs, including additive clips.
void bindGraph(
    GraphInstance& instance, std::shared_ptr<const AnimationGraphData> graph, std::shared_ptr<const Rig> rig,
    std::shared_ptr<const ModelAsset> model);
// Moves the graph on by dt seconds and writes the local pose (SoA, one per skeleton SoA
// joint) to out. dt 0 shows each layer's start state at time 0: the editor's still view.
// Also lists the events crossed (fired) and, with root motion, the root's movement
// (rootDelta), which it takes out of the pose so the mesh stays over the entity.
void evaluateGraph(GraphInstance& instance, float dt, ozz::vector<ozz::math::SoaTransform>& out);
// A layer's weight now: 1 for the base; the editor's override, the parameter or the number.
float layerWeight(const GraphInstance& instance, size_t layer);
// Whether a transition out of the layer's current state would fire now (conditions, or at_end).
bool graphConditionHolds(const GraphInstance& instance, const LayerInstance& layer, const GraphTransition& transition);

}   // namespace shockwave::animation
