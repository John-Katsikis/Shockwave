// Evaluating an animation graph: per layer, transitions, advancing, sampling clip and 1D
// blend states and the cross-fade from a frozen pose; then the layers mixed over the base
// through their masks (override) or added to it (additive). See GraphPlayer.h and
// docs/Animation.md.
#include "GraphPlayer.h"

#include <Assets/Model.h>

#include <ozz/animation/runtime/blending_job.h>
#include <ozz/base/span.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave::animation {
namespace {

using ozz::animation::SamplingJob;
using Pose = ozz::vector<ozz::math::SoaTransform>;

// What a layer shows with nothing to sample: the rest pose, or for an additive layer no change.
void neutralPose(const Rig& rig, bool additive, Pose& out) {
    if (additive) {
        out.assign(size_t(rig.skeleton->num_soa_joints()), ozz::math::SoaTransform::identity());
        return;
    }
    const auto rest = rig.skeleton->joint_rest_poses();
    out.assign(rest.begin(), rest.end());
}

void sampleClip(
    const Rig& rig, bool additive, const ozz::animation::Animation* clip, float time, float duration,
    SamplingJob::Context& context, Pose& out) {
    if (!clip) return neutralPose(rig, additive, out);
    if (context.max_tracks() < clip->num_tracks()) context.Resize(clip->num_tracks());
    SamplingJob job;
    job.animation = clip;
    job.context = &context;
    job.ratio = std::clamp(time / std::max(duration, 1e-3f), 0.0f, 1.0f);
    job.output = ozz::make_span(out);
    if (!job.Run()) neutralPose(rig, additive, out);
}

bool blendTwo(const Rig& rig, const Pose& first, float firstWeight, const Pose& second, float secondWeight, Pose& out) {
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

// One joint's lanes of a SoA pose, read and written as plain floats.
struct JointLane {
    float t[3][4], q[4][4];
};
void loadLanes(const Pose& pose, int joint, JointLane& out) {
    const ozz::math::SoaTransform& soa = pose[size_t(joint / 4)];
    ozz::math::StorePtrU(soa.translation.x, out.t[0]);
    ozz::math::StorePtrU(soa.translation.y, out.t[1]);
    ozz::math::StorePtrU(soa.translation.z, out.t[2]);
    ozz::math::StorePtrU(soa.rotation.x, out.q[0]);
    ozz::math::StorePtrU(soa.rotation.y, out.q[1]);
    ozz::math::StorePtrU(soa.rotation.z, out.q[2]);
    ozz::math::StorePtrU(soa.rotation.w, out.q[3]);
}
void storeLanes(Pose& pose, int joint, const JointLane& in) {
    ozz::math::SoaTransform& soa = pose[size_t(joint / 4)];
    soa.translation.x = ozz::math::simd_float4::LoadPtrU(in.t[0]);
    soa.translation.y = ozz::math::simd_float4::LoadPtrU(in.t[1]);
    soa.translation.z = ozz::math::simd_float4::LoadPtrU(in.t[2]);
    soa.rotation.x = ozz::math::simd_float4::LoadPtrU(in.q[0]);
    soa.rotation.y = ozz::math::simd_float4::LoadPtrU(in.q[1]);
    soa.rotation.z = ozz::math::simd_float4::LoadPtrU(in.q[2]);
    soa.rotation.w = ozz::math::simd_float4::LoadPtrU(in.q[3]);
}

float yawOf(float qy, float qw) { return 2.0f * std::atan2(qy, qw); }

// a - b, as an angle in (-pi, pi].
float angleBetween(float a, float b) {
    constexpr float pi = 3.14159265358979f;
    float d = std::fmod(a - b, 2.0f * pi);
    if (d > pi) d -= 2.0f * pi;
    if (d <= -pi) d += 2.0f * pi;
    return d;
}

RootKey lerpRoot(const RootKey& a, const RootKey& b, float w) {
    return {a.t + (b.t - a.t) * w, a.yaw + angleBetween(b.yaw, a.yaw) * w};
}

// Keeps the root over the entity: its horizontal translation and yaw become `first`'s;
// its height and the rest of its rotation stay.
void stripRoot(Pose& pose, int joint, const RootKey& first) {
    JointLane lanes;
    loadLanes(pose, joint, lanes);
    const int l = joint % 4;
    lanes.t[0][l] = first.t.x;
    lanes.t[2][l] = first.t.z;
    glm::quat q(lanes.q[3][l], lanes.q[0][l], lanes.q[1][l], lanes.q[2][l]);
    const float yaw = yawOf(q.y, q.w);
    q = glm::normalize(glm::angleAxis(angleBetween(first.yaw, yaw), glm::vec3(0, 1, 0)) * q);
    lanes.q[0][l] = q.x;
    lanes.q[1][l] = q.y;
    lanes.q[2][l] = q.z;
    lanes.q[3][l] = q.w;
    storeLanes(pose, joint, lanes);
}

// The events of one clip crossed going forward from `from` to `to` seconds; `wrapped`:
// past the end and round from 0. `fromStart`: the state was just entered, so an event at
// `from` itself counts.
void crossEvents(
    const GraphInstance& instance, const std::vector<int>& events, float from, float to, bool wrapped, bool fromStart,
    std::vector<int>& out) {
    const auto& all = instance.graph->events;
    auto after = [&](float t) { return fromStart ? t >= from : t > from; };
    if (!wrapped) {
        for (const int i : events)
            if (after(all[size_t(i)].time) && all[size_t(i)].time <= to) out.push_back(i);
        return;
    }
    for (const int i : events)
        if (after(all[size_t(i)].time)) out.push_back(i);
    for (const int i : events)
        if (all[size_t(i)].time <= to) out.push_back(i);
}

// The root in one base clip at `time` seconds, from the model's keys.
RootKey sampleRoot(const GraphInstance& instance, const ModelChannel* channel, float time) {
    RootKey key = instance.rootRest;
    if (!channel) return key;
    const auto& positions = channel->positions;
    if (!positions.empty()) {
        size_t b = 0;
        while (b < positions.size() && positions[b].time < time) ++b;
        if (b == 0)
            key.t = positions.front().value;
        else if (b == positions.size())
            key.t = positions.back().value;
        else {
            const auto& p0 = positions[b - 1];
            const auto& p1 = positions[b];
            const float span = p1.time - p0.time;
            key.t = span > 0 ? glm::mix(p0.value, p1.value, (time - p0.time) / span) : p1.value;
        }
    }
    const auto& rotations = channel->rotations;
    if (!rotations.empty()) {
        size_t b = 0;
        while (b < rotations.size() && rotations[b].time < time) ++b;
        glm::quat q;
        if (b == 0)
            q = rotations.front().value;
        else if (b == rotations.size())
            q = rotations.back().value;
        else {
            const auto& r0 = rotations[b - 1];
            const auto& r1 = rotations[b];
            const float span = r1.time - r0.time;
            q = span > 0 ? glm::slerp(r0.value, r1.value, (time - r0.time) / span) : r1.value;
        }
        key.yaw = yawOf(q.y, q.w);
    }
    return key;
}

// Adds one sampled base clip's root movement since the last evaluation, at this weight.
// wraps: how many times the clip passed its end (negative: its start, playing backwards).
void rootStep(GraphInstance& instance, size_t state, size_t slot, float time, int wraps, float weight) {
    const RootKey now = sampleRoot(instance, instance.rootChannels[state][slot], time);
    RootKey& last = instance.rootLast[state][slot];
    if (instance.rootValid[state][slot]) {
        const RootKey& start = instance.rootStart[state][slot];
        const RootKey& end = instance.rootEnd[state][slot];
        glm::vec3 t = now.t - last.t;
        float yaw = angleBetween(now.yaw, last.yaw);
        if (wraps != 0) {
            const glm::vec3 loopT = end.t - start.t;
            const float loopYaw = angleBetween(end.yaw, start.yaw);
            if (wraps > 0) {
                t = (end.t - last.t) + (now.t - start.t) + loopT * float(wraps - 1);
                yaw = angleBetween(end.yaw, last.yaw) + angleBetween(now.yaw, start.yaw) + loopYaw * float(wraps - 1);
            } else {
                t = (start.t - last.t) + (now.t - end.t) - loopT * float(-wraps - 1);
                yaw = angleBetween(start.yaw, last.yaw) + angleBetween(now.yaw, end.yaw) - loopYaw * float(-wraps - 1);
            }
        }
        instance.rootDelta.t += t * weight;
        instance.rootDelta.yaw += yaw * weight;
    }
    last = now;
    instance.rootValid[state][slot] = 1;
}

bool atEnd(const LayerInstance& layer) {
    const GraphState& state = (*layer.states)[size_t(layer.state)];
    if (state.loop || state.blendParam >= 0) return false;
    const float duration = layer.durations[size_t(layer.state)][0];
    const float time = layer.stateTime * state.speed;
    return state.speed >= 0 ? time >= duration : time <= -duration;
}

void enter(LayerInstance& layer, int state, float blend) {
    layer.outgoing = layer.current;   // a frozen pose to fade out of
    layer.fadeDuration = layer.skipped ? 0.0f : blend;   // a stale pose isn't worth fading from
    layer.fade = layer.fadeDuration > 0 ? 0.0f : 1.0f;
    layer.state = state;
    layer.stateTime = 0;
    layer.phase = 0;
    layer.fired = true;
}

// Samples the layer's current state into layer.current (with its cross-fade), and notes
// its events and, for the base layer, the root's movement.
void sampleLayer(GraphInstance& instance, LayerInstance& layer, bool base, float dt, bool still) {
    const Rig& rig = *instance.rig;
    const GraphState& state = (*layer.states)[size_t(layer.state)];
    const auto& clips = layer.clips[size_t(layer.state)];
    const auto& durations = layer.durations[size_t(layer.state)];
    Pose& pose = layer.blended;   // the state's own pose; current gets it after the fade
    const size_t stateIndex = size_t(layer.state);
    const bool events = !still && !layer.events.empty();
    const bool root = base && instance.rootJoint >= 0;   // rootFirst even when still
    if (state.blendParam < 0) {
        const float duration = durations[0];
        const float raw = layer.stateTime * state.speed, before = (layer.stateTime - dt) * state.speed;
        float time = raw, from = before;
        int wraps = 0;
        if (state.loop) {
            wraps = int(std::floor(raw / duration) - std::floor(before / duration));
            time = std::fmod(time, duration);
            if (time < 0) time += duration;
            from = std::fmod(from, duration);
            if (from < 0) from += duration;
        } else {
            time = std::clamp(time, 0.0f, duration);
            from = std::clamp(from, 0.0f, duration);
        }
        sampleClip(rig, layer.additive, clips[0], time, duration, *layer.contexts[0], pose);
        layer.sampled = 1;
        if (events && state.speed > 0)
            crossEvents(instance, layer.events[stateIndex][0], from, time, wraps > 0, layer.fired, instance.fired);
        if (root) {
            if (!still) rootStep(instance, stateIndex, 0, time, wraps, 1.0f);
            instance.rootFirst = instance.rootStart[stateIndex][0];
        }
    } else {
        size_t a = 0, b = 1;
        float w = 0;
        blendPoints(state, instance.values[size_t(state.blendParam)], a, b, w);
        const float before = layer.phase;
        if (!still) {
            const float cycle = durations[a] + (durations[b] - durations[a]) * w;
            layer.phase = std::fmod(layer.phase + dt / std::max(cycle, 1e-3f), 1.0f);
            if (layer.phase < 0) layer.phase += 1.0f;
        }
        const int wraps = !still && layer.phase < before ? 1 : 0;
        if (events) {   // only the clip with the larger weight fires events
            const size_t loud = w >= 0.5f ? b : a;
            crossEvents(
                instance, layer.events[stateIndex][loud], before * durations[loud], layer.phase * durations[loud],
                wraps > 0, layer.fired, instance.fired);
        }
        if (w <= 0.0f || w >= 1.0f) {
            const size_t only = w >= 1.0f ? b : a;
            sampleClip(
                rig, layer.additive, clips[only], layer.phase * durations[only], durations[only], *layer.contexts[0],
                pose);
            layer.sampled = 1;
            if (root) {
                for (size_t k = 0; k < clips.size(); ++k)
                    if (k != only) instance.rootValid[stateIndex][k] = 0;
                if (!still) rootStep(instance, stateIndex, only, layer.phase * durations[only], wraps, 1.0f);
                instance.rootFirst = instance.rootStart[stateIndex][only];
            }
        } else {
            sampleClip(
                rig, layer.additive, clips[a], layer.phase * durations[a], durations[a], *layer.contexts[0], layer.a);
            sampleClip(
                rig, layer.additive, clips[b], layer.phase * durations[b], durations[b], *layer.contexts[1], layer.b);
            layer.sampled = 2;
            if (!blendTwo(rig, layer.a, 1.0f - w, layer.b, w, pose)) pose = layer.a;
            if (root) {
                for (size_t k = 0; k < clips.size(); ++k)
                    if (k != a && k != b) instance.rootValid[stateIndex][k] = 0;
                if (!still) rootStep(instance, stateIndex, a, layer.phase * durations[a], wraps, 1.0f - w);
                if (!still) rootStep(instance, stateIndex, b, layer.phase * durations[b], wraps, w);
                instance.rootFirst = lerpRoot(instance.rootStart[stateIndex][a], instance.rootStart[stateIndex][b], w);
            }
        }
    }
    // Cross-fade from the frozen outgoing pose.
    if (!still && layer.fade < 1.0f) {
        layer.fade = std::min(1.0f, layer.fade + dt / std::max(layer.fadeDuration, 1e-4f));
        if (layer.fade < 1.0f && blendTwo(rig, layer.outgoing, 1.0f - layer.fade, pose, layer.fade, layer.current))
            return;   // current is what a transition now would fade out of
    }
    layer.current = pose;
}

}   // namespace

bool graphConditionHolds(const GraphInstance& instance, const LayerInstance& layer, const GraphTransition& transition) {
    if (transition.atEnd) return transition.from == layer.state && atEnd(layer);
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

float layerWeight(const GraphInstance& instance, size_t index) {
    if (index == 0) return 1.0f;
    if (index < instance.weightOverride.size() && instance.weightOverride[index] >= 0)
        return std::min(instance.weightOverride[index], 1.0f);
    const LayerInstance& layer = instance.layers[index];
    const float w = layer.weightParam >= 0 ? instance.values[size_t(layer.weightParam)] : layer.weight;
    return std::isfinite(w) ? std::clamp(w, 0.0f, 1.0f) : 0.0f;
}

void bindGraph(
    GraphInstance& instance, std::shared_ptr<const AnimationGraphData> graph, std::shared_ptr<const Rig> rig,
    std::shared_ptr<const ModelAsset> model) {
    instance = GraphInstance{};
    instance.graph = std::move(graph);
    instance.rig = std::move(rig);
    instance.model = std::move(model);
    const AnimationGraphData& g = *instance.graph;
    const Rig& r = *instance.rig;
    const ModelData& data = instance.model->data;
    const size_t soa = size_t(r.skeleton->num_soa_joints());
    auto index = [&](const std::string& name) {
        for (size_t i = 0; i < data.animations.size(); ++i)
            if (data.animations[i].name == name) return int(i);
        return -1;
    };
    auto bindLayer = [&](LayerInstance& layer) {
        for (const GraphState& state : *layer.states) {
            std::vector<const ozz::animation::Animation*> clips;
            std::vector<float> durations;
            auto add = [&](const std::string& name) {
                const int i = index(name);
                const ozz::animation::Animation* clip = nullptr;
                if (i >= 0 && layer.additive) {
                    const int reference = state.reference.empty() ? i : index(state.reference);
                    auto additive = additiveClip(r, data, i, reference);
                    clip = additive.get();
                    if (additive) layer.keep.push_back(std::move(additive));
                } else if (i >= 0 && size_t(i) < r.clips.size()) {
                    clip = r.clips[size_t(i)].get();
                }
                clips.push_back(clip);
                durations.push_back(i >= 0 ? std::max(data.animations[size_t(i)].duration, 1e-3f) : 1.0f);
            };
            if (state.blendParam < 0)
                add(state.clip);
            else
                for (const auto& point : state.points) add(point.clip);
            layer.clips.push_back(std::move(clips));
            layer.durations.push_back(std::move(durations));
        }
        if (!g.events.empty())
            for (const GraphState& state : *layer.states) {
                std::vector<std::vector<int>> perClip;
                auto add = [&](const std::string& clip) {
                    std::vector<int> list;
                    for (size_t i = 0; i < g.events.size(); ++i)
                        if (g.events[i].clip == clip) list.push_back(int(i));
                    std::stable_sort(list.begin(), list.end(), [&](int x, int y) {
                        return g.events[size_t(x)].time < g.events[size_t(y)].time;
                    });
                    perClip.push_back(std::move(list));
                };
                if (state.blendParam < 0)
                    add(state.clip);
                else
                    for (const auto& point : state.points) add(point.clip);
                layer.events.push_back(std::move(perClip));
            }
        layer.state = std::max(layer.start, 0);
        for (auto* buffer : {&layer.outgoing, &layer.current, &layer.a, &layer.b, &layer.blended}) buffer->resize(soa);
        neutralPose(r, layer.additive, layer.current);
        for (auto& context : layer.contexts) context = std::make_unique<SamplingJob::Context>();
    };

    instance.layers.resize(1 + g.layers.size());
    LayerInstance& base = instance.layers[0];
    base.states = &g.states;
    base.transitions = &g.transitions;
    base.start = g.start;
    bindLayer(base);
    for (size_t i = 0; i < g.layers.size(); ++i) {
        const GraphLayer& source = g.layers[i];
        LayerInstance& layer = instance.layers[i + 1];
        layer.states = &source.states;
        layer.transitions = &source.transitions;
        layer.start = source.start;
        layer.additive = source.additive;
        layer.weightParam = source.weightParam;
        layer.weight = source.weight;
        if (source.mask >= 0) {
            std::vector<float> weights = maskWeights(g.masks[size_t(source.mask)], data);
            weights.resize(soa * 4, 0.0f);   // joint i is node i; SoA padding lanes get 0
            layer.jointWeights.resize(soa);
            for (size_t j = 0; j < soa; ++j) layer.jointWeights[j] = ozz::math::simd_float4::LoadPtrU(&weights[j * 4]);
        }
        bindLayer(layer);
    }
    // Root motion: each base clip's root at its first and last frame, for loop wraps.
    if (!g.rootMotion.empty())
        for (size_t i = 0; i < data.nodes.size() && i < size_t(r.skeleton->num_joints()); ++i)
            if (data.nodes[i].name == g.rootMotion) {
                instance.rootJoint = int(i);
                break;
            }
    if (instance.rootJoint >= 0) {
        const glm::mat4& rest = data.nodes[size_t(instance.rootJoint)].local;
        instance.rootRest.t = glm::vec3(rest[3]);
        const glm::quat restRotation = glm::quat_cast(glm::mat3(
            glm::normalize(glm::vec3(rest[0])), glm::normalize(glm::vec3(rest[1])),
            glm::normalize(glm::vec3(rest[2]))));
        instance.rootRest.yaw = yawOf(restRotation.y, restRotation.w);
        for (size_t k = 0; k < base.clips.size(); ++k) {
            const GraphState& state = g.states[k];
            std::vector<const ModelChannel*> channels;
            auto add = [&](const std::string& name) {
                const int i = index(name);
                const ModelChannel* found = nullptr;
                if (i >= 0)
                    for (const ModelChannel& channel : data.animations[size_t(i)].channels)
                        if (channel.node == uint32_t(instance.rootJoint)) found = &channel;
                channels.push_back(found);
            };
            if (state.blendParam < 0)
                add(state.clip);
            else
                for (const auto& point : state.points) add(point.clip);
            std::vector<RootKey> starts, ends;
            for (size_t c = 0; c < channels.size(); ++c) {
                starts.push_back(sampleRoot(instance, channels[c], 0.0f));
                ends.push_back(sampleRoot(instance, channels[c], base.durations[k][c]));
            }
            instance.rootChannels.push_back(std::move(channels));
            instance.rootLast.push_back(starts);
            instance.rootValid.emplace_back(starts.size(), uint8_t(1));
            instance.rootStart.push_back(std::move(starts));
            instance.rootEnd.push_back(std::move(ends));
        }
        instance.rootFirst = instance.rootStart[size_t(base.state)][0];
    }
    instance.weightOverride.assign(instance.layers.size(), -1.0f);
    for (const GraphParam& param : g.params)
        instance.values.push_back(
            param.type == GraphParamType::Float
                ? param.defaultFloat
                : (param.type == GraphParamType::Bool && param.defaultBool ? 1.0f : 0.0f));
    instance.mixed.resize(soa);
    instance.scratch.resize(soa);
}

void evaluateGraph(GraphInstance& instance, float dt, Pose& out) {
    const AnimationGraphData& g = *instance.graph;
    const Rig& rig = *instance.rig;
    instance.sampled = 0;
    instance.fired.clear();
    instance.rootDelta = {};
    const bool still = dt == 0.0f;

    // 1. Transitions in every layer ("any" first, then the current state's own, each in
    //    file order), before triggers are cleared, so one trigger can move several layers.
    for (LayerInstance& layer : instance.layers) {
        layer.fired = false;
        layer.sampled = 0;
        if (still) {   // the editor's view: the start state at time 0
            layer.state = std::max(layer.start, 0);
            layer.stateTime = 0;
            layer.phase = 0;
            layer.fade = 1;
            if (&layer == &instance.layers[0] && instance.rootJoint >= 0) {
                instance.rootLast[size_t(layer.state)] = instance.rootStart[size_t(layer.state)];
                std::fill(
                    instance.rootValid[size_t(layer.state)].begin(), instance.rootValid[size_t(layer.state)].end(),
                    uint8_t(1));
            }
            continue;
        }
        const GraphTransition* chosen = nullptr;
        for (int pass = 0; pass < 2 && !chosen; ++pass)
            for (const GraphTransition& t : *layer.transitions) {
                if ((pass == 0) != (t.from < 0)) continue;
                if (pass == 1 && t.from != layer.state) continue;
                if (t.to == layer.state) continue;
                if (graphConditionHolds(instance, layer, t)) {
                    chosen = &t;
                    break;
                }
            }
        if (chosen) {
            enter(layer, chosen->to, chosen->blend);
            if (&layer == &instance.layers[0] &&
                instance.rootJoint >= 0) {   // root motion starts from the new clips' first frame
                instance.rootLast[size_t(layer.state)] = instance.rootStart[size_t(layer.state)];
                std::fill(
                    instance.rootValid[size_t(layer.state)].begin(), instance.rootValid[size_t(layer.state)].end(),
                    uint8_t(1));
            }
        }
    }
    if (!still)
        for (size_t i = 0; i < g.params.size(); ++i)   // triggers last one evaluation
            if (g.params[i].type == GraphParamType::Trigger) instance.values[i] = 0;

    // 2. Advance and sample each layer; a layer at weight 0 samples nothing.
    for (size_t i = 0; i < instance.layers.size(); ++i) {
        LayerInstance& layer = instance.layers[i];
        if (!still) layer.stateTime += dt;
        if (layerWeight(instance, i) <= 0.0f) {
            layer.skipped = true;
            continue;
        }
        if (layer.skipped) layer.fade = 1;   // coming back: no fade from a stale pose
        layer.skipped = false;
        sampleLayer(instance, layer, i == 0, dt, still);
        instance.sampled += layer.sampled;
    }

    // 3. Override layers over the base, in file order: per joint,
    //    result = below * (1 - w * mask) + layer * (w * mask).
    const Pose* result = &instance.layers[0].current;
    for (size_t i = 1; i < instance.layers.size(); ++i) {
        const LayerInstance& layer = instance.layers[i];
        if (layer.additive || layer.skipped) continue;
        const float w = layerWeight(instance, i);
        Pose& target = result == &instance.mixed ? instance.scratch : instance.mixed;
        bool ok = false;
        if (layer.jointWeights.empty()) {
            ok = blendTwo(rig, *result, 1.0f - w, layer.current, w, target);
        } else {
            const size_t soa = layer.jointWeights.size();
            auto& below = instance.below;
            auto& above = instance.above;
            below.resize(soa);
            above.resize(soa);
            const ozz::math::SimdFloat4 weight = ozz::math::simd_float4::Load1(w);
            const ozz::math::SimdFloat4 one = ozz::math::simd_float4::one();
            for (size_t j = 0; j < soa; ++j) {
                above[j] = layer.jointWeights[j] * weight;
                below[j] = one - above[j];
            }
            ozz::animation::BlendingJob::Layer layers[2];
            layers[0].transform = ozz::make_span(*result);
            layers[0].weight = 1;
            layers[0].joint_weights = ozz::make_span(below);
            layers[1].transform = ozz::make_span(layer.current);
            layers[1].weight = 1;
            layers[1].joint_weights = ozz::make_span(above);
            ozz::animation::BlendingJob job;
            job.layers = layers;
            job.rest_pose = rig.skeleton->joint_rest_poses();
            job.output = ozz::make_span(target);
            ok = job.Run();
        }
        if (ok) result = &target;
    }

    // 4. Additive layers on top, all in one job.
    ozz::animation::BlendingJob::Layer additive[kMaxGraphLayers];
    size_t additiveCount = 0;
    for (size_t i = 1; i < instance.layers.size(); ++i) {
        const LayerInstance& layer = instance.layers[i];
        if (!layer.additive || layer.skipped || additiveCount == kMaxGraphLayers) continue;
        additive[additiveCount].transform = ozz::make_span(layer.current);
        additive[additiveCount].weight = layerWeight(instance, i);
        if (!layer.jointWeights.empty()) additive[additiveCount].joint_weights = ozz::make_span(layer.jointWeights);
        ++additiveCount;
    }
    if (additiveCount > 0) {
        ozz::animation::BlendingJob::Layer baseLayer;
        baseLayer.transform = ozz::make_span(*result);
        baseLayer.weight = 1;
        Pose& target = result == &instance.mixed ? instance.scratch : instance.mixed;
        ozz::animation::BlendingJob job;
        job.layers = ozz::span<const ozz::animation::BlendingJob::Layer>(&baseLayer, 1);
        job.additive_layers = ozz::span<const ozz::animation::BlendingJob::Layer>(additive, additiveCount);
        job.rest_pose = rig.skeleton->joint_rest_poses();
        job.output = ozz::make_span(target);
        if (job.Run()) result = &target;
    }
    out = *result;
    if (instance.rootJoint >= 0) stripRoot(out, instance.rootJoint, instance.rootFirst);
}

}   // namespace shockwave::animation
