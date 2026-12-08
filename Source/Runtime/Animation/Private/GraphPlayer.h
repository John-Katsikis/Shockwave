#pragma once

// Plays an AnimationGraphData on one entity: its parameter values, its current state and
// the pose it is fading out of. AnimationWorld owns one per entity with an AnimationGraph.
// Parameters are written on the main thread between updates; evaluateGraph runs on a job
// worker and touches nothing but the instance.

#include "Rig.h"

#include <Animation/AnimationGraph.h>

#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/base/containers/vector.h>
#include <ozz/base/maths/soa_transform.h>

#include <array>
#include <memory>
#include <vector>

namespace shockwave::animation {

struct GraphInstance {
    std::shared_ptr<const AnimationGraphData> graph;
    std::shared_ptr<const Rig> rig;
    std::shared_ptr<const ModelAsset> model;
    // Per state, the clips it samples (model clip indices, -1 when the model lacks one)
    // and their lengths in seconds: one for a clip state, one per point for a blend.
    std::vector<std::vector<int>> clips;
    std::vector<std::vector<float>> durations;

    std::vector<float> values;   // per parameter: the float, or 0/1 for bools and triggers
    int state = 0;
    float stateTime = 0;   // seconds in the current state
    float phase = 0;   // 0..1 through a blend state's clips, so the feet stay in step
    float fade = 1, fadeDuration = 0;   // cross-fade from `outgoing`, 0..1
    bool fired = false;   // a transition fired in the last evaluation
    uint32_t sampled = 0;   // clips sampled in the last evaluation

    ozz::vector<ozz::math::SoaTransform> outgoing, current, a, b, blended;
    std::array<std::unique_ptr<ozz::animation::SamplingJob::Context>, 2> contexts;
};

// Makes instance play graph on rig's model, from its start state with every parameter at
// its default. Allocates everything evaluation needs.
void bindGraph(
    GraphInstance& instance, std::shared_ptr<const AnimationGraphData> graph, std::shared_ptr<const Rig> rig,
    std::shared_ptr<const ModelAsset> model);
// Moves the graph on by dt seconds and writes the local pose (SoA, one per skeleton SoA
// joint) to out. dt 0 shows the start state at time 0: the editor's still view.
void evaluateGraph(GraphInstance& instance, float dt, ozz::vector<ozz::math::SoaTransform>& out);
// Whether a transition out of the current state would fire now (its conditions, or at_end).
bool graphConditionHolds(const GraphInstance& instance, const GraphTransition& transition);

}   // namespace shockwave::animation
