#pragma once
// COSMETIC ONLY: not deterministic across machines, never replicated, and never to be read by
// gameplay code. Presentation physics (PX1): debris, ragdolls and other bodies that only
// look physical. Every machine, a network client included, simulates its own.
//
// A second Jolt system beside the gameplay one. It holds a mirror of every static gameplay
// body (sharing the same shapes, so the copy is one body record each) and the cosmetic
// bodies, which have no entity. Cosmetic bodies collide with the static world and with each
// other (unless they share a group), and pass through moving gameplay bodies, which they never
// move. PhysicsWorld owns it and steps it after the gameplay step; reach it as
// PhysicsWorld::cosmetic(), which is null when the budget is 0 (the off switch).
//
// It is self-contained on purpose: one public header, one source file, and a handful of hooks
// in PhysicsWorld (create, mirror statics, step). It steps on one thread with a fixed order, so
// one machine replays the same inputs the same way: what a training loop (reinforcement
// learning) needs to observe bodies, act through joint motors and step. See docs/Physics.md.
//
//     CosmeticBody box;
//     box.shape.halfExtents = {0.2f, 0.2f, 0.2f};
//     box.position = hit.point;
//     box.linearVelocity = direction * 4.0f;
//     if (CosmeticPhysics* cosmetic = physics.cosmetic()) {   // null when switched off
//         CosmeticId id = cosmetic->add(box);              // 0 when it couldn't be added
//         glm::vec3 p; glm::quat q;
//         if (cosmetic->pose(id, p, q)) ...                // false once it has gone
//     }
//
// Threading: main thread only, between steps.

#include <Engine/PhysicsComponents.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace shockwave {

class JobSystem;

// Box (halfExtents), Sphere (radius) or Capsule (radius, halfHeight; along local +Y).
struct CosmeticShape {
    Collider::Shape shape = Collider::Shape::Box;
    glm::vec3 halfExtents{0.1f};
    float radius = 0.1f, halfHeight = 0.1f;
};

struct CosmeticBody {
    CosmeticShape shape;
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 linearVelocity{0.0f}, angularVelocity{0.0f};   // m/s, radians/s
    float mass = 1.0f, friction = 0.6f, restitution = 0.1f;
    float linearDamping = 0.05f, angularDamping = 0.05f;
    float lifetime = 8.0f;   // seconds, then it's removed; 0 or less: until removed
    // Bodies with the same nonzero group never collide with each other (a ragdoll's parts).
    uint32_t group = 0;
};

using CosmeticId = uint32_t;   // a body; 0 is none
using CosmeticJointId = uint32_t;   // a constraint between two bodies; 0 is none

// Everything a body is doing, for tools and for a training loop's observations.
struct CosmeticBodyState {
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 linearVelocity{0.0f}, angularVelocity{0.0f};
    bool awake = false;   // false once it has come to rest
    float lifetime = 0;   // seconds left; 0 or less: until removed
};

struct CosmeticStats {
    uint32_t bodies = 0, budget = 0, joints = 0, statics = 0, awake = 0;
};

class CosmeticPhysics {
public:
    // budget: the most cosmetic bodies at once (1..4096). Use PhysicsWorld::cosmetic().
    explicit CosmeticPhysics(uint32_t budget);
    ~CosmeticPhysics();
    CosmeticPhysics(const CosmeticPhysics&) = delete;
    CosmeticPhysics& operator=(const CosmeticPhysics&) = delete;

    // ---- Bodies ----
    // A new body. When the budget is full, the body with the least lifetime left goes first
    // (one that lives until removed counts as the most). 0 for a bad body (non-finite,
    // non-positive size or mass).
    CosmeticId add(const CosmeticBody& body);
    void remove(CosmeticId id);
    bool alive(CosmeticId id) const;
    bool pose(CosmeticId id, glm::vec3& position, glm::quat& rotation) const;   // false once removed
    bool state(CosmeticId id, CosmeticBodyState& state) const;
    bool addImpulse(CosmeticId id, const glm::vec3& impulse);   // at the centre of mass
    bool addImpulse(CosmeticId id, const glm::vec3& impulse, const glm::vec3& worldPoint);
    bool addAngularImpulse(CosmeticId id, const glm::vec3& impulse);
    // Teleports a body (a training loop's reset). Wakes it.
    bool setState(CosmeticId id, const CosmeticBodyState& state);

    // ---- Joints (ragdolls, AN5) ----
    // Both bodies must be alive. A joint goes when either body goes.
    // Swing-twist: the child twists about twistAxis (world space, at creation) within
    // +-twistDegrees and swings away from it within swingDegrees.
    CosmeticJointId addSwingTwist(
        CosmeticId parent, CosmeticId child, const glm::vec3& worldAnchor, const glm::vec3& twistAxis,
        float swingDegrees, float twistDegrees);
    // Hinge about axis (world space, at creation), between minDegrees and maxDegrees.
    CosmeticJointId addHinge(
        CosmeticId parent, CosmeticId child, const glm::vec3& worldAnchor, const glm::vec3& axis, float minDegrees,
        float maxDegrees);
    void removeJoint(CosmeticJointId joint);
    bool jointAlive(CosmeticJointId joint) const;
    // Joint motors, for active ragdolls and learned controllers: drive the child toward a
    // rotation relative to the parent, measured from how they sat when the joint was made
    // (identity = that pose), in the joint's frame: x along the twist or hinge axis. For a
    // hinge only the angle about x counts. The motor is a spring at 10 Hz, critically
    // damped; strength is the most torque (N m) it may use. setJointMotorOff lets the joint
    // hang free again.
    bool setJointTarget(CosmeticJointId joint, const glm::quat& relativeRotation, float strength);
    bool setJointMotorOff(CosmeticJointId joint);
    // The child's rotation relative to the parent, from the same reference as above.
    bool jointRotation(CosmeticJointId joint, glm::quat& relativeRotation) const;

    // ---- Stepping (PhysicsWorld calls these; a training loop with its own world may too) ----
    void step(float seconds, const glm::vec3& gravity, int collisionSteps = 1);
    CosmeticStats stats() const;
    uint32_t count() const;   // cosmetic bodies alive
    uint32_t budget() const;

    struct Impl;

private:
    friend struct CosmeticMirrorAccess;   // PhysicsWorld's static mirror (Private/CosmeticPhysicsMirror.h)
    std::unique_ptr<Impl> m;
};

}   // namespace shockwave
