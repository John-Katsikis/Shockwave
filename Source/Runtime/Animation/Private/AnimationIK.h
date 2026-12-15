#pragma once

// FootIK, HandIK and LookAt (Animation.h), applied to one entity's pose after the clips and
// layers are blended. Runs on a job worker: reads the World, writes nothing but its arguments.

#include <Animation/Animation.h>
#include <Animation/AnimationWorld.h>
#include <Assets/Model.h>

#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/containers/vector.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>

#include <glm/glm.hpp>

#include <vector>

namespace shockwave::animation {

// What IK keeps between frames for one entity.
struct IKState {
    float footWeight = 1;   // fades to 0 while the character isn't grounded
    float pelvis = 0;   // smoothed pelvis drop, model space
    // The ground under each foot, smoothed in world space so that a character climbing
    // (its origin rising under a planted foot) doesn't make the foot lag behind.
    float ground[2] = {0, 0};
    bool hasGround = false;
    std::vector<glm::vec3> targets;   // world space, for the editor's "show IK targets"
};

// Whether e has an enabled FootIK, HandIK or LookAt.
bool hasIK(const World& world, Entity e);

// Applies them to locals (SoA) and models (model-space matrices, already computed from
// locals). raycast may be empty: FootIK then does nothing.
void applyIK(
    const World& world, Entity e, const ModelData& model, const ozz::animation::Skeleton& skeleton,
    const AnimationRaycast& raycast, float dt, ozz::vector<ozz::math::SoaTransform>& locals,
    ozz::vector<ozz::math::Float4x4>& models, IKState& state);

}   // namespace shockwave::animation
