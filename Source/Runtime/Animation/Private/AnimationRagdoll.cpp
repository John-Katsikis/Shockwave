// Ragdolls (AN5): see AnimationRagdoll.h.
#include "AnimationRagdoll.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>

namespace shockwave::animation {
namespace {

glm::quat rotationOf(const glm::mat4& m) {
    const glm::vec3 x(m[0]), y(m[1]), z(m[2]);
    const float lx = glm::length(x), ly = glm::length(y), lz = glm::length(z);
    if (lx < 1e-8f || ly < 1e-8f || lz < 1e-8f) return glm::quat(1, 0, 0, 0);
    // A mirrored joint (negative scale): take the reflection as a negative x scale, so the
    // rest is a proper rotation.
    const float flip = glm::dot(glm::cross(x, y), z) < 0 ? -1.0f : 1.0f;
    return glm::normalize(glm::quat_cast(glm::mat3(flip * x / lx, y / ly, z / lz)));
}

glm::mat4 compose(const JointPose& p) {
    return glm::translate(glm::mat4(1.0f), p.translation) * glm::mat4_cast(glm::normalize(p.rotation)) *
           glm::scale(glm::mat4(1.0f), p.scale);
}

// Translation, rotation and scale of an affine matrix without shear.
JointPose decompose(const glm::mat4& m, const JointPose& fallback) {
    const glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
    if (!(scale.x > 1e-8f) || !(scale.y > 1e-8f) || !(scale.z > 1e-8f)) return fallback;
    const bool mirrored = glm::dot(glm::cross(glm::vec3(m[0]), glm::vec3(m[1])), glm::vec3(m[2])) < 0;
    return {glm::vec3(m[3]), rotationOf(m), mirrored ? scale * glm::vec3(-1, 1, 1) : scale};
}

int firstChild(const ModelData& model, int node) {
    for (size_t i = size_t(node) + 1; i < model.nodes.size(); ++i)
        if (model.nodes[i].parent == node) return int(i);
    return -1;
}

int nodeNamed(const ModelData& model, const std::string& name) {
    for (size_t i = 0; i < model.nodes.size(); ++i)
        if (model.nodes[i].name == name) return int(i);
    return -1;
}

// Where a body sits for its joint: centred between the joint and its first child (a capsule
// along that line), else on the joint; turned as the joint is.
glm::mat4 bodyPlacement(const RagdollBodyData& body, const glm::mat4& joint, const glm::vec3* child) {
    glm::quat rotation = rotationOf(joint);
    glm::vec3 centre(joint[3]);
    if (child) {
        const glm::vec3 bone = *child - centre;
        if (glm::length(bone) > 1e-6f) {
            if (body.shape == Collider::Shape::Capsule) {
                const glm::vec3 up = rotation * glm::vec3(0, 1, 0);
                rotation = glm::normalize(glm::quat(glm::normalize(up), glm::normalize(bone)) * rotation);
            }
            centre += bone * 0.5f;
        }
    }
    return glm::translate(glm::mat4(1.0f), centre) * glm::mat4_cast(rotation);
}

}   // namespace

bool activateRagdoll(
    RagdollRun& run, RagdollPhysics& physics, std::shared_ptr<const RagdollData> data, const ModelData& model,
    std::span<const glm::mat4> models, std::span<const glm::mat4> previous, const glm::mat4& world,
    const glm::mat4& previousWorld, float dt, uint32_t group) {
    run = RagdollRun{};
    run.data = data;
    run.nodeBody.assign(model.nodes.size(), -1);
    const bool moving = dt > 0 && previous.size() == models.size();
    std::vector<glm::mat4> placements;
    for (size_t b = 0; b < data->bodies.size(); ++b) {
        const RagdollBodyData& body = data->bodies[b];
        const int node = nodeNamed(model, body.joint);
        if (node < 0 || size_t(node) >= models.size()) {
            releaseRagdoll(run, &physics);
            return false;
        }
        const int child = firstChild(model, node);
        auto place = [&](std::span<const glm::mat4> pose, const glm::mat4& at) {
            const glm::mat4 joint = at * pose[size_t(node)];
            const glm::vec3 childAt = child >= 0 ? glm::vec3((at * pose[size_t(child)])[3]) : glm::vec3(0.0f);
            return std::pair{joint, bodyPlacement(body, joint, child >= 0 ? &childAt : nullptr)};
        };
        const auto [joint, placement] = place(models, world);
        RagdollBodyDesc desc;
        desc.shape = body.shape;
        desc.radius = body.radius;
        desc.halfHeight = body.halfHeight;
        desc.halfExtents = body.halfExtents;
        desc.mass = body.mass;
        desc.position = glm::vec3(placement[3]);
        desc.rotation = rotationOf(placement);
        desc.group = group;
        if (moving) {
            const auto [jointBefore, before] = place(previous, previousWorld);
            (void)jointBefore;
            desc.linearVelocity = (desc.position - glm::vec3(before[3])) / dt;
            const glm::quat turn = desc.rotation * glm::inverse(rotationOf(before));
            const float angle = glm::angle(turn);
            if (angle > 1e-5f && std::isfinite(angle))
                desc.angularVelocity =
                    glm::axis(turn) * ((angle > glm::pi<float>() ? angle - glm::two_pi<float>() : angle) / dt);
        }
        RagdollBodyHandle handle;
        handle.joint = body.joint;
        handle.node = node;
        handle.body = physics.addBody(desc);
        if (!handle.body) {
            releaseRagdoll(run, &physics);
            return false;
        }
        run.nodeBody[size_t(node)] = int(b);
        run.bodies.push_back(handle);
        run.bodyToJoint.push_back(glm::inverse(placement) * joint);
        placements.push_back(placement);
        if (body.parent >= 0) {
            const glm::vec3 anchor(joint[3]);
            const glm::vec3 parentAt(world * models[size_t(run.bodies[size_t(body.parent)].node)][3]);
            glm::vec3 axis = child >= 0 ? glm::vec3((world * models[size_t(child)])[3]) - anchor : anchor - parentAt;
            if (glm::length(axis) < 1e-6f) axis = rotationOf(joint) * glm::vec3(0, 1, 0);
            const uint32_t parentBody = run.bodies[size_t(body.parent)].body;
            uint32_t constraint = 0;
            if (body.kind == RagdollBodyData::Joint::Hinge)
                constraint = physics.addHinge(
                    parentBody, handle.body, anchor, rotationOf(joint) * glm::vec3(1, 0, 0), body.hingeMin,
                    body.hingeMax);
            else
                constraint = physics.addSwingTwist(parentBody, handle.body, anchor, axis, body.swing, body.twist);
            if (!constraint) {
                releaseRagdoll(run, &physics);
                return false;
            }
            run.bodies.back().parentJoint = constraint;
        }
    }
    run.targets.resize(run.bodies.size());
    const glm::mat4 toModel = glm::inverse(world);
    for (size_t b = 0; b < run.bodies.size(); ++b) run.targets[b] = toModel * placements[b] * run.bodyToJoint[b];
    return true;
}

void releaseRagdoll(RagdollRun& run, RagdollPhysics* physics) {
    if (physics)
        for (auto it = run.bodies.rbegin(); it != run.bodies.rend(); ++it) physics->removeBody(it->body);
    run = RagdollRun{};
}

void readRagdoll(RagdollRun& run, const RagdollPhysics& physics, const glm::mat4& world) {
    const glm::mat4 toModel = glm::inverse(world);
    run.targets.resize(run.bodies.size());
    for (size_t b = 0; b < run.bodies.size(); ++b) {
        glm::vec3 position;
        glm::quat rotation;
        if (!physics.pose(run.bodies[b].body, position, rotation)) continue;   // keeps its last target
        const glm::mat4 body = glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation);
        run.targets[b] = toModel * body * run.bodyToJoint[b];
    }
}

bool applyRagdoll(const RagdollRun& run, const ModelData& model, std::vector<JointPose>& locals) {
    if (run.bodies.empty() || run.targets.size() != run.bodies.size()) return false;
    const size_t count = std::min(locals.size(), model.nodes.size());
    std::vector<glm::mat4> modelSpace(count);
    for (size_t i = 0; i < count; ++i) {
        const int parent = model.nodes[i].parent;
        const glm::mat4 above = parent >= 0 && size_t(parent) < i ? modelSpace[size_t(parent)] : glm::mat4(1.0f);
        const int body = i < run.nodeBody.size() ? run.nodeBody[i] : -1;
        if (body >= 0) {
            modelSpace[i] = run.targets[size_t(body)];
            locals[i] = decompose(glm::inverse(above) * modelSpace[i], locals[i]);
        } else {
            modelSpace[i] = above * compose(locals[i]);
        }
    }
    return true;
}

}   // namespace shockwave::animation
