// Inverse kinematics without a GPU or physics (AN4): HandIK reaches a target to 1 mm and
// points straight at one out of reach; FootIK leaves a pose alone on a flat floor at the
// rest height and stands the feet on a step up and a step down; LookAt turns the head
// within max_angle and not beyond; and switched off, all three leave the pose exactly.
// The models are built here through ModelData, so no file is needed.
#include <Animation/Animation.h>
#include <Animation/AnimationWorld.h>

#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Pose.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace shockwave;

namespace {
void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

// A chain of named nodes: each {name, parent, local offset}.
struct NodeSpec {
    const char* name;
    int parent;
    glm::vec3 offset;
};
std::shared_ptr<ModelAsset> buildModel(std::initializer_list<NodeSpec> specs) {
    auto asset = std::make_shared<ModelAsset>();
    ModelData& data = asset->data;
    for (const NodeSpec& spec : specs) {
        ModelNode node;
        node.name = spec.name;
        node.parent = spec.parent;
        node.local = glm::translate(glm::mat4(1.0f), spec.offset);
        node.world = spec.parent < 0 ? node.local : data.nodes[size_t(spec.parent)].world * node.local;
        data.nodes.push_back(node);
    }
    ModelAnimation still;
    still.name = "Still";
    still.duration = 1.0f;
    data.animations.push_back(still);
    return asset;
}

glm::vec3 at(const World& world, Entity e, size_t node) {
    return glm::vec3(world.get<ModelPose>(e)->nodes[node][3]);   // the entity sits at the origin
}

float difference(const ModelPose& a, const ModelPose& b) {
    float most = 0;
    for (size_t i = 0; i < a.nodes.size(); ++i)
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a.nodes[i][c][r] - b.nodes[i][c][r]));
    return most;
}

struct Scene {
    Assets assets;
    JobSystem jobs{2};
    World world;
    std::unique_ptr<AnimationWorld> animation;
    ModelHandle model;
    explicit Scene(std::shared_ptr<ModelAsset> asset) {
        model = assets.addModel("models/test.glb", std::move(asset));
        animation = std::make_unique<AnimationWorld>(world, &assets, jobs);
    }
    Entity add() {
        const Entity e = world.create();
        world.add<Transform>(e);
        world.add<ModelRenderer>(e, {model});
        world.add<Animator>(e, {.clip = "Still"});
        return e;
    }
    Entity marker(glm::vec3 position) {
        const Entity e = world.create();
        world.add<Transform>(e, {.position = position});
        return e;
    }
};
}   // namespace

int main() {
    try {
        registerAnimationComponents();

        // ---- 1. HandIK on a straight three-joint arm hanging from (0, 2, 0) ----
        {
            Scene scene(buildModel(
                {{"root", -1, {0, 0, 0}},
                 {"shoulder", 0, {0, 2, 0}},
                 {"elbow", 1, {0, -1, 0}},
                 {"hand", 2, {0, -1, 0}}}));
            const Entity reach = scene.add(), far = scene.add(), off = scene.add(), plain = scene.add();
            const glm::vec3 target(0.5f, 0.6f, 0.5f);
            scene.world.add<HandIK>(reach, {"hand", "elbow", "shoulder", scene.marker(target)});
            const glm::vec3 away(0.0f, 2.0f, -5.0f);
            scene.world.add<HandIK>(far, {"hand", "elbow", "shoulder", scene.marker(away)});
            scene.world.add<HandIK>(off, {"hand", "elbow", "shoulder", scene.marker(target), 1.0f, false});
            scene.animation->update(1.0 / 60.0);
            const float miss = glm::length(at(scene.world, reach, 3) - target);
            check(
                miss <= 1e-3f, "the hand reaches a target within reach to 1 mm (off by " + std::to_string(miss) + ")");
            check(
                std::abs(glm::length(at(scene.world, reach, 2) - at(scene.world, reach, 1)) - 1.0f) < 1e-4f,
                "the bones keep their length");
            const glm::vec3 shoulder = at(scene.world, far, 1), elbow = at(scene.world, far, 2),
                            hand = at(scene.world, far, 3);
            const glm::vec3 toward = glm::normalize(away - shoulder);
            check(
                glm::length(hand - (shoulder + toward * 2.0f)) < 1e-3f &&
                    glm::length(elbow - (shoulder + toward * 1.0f)) < 1e-3f,
                "out of reach, the arm is straight and points at the target");
            check(
                difference(*scene.world.get<ModelPose>(off), *scene.world.get<ModelPose>(plain)) == 0.0f,
                "HandIK switched off leaves the pose exactly");
            check(scene.animation->ikTargets(reach).size() == 1, "the target is listed for the editor");
        }
        std::cout << "hand: ok\n";

        // ---- 2. FootIK on two slightly bent legs, feet 0.1 above the model's origin ----
        auto legs = [] {
            return buildModel(
                {{"root", -1, {0, 0, 0}},
                 {"pelvis", 0, {0, 1, 0}},
                 {"hip_l", 1, {0.2f, 0, 0}},
                 {"knee_l", 2, {0, -0.45f, 0.03f}},
                 {"foot_l", 3, {0, -0.45f, -0.03f}},
                 {"hip_r", 1, {-0.2f, 0, 0}},
                 {"knee_r", 5, {0, -0.45f, 0.03f}},
                 {"foot_r", 6, {0, -0.45f, -0.03f}}});
        };
        const FootIK feet{"foot_l", "knee_l", "hip_l", "foot_r", "knee_r", "hip_r", "pelvis"};
        {
            Scene scene(legs());
            const Entity flat = scene.add(), plain = scene.add(), off = scene.add();
            scene.world.add<FootIK>(flat, feet);
            FootIK disabled = feet;
            disabled.enabled = false;
            scene.world.add<FootIK>(off, disabled);
            // A floor at y = 0 everywhere.
            scene.animation->setRaycast([](const glm::vec3& origin, const glm::vec3& direction, float distance, Entity,
                                           glm::vec3& point, glm::vec3& normal) {
                if (direction.y >= 0 || origin.y < 0 || origin.y > distance) return false;
                point = {origin.x, 0, origin.z};
                normal = {0, 1, 0};
                return true;
            });
            for (int i = 0; i < 10; ++i) scene.animation->update(1.0 / 60.0);
            check(
                difference(*scene.world.get<ModelPose>(flat), *scene.world.get<ModelPose>(plain)) < 1e-6f,
                "a flat floor at the rest height changes nothing");
            check(
                difference(*scene.world.get<ModelPose>(off), *scene.world.get<ModelPose>(plain)) == 0.0f,
                "FootIK switched off leaves the pose exactly");
        }
        {
            Scene scene(legs());
            const Entity e = scene.add();
            scene.world.add<FootIK>(e, feet);
            // A step: 0.1 up under the left foot (x > 0), 0.1 down under the right.
            scene.animation->setRaycast([](const glm::vec3& origin, const glm::vec3&, float distance, Entity,
                                           glm::vec3& point, glm::vec3& normal) {
                const float ground = origin.x > 0 ? 0.1f : -0.1f;
                if (origin.y < ground || origin.y - ground > distance) return false;
                point = {origin.x, ground, origin.z};
                normal = {0, 1, 0};
                return true;
            });
            for (int i = 0; i < 120; ++i) scene.animation->update(1.0 / 60.0);
            const float left = at(scene.world, e, 4).y, right = at(scene.world, e, 7).y,
                        pelvis = at(scene.world, e, 1).y;
            check(std::abs(left - 0.2f) < 0.01f, "the left foot stands on the step up (" + std::to_string(left) + ")");
            check(std::abs(right - 0.0f) < 0.01f, "the right foot on the step down (" + std::to_string(right) + ")");
            check(
                std::abs(pelvis - 0.9f) < 0.01f,
                "the pelvis drops for the lower foot (" + std::to_string(pelvis) + ")");
            check(scene.animation->ikTargets(e).size() == 2, "both feet's targets are listed");
            // Without a raycast (the editor) FootIK does nothing.
            scene.animation->setRaycast({});
            scene.animation->update(1.0 / 60.0);
            check(std::abs(at(scene.world, e, 4).y - 0.1f) < 1e-3f, "no raycast, no foot IK");
        }
        std::cout << "feet: ok\n";

        // ---- 3. LookAt: a head at (0, 1.7, 0) facing +Z ----
        {
            Scene scene(buildModel({{"root", -1, {0, 0, 0}}, {"head", 0, {0, 1.7f, 0}}}));
            const Entity side = scene.add(), behind = scene.add(), plain = scene.add();
            scene.world.add<LookAt>(side, {"head", {1, 1.7f, 1}});
            scene.world.add<LookAt>(behind, {"head", {0.1f, 1.7f, -1}});
            scene.animation->update(1.0 / 60.0);
            const glm::vec3 facing =
                glm::normalize(glm::mat3(scene.world.get<ModelPose>(side)->nodes[1]) * glm::vec3(0, 0, 1));
            check(
                glm::length(facing - glm::normalize(glm::vec3(1, 0, 1))) < 1e-3f,
                "the head turns to a target 45 degrees away");
            check(
                difference(*scene.world.get<ModelPose>(behind), *scene.world.get<ModelPose>(plain)) == 0.0f,
                "past max_angle the head stays as animated");
        }
        std::cout << "look: ok\n";

        std::cout << "animation IK checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
