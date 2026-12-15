// FootIK on stairs (AN4): the Sample's CC0 mannequin walks up Tests/fixtures/animation/
// stairs.swscene on a CharacterController, with its ground rays on the physics world as a
// Play session sets them up. Whenever a foot is planted (in the walk clip it's at its
// lowest), that foot joint's height is checked against the step under it: within 3 cm of
// the step's top plus the foot's height in the clip. Without FootIK the same feet float or sink by
// a step's height, which the test also checks, so it can't pass by accident.
#include <Animation/Animation.h>
#include <Animation/AnimationWorld.h>
#include <Physics/Physics.h>

#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Pose.h>
#include <Engine/SceneFile.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {
void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

struct Walk {
    int planted = 0;   // foot-frames checked
    float worst = 0;   // largest |foot - (step + rest)| over them, metres
    float climbed = 0;   // the walker's height at the end
    int stepsUnderFeet = 0;   // distinct step heights a planted foot stood on
    int onSteps[2] = {0, 0};   // planted frames per foot on a step (not the floor or landing)
};

Walk walkUp(const fs::path& source, bool footIK) {
    const fs::path content = source / "Games/Sample/Content";
    Assets assets;
    auto model = std::make_shared<ModelAsset>();
    std::string error;
    check(loadModel(content / "models/Mannequin.glb", model->data, error), "Mannequin.glb loads: " + error);
    assets.addModel("models/Mannequin.glb", model);
    assets.setContentRoot(content);

    World world;
    std::vector<std::string> warnings;
    check(
        loadScene(world, assets, (source / "Tests/fixtures/animation/stairs.swscene").string(), error, {}, &warnings),
        "stairs.swscene loads: " + error);
    check(warnings.empty(), "stairs.swscene loads cleanly" + (warnings.empty() ? "" : ": " + warnings.front()));
    Entity walker;
    world.each<const Name>([&](Entity e, const Name& name) {
        if (name.value == "Walker") walker = e;
    });
    check(walker.valid(), "the scene has a Walker");
    if (!footIK) world.get<FootIK>(walker)->enabled = false;
    // The same clip without IK, following the walker: says when a foot is planted.
    const Entity reference = world.create();
    world.add<Transform>(reference);
    world.add<ModelRenderer>(reference, *world.get<ModelRenderer>(walker));
    world.add<Animator>(reference, *world.get<Animator>(walker));

    JobSystem jobs(2);
    PhysicsWorld physics(world, jobs, &assets);
    physics.synchronize();
    AnimationWorld animation(world, &assets, jobs);
    animation.setRaycast([&](const glm::vec3& origin, const glm::vec3& direction, float distance, Entity ignore,
                             glm::vec3& point, glm::vec3& normal) {
        const auto hit = physics.raycast(origin, direction, distance, ignore);
        if (!hit) return false;
        point = hit->point;
        normal = hit->normal;
        return true;
    });

    const ModelData& data = model->data;
    auto node = [&](const std::string& name) {
        for (size_t i = 0; i < data.nodes.size(); ++i)
            if (data.nodes[i].name == name) return i;
        throw std::runtime_error("Mannequin.glb has no " + name);
    };
    const size_t feet[2] = {node("foot_l"), node("foot_r")};

    // The clip's lowest foot heights, from one pass over it before walking.
    float lowest[2] = {1e9f, 1e9f};
    for (int i = 0; i < 120; ++i) {
        animation.update(1.0 / 60.0);
        const ModelPose& pose = *world.get<ModelPose>(reference);
        for (int side = 0; side < 2; ++side) lowest[side] = std::min(lowest[side], pose.nodes[feet[side]][3].y);
    }

    Walk walk;
    std::vector<float> stepTops;
    const double dt = 1.0 / 60.0;
    for (int frame = 0; frame < 330; ++frame) {
        world.get<CharacterController>(walker)->desiredVelocity = {0, 0, 1.2f};
        physics.step(dt);
        world.get<Transform>(reference)->position = world.get<Transform>(walker)->position;
        animation.update(dt);
        if (frame < 30) continue;   // settling onto the floor
        const glm::vec3 origin = world.get<Transform>(walker)->position;
        const ModelPose& pose = *world.get<ModelPose>(walker);
        const ModelPose& base = *world.get<ModelPose>(reference);
        for (int side = 0; side < 2; ++side) {
            if (base.nodes[feet[side]][3].y > lowest[side] + 0.01f) continue;   // swinging
            const glm::vec3 foot = origin + glm::vec3(pose.nodes[feet[side]][3]);
            const auto ground = physics.raycast(foot + glm::vec3(0, 1, 0), {0, -1, 0}, 3.0f, walker);
            check(ground.has_value(), "there is ground under every planted foot");
            // Feet near a step's edge stand half on two heights; skip the 4 cm either side.
            const auto ahead = physics.raycast(foot + glm::vec3(0, 1, 0.04f), {0, -1, 0}, 3.0f, walker);
            const auto behind = physics.raycast(foot + glm::vec3(0, 1, -0.04f), {0, -1, 0}, 3.0f, walker);
            if (!ahead || !behind || std::abs(ahead->point.y - behind->point.y) > 1e-3f) continue;
            const float wanted = ground->point.y + base.nodes[feet[side]][3].y;   // its height in the clip
            walk.worst = std::max(walk.worst, std::abs(foot.y - wanted));
            ++walk.planted;
            if (ground->point.y > 0.1f && ground->point.y < 1.4f) ++walk.onSteps[side];
            if (std::none_of(
                    stepTops.begin(), stepTops.end(), [&](float t) { return std::abs(t - ground->point.y) < 0.01f; }))
                stepTops.push_back(ground->point.y);
        }
    }
    walk.climbed = world.get<Transform>(walker)->position.y;
    walk.stepsUnderFeet = int(stepTops.size());
    return walk;
}
}   // namespace

int main(int argc, char** argv) {
    try {
        check(argc > 1, "usage: animation_stairs_test <source folder>");
        registerAnimationComponents();
        const fs::path source = argv[1];
        const Walk with = walkUp(source, true), without = walkUp(source, false);
        std::printf(
            "with FootIK: %d planted foot-frames on %d step heights, worst %.1f cm, climbed to %.2f m\n"
            "without:     %d planted foot-frames, worst %.1f cm\n",
            with.planted, with.stepsUnderFeet, with.worst * 100, with.climbed, without.planted, without.worst * 100);
        check(with.climbed > 1.4f, "the walker climbs all eight steps (" + std::to_string(with.climbed) + " m)");
        // The clip's stride is fixed, so feet land on every other step or so: four steps
        // between the floor and the landing.
        check(
            with.stepsUnderFeet >= 6, "planted feet stand on the floor, four steps and the landing (" +
                                          std::to_string(with.stepsUnderFeet) + " heights)");
        check(with.onSteps[0] > 0 && with.onSteps[1] > 0, "both feet plant on steps");
        check(with.planted >= 100, "enough planted feet to judge (" + std::to_string(with.planted) + ")");
        check(
            with.worst <= 0.03f,
            "with FootIK every planted foot is on its step, within 3 cm (worst " + std::to_string(with.worst) + " m)");
        check(
            without.worst > 0.05f,
            "without FootIK the feet miss the steps (worst " + std::to_string(without.worst) + " m)");
        std::cout << "animation stairs checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
