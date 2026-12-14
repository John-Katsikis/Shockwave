#pragma once

// Ragdolls (AN5): a character goes limp and falls as physics bodies. Cosmetic: every machine
// simulates its own and they need not agree, so they never move the entity, its collider or
// anything in gameplay. See docs/Animation.md#ragdolls.
//
// A .swragdoll file (in Content) lists one body per joint and how each hangs from its parent:
//
//     swragdoll 1
//     model models/Soldier.glb
//     body pelvis capsule 0.12 0.10 mass 12          # joint, shape, sizes, mass in kg
//     body spine_02 capsule 0.14 0.12 mass 16 parent pelvis swing 25 twist 20
//     body head sphere 0.11 mass 5 parent spine_02 swing 40 twist 30
//     body calf_l capsule 0.06 0.19 mass 4 parent thigh_l hinge 0 130
//
// The Ragdoll component names the file; turning `active` on swaps the animation for the
// bodies, off brings the animation back. The animation module never talks to a physics engine
// itself: it asks a RagdollPhysics (below), which the Play session provides from the cosmetic
// physics (PX1). A game can provide its own instead, a learned controller's simulator, say.

#include <Engine/PhysicsComponents.h>
#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace shockwave {

class Assets;
struct AnimationProblem;
struct ModelData;

struct Ragdoll {
    std::string ragdoll;   // the .swragdoll, from Content
    bool active = false;   // on: physics poses the character; off: animation does
    bool enabled = true;   // off: the component does nothing, active or not
};

// One `body` line.
struct RagdollBodyData {
    std::string joint;   // a node of the model
    Collider::Shape shape = Collider::Shape::Capsule;   // Capsule, Sphere or Box
    float radius = 0.1f, halfHeight = 0.1f;   // metres
    glm::vec3 halfExtents{0.1f};
    float mass = 1.0f;   // kg
    int parent = -1;   // index of the parent body; -1 for a root
    enum class Joint { None, SwingTwist, Hinge } kind = Joint::None;
    float swing = 30.0f, twist = 20.0f;   // degrees, for SwingTwist
    float hingeMin = 0.0f, hingeMax = 90.0f;   // degrees, for Hinge
    int line = 0;
};

struct RagdollData {
    std::string model;   // the `model` line; empty if the file has none
    std::vector<RagdollBodyData> bodies;   // parents before children
};

bool parseRagdoll(const std::string& text, const std::string& shown, RagdollData& out, Diagnostic& error);
// From a file, cached and reloaded when it changes (as animation graphs are). Null and the
// reason when it can't be read.
std::shared_ptr<const RagdollData> loadRagdoll(const std::filesystem::path& path, std::string* error = nullptr);
// Joints the model lacks.
std::vector<std::string> validateRagdoll(const RagdollData& ragdoll, const ModelData& model);
// What's wrong with the Ragdoll on e: no ModelRenderer, a missing or broken file, joints the
// model lacks.
std::vector<AnimationProblem> validateRagdollComponent(const World& world, Entity e, const Assets& assets);

// ---- The physics a ragdoll runs on ----
// World space, metres. Ids are the implementation's; 0 is none.
struct RagdollBodyDesc {
    Collider::Shape shape = Collider::Shape::Capsule;   // a capsule lies along local +Y
    float radius = 0.1f, halfHeight = 0.1f;
    glm::vec3 halfExtents{0.1f};
    float mass = 1.0f;
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 linearVelocity{0.0f}, angularVelocity{0.0f};
    uint32_t group = 0;   // bodies of one ragdoll share it and don't collide with each other
};

class RagdollPhysics {
public:
    virtual ~RagdollPhysics() = default;
    virtual uint32_t addBody(const RagdollBodyDesc& body) = 0;   // lives until removed
    virtual void removeBody(uint32_t body) = 0;
    virtual bool pose(uint32_t body, glm::vec3& position, glm::quat& rotation) const = 0;
    virtual bool addImpulse(uint32_t body, const glm::vec3& impulse, const glm::vec3& worldPoint) = 0;
    virtual uint32_t addSwingTwist(
        uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& twistAxis, float swingDegrees,
        float twistDegrees) = 0;
    virtual uint32_t addHinge(
        uint32_t parent, uint32_t child, const glm::vec3& anchor, const glm::vec3& axis, float minDegrees,
        float maxDegrees) = 0;
};

// One body of a running ragdoll, for tools and controllers (AnimationWorld::ragdollBodies):
// the ids are the RagdollPhysics' own, so a controller with that physics can read the body's
// state and drive its joint.
struct RagdollBodyHandle {
    std::string joint;
    int node = -1;   // the model node it poses
    uint32_t body = 0;
    uint32_t parentJoint = 0;   // the constraint to its parent body; 0 for the root
};

}   // namespace shockwave
