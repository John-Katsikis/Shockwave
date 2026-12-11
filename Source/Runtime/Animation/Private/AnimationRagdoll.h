#pragma once

// Ragdolls (AN5) for one entity: making the bodies from the current pose, reading them back
// each frame and writing the pose they give. The physics itself is a RagdollPhysics
// (Ragdoll.h). Main thread, except apply(), which runs as the "ragdoll" pose stage on a job
// worker and only reads what read() left.

#include <Animation/AnimationWorld.h>
#include <Animation/Ragdoll.h>
#include <Assets/Model.h>

#include <glm/glm.hpp>

#include <memory>
#include <span>
#include <vector>

namespace shockwave::animation {

struct RagdollRun {
    std::shared_ptr<const RagdollData> data;
    std::vector<RagdollBodyHandle> bodies;   // as data->bodies
    std::vector<glm::mat4> bodyToJoint;   // each joint relative to its body, fixed at activation
    std::vector<glm::mat4> targets;   // each body's joint in model space, as of the last read()
    std::vector<int> nodeBody;   // per model node: its body, or -1
    uint64_t order = 0;   // when it started, for the active-ragdoll limit
};

// Makes the bodies and joints at the pose `models` (model space; `previous` the frame
// before, for velocities over dt) of an entity placed at `world` (`previousWorld` before).
// False, with nothing left behind, if the physics refused a body or a joint is missing.
bool activateRagdoll(
    RagdollRun& run, RagdollPhysics& physics, std::shared_ptr<const RagdollData> data, const ModelData& model,
    std::span<const glm::mat4> models, std::span<const glm::mat4> previous, const glm::mat4& world,
    const glm::mat4& previousWorld, float dt, uint32_t group);
// Removes the bodies (physics may be null when it has gone; then only forgets them).
void releaseRagdoll(RagdollRun& run, RagdollPhysics* physics);
// The bodies' poses, as model-space joint matrices for apply().
void readRagdoll(RagdollRun& run, const RagdollPhysics& physics, const glm::mat4& world);
// Writes the bodies' joints into locals; unlisted joints follow their parents with the
// local transforms they had. False if there is nothing to apply.
bool applyRagdoll(const RagdollRun& run, const ModelData& model, std::vector<JointPose>& locals);

}   // namespace shockwave::animation
