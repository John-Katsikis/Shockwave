// FootIK, HandIK and LookAt: ozz's two-bone and aim jobs on the blended pose. Each solve
// multiplies rotation corrections into the joints' local rotations, then recomputes the
// model-space matrices below the first joint it changed. See AnimationIK.h.
#include "AnimationIK.h"

#include <Assets/Model.h>
#include <Engine/Hierarchy.h>
#include <Engine/PhysicsComponents.h>

#include <ozz/animation/runtime/ik_aim_job.h>
#include <ozz/animation/runtime/ik_two_bone_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/base/maths/simd_quaternion.h>
#include <ozz/base/span.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave::animation {
namespace {

using Locals = ozz::vector<ozz::math::SoaTransform>;
using Models = ozz::vector<ozz::math::Float4x4>;

int jointOf(const ModelData& model, const ozz::animation::Skeleton& skeleton, const std::string& name) {
    if (name.empty()) return -1;
    for (size_t i = 0; i < model.nodes.size() && i < size_t(skeleton.num_joints()); ++i)
        if (model.nodes[i].name == name) return int(i);
    return -1;
}

glm::mat4 toGlm(const ozz::math::Float4x4& m) {
    glm::mat4 out;
    for (int c = 0; c < 4; ++c) ozz::math::StorePtrU(m.cols[c], &out[c][0]);
    return out;
}
ozz::math::SimdFloat4 point(const glm::vec3& v) { return ozz::math::simd_float4::Load(v.x, v.y, v.z, 1.0f); }
ozz::math::SimdFloat4 direction(const glm::vec3& v) { return ozz::math::simd_float4::Load(v.x, v.y, v.z, 0.0f); }

// One lane of a SoA transform, as plain floats.
struct Lane {
    float t[3][4], q[4][4];
};
void load(const Locals& locals, int joint, Lane& out) {
    const ozz::math::SoaTransform& soa = locals[size_t(joint / 4)];
    ozz::math::StorePtrU(soa.translation.x, out.t[0]);
    ozz::math::StorePtrU(soa.translation.y, out.t[1]);
    ozz::math::StorePtrU(soa.translation.z, out.t[2]);
    ozz::math::StorePtrU(soa.rotation.x, out.q[0]);
    ozz::math::StorePtrU(soa.rotation.y, out.q[1]);
    ozz::math::StorePtrU(soa.rotation.z, out.q[2]);
    ozz::math::StorePtrU(soa.rotation.w, out.q[3]);
}
void store(Locals& locals, int joint, const Lane& in) {
    ozz::math::SoaTransform& soa = locals[size_t(joint / 4)];
    soa.translation.x = ozz::math::simd_float4::LoadPtrU(in.t[0]);
    soa.translation.y = ozz::math::simd_float4::LoadPtrU(in.t[1]);
    soa.translation.z = ozz::math::simd_float4::LoadPtrU(in.t[2]);
    soa.rotation.x = ozz::math::simd_float4::LoadPtrU(in.q[0]);
    soa.rotation.y = ozz::math::simd_float4::LoadPtrU(in.q[1]);
    soa.rotation.z = ozz::math::simd_float4::LoadPtrU(in.q[2]);
    soa.rotation.w = ozz::math::simd_float4::LoadPtrU(in.q[3]);
}

// local rotation = local rotation * correction, as ozz's IK samples do.
void correct(Locals& locals, int joint, const ozz::math::SimdQuaternion& correction) {
    float c[4];
    ozz::math::StorePtrU(correction.xyzw, c);
    Lane lane;
    load(locals, joint, lane);
    const int l = joint % 4;
    glm::quat q(lane.q[3][l], lane.q[0][l], lane.q[1][l], lane.q[2][l]);
    q = glm::normalize(q * glm::quat(c[3], c[0], c[1], c[2]));
    lane.q[0][l] = q.x;
    lane.q[1][l] = q.y;
    lane.q[2][l] = q.z;
    lane.q[3][l] = q.w;
    store(locals, joint, lane);
}

void translate(Locals& locals, int joint, const glm::vec3& delta) {
    Lane lane;
    load(locals, joint, lane);
    const int l = joint % 4;
    for (int i = 0; i < 3; ++i) lane.t[i][l] += delta[i];
    store(locals, joint, lane);
}

// Model-space matrices of from and everything below it, again.
void recompute(const ozz::animation::Skeleton& skeleton, const Locals& locals, Models& models, int from) {
    ozz::animation::LocalToModelJob job;
    job.skeleton = &skeleton;
    job.input = ozz::make_span(locals);
    job.output = ozz::make_span(models);
    job.from = from;
    job.Run();
}

glm::vec3 position(const Models& models, int joint) { return glm::vec3(toGlm(models[size_t(joint)])[3]); }

// Bends start-mid-end so end reaches target (model space). The bend axis comes from the
// chain's current bend (else its rest pose, else model x); the pole from where the middle
// joint sits off the start-end line (else model +z).
bool twoBonePass(
    const ozz::animation::Skeleton& skeleton, const ModelData& model, Locals& locals, Models& models, int start,
    int mid, int end, const glm::vec3& target, float weight) {
    const glm::vec3 a = position(models, start), b = position(models, mid), c = position(models, end);
    // ozz bends the chain the way cross(mid_axis... ) allows: (end - mid) x (mid - start) keeps
    // the current bend's side.
    glm::vec3 axis = glm::cross(c - b, b - a);
    if (glm::length(axis) < 1e-6f) {
        const glm::vec3 ra(model.nodes[size_t(start)].world[3]), rb(model.nodes[size_t(mid)].world[3]),
            rc(model.nodes[size_t(end)].world[3]);
        axis = glm::cross(rc - rb, rb - ra);
    }
    if (glm::length(axis) < 1e-6f) axis = {1, 0, 0};
    const glm::mat4 midModel = toGlm(models[size_t(mid)]);
    const glm::mat3 midRotation(
        glm::normalize(glm::vec3(midModel[0])), glm::normalize(glm::vec3(midModel[1])),
        glm::normalize(glm::vec3(midModel[2])));
    const glm::vec3 midAxis = glm::normalize(glm::transpose(midRotation) * glm::normalize(axis));
    const glm::vec3 line = c - a;
    const float length = glm::length(line);
    glm::vec3 pole = length > 1e-6f ? b - (a + line * (glm::dot(b - a, line) / (length * length))) : glm::vec3(0);
    if (glm::length(pole) < 1e-5f) pole = {0, 0, 1};
    ozz::math::SimdQuaternion startCorrection, midCorrection;
    ozz::animation::IKTwoBoneJob job;
    job.target = point(target);
    job.mid_axis = direction(midAxis);
    job.pole_vector = direction(glm::normalize(pole));
    job.weight = std::min(weight, 1.0f);
    job.start_joint = &models[size_t(start)];
    job.mid_joint = &models[size_t(mid)];
    job.end_joint = &models[size_t(end)];
    job.start_joint_correction = &startCorrection;
    job.mid_joint_correction = &midCorrection;
    if (!job.Run()) return false;
    correct(locals, start, startCorrection);
    correct(locals, mid, midCorrection);
    recompute(skeleton, locals, models, start);
    return true;
}

// One ozz solve can land a little off when the chain starts straight (its bend axis is then a
// guess) or with single-precision maths on some CPUs (1.8 mm on Apple silicon): a fully
// weighted solve that misses by more than 1/10000 of the chain gets up to two more passes, each
// starting from the bend the last one made.
void twoBone(
    const ozz::animation::Skeleton& skeleton, const ModelData& model, Locals& locals, Models& models, int start,
    int mid, int end, const glm::vec3& target, float weight) {
    if (weight <= 0) return;
    const float chain = glm::length(position(models, mid) - position(models, start)) +
                        glm::length(position(models, end) - position(models, mid));
    for (int pass = 0; pass < 3; ++pass) {
        if (!twoBonePass(skeleton, model, locals, models, start, mid, end, target, weight)) return;
        if (weight < 1 || glm::length(position(models, end) - target) <= chain * 1e-4f) return;
    }
}

}   // namespace

bool hasIK(const World& world, Entity e) {
    const FootIK* foot = world.get<FootIK>(e);
    const HandIK* hand = world.get<HandIK>(e);
    const LookAt* look = world.get<LookAt>(e);
    return (foot && foot->enabled) || (hand && hand->enabled) || (look && look->enabled);
}

void applyIK(
    const World& world, Entity e, const ModelData& model, const ozz::animation::Skeleton& skeleton,
    const AnimationRaycast& raycast, float dt, Locals& locals, Models& models, IKState& state) {
    state.targets.clear();
    const glm::mat4 toWorld = worldMatrix(world, e);
    const glm::mat4 toModel = glm::inverse(toWorld);
    const float follow =
        dt > 0 ? 1.0f - std::exp(-std::max(world.get<FootIK>(e) ? world.get<FootIK>(e)->smoothing : 0.0f, 0.0f) * dt)
               : 1.0f;

    // ---- Feet ----
    if (const FootIK* foot = world.get<FootIK>(e); foot && foot->enabled && raycast) {
        const int pelvis = jointOf(model, skeleton, foot->pelvis);
        const int legs[2][3] = {
            {jointOf(model, skeleton, foot->leftHip), jointOf(model, skeleton, foot->leftKnee),
             jointOf(model, skeleton, foot->leftFoot)},
            {jointOf(model, skeleton, foot->rightHip), jointOf(model, skeleton, foot->rightKnee),
             jointOf(model, skeleton, foot->rightFoot)}};
        bool joints = pelvis >= 0;
        for (const auto& leg : legs)
            for (const int j : leg) joints = joints && j >= 0;
        if (joints) {
            const CharacterController* controller = world.get<CharacterController>(e);
            const float wanted = !controller || controller->grounded ? 1.0f : 0.0f;
            if (dt > 0)
                state.footWeight += std::clamp(wanted - state.footWeight, -dt / 0.15f, dt / 0.15f);
            else
                state.footWeight = wanted;
            // Metres in the world to model units, along up.
            const float scale = std::max(glm::length(glm::vec3(toWorld[1])), 1e-6f);
            // Each foot keeps its animated height above the character's floor (the model's
            // y = 0) and moves with the ground under it: a foot over a step 18 cm up is
            // raised 18 cm, mid-stride or planted alike.
            float offsets[2] = {0, 0};
            for (int side = 0; side < 2; ++side) {
                const int f = legs[side][2];
                const glm::vec3 feet = position(models, f);
                const glm::vec3 worldFoot = glm::vec3(toWorld * glm::vec4(feet, 1));
                const glm::vec3 floor = glm::vec3(toWorld * glm::vec4(feet.x, 0, feet.z, 1));
                glm::vec3 hit, normal;
                float wanted = floor.y;
                if (raycast(
                        worldFoot + glm::vec3(0, foot->rayUp, 0), {0, -1, 0}, foot->rayUp + foot->rayDown, e, hit,
                        normal))
                    wanted = hit.y;
                // A planted foot (within 3 cm of its rest height above the floor) stands on
                // the ground under it at once; a lifted one eases toward it at `smoothing`,
                // so crossing a step's edge mid-stride doesn't pop.
                const float rest = model.nodes[size_t(f)].world[3].y;
                const bool planted = (feet.y - rest) * scale <= 0.03f;
                state.ground[side] =
                    state.hasGround && !planted ? state.ground[side] + (wanted - state.ground[side]) * follow : wanted;
                offsets[side] = glm::vec3(toModel * glm::vec4(floor.x, state.ground[side], floor.z, 1)).y;
                // Under a millimetre is clip noise (ozz keeps translations at 16 bits).
                if (std::abs(offsets[side]) * scale < 1e-3f) offsets[side] = 0;
            }
            state.hasGround = true;
            const float drop = std::min(std::max(0.0f, -std::min(offsets[0], offsets[1])), foot->maxPelvisDrop / scale);
            state.pelvis += (drop - state.pelvis) * follow;
            const float w = state.footWeight;
            if (state.pelvis * w != 0.0f) {
                const int parent = skeleton.joint_parents()[size_t(pelvis)];
                const glm::mat3 parentModel = parent >= 0 ? glm::mat3(toGlm(models[size_t(parent)])) : glm::mat3(1.0f);
                translate(locals, pelvis, glm::inverse(parentModel) * glm::vec3(0, -state.pelvis * w, 0));
                recompute(skeleton, locals, models, pelvis);
            }
            const float sideOffsets[2] = {offsets[0], offsets[1]};
            for (int side = 0; side < 2; ++side) {
                const auto& leg = legs[side];
                const glm::vec3 target =
                    position(models, leg[2]) + glm::vec3(0, (sideOffsets[side] + state.pelvis) * w, 0);
                state.targets.push_back(glm::vec3(toWorld * glm::vec4(target, 1)));
                if (std::abs(sideOffsets[side] + state.pelvis) * w > 1e-6f)
                    twoBone(skeleton, model, locals, models, leg[0], leg[1], leg[2], target, 1.0f);
            }
        } else {
            state.hasGround = false;
        }
    } else {
        // Off, or no physics: when the feet come back they start from the ground under them.
        state.hasGround = false;
    }

    // ---- Hand ----
    if (const HandIK* hand = world.get<HandIK>(e);
        hand && hand->enabled && hand->target.valid() && world.alive(hand->target) && hand->weight > 0) {
        const int shoulder = jointOf(model, skeleton, hand->shoulder), elbow = jointOf(model, skeleton, hand->elbow),
                  wrist = jointOf(model, skeleton, hand->hand);
        if (shoulder >= 0 && elbow >= 0 && wrist >= 0) {
            const glm::vec3 grip(worldMatrix(world, hand->target)[3]);
            state.targets.push_back(grip);
            twoBone(
                skeleton, model, locals, models, shoulder, elbow, wrist, glm::vec3(toModel * glm::vec4(grip, 1)),
                hand->weight);
        }
    }

    // ---- Head ----
    if (const LookAt* look = world.get<LookAt>(e); look && look->enabled && look->weight > 0) {
        const int head = jointOf(model, skeleton, look->head);
        if (head >= 0) {
            // The head's forward and up in its own space: the model faces +Z with +Y up, as
            // glTF does, and the rest pose says how the head joint is turned.
            const glm::mat4& rest = model.nodes[size_t(head)].world;
            const glm::mat3 restRotation(
                glm::normalize(glm::vec3(rest[0])), glm::normalize(glm::vec3(rest[1])),
                glm::normalize(glm::vec3(rest[2])));
            const glm::vec3 forward = glm::transpose(restRotation) * glm::vec3(0, 0, 1);
            const glm::vec3 up = glm::transpose(restRotation) * glm::vec3(0, 1, 0);
            const glm::vec3 target(toModel * glm::vec4(look->target, 1));
            const glm::mat4 headModel = toGlm(models[size_t(head)]);
            const glm::vec3 facing = glm::normalize(glm::mat3(headModel) * forward);
            const glm::vec3 toTarget = target - glm::vec3(headModel[3]);
            if (glm::length(toTarget) > 1e-5f) {
                const float angle =
                    glm::degrees(std::acos(std::clamp(glm::dot(facing, glm::normalize(toTarget)), -1.0f, 1.0f)));
                // Full weight up to 70% of max_angle, fading to none at it.
                const float limit = std::max(look->maxAngle, 1e-3f);
                const float fade = std::clamp((limit - angle) / (0.3f * limit), 0.0f, 1.0f);
                if (fade > 0) {
                    state.targets.push_back(look->target);
                    ozz::math::SimdQuaternion correction;
                    ozz::animation::IKAimJob job;
                    job.target = point(target);
                    job.forward = direction(glm::normalize(forward));
                    job.up = direction(glm::normalize(up));
                    job.pole_vector = direction({0, 1, 0});
                    job.weight = std::min(look->weight, 1.0f) * fade;
                    job.joint = &models[size_t(head)];
                    job.joint_correction = &correction;
                    if (job.Run()) {
                        correct(locals, head, correction);
                        recompute(skeleton, locals, models, head);
                    }
                }
            }
        }
    }
}

}   // namespace shockwave::animation
