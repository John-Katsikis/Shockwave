// Ragdolls (AN5) on the cosmetic physics (PX1), with a model built here through ModelData:
// .swragdoll mistakes fail with their line; a ragdoll dropped from 2 m comes to rest on the
// floor within 5 s without any joint parting from its parent by more than 5 cm; turning active
// off removes every body and brings the animation back; with cosmetic physics off, activating
// holds the last pose; a shot's impulse pushes a body; and the "ragdoll" pose stage can be
// switched off for a controller that reads the bodies itself.
#include <Animation/Animation.h>
#include <Animation/AnimationWorld.h>
#include <Animation/Ragdoll.h>
#include <GameFramework/CosmeticRagdollPhysics.h>
#include <Physics/Physics.h>

#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Pose.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {
void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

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

// root, pelvis 2 m up, spine, head, a left leg.
enum Node { Root, Pelvis, Spine, Head, HeadEnd, Thigh, Calf, Foot };
const char* kRagdoll = R"(swragdoll 1
model models/test.glb
body pelvis capsule 0.1 0.05 mass 10
body spine capsule 0.1 0.1 mass 10 parent pelvis swing 30 twist 20
body head sphere 0.1 mass 4 parent spine swing 40 twist 30
body thigh_l capsule 0.07 0.15 mass 6 parent pelvis swing 50 twist 15
body calf_l capsule 0.05 0.15 mass 4 parent thigh_l hinge 0 130
)";

int failingLine(const std::string& text) {
    RagdollData data;
    Diagnostic error;
    return parseRagdoll(text, "test.swragdoll", data, error) ? 0 : error.line;
}

struct Scene {
    fs::path content;
    Assets assets;
    JobSystem jobs{2};
    World world;
    std::unique_ptr<PhysicsWorld> physics;
    std::unique_ptr<CosmeticRagdollPhysics> bridge;
    std::unique_ptr<AnimationWorld> animation;
    Entity character;
    explicit Scene(uint32_t cosmeticBodies) {
        content = fs::temp_directory_path() / ("shockwave-ragdoll-" + std::to_string(std::random_device{}()));
        fs::create_directories(content / "Animation");
        std::ofstream(content / "Animation" / "test.swragdoll") << kRagdoll;
        assets.setContentRoot(content);
        const ModelHandle model = assets.addModel(
            "models/test.glb", buildModel(
                                   {{"root", -1, {0, 0, 0}},
                                    {"pelvis", 0, {0, 2.0f, 0}},
                                    {"spine", 1, {0, 0.3f, 0}},
                                    {"head", 2, {0, 0.3f, 0}},
                                    {"head_end", 3, {0, 0.2f, 0}},
                                    {"thigh_l", 1, {0.1f, -0.05f, 0}},
                                    {"calf_l", 5, {0, -0.45f, 0}},
                                    {"foot_l", 6, {0, -0.45f, 0}}}));
        const Entity ground = world.create();
        world.add<Transform>(ground, {glm::vec3(0, -0.5f, 0)});
        Collider floor;
        floor.halfExtents = {20, 0.5f, 20};
        world.add<Collider>(ground, floor);
        RigidBody still;
        still.motion = RigidBody::Motion::Static;
        world.add<RigidBody>(ground, still);
        character = world.create();
        world.add<Transform>(character);
        world.add<ModelRenderer>(character, {model});
        world.add<Animator>(character, {.clip = "Still"});
        world.add<Ragdoll>(character, {.ragdoll = "Animation/test.swragdoll"});
        physics = std::make_unique<PhysicsWorld>(world, jobs, &assets, PhysicsConfig{.cosmeticBodies = cosmeticBodies});
        physics->synchronize();
        bridge = std::make_unique<CosmeticRagdollPhysics>([this] { return physics->cosmetic(); });
        animation = std::make_unique<AnimationWorld>(world, &assets, jobs);
        animation->setRagdollPhysics(bridge.get());
    }
    ~Scene() {
        animation.reset();
        std::error_code ec;
        fs::remove_all(content, ec);
    }
    void tick() {
        physics->step(1.0 / 60);
        animation->update(1.0 / 60);
    }
    glm::vec3 joint(Node n) const { return glm::vec3(world.get<ModelPose>(character)->nodes[size_t(n)][3]); }
    void activate(bool on) { world.get<Ragdoll>(character)->active = on; }
};

float maxDifference(const ModelPose& a, const ModelPose& b) {
    float most = 0;
    for (size_t i = 0; i < a.nodes.size(); ++i)
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a.nodes[i][c][r] - b.nodes[i][c][r]));
    return most;
}
}   // namespace

int main() {
    try {
        registerAnimationComponents();

        // ---- 1. The file format ----
        {
            RagdollData data;
            Diagnostic error;
            check(parseRagdoll(kRagdoll, "test.swragdoll", data, error), "the test ragdoll parses: " + error.text());
            check(data.model == "models/test.glb" && data.bodies.size() == 5, "five bodies and the model");
            check(
                data.bodies[4].kind == RagdollBodyData::Joint::Hinge && data.bodies[4].hingeMax == 130 &&
                    data.bodies[1].kind == RagdollBodyData::Joint::SwingTwist && data.bodies[0].parent == -1 &&
                    data.bodies[4].parent == 3,
                "joints and parents read");
            check(failingLine("swragdoll 2\n") == 1, "a wrong version fails on line 1");
            check(failingLine("swragdoll 1\nbody a cone 1\n") == 2, "an unknown shape fails on its line");
            check(
                failingLine("swragdoll 1\nbody a sphere 0.1 parent b\nbody b sphere 0.1\n") == 2,
                "a parent named before it has a body fails");
            check(
                failingLine("swragdoll 1\nbody a sphere 0.1\nbody b sphere 0.1 parent a hinge 0 90 swing 10\n") == 3,
                "hinge with swing fails");
            check(failingLine("swragdoll 1\nbody a sphere 0.1\nbody a sphere 0.2\n") == 3, "a joint twice fails");
            check(failingLine("swragdoll 1\nbody a capsule 0.1\n") == 2, "a capsule without its half height fails");
            check(failingLine("swragdoll 1\nbody a sphere 0.1 swing 10\n") == 2, "swing without a parent fails");
            check(
                failingLine("swragdoll 1\nmodel models/My Soldier.glb\nbody a sphere 0.1\n") == 2,
                "a model path with a space fails instead of being cut short");
            check(
                failingLine("swragdoll 1\nmodel a.glb\nmodel b.glb\nbody a sphere 0.1\n") == 3,
                "a second model line fails");
            check(
                failingLine("swragdoll 1\nbody a sphere 0.1\nbody b sphere 0.1 parent a parent zz\n") == 3,
                "a second parent fails");
        }
        std::cout << "format: ok\n";

        // ---- 2. Dropped from 2 m: comes to rest, joints hold ----
        {
            Scene scene(256);
            for (int i = 0; i < 3; ++i) scene.tick();
            check(std::abs(scene.joint(Pelvis).y - 2.0f) < 1e-3f, "animated, the pelvis is 2 m up");
            const uint32_t before = scene.physics->cosmetic()->count();
            scene.activate(true);
            const float rest[][3] = {
                {Pelvis, Spine, 0.3f}, {Spine, Head, 0.3f}, {Pelvis, Thigh, 0.1118f}, {Thigh, Calf, 0.45f}};
            float worst = 0;
            glm::vec3 settledFrom(0.0f);
            for (int i = 0; i < 300; ++i) {
                scene.tick();
                for (const auto& pair : rest) {
                    const float length = glm::length(scene.joint(Node(int(pair[1]))) - scene.joint(Node(int(pair[0]))));
                    worst = std::max(worst, std::abs(length - pair[2]));
                }
                if (i == 269) settledFrom = scene.joint(Pelvis);
            }
            check(scene.physics->cosmetic()->count() == before + 5, "one cosmetic body per body line");
            check(worst < 0.05f, "no joint parts from its parent by more than 5 cm (" + std::to_string(worst) + ")");
            const glm::vec3 pelvis = scene.joint(Pelvis);
            check(pelvis.y < 0.5f, "the body fell (pelvis at " + std::to_string(pelvis.y) + ")");
            float lowest = 1e9f;
            for (Node n : {Pelvis, Spine, Head, Thigh, Calf, Foot}) lowest = std::min(lowest, scene.joint(n).y);
            check(
                lowest > -0.03f, "it lies on the floor, not through it (lowest joint " + std::to_string(lowest) + ")");
            check(glm::length(pelvis - settledFrom) < 0.01f, "at rest within 5 s");
            check(scene.animation->stats().ragdolls == 1, "one ragdoll running");

            // Bodies for controllers, and a shot's push.
            const auto bodies = scene.animation->ragdollBodies(scene.character);
            check(
                bodies.size() == 5 && bodies[0].joint == "pelvis" && bodies[0].parentJoint == 0 &&
                    bodies[4].parentJoint != 0 && bodies[2].node == Head,
                "the bodies are listed with their joints");
            const glm::vec3 head = scene.joint(Head);
            check(scene.animation->addRagdollImpulse(scene.character, "head", {30, 20, 0}), "an impulse on the head");
            check(
                !scene.animation->addRagdollImpulse(scene.character, "foot_l", {1, 0, 0}),
                "no impulse for a joint without a body");
            for (int i = 0; i < 10; ++i) scene.tick();
            check(glm::length(scene.joint(Head) - head) > 0.05f, "the impulse moved the head");

            // The pose stage off: the bodies run, the pose holds, for a controller of one's own.
            check(scene.animation->setPoseStageEnabled("ragdoll", false), "the ragdoll stage turns off");
            scene.tick();
            const ModelPose held = *scene.world.get<ModelPose>(scene.character);
            for (int i = 0; i < 10; ++i) scene.tick();
            check(
                maxDifference(held, *scene.world.get<ModelPose>(scene.character)) == 0.0f &&
                    scene.physics->cosmetic()->count() == before + 5,
                "with the stage off, the bodies stay and the pose holds");
            scene.animation->setPoseStageEnabled("ragdoll", true);

            // Off again: bodies go, the animation comes back.
            scene.activate(false);
            scene.tick();
            check(scene.physics->cosmetic()->count() == before, "turning active off removes every body");
            check(std::abs(scene.joint(Pelvis).y - 2.0f) < 1e-3f, "and the animation plays again");
            check(scene.animation->stats().ragdolls == 0, "no ragdoll running");
        }
        std::cout << "drop and rest: ok\n";

        // ---- 3. Cosmetic physics off: activating holds the last pose ----
        {
            Scene scene(0);
            for (int i = 0; i < 3; ++i) scene.tick();
            const ModelPose before = *scene.world.get<ModelPose>(scene.character);
            scene.activate(true);
            for (int i = 0; i < 30; ++i) scene.tick();
            check(
                maxDifference(before, *scene.world.get<ModelPose>(scene.character)) == 0.0f,
                "with cosmetic physics off the character holds its last pose");
            check(scene.animation->ragdollBodies(scene.character).empty(), "and has no bodies");
        }
        std::cout << "off: ok\n";

        // ---- 4. Switched off: the component does nothing ----
        {
            Scene scene(256);
            scene.world.get<Ragdoll>(scene.character)->enabled = false;
            scene.activate(true);
            for (int i = 0; i < 30; ++i) scene.tick();
            check(
                scene.physics->cosmetic()->count() == 0 && std::abs(scene.joint(Pelvis).y - 2.0f) < 1e-3f,
                "a disabled Ragdoll leaves the animation alone");
            const auto problems = validateRagdollComponent(scene.world, scene.character, scene.assets);
            check(problems.empty(), "nothing to report for a disabled Ragdoll");
            scene.world.get<Ragdoll>(scene.character)->enabled = true;
            scene.world.get<Ragdoll>(scene.character)->ragdoll = "Animation/missing.swragdoll";
            check(
                !validateRagdollComponent(scene.world, scene.character, scene.assets).empty(),
                "a missing file is reported");
            scene.world.remove<Animator>(scene.character);
            const auto unanimated = validateRagdollComponent(scene.world, scene.character, scene.assets);
            check(
                !unanimated.empty() && unanimated[0].message.find("Animator") != std::string::npos,
                "a Ragdoll without an Animator or graph is reported");
        }
        std::cout << "disabled: ok\n";

        std::cout << "ragdoll checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
