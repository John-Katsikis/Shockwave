// Presentation physics (PX1): cosmetic bodies rest on the static world, expire, pass through
// moving gameplay bodies without touching them, fall on network clients too, keep to their
// budget, follow static bodies being removed, and are absent with a budget of 0. Joints hold
// together, motors drive them, and one machine replays the same steps the same way (what a
// training loop needs).
#include <Engine/Components.h>
#include <Physics/CosmeticPhysics.h>
#include <Physics/Physics.h>

#include <Core/Jobs.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;

namespace {
void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

Entity box(World& world, glm::vec3 position, glm::vec3 half, RigidBody::Motion motion) {
    const Entity e = world.create();
    world.add<Transform>(e, {position});
    Collider c;
    c.halfExtents = half;
    world.add<Collider>(e, c);
    RigidBody r;
    r.motion = motion;
    world.add<RigidBody>(e, r);
    return e;
}
Entity floorBox(World& world) { return box(world, {0, -0.5f, 0}, {20, 0.5f, 20}, RigidBody::Motion::Static); }

void steps(PhysicsWorld& physics, float seconds) {
    for (int i = 0; i < int(std::lround(seconds * 60)); ++i) physics.step(1.0 / 60);
}

CosmeticBody cosmeticBox(glm::vec3 position, float half = 0.1f, float lifetime = 8.0f) {
    CosmeticBody body;
    body.shape.halfExtents = glm::vec3(half);
    body.position = position;
    body.lifetime = lifetime;
    return body;
}
}   // namespace

int main() {
    try {
        JobSystem jobs(2);

        // ---- 1. Rests on a static floor, then expires ----
        {
            World world;
            floorBox(world);
            PhysicsWorld physics(world, jobs);
            physics.synchronize();
            CosmeticPhysics* cosmetic = physics.cosmetic();
            check(cosmetic && cosmetic->budget() == 256, "on by default with a budget of 256");
            const CosmeticId id = cosmetic->add(cosmeticBox({0, 2, 0}, 0.1f, 3.0f));
            check(id != 0 && cosmetic->count() == 1, "a box is added");
            steps(physics, 2.0f);
            glm::vec3 p;
            glm::quat q;
            check(cosmetic->pose(id, p, q), "still there after 2 s");
            check(std::abs(p.y - 0.1f) < 0.01f, "rests on the floor (y " + std::to_string(p.y) + ")");
            check(cosmetic->stats().statics == 1, "the floor is mirrored");
            steps(physics, 1.5f);
            check(!cosmetic->pose(id, p, q) && cosmetic->count() == 0, "removed when its lifetime ends");
            check(physics.bodyCount() == 1, "the gameplay system holds only the floor");
        }
        std::cout << "rest and lifetime: ok\n";

        // ---- 2. Passes through a dynamic gameplay body without moving it ----
        {
            auto run = [&](bool withCosmetic) {
                World world;
                floorBox(world);
                const Entity crate = box(world, {0, 1, 0}, {0.5f, 0.5f, 0.5f}, RigidBody::Motion::Dynamic);
                PhysicsWorld physics(world, jobs);
                physics.synchronize();
                CosmeticId id = 0;
                if (withCosmetic) {
                    CosmeticBody body = cosmeticBox({0, 3, 0}, 0.3f);
                    body.linearVelocity = {0, -10, 0};
                    body.mass = 50;
                    id = physics.cosmetic()->add(body);
                }
                steps(physics, 1.0f);
                glm::vec3 p;
                glm::quat q;
                if (withCosmetic)
                    check(physics.cosmetic()->pose(id, p, q) && p.y < 0.5f, "the cosmetic box fell through the crate");
                return *world.get<Transform>(crate);
            };
            const Transform alone = run(false), beside = run(true);
            check(
                std::memcmp(&alone.position, &beside.position, sizeof(glm::vec3)) == 0 &&
                    std::memcmp(&alone.rotation, &beside.rotation, sizeof(glm::quat)) == 0,
                "the gameplay crate is bit-identical with and without the cosmetic box");
        }
        std::cout << "gameplay untouched: ok\n";

        // ---- 3. Falls on a network client ----
        {
            World world;
            floorBox(world);
            PhysicsWorld physics(world, jobs);
            physics.setNetworkMode(PhysicsNetworkMode::Client);
            physics.synchronize();
            const CosmeticId id = physics.cosmetic()->add(cosmeticBox({0, 2, 0}));
            steps(physics, 0.5f);
            glm::vec3 p;
            glm::quat q;
            check(physics.cosmetic()->pose(id, p, q) && p.y < 1.5f, "a client's cosmetic box falls");
        }
        std::cout << "client: ok\n";

        // ---- 4. The budget: the bodies with the least lifetime go first ----
        {
            World world;
            PhysicsWorld physics(world, jobs, nullptr, PhysicsConfig{.cosmeticBodies = 4});
            CosmeticPhysics& cosmetic = *physics.cosmetic();
            std::vector<CosmeticId> ids;
            for (float lifetime : {5.0f, 1.0f, 6.0f, 2.0f, 7.0f, 8.0f})
                ids.push_back(cosmetic.add(cosmeticBox({lifetime, 5, 0}, 0.1f, lifetime)));
            check(cosmetic.count() == 4, "a budget of 4 keeps 4");
            check(!cosmetic.alive(ids[1]) && !cosmetic.alive(ids[3]), "the two with the least lifetime went");
            check(
                cosmetic.alive(ids[0]) && cosmetic.alive(ids[2]) && cosmetic.alive(ids[4]) && cosmetic.alive(ids[5]),
                "the others stay");
            // Bodies that live until removed are never evicted.
            World world2;
            PhysicsWorld physics2(world2, jobs, nullptr, PhysicsConfig{.cosmeticBodies = 2});
            CosmeticPhysics& forever = *physics2.cosmetic();
            check(
                forever.add(cosmeticBox({0, 5, 0}, 0.1f, 0)) && forever.add(cosmeticBox({1, 5, 0}, 0.1f, 0)),
                "two permanent bodies");
            check(forever.add(cosmeticBox({2, 5, 0})) == 0, "a full budget of permanent bodies refuses a third");
        }
        std::cout << "budget: ok\n";

        // ---- 5. Removing a static gameplay body removes its mirror ----
        {
            World world;
            const Entity ground = floorBox(world);
            PhysicsWorld physics(world, jobs);
            physics.synchronize();
            const CosmeticId id = physics.cosmetic()->add(cosmeticBox({0, 0.5f, 0}, 0.1f, 0));
            steps(physics, 1.0f);
            glm::vec3 p;
            glm::quat q;
            check(physics.cosmetic()->pose(id, p, q) && std::abs(p.y - 0.1f) < 0.01f, "resting on the floor");
            world.destroy(ground);
            steps(physics, 0.5f);
            check(physics.cosmetic()->pose(id, p, q) && p.y < -0.3f, "falls once the floor is gone");
            check(physics.cosmetic()->stats().statics == 0, "the mirror went with it");
        }
        std::cout << "mirror removal: ok\n";

        // ---- 6. A budget of 0: no second system ----
        {
            World world;
            floorBox(world);
            PhysicsWorld physics(world, jobs, nullptr, PhysicsConfig{.cosmeticBodies = 0});
            check(physics.cosmetic() == nullptr, "cosmetic() is null with a budget of 0");
            steps(physics, 0.25f);
        }
        std::cout << "off: ok\n";

        // ---- 7. Joints hold; motors drive; the same steps replay the same way ----
        {
            auto pendulum = [&](bool motor, std::vector<glm::vec3>* trace) {
                World world;
                if (!motor) floorBox(world);   // with a motor: in free fall, nothing else pushes the arm
                PhysicsWorld physics(world, jobs);
                physics.synchronize();
                CosmeticPhysics& c = *physics.cosmetic();
                CosmeticBody top = cosmeticBox({0, 3, 0}, 0.1f, 0);
                top.mass = 5;
                CosmeticBody arm;
                arm.shape.shape = Collider::Shape::Capsule;
                arm.shape.radius = 0.05f;
                arm.shape.halfHeight = 0.25f;
                arm.position = {0, 2.7f, 0};
                arm.lifetime = 0;
                arm.group = 7;
                top.group = 7;
                const CosmeticId a = c.add(top), b = c.add(arm);
                // Tip the arm sideways so it swings.
                CosmeticBodyState state;
                c.state(b, state);
                state.angularVelocity = {0, 0, 6};
                c.setState(b, state);
                const CosmeticJointId joint = c.addSwingTwist(a, b, {0, 2.95f, 0}, {0, -1, 0}, 60, 30);
                check(joint != 0 && c.jointAlive(joint), "a swing-twist joint is made");
                if (motor) check(c.setJointTarget(joint, glm::quat(1, 0, 0, 0), 500), "a motor target is set");
                float worst = 0;
                for (int i = 0; i < 300; ++i) {
                    physics.step(1.0 / 60);
                    glm::vec3 pa, pb;
                    glm::quat qa, qb;
                    c.pose(a, pa, qa);
                    c.pose(b, pb, qb);
                    const glm::vec3 anchorA = pa + qa * glm::vec3(0, -0.05f, 0);
                    const glm::vec3 anchorB = pb + qb * glm::vec3(0, 0.25f, 0);
                    worst = std::max(worst, glm::length(anchorA - anchorB));
                    if (trace) trace->push_back(pb);
                }
                glm::quat relative;
                check(c.jointRotation(joint, relative), "the joint's rotation reads back");
                c.remove(a);
                check(!c.jointAlive(joint), "removing a body removes its joints");
                return std::pair{worst, glm::angle(relative)};
            };
            std::vector<glm::vec3> first, second;
            const auto [gap, freeAngle] = pendulum(false, &first);
            check(gap < 0.02f, "the joint never separates by more than 2 cm (" + std::to_string(gap) + ")");
            pendulum(false, &second);
            check(
                first.size() == second.size() &&
                    std::memcmp(first.data(), second.data(), first.size() * sizeof(glm::vec3)) == 0,
                "the same steps replay bit for bit on one machine");
            const auto [motorGap, heldAngle] = pendulum(true, nullptr);
            check(motorGap < 0.02f, "the joint holds with a motor");
            check(heldAngle < 0.1f, "the motor holds the arm at its target (" + std::to_string(heldAngle) + " rad)");
        }
        std::cout << "joints and motors: ok\n";

        // ---- 8. One nonzero group: no collisions inside it; different groups collide ----
        {
            auto apart = [&](uint32_t groupA, uint32_t groupB) {
                World world;   // free fall: only the overlap can push them
                PhysicsWorld physics(world, jobs);
                physics.synchronize();
                CosmeticPhysics& c = *physics.cosmetic();
                CosmeticBody a = cosmeticBox({0, 5, 0}, 0.2f, 0), b = cosmeticBox({0.1f, 5, 0}, 0.2f, 0);
                a.group = groupA;
                b.group = groupB;
                const CosmeticId ia = c.add(a), ib = c.add(b);
                for (int i = 0; i < 30; ++i) physics.step(1.0 / 60);
                glm::vec3 pa, pb;
                glm::quat q;
                c.pose(ia, pa, q);
                c.pose(ib, pb, q);
                return std::abs(pb.x - pa.x);
            };
            check(apart(3, 3) < 0.11f, "bodies in one group pass through each other");
            check(apart(3, 4) > 0.2f, "bodies in different groups push apart");
            check(apart(0, 0) > 0.2f, "bodies in no group collide");
        }
        std::cout << "groups: ok\n";

        // ---- 9. A hinge motor reaches its target, whichever sign the quaternion has ----
        {
            World world;   // free fall: nothing but the motor turns the hinge
            PhysicsWorld physics(world, jobs);
            physics.synchronize();
            CosmeticPhysics& c = *physics.cosmetic();
            CosmeticBody top = cosmeticBox({0, 3, 0}, 0.1f, 0);
            top.mass = 5;
            top.group = 9;
            CosmeticBody arm = cosmeticBox({0, 2.7f, 0}, 0.1f, 0);
            arm.group = 9;
            const CosmeticId a = c.add(top), b = c.add(arm);
            const CosmeticJointId hinge = c.addHinge(a, b, {0, 2.85f, 0}, {0, 0, 1}, -90, 90);
            check(hinge != 0, "a hinge is made");
            const glm::quat target = glm::angleAxis(0.5f, glm::vec3(1, 0, 0));   // joint frame: x is the hinge
            check(c.setJointTarget(hinge, -target, 500), "a hinge target given as -q is accepted");
            for (int i = 0; i < 180; ++i) physics.step(1.0 / 60);
            glm::quat reached;
            check(c.jointRotation(hinge, reached), "the hinge's rotation reads back");
            const float angle = 2.0f * std::atan2(reached.x, reached.w);
            check(
                std::abs(angle - 0.5f) < 0.05f,
                "the hinge turns to 0.5 rad, not a turn away (" + std::to_string(angle) + " rad)");
        }
        std::cout << "hinge motor: ok\n";

        std::cout << "cosmetic physics checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
