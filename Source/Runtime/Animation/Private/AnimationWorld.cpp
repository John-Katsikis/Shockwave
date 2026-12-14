#include <Animation/AnimationWorld.h>

#include "AnimationIK.h"
#include "AnimationRagdoll.h"
#include "GraphPlayer.h"
#include "Rig.h"

#include <Animation/AnimationGraph.h>
#include <Animation/Ragdoll.h>

#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Core/Profile.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Pose.h>

#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/containers/vector.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/span.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace shockwave {
namespace {

using ozz::animation::SamplingJob;

// One clip being played: which, where in it, and ozz's sampling cache for it.
struct Track {
    int clip = -1;   // index into ModelData::animations; -1: the rest pose
    float time = 0;
    std::unique_ptr<SamplingJob::Context> context = std::make_unique<SamplingJob::Context>();
};

// What an Animator is doing. Kept here, not in the component, so the Animator stays
// plain data that scenes save and Play restores exactly.
struct State {
    Entity entity;
    std::shared_ptr<const ModelAsset> model;
    std::shared_ptr<const animation::Rig> rig;
    bool started = false;
    std::string clipName;   // the Animator's clip as last seen, to notice changes
    float seenTime = 0;   // its time as last seen, to notice jumps
    Track current, previous;
    float fade = 1, fadeDuration = 0;   // cross-fade progress from previous to current, 0..1
    float nextBlend = -1;   // play()'s blend time for the next clip change
    bool finished = false;
    ozz::vector<ozz::math::SoaTransform> locals, previousLocals, blended;
    ozz::vector<ozz::math::Float4x4> models;
    // An AnimationGraph's player, when the entity has one that's on and loaded; it then
    // poses the model instead of the Animator.
    std::unique_ptr<animation::GraphInstance> graph;
    bool graphActive = false;
    std::string graphError;   // why the AnimationGraph's file didn't load
    std::vector<AnimationEvent> events;   // crossed in the last update
    glm::vec3 rootTranslation{0.0f};   // root motion not yet consumed, model space
    float rootYaw = 0;
    bool rootFresh = false;   // an update ran since the last consumeRootMotion
    animation::IKState ik;
    ozz::vector<ozz::math::SoaTransform> ikLocals;   // the pose IK and pose stages change
    std::vector<JointPose> stageLocals;   // ikLocals for pose stages, one per joint
    std::vector<glm::mat4> stageModels;
    // Ragdoll (AN5)
    bool hasRagdoll = false;   // an enabled Ragdoll component
    bool holding = false;   // its active is on: the animation holds still
    bool ragdollFailed = false;   // the physics refused it; tried again once active goes off and on
    std::unique_ptr<animation::RagdollRun> ragdoll;   // its bodies, while they run
    std::vector<glm::mat4> poseNow, posePrevious;   // final model-space poses of the last two frames
    glm::mat4 worldNow{1.0f}, worldPrevious{1.0f};   // where the entity was for them
    float lastDt = 0;
    ozz::vector<ozz::math::SoaTransform> heldLocals;   // the last final pose, held while active
};

// A pose stage (AnimationWorld.h). The built-in IK has no function.
struct PoseStage {
    enum class BuiltIn { None, IK, Ragdoll };
    std::string name;
    int order = 0;
    AnimationPoseStage run;
    bool enabled = true;
    BuiltIn builtin = BuiltIn::None;
    bool builtIn() const { return builtin != BuiltIn::None; }
};
constexpr std::string_view kIKStage = "ik", kRagdollStage = "ragdoll";
constexpr size_t kMaxActiveRagdolls = 16;

// SoA locals to one JointPose per joint, and back (lanes past the last joint are kept).
void toJoints(const ozz::vector<ozz::math::SoaTransform>& soa, std::vector<JointPose>& joints) {
    for (size_t j = 0; j < joints.size(); ++j) {
        const ozz::math::SoaTransform& t = soa[j / 4];
        float v[10][4];
        ozz::math::StorePtrU(t.translation.x, v[0]);
        ozz::math::StorePtrU(t.translation.y, v[1]);
        ozz::math::StorePtrU(t.translation.z, v[2]);
        ozz::math::StorePtrU(t.rotation.x, v[3]);
        ozz::math::StorePtrU(t.rotation.y, v[4]);
        ozz::math::StorePtrU(t.rotation.z, v[5]);
        ozz::math::StorePtrU(t.rotation.w, v[6]);
        ozz::math::StorePtrU(t.scale.x, v[7]);
        ozz::math::StorePtrU(t.scale.y, v[8]);
        ozz::math::StorePtrU(t.scale.z, v[9]);
        const size_t l = j % 4;
        joints[j].translation = {v[0][l], v[1][l], v[2][l]};
        joints[j].rotation = glm::quat(v[6][l], v[3][l], v[4][l], v[5][l]);
        joints[j].scale = {v[7][l], v[8][l], v[9][l]};
    }
}
void fromJoints(const std::vector<JointPose>& joints, ozz::vector<ozz::math::SoaTransform>& soa) {
    for (size_t base = 0; base < joints.size(); base += 4) {
        ozz::math::SoaTransform& t = soa[base / 4];
        float v[10][4];
        ozz::math::StorePtrU(t.translation.x, v[0]);
        ozz::math::StorePtrU(t.translation.y, v[1]);
        ozz::math::StorePtrU(t.translation.z, v[2]);
        ozz::math::StorePtrU(t.rotation.x, v[3]);
        ozz::math::StorePtrU(t.rotation.y, v[4]);
        ozz::math::StorePtrU(t.rotation.z, v[5]);
        ozz::math::StorePtrU(t.rotation.w, v[6]);
        ozz::math::StorePtrU(t.scale.x, v[7]);
        ozz::math::StorePtrU(t.scale.y, v[8]);
        ozz::math::StorePtrU(t.scale.z, v[9]);
        for (size_t l = 0; l < 4 && base + l < joints.size(); ++l) {
            const JointPose& p = joints[base + l];
            const glm::quat q = glm::normalize(p.rotation);
            const float values[10] = {p.translation.x, p.translation.y, p.translation.z, q.x, q.y, q.z, q.w,
                                      p.scale.x,       p.scale.y,       p.scale.z};
            for (int c = 0; c < 10; ++c) v[c][l] = values[c];
        }
        t.translation.x = ozz::math::simd_float4::LoadPtrU(v[0]);
        t.translation.y = ozz::math::simd_float4::LoadPtrU(v[1]);
        t.translation.z = ozz::math::simd_float4::LoadPtrU(v[2]);
        t.rotation.x = ozz::math::simd_float4::LoadPtrU(v[3]);
        t.rotation.y = ozz::math::simd_float4::LoadPtrU(v[4]);
        t.rotation.z = ozz::math::simd_float4::LoadPtrU(v[5]);
        t.rotation.w = ozz::math::simd_float4::LoadPtrU(v[6]);
        t.scale.x = ozz::math::simd_float4::LoadPtrU(v[7]);
        t.scale.y = ozz::math::simd_float4::LoadPtrU(v[8]);
        t.scale.z = ozz::math::simd_float4::LoadPtrU(v[9]);
    }
}

const Animator& defaultAnimator() {
    static const Animator animator;
    return animator;
}

int clipIndex(const ModelData& model, const std::string& name) {
    if (name.empty()) return model.animations.empty() ? -1 : 0;
    for (size_t i = 0; i < model.animations.size(); ++i)
        if (model.animations[i].name == name) return static_cast<int>(i);
    return -1;
}

float clipDuration(const State& s, int clip) {
    return clip >= 0 ? std::max(s.model->data.animations[size_t(clip)].duration, 1e-3f) : 0.0f;
}

// Moves a track on by dt seconds. Returns true when a clip that doesn't loop hit its end.
bool advance(const State& s, Track& track, float dt, bool loop) {
    if (track.clip < 0) return false;
    const float duration = clipDuration(s, track.clip);
    track.time += dt;
    if (loop) {
        track.time = std::fmod(track.time, duration);
        if (track.time < 0) track.time += duration;
        return false;
    }
    const float clamped = std::clamp(track.time, 0.0f, duration);
    const bool ended = clamped != track.time || (dt > 0 && clamped >= duration) || (dt < 0 && clamped <= 0);
    track.time = clamped;
    return ended;
}

void sample(const State& s, Track& track, ozz::vector<ozz::math::SoaTransform>& output) {
    const auto& skeleton = *s.rig->skeleton;
    const auto* clip = track.clip >= 0 && size_t(track.clip) < s.rig->clips.size() ? s.rig->clips[size_t(track.clip)].get()
                                                                                       : nullptr;
    if (!clip) {   // no clip (or it couldn't be built): the model as it was made
        const auto rest = skeleton.joint_rest_poses();
        output.assign(rest.begin(), rest.end());
        return;
    }
    if (track.context->max_tracks() < clip->num_tracks()) track.context->Resize(clip->num_tracks());
    SamplingJob job;
    job.animation = clip;
    job.context = track.context.get();
    job.ratio = std::clamp(track.time / clipDuration(s, track.clip), 0.0f, 1.0f);
    job.output = ozz::make_span(output);
    if (!job.Run()) {
        const auto rest = skeleton.joint_rest_poses();
        output.assign(rest.begin(), rest.end());
    }
}

}   // namespace

struct AnimationWorld::Impl {
    World& world;
    const Assets* assets;
    JobSystem& jobs;
    std::vector<std::unique_ptr<State>> states;   // by entity index
    AnimationRaycast raycast;   // FootIK's rays; empty outside Play
    std::vector<PoseStage> stages{
        PoseStage{std::string(kIKStage), 0, {}, true, PoseStage::BuiltIn::IK},
        PoseStage{std::string(kRagdollStage), 100, {}, true, PoseStage::BuiltIn::Ragdoll}};   // in the order they run
    RagdollPhysics* ragdollPhysics = nullptr;   // null outside Play
    uint64_t ragdollOrder = 0;
    std::vector<State*> work;   // this update's
    AnimationStats stats;

    Impl(World& w, const Assets* a, JobSystem& j) : world(w), assets(a), jobs(j) {}

    State* find(Entity e) const {
        if (e.index >= states.size() || !states[e.index]) return nullptr;
        State* s = states[e.index].get();
        return s->entity == e && world.alive(e) ? s : nullptr;
    }
    State& stateFor(Entity e) {
        if (e.index >= states.size()) states.resize(size_t(e.index) + 1);
        auto& slot = states[e.index];
        if (!slot || slot->entity != e) {
            if (slot) releaseRagdoll(*slot);   // a destroyed entity's bodies, its index reused
            slot = std::make_unique<State>();
            slot->entity = e;
        }
        return *slot;
    }

    // Binds or rebinds the entity's graph player to its AnimationGraph's file. Main thread.
    void syncGraph(State& s);
    // Finds the state of an entity with a playing graph, setting it up if need be.
    animation::GraphInstance* graphFor(Entity e);
    void animate(State& s, const Animator* animator, ModelPose& pose, float dt);
    // Returns the final locals.
    const ozz::vector<ozz::math::SoaTransform>*
    runStages(State& s, const ozz::vector<ozz::math::SoaTransform>& blended, float dt);
    // Main thread: starts, reads and ends ragdolls before the parallel part of update().
    void updateRagdolls(const std::vector<Entity>& animated);
    void releaseRagdoll(State& s) {
        if (s.ragdoll) animation::releaseRagdoll(*s.ragdoll, ragdollPhysics);
        s.ragdoll.reset();
    }
    PoseStage* stage(std::string_view name) {
        for (PoseStage& p : stages)
            if (p.name == name) return &p;
        return nullptr;
    }
    const ozz::vector<ozz::math::SoaTransform>* playAnimator(State& s, const Animator& animator, float dt);
};

void AnimationWorld::Impl::syncGraph(State& s) {
    s.graphActive = false;
    const AnimationGraph* component = world.get<AnimationGraph>(s.entity);
    if (!component || !component->enabled || component->graph.empty() || !assets || !s.rig || !s.rig->skeleton) {
        s.graph.reset();
        return;
    }
    auto graph = loadAnimationGraph(assets->contentRoot() / component->graph, &s.graphError);
    if (!graph) {
        s.graph.reset();
        return;
    }
    if (!s.graph || s.graph->graph != graph || s.graph->rig != s.rig) {
        if (!s.graph) s.graph = std::make_unique<animation::GraphInstance>();
        animation::bindGraph(*s.graph, graph, s.rig, s.model);
    }
    s.graphActive = true;
}

animation::GraphInstance* AnimationWorld::Impl::graphFor(Entity e) {
    if (!assets || !world.alive(e) || !world.has<AnimationGraph>(e)) return nullptr;
    const ModelRenderer* renderer = world.get<ModelRenderer>(e);
    if (!renderer) return nullptr;
    auto asset = assets->model(renderer->model);
    State& s = stateFor(e);
    if (s.model != asset) {
        const Entity entity = s.entity;
        releaseRagdoll(s);
        s = State{};
        s.entity = entity;
        s.model = asset;
        s.rig = animation::rigFor(asset);
    }
    if (!asset) return nullptr;
    syncGraph(s);
    return s.graphActive ? s.graph.get() : nullptr;
}

AnimationWorld::AnimationWorld(World& world, const Assets* assets, JobSystem& jobs)
    : m(std::make_unique<Impl>(world, assets, jobs)) {}
AnimationWorld::~AnimationWorld() = default;

void AnimationWorld::restart() {
    for (auto& s : m->states)
        if (s) m->releaseRagdoll(*s);
    m->states.clear();
}

void AnimationWorld::update(double dt) {
    SW_PROFILE_SCOPE("Animation");
    const auto start = std::chrono::steady_clock::now();
    World& world = m->world;
    m->work.clear();
    AnimationStats stats;
    // On the main thread: who animates which model. Structural changes (adding poses)
    // happen here, before the parallel part.
    std::vector<Entity> animated;
    if (m->assets) {
        auto take = [&](Entity e, const ModelRenderer& renderer) {
            auto asset = m->assets->model(renderer.model);
            State& s = m->stateFor(e);
            if (s.model != asset) {
                const Entity entity = s.entity;
                m->releaseRagdoll(s);
                s = State{};
                s.entity = entity;
                s.model = asset;
                s.rig = animation::rigFor(asset);
            }
            if (!asset || !s.rig || !s.rig->skeleton) return;
            m->syncGraph(s);
            animated.push_back(e);
        };
        world.each<const Animator, const ModelRenderer>(
            [&](Entity e, const Animator&, const ModelRenderer& renderer) { take(e, renderer); });
        // An enabled AnimationGraph animates without an Animator too.
        world.each<const AnimationGraph, const ModelRenderer>(
            [&](Entity e, const AnimationGraph& graph, const ModelRenderer& renderer) {
                if (!world.has<Animator>(e) && graph.enabled && !graph.graph.empty()) take(e, renderer);
            });
    }
    // Poses of entities that stopped animating go, so they show their rest pose again.
    if (const Pool<ModelPose>* poses = world.pool<ModelPose>()) {
        std::vector<uint8_t> keep;
        for (Entity e : animated) {
            if (e.index >= keep.size()) keep.resize(size_t(e.index) + 1, 0);
            keep[e.index] = 1;
        }
        std::vector<Entity> stale;
        for (Entity e : poses->entities())
            if (e.index >= keep.size() || !keep[e.index]) stale.push_back(e);
        for (Entity e : stale) world.remove<ModelPose>(e);
    }
    for (Entity e : animated) {
        if (!world.has<ModelPose>(e)) world.add<ModelPose>(e);
        m->work.push_back(&m->stateFor(e));
    }
    for (auto& s : m->states)
        if (s) s->events.clear();
    m->updateRagdolls(animated);
    // On every core: advance, sample, blend and pose each Animator.
    const float step = std::isfinite(dt) ? static_cast<float>(dt) : 0.0f;
    m->jobs.parallelFor(m->work.size(), 4, [&](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            State& s = *m->work[i];
            m->animate(s, world.get<Animator>(s.entity), *world.get<ModelPose>(s.entity), step);
        }
    });
    for (const State* s : m->work) {
        ++stats.animators;
        if (s->ragdoll) ++stats.ragdolls;
        stats.joints += static_cast<uint32_t>(s->model->data.nodes.size());
        if (s->graphActive) {
            ++stats.graphs;
            if (s->graph->layers[0].fade < 1) ++stats.blending;
            stats.sampled += s->graph->sampled;
        } else {
            if (s->fade < 1) ++stats.blending;
            stats.sampled += s->fade < 1 ? 2 : 1;
        }
    }
    stats.rigs = animation::rigCount();
    stats.updateMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    m->stats = stats;
}

void AnimationWorld::Impl::animate(State& s, const Animator* animator, ModelPose& pose, float dt) {
    const ModelData& model = s.model->data;
    const auto& skeleton = *s.rig->skeleton;
    const ozz::vector<ozz::math::SoaTransform>* result = nullptr;
    s.lastDt = dt;
    if (s.holding && !s.heldLocals.empty()) {
        result = &s.heldLocals;   // a ragdoll (or a held pose) instead of the animation
    } else if (s.graphActive) {
        s.locals.resize(size_t(skeleton.num_soa_joints()));
        animation::evaluateGraph(*s.graph, dt, s.locals);
        result = &s.locals;
        const animation::GraphInstance& g = *s.graph;
        for (const int i : g.fired) s.events.push_back(g.graph->events[size_t(i)]);
        if (g.rootJoint >= 0 && dt > 0) {
            // Into model space through the root's parent, as the model places it at rest.
            const int parent = model.nodes[size_t(g.rootJoint)].parent;
            const glm::mat3 toModel = parent >= 0 ? glm::mat3(model.nodes[size_t(parent)].world) : glm::mat3(1.0f);
            s.rootTranslation += toModel * g.rootDelta.t;
            s.rootYaw += g.rootDelta.yaw;
            s.rootFresh = true;
        }
    } else {
        result = playAnimator(s, animator ? *animator : defaultAnimator(), dt);
    }
    s.models.resize(size_t(skeleton.num_joints()));
    ozz::animation::LocalToModelJob toModel;
    toModel.skeleton = &skeleton;
    toModel.input = ozz::make_span(*result);
    toModel.output = ozz::make_span(s.models);
    pose.model = s.model;
    pose.nodes.resize(s.models.size());
    if (!toModel.Run()) {
        for (size_t i = 0; i < pose.nodes.size(); ++i) pose.nodes[i] = model.nodes[i].world;
        return;
    }
    const ozz::vector<ozz::math::SoaTransform>* final = runStages(s, *result, dt);
    for (size_t i = 0; i < s.models.size(); ++i)
        for (int c = 0; c < 4; ++c) ozz::math::StorePtrU(s.models[i].cols[c], &pose.nodes[i][c][0]);
    if (s.hasRagdoll) {   // what a ragdoll starts from, and holds
        if (final != &s.heldLocals) s.heldLocals = *final;
        s.posePrevious.swap(s.poseNow);
        s.poseNow = pose.nodes;
    }
}

// The pose stages, in order, on the blended pose; s.models is already its model space.
const ozz::vector<ozz::math::SoaTransform>*
AnimationWorld::Impl::runStages(State& s, const ozz::vector<ozz::math::SoaTransform>& blended, float dt) {
    const ModelData& model = s.model->data;
    const auto& skeleton = *s.rig->skeleton;
    const size_t joints = s.models.size();
    bool owned = &blended == &s.ikLocals;   // s.ikLocals holds the pose so far
    bool jointsCurrent = false;   // s.stageLocals matches it
    bool ikRan = false;
    // Writes stageLocals back as the pose and recomputes model space.
    auto commit = [&] {
        if (!owned) s.ikLocals = blended;
        owned = true;
        fromJoints(s.stageLocals, s.ikLocals);
        ozz::animation::LocalToModelJob toModel;
        toModel.skeleton = &skeleton;
        toModel.input = ozz::make_span(s.ikLocals);
        toModel.output = ozz::make_span(s.models);
        toModel.Run();
    };
    auto joints_ = [&] {
        if (jointsCurrent) return;
        s.stageLocals.resize(joints);
        toJoints(owned ? s.ikLocals : blended, s.stageLocals);
        jointsCurrent = true;
    };
    for (const PoseStage& stage : stages) {
        if (!stage.enabled) continue;
        if (stage.builtin == PoseStage::BuiltIn::Ragdoll) {
            if (!s.ragdoll) continue;
            joints_();
            if (animation::applyRagdoll(*s.ragdoll, model, s.stageLocals)) commit();
            continue;
        }
        if (stage.builtin == PoseStage::BuiltIn::IK) {
            if (s.holding || !animation::hasIK(world, s.entity)) continue;   // no IK on a ragdoll
            if (!owned) s.ikLocals = blended;
            owned = true;
            animation::applyIK(world, s.entity, model, skeleton, raycast, dt, s.ikLocals, s.models, s.ik);
            jointsCurrent = false;
            ikRan = true;
            continue;
        }
        joints_();
        s.stageModels.resize(joints);
        for (size_t i = 0; i < joints; ++i)
            for (int c = 0; c < 4; ++c) ozz::math::StorePtrU(s.models[i].cols[c], &s.stageModels[i][c][0]);
        AnimationPoseContext context{
            world, s.entity, model, dt, s.stageLocals, s.stageModels, raycast ? &raycast : nullptr};
        if (!stage.run(context)) continue;
        commit();
    }
    if (!ikRan) s.ik.targets.clear();
    return owned ? &s.ikLocals : &blended;
}

void AnimationWorld::Impl::updateRagdolls(const std::vector<Entity>& animated) {
    std::vector<uint8_t> live;
    for (Entity e : animated) {
        if (e.index >= live.size()) live.resize(size_t(e.index) + 1, 0);
        live[e.index] = 1;
    }
    // Ragdolls of entities that went, or stopped animating.
    for (auto& slot : states)
        if (slot && slot->ragdoll &&
            (!world.alive(slot->entity) || slot->entity.index >= live.size() || !live[slot->entity.index]))
            releaseRagdoll(*slot);
    size_t running = 0;
    for (auto& slot : states) running += slot && slot->ragdoll ? 1 : 0;
    for (Entity e : animated) {
        State& s = stateFor(e);
        const Ragdoll* component = world.get<Ragdoll>(e);
        s.hasRagdoll = component && component->enabled;
        const glm::mat4 now = worldMatrix(world, e);
        const bool wanted = s.hasRagdoll && component->active;
        if (!wanted) {
            if (s.ragdoll) {
                releaseRagdoll(s);
                --running;
            }
            s.holding = false;
            s.ragdollFailed = false;
        } else {
            s.holding = true;
            if (!s.ragdoll && !s.ragdollFailed && ragdollPhysics && assets && !s.poseNow.empty()) {
                std::string error;
                auto data = loadRagdoll(assets->contentRoot() / component->ragdoll, &error);
                auto run = std::make_unique<animation::RagdollRun>();
                if (data && animation::activateRagdoll(
                                *run, *ragdollPhysics, data, s.model->data, s.poseNow, s.posePrevious, s.worldNow,
                                s.worldPrevious, s.lastDt, 0x80000000u | e.index)) {
                    // Only a ragdoll that started takes a running one's place: the oldest
                    // stops, holding where it lies.
                    if (running >= kMaxActiveRagdolls) {
                        State* oldest = nullptr;
                        for (auto& slot : states)
                            if (slot && slot->ragdoll && (!oldest || slot->ragdoll->order < oldest->ragdoll->order))
                                oldest = slot.get();
                        if (oldest) {
                            releaseRagdoll(*oldest);
                            oldest->ragdollFailed = true;   // not started again until active goes off and on
                            --running;
                        }
                    }
                    run->order = ++ragdollOrder;
                    s.ragdoll = std::move(run);
                    ++running;
                } else {
                    s.ragdollFailed = true;
                }
            }
            if (s.ragdoll && ragdollPhysics) animation::readRagdoll(*s.ragdoll, *ragdollPhysics, now);
        }
        s.worldPrevious = s.worldNow;
        s.worldNow = now;
    }
}

const ozz::vector<ozz::math::SoaTransform>*
AnimationWorld::Impl::playAnimator(State& s, const Animator& animator, float dt) {
    const ModelData& model = s.model->data;
    const bool editing = dt == 0.0f;   // the editor's still view: no fades, show time as set
    if (!s.started) {
        s.current.clip = clipIndex(model, animator.clip);
        s.current.time = animator.time;
        s.clipName = animator.clip;
        s.seenTime = animator.time;
        s.started = true;
    } else if (animator.clip != s.clipName) {
        s.clipName = animator.clip;
        const int wanted = clipIndex(model, animator.clip);
        if (wanted != s.current.clip) {
            std::swap(s.previous, s.current);
            s.current.clip = wanted;
            s.current.time = 0;
            s.finished = false;
            const float blend = s.nextBlend >= 0 ? s.nextBlend : animator.blendTime;
            s.fadeDuration = std::max(blend, 0.0f);
            s.fade = s.fadeDuration > 0 && s.previous.clip >= 0 && !editing ? 0.0f : 1.0f;
            if (editing) s.current.time = animator.time;
        }
        s.nextBlend = -1;
    }
    if (animator.time != s.seenTime || editing) {   // jumped (game code), or the editor's view
        s.seenTime = animator.time;
        s.current.time = animator.time;
        s.finished = false;
    }
    if (animator.playing && !editing) {
        if (advance(s, s.current, dt * animator.speed, animator.loop)) s.finished = true;
        if (s.fade < 1) advance(s, s.previous, dt * animator.speed, true);
    } else if (s.current.clip >= 0) {
        s.current.time = std::clamp(s.current.time, 0.0f, clipDuration(s, s.current.clip));
    }
    if (editing)
        s.fade = 1;
    else if (s.fade < 1)
        s.fade = std::min(1.0f, s.fade + std::abs(dt) / std::max(s.fadeDuration, 1e-4f));

    const auto& skeleton = *s.rig->skeleton;
    const size_t soa = size_t(skeleton.num_soa_joints());
    s.locals.resize(soa);
    sample(s, s.current, s.locals);
    const ozz::vector<ozz::math::SoaTransform>* result = &s.locals;
    if (s.fade < 1) {
        s.previousLocals.resize(soa);
        s.blended.resize(soa);
        sample(s, s.previous, s.previousLocals);
        ozz::animation::BlendingJob::Layer layers[2];
        layers[0].transform = ozz::make_span(s.previousLocals);
        layers[0].weight = 1.0f - s.fade;
        layers[1].transform = ozz::make_span(s.locals);
        layers[1].weight = s.fade;
        ozz::animation::BlendingJob blend;
        blend.layers = layers;
        blend.rest_pose = skeleton.joint_rest_poses();
        blend.output = ozz::make_span(s.blended);
        if (blend.Run()) result = &s.blended;
    }
    return result;
}

// ---- Game code ----

bool AnimationWorld::play(Entity entity, std::string_view clip, float blendTime) {
    Animator* animator = m->world.get<Animator>(entity);
    const ModelRenderer* renderer = m->world.get<ModelRenderer>(entity);
    if (!animator || !renderer || !m->assets) return false;
    const auto asset = m->assets->model(renderer->model);
    if (!asset || !findAnimation(asset->data, clip)) return false;
    animator->playing = true;
    if (animator->clip == clip) return true;
    animator->clip = std::string(clip);
    if (State* s = m->find(entity)) s->nextBlend = blendTime;
    return true;
}

bool AnimationWorld::stop(Entity entity) {
    Animator* animator = m->world.get<Animator>(entity);
    if (!animator) return false;
    animator->playing = false;
    return true;
}

float AnimationWorld::time(Entity entity) const {
    const State* s = m->find(entity);
    return s ? s->current.time : 0.0f;
}

std::string AnimationWorld::clip(Entity entity) const {
    const State* s = m->find(entity);
    if (!s || !s->model || s->current.clip < 0) return {};
    return s->model->data.animations[size_t(s->current.clip)].name;
}

float AnimationWorld::duration(Entity entity) const {
    const State* s = m->find(entity);
    return s && s->model ? clipDuration(*s, s->current.clip) : 0.0f;
}

bool AnimationWorld::finished(Entity entity) const {
    const State* s = m->find(entity);
    return s && s->finished;
}

std::vector<std::string> AnimationWorld::clips(Entity entity) const {
    std::vector<std::string> names;
    const ModelRenderer* renderer = m->world.get<ModelRenderer>(entity);
    if (!renderer || !m->assets) return names;
    if (const auto asset = m->assets->model(renderer->model))
        for (const auto& clip : asset->data.animations) names.push_back(clip.name);
    return names;
}

bool AnimationWorld::jointTransform(Entity entity, std::string_view joint, glm::mat4& result) const {
    const ModelRenderer* renderer = m->world.get<ModelRenderer>(entity);
    if (!renderer || !m->assets || !m->world.has<Transform>(entity)) return false;
    const auto asset = m->assets->model(renderer->model);
    if (!asset) return false;
    const ModelPose* pose = m->world.get<ModelPose>(entity);
    if (pose && pose->model != asset) pose = nullptr;
    const auto& nodes = asset->data.nodes;
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name != joint) continue;
        result = worldMatrix(m->world, entity) * (pose ? pose->nodes[i] : nodes[i].world);
        return true;
    }
    return false;
}

// ---- Graphs ----

namespace {
int paramOf(const animation::GraphInstance* graph, std::string_view name, GraphParamType type) {
    if (!graph) return -1;
    const int i = graph->graph->param(name);
    return i >= 0 && graph->graph->params[size_t(i)].type == type ? i : -1;
}
}   // namespace

bool AnimationWorld::setFloat(Entity e, std::string_view param, float value) {
    auto* graph = m->graphFor(e);
    const int i = paramOf(graph, param, GraphParamType::Float);
    if (i < 0 || !std::isfinite(value)) return false;
    graph->values[size_t(i)] = value;
    return true;
}

bool AnimationWorld::setBool(Entity e, std::string_view param, bool value) {
    auto* graph = m->graphFor(e);
    const int i = paramOf(graph, param, GraphParamType::Bool);
    if (i < 0) return false;
    graph->values[size_t(i)] = value ? 1.0f : 0.0f;
    return true;
}

bool AnimationWorld::trigger(Entity e, std::string_view param) {
    auto* graph = m->graphFor(e);
    const int i = paramOf(graph, param, GraphParamType::Trigger);
    if (i < 0) return false;
    graph->values[size_t(i)] = 1.0f;
    return true;
}

float AnimationWorld::param(Entity e, std::string_view name) const {
    const State* s = m->find(e);
    if (!s || !s->graphActive) return 0.0f;
    const int i = s->graph->graph->param(name);
    return i >= 0 ? s->graph->values[size_t(i)] : 0.0f;
}

std::string AnimationWorld::state(Entity e) const {
    const State* s = m->find(e);
    if (!s || !s->graphActive) return {};
    return s->graph->graph->states[size_t(s->graph->layers[0].state)].name;
}

float AnimationWorld::stateTime(Entity e) const {
    const State* s = m->find(e);
    return s && s->graphActive ? s->graph->layers[0].stateTime : 0.0f;
}

void AnimationWorld::setRaycast(AnimationRaycast raycast) { m->raycast = std::move(raycast); }

void AnimationWorld::setRagdollPhysics(RagdollPhysics* physics) {
    if (physics == m->ragdollPhysics) return;
    for (auto& s : m->states)
        if (s) {
            m->releaseRagdoll(*s);
            s->ragdollFailed = false;   // the new physics may take what the old one refused
        }
    m->ragdollPhysics = physics;
}

void AnimationWorld::forgetRagdolls() {
    for (auto& s : m->states)
        if (s && s->ragdoll) {
            animation::releaseRagdoll(*s->ragdoll, nullptr);
            s->ragdoll.reset();
            s->ragdollFailed = false;
        }
}

bool AnimationWorld::addRagdollImpulse(Entity e, std::string_view joint, const glm::vec3& impulse) {
    State* s = m->find(e);
    if (!s || !s->ragdoll || !m->ragdollPhysics) return false;
    for (const RagdollBodyHandle& body : s->ragdoll->bodies)
        if (body.joint == joint) {
            glm::vec3 position;
            glm::quat rotation;
            return m->ragdollPhysics->pose(body.body, position, rotation) &&
                   m->ragdollPhysics->addImpulse(body.body, impulse, position);
        }
    return false;
}

std::vector<RagdollBodyHandle> AnimationWorld::ragdollBodies(Entity e) const {
    const State* s = m->find(e);
    return s && s->ragdoll ? s->ragdoll->bodies : std::vector<RagdollBodyHandle>{};
}

bool AnimationWorld::addPoseStage(std::string name, AnimationPoseStage stage, int order) {
    if (name.empty() || !stage) return false;
    if (PoseStage* existing = m->stage(name)) {
        if (existing->builtIn()) return false;
        std::erase_if(m->stages, [&](const PoseStage& p) { return p.name == name; });
    }
    // After every stage of the same or a lower order: equal orders run in the order added.
    const auto at =
        std::find_if(m->stages.begin(), m->stages.end(), [&](const PoseStage& p) { return p.order > order; });
    m->stages.insert(at, PoseStage{std::move(name), order, std::move(stage), true, PoseStage::BuiltIn::None});
    return true;
}

bool AnimationWorld::removePoseStage(std::string_view name) {
    const PoseStage* stage = m->stage(name);
    if (!stage || stage->builtIn()) return false;
    std::erase_if(m->stages, [&](const PoseStage& p) { return p.name == name; });
    return true;
}

bool AnimationWorld::setPoseStageEnabled(std::string_view name, bool enabled) {
    PoseStage* stage = m->stage(name);
    if (!stage) return false;
    stage->enabled = enabled;
    return true;
}

std::vector<AnimationPoseStageInfo> AnimationWorld::poseStages() const {
    std::vector<AnimationPoseStageInfo> out;
    for (const PoseStage& p : m->stages) out.push_back({p.name, p.order, p.enabled, p.builtIn()});
    return out;
}

std::vector<glm::vec3> AnimationWorld::ikTargets(Entity e) const {
    const State* s = m->find(e);
    return s ? s->ik.targets : std::vector<glm::vec3>{};
}

std::span<const AnimationEvent> AnimationWorld::events(Entity e) const {
    const State* s = m->find(e);
    if (!s) return {};
    return s->events;
}

bool AnimationWorld::consumeRootMotion(Entity e, glm::vec3& translation, float& yawRadians) {
    State* s = m->find(e);
    if (!s || !s->rootFresh || !m->world.alive(e)) return false;
    translation = glm::mat3(worldMatrix(m->world, e)) * s->rootTranslation;
    yawRadians = s->rootYaw;
    s->rootTranslation = glm::vec3(0.0f);
    s->rootYaw = 0;
    s->rootFresh = false;
    return true;
}

std::string AnimationWorld::layerState(Entity e, size_t layer) const {
    const State* s = m->find(e);
    if (!s || !s->graphActive || layer >= s->graph->layers.size()) return {};
    const auto& l = s->graph->layers[layer];
    return (*l.states)[size_t(l.state)].name;
}

float AnimationWorld::layerWeight(Entity e, size_t layer) const {
    const State* s = m->find(e);
    if (!s || !s->graphActive || layer >= s->graph->layers.size()) return 0.0f;
    return animation::layerWeight(*s->graph, layer);
}

bool AnimationWorld::setLayerWeight(Entity e, size_t layer, float weight) {
    auto* graph = m->graphFor(e);
    if (!graph || layer == 0 || layer >= graph->weightOverride.size() || std::isnan(weight)) return false;
    graph->weightOverride[layer] = weight < 0 ? -1.0f : std::min(weight, 1.0f);
    return true;
}

std::shared_ptr<const AnimationGraphData> AnimationWorld::graph(Entity e) const {
    const State* s = m->find(e);
    return s && s->graphActive ? s->graph->graph : nullptr;
}

std::string AnimationWorld::graphError(Entity e) const {
    const State* s = m->find(e);
    return s && !s->graphActive ? s->graphError : std::string{};
}

AnimationStats AnimationWorld::stats() const { return m->stats; }

}   // namespace shockwave
