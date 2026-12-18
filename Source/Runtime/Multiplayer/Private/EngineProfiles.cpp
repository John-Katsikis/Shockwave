// The engine's replication profiles (engine.pose.v1, engine.rigidbody.v1,
// engine.destructible.v1) and its game events (engine.destructible_broken).
#include <Multiplayer/Replication.h>

#include <Engine/Components.h>
#include <Engine/Destructible.h>
#include <Engine/PhysicsComponents.h>

#include <algorithm>
#include <cmath>

namespace shockwave::net {

namespace {

enum PoseField : size_t { kPosition, kRotation, kLinear, kAngular, kFlags };

const char* capturePose(const World& world, Entity e, const ReplicationContext&, ProfileValue& out) {
    return capturePoseFields(world, e, out);
}

void applyPose(World& world, Entity e, const ReplicationContext&, const ProfileValue& value) {
    applyPoseFields(world, e, value);
}

// engine.destructible.v1 (DS2, DS3): broken and the damage stage. The prop's own code
// hides it when broken turns true and shows the stage's model (DestructibleWorld); a client
// never breaks or damages one itself.
const char* captureDestructible(const World& world, Entity e, const ReplicationContext&, ProfileValue& out) {
    const Destructible* d = world.get<Destructible>(e);
    if (!d) return "the entity has no Destructible";
    out.fields[0].u = d->broken ? 1 : 0;
    out.fields[1].u = uint64_t(std::clamp(d->stage, 0, 3));
    return nullptr;
}

void applyDestructible(World& world, Entity e, const ReplicationContext&, const ProfileValue& value) {
    if (Destructible* d = world.get<Destructible>(e)) {
        d->broken = value.fields[0].u != 0;
        d->stage = int(value.fields[1].u);
    }
}

}   // namespace

// Network roots are unparented (--check), so their Transform is their world pose.
const char* capturePoseFields(const World& world, Entity e, ProfileValue& out) {
    const Transform* t = world.get<Transform>(e);
    if (!t) return "the entity has no Transform";
    setVec3(out.fields[kPosition], t->position.x, t->position.y, t->position.z);
    setQuat(out.fields[kRotation], t->rotation.x, t->rotation.y, t->rotation.z, t->rotation.w);
    glm::vec3 linear{0.0f}, angular{0.0f};
    uint8_t flags = 0;
    if (const RigidBody* body = world.get<RigidBody>(e)) {
        linear = body->linearVelocity;
        angular = body->angularVelocity;
    } else if (const CharacterController* character = world.get<CharacterController>(e)) {
        linear = character->velocity;
        if (character->grounded) flags |= PoseState::kGrounded;
    }
    setVec3(out.fields[kLinear], linear.x, linear.y, linear.z);
    setVec3(out.fields[kAngular], angular.x, angular.y, angular.z);
    out.fields[kFlags].u = flags;
    return nullptr;
}

void applyPoseFields(World& world, Entity e, const ProfileValue& value) {
    Transform* t = world.get<Transform>(e);
    if (!t) return;
    const auto& p = value.fields[kPosition].f;
    const auto& r = value.fields[kRotation].f;
    t->position = {p[0], p[1], p[2]};
    // Validated to length 0.99..1.01; stored exactly unit length.
    t->rotation = glm::normalize(glm::quat(r[3], r[0], r[1], r[2]));
    const auto& l = value.fields[kLinear].f;
    const auto& a = value.fields[kAngular].f;
    if (RigidBody* body = world.get<RigidBody>(e)) {
        body->linearVelocity = {l[0], l[1], l[2]};
        body->angularVelocity = {a[0], a[1], a[2]};
    } else if (CharacterController* character = world.get<CharacterController>(e)) {
        character->velocity = {l[0], l[1], l[2]};
        character->grounded = (value.fields[kFlags].u & PoseState::kGrounded) != 0;
    }
}

void registerEngineReplication(ReplicationRegistry& registry) {
    std::string why;
    ReplicationProfile pose;
    pose.id = kProfilePose;
    pose.name = "engine.pose.v1";
    pose.fields = poseFields();
    pose.requiredComponents = {"Transform"};
    pose.capture = capturePose;
    pose.apply = applyPose;
    if (!registry.addProfile(std::move(pose), why)) SW_LOG(LogNetwork, Error, "{}", why);

    ReplicationProfile body;
    body.id = kProfileRigidBody;
    body.name = "engine.rigidbody.v1";
    body.fields = poseFields();
    body.requiredComponents = {"Transform", "RigidBody", "Collider"};
    body.capture = capturePose;
    body.apply = applyPose;
    if (!registry.addProfile(std::move(body), why)) SW_LOG(LogNetwork, Error, "{}", why);

    // Destructible props that matter to gameplay (DS2, docs/Destruction.md).
    ReplicationProfile destructible;
    destructible.id = kProfileDestructible;
    destructible.name = "engine.destructible.v1";
    destructible.fields = {
        netInt("broken", NetFieldType::Bool, 0, 1, NetFieldRole::State),
        netInt("stage", NetFieldType::U8, 0, 3, NetFieldRole::State)};
    destructible.requiredComponents = {"Transform", "Destructible"};
    destructible.capture = captureDestructible;
    destructible.apply = applyDestructible;
    if (!registry.addProfile(std::move(destructible), why)) SW_LOG(LogNetwork, Error, "{}", why);

    EventDesc broken;
    broken.id = kEventDestructibleBroken;
    broken.name = "engine.destructible_broken";
    broken.payload = {
        netVec3("point", 32768, NetFieldRole::Position), netVec3("direction", 2, NetFieldRole::None),
        netVec3("position", 32768, NetFieldRole::Position)};
    if (!registry.addEvent(std::move(broken), why)) SW_LOG(LogNetwork, Error, "{}", why);
}

}   // namespace shockwave::net
