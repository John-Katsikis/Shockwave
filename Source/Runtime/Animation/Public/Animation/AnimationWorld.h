#pragma once

// AnimationWorld: plays every Animator in a World, and game code's way into animation
// during Play, as game.animation(). One per Play session, like AudioWorld; the editor
// keeps one more to show Animators while editing.
//
//     game.animation().play(hero, "Run");          // cross-fades over the Animator's blend_time
//     game.animation().play(hero, "Jump", 0.1f);   // ...or over 0.1 s
//     if (game.animation().finished(hero)) ...     // a clip that doesn't loop reached its end
//     glm::mat4 hand;
//     if (game.animation().jointTransform(hero, "hand_r", hand)) sword.setTransform(hand);
//
// Calls with an entity that has no Animator (or whose model has no such clip) do nothing
// and return false.
//
// Threading: main thread only (GameMode::beginPlay, frame, fixedUpdate, endPlay), never
// from systems. update() spreads the sampling across the job system.

#include <Animation/Animation.h>
#include <Animation/Ragdoll.h>
#include <Engine/EntityRef.h>
#include <Engine/Subsystem.h>
#include <Engine/World.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class JobSystem;
struct AnimationGraphData;
struct ModelData;

// A ray into the game's world for FootIK: true with the hit point and normal. Installed by
// the Play session from physics; may be called from job workers between physics steps.
using AnimationRaycast = std::function<bool(
    const glm::vec3& origin, const glm::vec3& direction, float maxDistance, Entity ignore, glm::vec3& point,
    glm::vec3& normal)>;

// ---- Pose stages ----
// A pose stage changes an entity's pose after its clips and graph layers are blended and
// before the pose is final (ModelPose: what skinning, attachments and jointTransform read).
// The built-in IK (FootIK, HandIK, LookAt) is the stage named "ik". A game can add its own,
// such as a learned (neural) pose model or a custom solver, and turn "ik" off to replace it:
//
//     game.animation().setPoseStageEnabled("ik", false);
//     game.animation().addPoseStage("neural", [&](AnimationPoseContext& pose) {
//         if (!pose.world.has<MyBrain>(pose.entity)) return false;   // not ours: untouched
//         for (size_t i = 0; i < pose.locals.size(); ++i) pose.locals[i].rotation = ...;
//         return true;   // the locals changed
//     });
//
// Stages run in order (lowest first, then in the order they were added; "ik" is at 0), on
// job workers, for many entities at once: a stage must be safe to call from several threads
// and may read the World but not change it. Poses never go over the network; each peer runs
// its own stages.

// One joint's transform relative to its parent.
struct JointPose {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// One entity's pose, as a stage sees it. Joints are the model's nodes, by index
// (model.nodes[i].name, .parent).
struct AnimationPoseContext {
    const World& world;
    Entity entity;
    const ModelData& model;
    float dt;   // seconds since the last update; 0 in the editor's still view
    std::span<JointPose> locals;   // change these, then return true
    std::span<const glm::mat4> modelSpace;   // each joint in model space, from locals as given
    const AnimationRaycast* raycast;   // the Play session's rays, or null outside Play
};

// Returns whether it changed locals (false leaves the pose exactly as it was).
using AnimationPoseStage = std::function<bool(AnimationPoseContext& pose)>;

// A stage as listed by poseStages(), for tools.
struct AnimationPoseStageInfo {
    std::string name;
    int order = 0;
    bool enabled = true;
    bool builtIn = false;
};

// Per-frame cost and size, for the Stats window and tools.
struct AnimationStats {
    uint32_t animators = 0;   // Animators posed last update
    uint32_t joints = 0;   // joints (model nodes) posed
    uint32_t blending = 0;   // Animators and graphs mid cross-fade
    uint32_t graphs = 0;   // entities posed by an AnimationGraph
    uint32_t sampled = 0;   // clips sampled last update
    uint32_t rigs = 0;   // models with a skeleton built for animation
    uint32_t ragdolls = 0;   // ragdolls running (at most 16)
    float updateMs = 0;   // the last update, sampling on all cores included
};

class AnimationWorld final : public Subsystem {
public:
    // assets: where models come from; null in tools without any (nothing animates).
    AnimationWorld(World& world, const Assets* assets, JobSystem& jobs);
    ~AnimationWorld() override;
    AnimationWorld(const AnimationWorld&) = delete;
    AnimationWorld& operator=(const AnimationWorld&) = delete;

    // Once per frame, before rendering: moves every playing Animator on by dt seconds
    // (times its speed) and poses its model. dt 0 holds everything still, finishes
    // cross-fades at once, and shows each Animator at its time: the editor's view.
    void update(double dt);
    // Forgets where every Animator had got to: the next update starts each from its time.
    void restart();

    // ---- Game code ----
    // Cross-fades to clip over blendTime seconds (negative: the Animator's blend_time) and
    // plays it from the start. Already playing it: nothing changes. False if the model
    // has no such clip.
    bool play(Entity entity, std::string_view clip, float blendTime = -1.0f);
    bool play(const EntityRef& entity, std::string_view clip, float blendTime = -1.0f) {
        return play(entity.entity(), clip, blendTime);
    }
    // Holds the current pose (playing off).
    bool stop(Entity entity);
    bool stop(const EntityRef& entity) { return stop(entity.entity()); }
    // Seconds into the clip that's playing, and that clip's name and length.
    float time(Entity entity) const;
    std::string clip(Entity entity) const;
    float duration(Entity entity) const;
    // A clip that doesn't loop has reached its end (or start, playing backwards).
    bool finished(Entity entity) const;
    bool finished(const EntityRef& entity) const { return finished(entity.entity()); }
    // The clips of the entity's model, in file order.
    std::vector<std::string> clips(Entity entity) const;
    // Where a joint (any node of the model, by name) is in the world this frame. For
    // holding a sword in a hand, or a camera on a head. False if there's no such joint.
    bool jointTransform(Entity entity, std::string_view joint, glm::mat4& world) const;

    // ---- Animation graphs (AnimationGraph.h) ----
    // Set a parameter of the entity's graph. Write them from the main thread, before the
    // frame's update (GameMode::frame, fixedUpdate). A trigger is true for the next
    // evaluation only. False when the entity has no playing graph, or the graph has no such
    // parameter of that type.
    bool setFloat(Entity e, std::string_view param, float value);
    bool setBool(Entity e, std::string_view param, bool value);
    bool trigger(Entity e, std::string_view param);
    float param(Entity e, std::string_view name) const;   // its value; bools and triggers 0 or 1
    std::string state(Entity e) const;   // the current state's name; empty without a graph
    float stateTime(Entity e) const;   // seconds in the current state
    // Events (event lines in the graph) the entity's clips crossed in the last update, in
    // order. Cleared at the start of each update; none while the editor shows a still pose.
    std::span<const AnimationEvent> events(Entity e) const;
    // Root motion (a root_motion line): the root's movement since the last call, in world
    // space (by the entity's Transform), and its turn about +Y in radians; then clears it.
    // False, leaving both alone, when no update has run since the last call.
    bool consumeRootMotion(Entity e, glm::vec3& translation, float& yawRadians);
    // FootIK's rays (main thread, before Play's first frame). Without one, FootIK does nothing.
    void setRaycast(AnimationRaycast raycast);
    // Where e's IK reached for in the last update, in world space: feet, hand, look target.
    std::vector<glm::vec3> ikTargets(Entity e) const;
    // Pose stages (above). Main thread, never during update(). addPoseStage replaces a
    // stage of the same name (the built-in "ik" can't be replaced, only turned off) and
    // returns false for an empty name or stage.
    bool addPoseStage(std::string name, AnimationPoseStage stage, int order = 0);
    bool removePoseStage(std::string_view name);   // false if none; "ik" can't be removed
    bool setPoseStageEnabled(std::string_view name, bool enabled);   // false if none
    std::vector<AnimationPoseStageInfo> poseStages() const;   // in the order they run
    // ---- Ragdolls (Ragdoll.h, AN5) ----
    // The physics ragdolls run on (main thread, before Play's first frame). The Play session
    // gives the cosmetic physics; without one a Ragdoll that turns active holds its last pose.
    // Changing it removes every running ragdoll's bodies.
    void setRagdollPhysics(RagdollPhysics* physics);
    // Forgets running ragdolls without removing their bodies, for when the physics they ran on
    // has gone (a save loaded); active ones start again from their held pose.
    void forgetRagdolls();
    // Pushes the body of a running ragdoll's joint (a shot's hit). False without one.
    bool addRagdollImpulse(Entity e, std::string_view joint, const glm::vec3& impulse);
    // A running ragdoll's bodies, joints and constraints, in file order (empty without one),
    // for tools and controllers that drive the bodies themselves.
    std::vector<RagdollBodyHandle> ragdollBodies(Entity e) const;
    // Layers, 0 being the base and 1.. the graph's layers in file order: the current state's
    // name (empty when there's no such layer) and the weight in use (0..1).
    std::string layerState(Entity e, size_t layer) const;
    float layerWeight(Entity e, size_t layer) const;
    // The editor's weight slider: plays the layer at this weight instead of the file's
    // (negative: back to the file's). Not saved. False when there's no such layer.
    bool setLayerWeight(Entity e, size_t layer, float weight);
    // The graph the entity plays (null without one), and why its file didn't load.
    std::shared_ptr<const AnimationGraphData> graph(Entity e) const;
    std::string graphError(Entity e) const;

    AnimationStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

}   // namespace shockwave
