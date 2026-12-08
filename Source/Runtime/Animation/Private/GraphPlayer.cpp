// Evaluating an animation graph: transitions, advancing, sampling clip and 1D blend
// states, and the cross-fade from a frozen pose. See GraphPlayer.h and docs/Animation.md.
#include "GraphPlayer.h"

#include <Assets/Model.h>

#include <ozz/animation/runtime/blending_job.h>
#include <ozz/base/span.h>

#include <algorithm>
#include <cmath>

namespace shockwave::animation {
namespace {

using ozz::animation::SamplingJob;

void restPose(const Rig& rig, ozz::vector<ozz::math::SoaTransform>& out) {
    const auto rest = rig.skeleton->joint_rest_poses();
    out.assign(rest.begin(), rest.end());
}

void sampleClip(
    const Rig& rig, int clipIndex, float time, float duration, SamplingJob::Context& context,
    ozz::vector<ozz::math::SoaTransform>& out) {
    const auto* clip =
        clipIndex >= 0 && size_t(clipIndex) < rig.clips.size() ? rig.clips[size_t(clipIndex)].get() : nullptr;
    if (!clip) return restPose(rig, out);
    if (context.max_tracks() < clip->num_tracks()) context.Resize(clip->num_tracks());
    SamplingJob job;
    job.animation = clip;
    job.context = &context;
    job.ratio = std::clamp(time / std::max(duration, 1e-3f), 0.0f, 1.0f);
    job.output = ozz::make_span(out);
    if (!job.Run()) restPose(rig, out);
}

bool blendTwo(
    const Rig& rig, const ozz::vector<ozz::math::SoaTransform>& first, float firstWeight,
    const ozz::vector<ozz::math::SoaTransform>& second, float secondWeight, ozz::vector<ozz::math::SoaTransform>& out) {
    ozz::animation::BlendingJob::Layer layers[2];
    layers[0].transform = ozz::make_span(first);
    layers[0].weight = firstWeight;
    layers[1].transform = ozz::make_span(second);
    layers[1].weight = secondWeight;
    ozz::animation::BlendingJob job;
    job.layers = layers;
    job.rest_pose = rig.skeleton->joint_rest_poses();
    job.output = ozz::make_span(out);
    return job.Run();
}

// Where a blend state's parameter sits between its points: the two clips and B's weight.
void blendPoints(const GraphState& state, float value, size_t& a, size_t& b, float& w) {
    const auto& points = state.points;
    value = std::clamp(value, points.front().value, points.back().value);
    b = 1;
    while (b + 1 < points.size() && points[b].value < value) ++b;
    a = b - 1;
    const float span = points[b].value - points[a].value;
    w = span > 0 ? std::clamp((value - points[a].value) / span, 0.0f, 1.0f) : 0.0f;
}

bool atEnd(const GraphInstance& instance) {
    const GraphState& state = instance.graph->states[size_t(instance.state)];
    if (state.loop || state.blendParam >= 0) return false;
    const float duration = instance.durations[size_t(instance.state)][0];
    const float time = instance.stateTime * state.speed;
    return state.speed >= 0 ? time >= duration : time <= -duration;
}

void enter(GraphInstance& instance, int state, float blend) {
    instance.outgoing = instance.current;   // a frozen pose to fade out of
    instance.fadeDuration = blend;
    instance.fade = blend > 0 ? 0.0f : 1.0f;
    instance.state = state;
    instance.stateTime = 0;
    instance.phase = 0;
    instance.fired = true;
}

}   // namespace

bool graphConditionHolds(const GraphInstance& instance, const GraphTransition& transition) {
    if (transition.atEnd) return transition.from == instance.state && atEnd(instance);
    for (const GraphCondition& c : transition.conditions) {
        const float v = instance.values[size_t(c.param)];
        bool holds = false;
        switch (c.op) {
        case GraphOp::True: holds = v != 0; break;
        case GraphOp::False: holds = v == 0; break;
        case GraphOp::Greater: holds = v > c.value; break;
        case GraphOp::Less: holds = v < c.value; break;
        case GraphOp::GreaterEqual: holds = v >= c.value; break;
        case GraphOp::LessEqual: holds = v <= c.value; break;
        }
        if (!holds) return false;
    }
    return true;
}

void bindGraph(
    GraphInstance& instance, std::shared_ptr<const AnimationGraphData> graph, std::shared_ptr<const Rig> rig,
    std::shared_ptr<const ModelAsset> model) {
    instance = GraphInstance{};
    instance.graph = std::move(graph);
    instance.rig = std::move(rig);
    instance.model = std::move(model);
    const AnimationGraphData& g = *instance.graph;
    const ModelData& data = instance.model->data;
    auto index = [&](const std::string& name) {
        for (size_t i = 0; i < data.animations.size(); ++i)
            if (data.animations[i].name == name) return int(i);
        return -1;
    };
    for (const GraphState& state : g.states) {
        std::vector<int> clips;
        std::vector<float> durations;
        auto add = [&](const std::string& name) {
            const int i = index(name);
            clips.push_back(i);
            durations.push_back(i >= 0 ? std::max(data.animations[size_t(i)].duration, 1e-3f) : 1.0f);
        };
        if (state.blendParam < 0)
            add(state.clip);
        else
            for (const auto& point : state.points) add(point.clip);
        instance.clips.push_back(std::move(clips));
        instance.durations.push_back(std::move(durations));
    }
    for (const GraphParam& param : g.params)
        instance.values.push_back(
            param.type == GraphParamType::Float
                ? param.defaultFloat
                : (param.type == GraphParamType::Bool && param.defaultBool ? 1.0f : 0.0f));
    instance.state = std::max(g.start, 0);
    const size_t soa = size_t(instance.rig->skeleton->num_soa_joints());
    for (auto* buffer : {&instance.outgoing, &instance.current, &instance.a, &instance.b, &instance.blended})
        buffer->resize(soa);
    restPose(*instance.rig, instance.current);
    for (auto& context : instance.contexts) context = std::make_unique<SamplingJob::Context>();
}

void evaluateGraph(GraphInstance& instance, float dt, ozz::vector<ozz::math::SoaTransform>& out) {
    const AnimationGraphData& g = *instance.graph;
    const Rig& rig = *instance.rig;
    instance.fired = false;
    instance.sampled = 0;
    const bool still = dt == 0.0f;
    if (still) {   // the editor's view: the start state at time 0
        instance.state = std::max(g.start, 0);
        instance.stateTime = 0;
        instance.phase = 0;
        instance.fade = 1;
    } else {
        // 1. Transitions: "any" first, then the current state's own, each in file order.
        const GraphTransition* chosen = nullptr;
        for (int pass = 0; pass < 2 && !chosen; ++pass)
            for (const GraphTransition& t : g.transitions) {
                if ((pass == 0) != (t.from < 0)) continue;
                if (pass == 1 && t.from != instance.state) continue;
                if (t.to == instance.state) continue;
                if (graphConditionHolds(instance, t)) {
                    chosen = &t;
                    break;
                }
            }
        if (chosen) enter(instance, chosen->to, chosen->blend);
        for (size_t i = 0; i < g.params.size(); ++i)   // triggers last one evaluation
            if (g.params[i].type == GraphParamType::Trigger) instance.values[i] = 0;
        // 2. Advance.
        instance.stateTime += dt;
    }

    // 3. Sample the current state.
    const GraphState& state = g.states[size_t(instance.state)];
    const auto& clips = instance.clips[size_t(instance.state)];
    const auto& durations = instance.durations[size_t(instance.state)];
    ozz::vector<ozz::math::SoaTransform>& pose = instance.current;
    if (state.blendParam < 0) {
        float time = instance.stateTime * state.speed;
        if (state.loop) {
            time = std::fmod(time, durations[0]);
            if (time < 0) time += durations[0];
        } else {
            time = std::clamp(time, 0.0f, durations[0]);
        }
        sampleClip(rig, clips[0], time, durations[0], *instance.contexts[0], pose);
        instance.sampled = 1;
    } else {
        size_t a = 0, b = 1;
        float w = 0;
        blendPoints(state, instance.values[size_t(state.blendParam)], a, b, w);
        if (!still) {
            const float cycle = durations[a] + (durations[b] - durations[a]) * w;
            instance.phase = std::fmod(instance.phase + dt / std::max(cycle, 1e-3f), 1.0f);
            if (instance.phase < 0) instance.phase += 1.0f;
        }
        if (w <= 0.0f || w >= 1.0f) {
            const size_t only = w >= 1.0f ? b : a;
            sampleClip(
                rig, clips[only], instance.phase * durations[only], durations[only], *instance.contexts[0], pose);
            instance.sampled = 1;
        } else {
            sampleClip(rig, clips[a], instance.phase * durations[a], durations[a], *instance.contexts[0], instance.a);
            sampleClip(rig, clips[b], instance.phase * durations[b], durations[b], *instance.contexts[1], instance.b);
            instance.sampled = 2;
            if (!blendTwo(rig, instance.a, 1.0f - w, instance.b, w, pose)) pose = instance.a;
        }
    }

    // 5. Cross-fade from the frozen outgoing pose.
    if (!still && instance.fade < 1.0f) {
        instance.fade = std::min(1.0f, instance.fade + dt / std::max(instance.fadeDuration, 1e-4f));
        if (instance.fade < 1.0f &&
            blendTwo(rig, instance.outgoing, 1.0f - instance.fade, pose, instance.fade, instance.blended)) {
            out = instance.blended;
            instance.current = instance.blended;   // what a transition now would fade out of
            return;
        }
    }
    out = pose;
}

}   // namespace shockwave::animation
