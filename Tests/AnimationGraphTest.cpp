// Animation graphs without a GPU (AN1): the .swanim grammar and its line numbers, 1D
// blends that keep clips in phase, transitions and cross-fades, triggers, determinism, and
// the off switch. Uses the Sample's Fox.glb (clips Survey, Walk, Run).
#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <Animation/AnimationWorld.h>

#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Pose.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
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

float difference(const glm::mat4& a, const glm::mat4& b) {
    float most = 0;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) most = std::max(most, std::abs(a[c][r] - b[c][r]));
    return most;
}

float difference(const ModelPose& a, const ModelPose& b) {
    float most = 0;
    for (size_t i = 0; i < a.nodes.size(); ++i) most = std::max(most, difference(a.nodes[i], b.nodes[i]));
    return most;
}

// The line a parse error is reported on, or 0 if it parsed.
int errorLine(const std::string& text) {
    AnimationGraphData graph;
    Diagnostic error;
    if (parseAnimationGraph(text, "test.swanim", graph, error)) return 0;
    std::cout << "  expected error: " << error.text() << "\n";
    return error.line;
}

struct Local {
    glm::vec3 t, s;
    glm::quat r;
};
Local decompose(const glm::mat4& m) {
    Local l;
    l.t = glm::vec3(m[3]);
    l.s = {glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))};
    const glm::mat3 rotation(glm::vec3(m[0]) / l.s.x, glm::vec3(m[1]) / l.s.y, glm::vec3(m[2]) / l.s.z);
    l.r = glm::normalize(glm::quat_cast(rotation));
    return l;
}
glm::mat4 compose(const Local& l) {
    return glm::translate(glm::mat4(1.0f), l.t) * glm::mat4_cast(l.r) * glm::scale(glm::mat4(1.0f), l.s);
}

const char* kGraph = R"(swanim 1
model models/Fox.glb
param speed float 0
param grounded bool true
param jump trigger
state Idle clip "Survey" loop
state Move blend speed
  point 0 "Survey"
  point 1.6 "Walk"
  point 5.5 "Run"
state Jump clip "Run" loop
start Idle
transition Idle Move when speed > 0.1 blend 0.2
transition Move Idle when speed < 0.1 blend 0.25
transition any Jump when jump blend 0.1
transition Jump Idle when not grounded blend 0
)";

struct Rig {
    Assets assets;
    ModelHandle fox;
    JobSystem jobs{2};
    World world;
    std::unique_ptr<AnimationWorld> animation;

    Rig(const fs::path& foxFile, const fs::path& content) {
        auto asset = std::make_shared<ModelAsset>();
        std::string error;
        check(loadModel(foxFile, asset->data, error), "Fox.glb doesn't load: " + error);
        fox = assets.addModel("models/Fox.glb", asset);
        assets.setContentRoot(content);
        animation = std::make_unique<AnimationWorld>(world, &assets, jobs);
    }
    Entity add(const std::string& graph, bool enabled = true, bool animator = true) {
        const Entity e = world.create();
        world.add<Transform>(e);
        world.add<ModelRenderer>(e, {fox});
        if (animator) world.add<Animator>(e, {.clip = "Survey"});
        if (!graph.empty()) world.add<AnimationGraph>(e, {graph, enabled});
        return e;
    }
};
}   // namespace

int main(int argc, char** argv) {
    try {
        check(argc > 1, "usage: animation_graph_test <source folder>");
        const fs::path fox = fs::path(argv[1]) / "Games/Sample/Content/models/Fox.glb";
        const fs::path content = fs::temp_directory_path() / "shockwave-animation-graph-test";
        fs::create_directories(content / "Animation");
        std::ofstream(content / "Animation/fox.swanim") << kGraph;
        const char* blendOnly = R"(swanim 1
param speed float 0.8
state Move blend speed
  point 0 "Survey"
  point 1.6 "Walk"
start Move
)";
        std::ofstream(content / "Animation/blend.swanim") << blendOnly;
        registerAnimationComponents();

        // ---- 1. Grammar errors name their line ----
        check(errorLine(kGraph) == 0, "the example graph parses");
        check(errorLine("swanim 1\nstate A clip \"Survey\" loop\nstart A\nwobble\n") == 4, "unknown word: line 4");
        check(errorLine("swanim 1\nstate A blend nope\n  point 0 \"Survey\"\n") == 2, "unknown parameter: line 2");
        check(
            errorLine(
                "swanim 1\nparam s float 0\nstate A blend s\n  point 1 \"Survey\"\n  point 1 \"Walk\"\nstart A\n") == 5,
            "non-increasing points: line 5");
        check(errorLine("swanim 1\nstate A clip \"Survey\" loop\n") != 0, "a missing start is an error");
        check(errorLine("swanim 1\nstate A clip \"Survey\" loop\nstart A\nstart A\n") == 4, "two start lines: line 4");
        check(errorLine("swanim 2\n") == 1, "an unknown version: line 1");
        check(
            errorLine(
                "swanim 1\nparam s float 0\nstate A clip \"Survey\" loop\nstart A\ntransition A A when s blend 0\n") ==
                5,
            "a float condition without a comparison: line 5");
        {
            AnimationGraphData graph;
            Diagnostic error;
            check(parseAnimationGraph(kGraph, "fox.swanim", graph, error), "parses");
            ModelData model;
            check(loadModel(fox, model, error.message), "loads");
            check(validateAnimationGraph(graph, model).empty(), "the example graph fits Fox.glb");
            graph.states[0].clip = "Dance";
            const auto problems = validateAnimationGraph(graph, model);
            check(
                problems.size() == 1 && problems[0].message.find("Survey, Walk, Run") != std::string::npos,
                "a clip the model lacks lists the clips it has");
        }
        std::cout << "grammar: ok\n";

        // ---- 2. A 1D blend is the two clips at the same phase, blended 50/50 ----
        {
            Rig rig(fox, content);
            const Entity blend = rig.add("Animation/blend.swanim");
            const Entity survey = rig.add("");
            const Entity walk = rig.add("");
            rig.animation->update(0.0);
            check(rig.animation->state(blend) == "Move", "the blend graph plays Move");
            const float dt = 0.3f;
            rig.animation->update(dt);   // speed 0.8: halfway between the points
            const ModelData& data = rig.assets.model(rig.fox)->data;
            const float ds = findAnimation(data, "Survey")->duration, dw = findAnimation(data, "Walk")->duration;
            const float phase = dt / (0.5f * ds + 0.5f * dw);
            rig.world.get<Animator>(survey)->time = phase * ds;
            *rig.world.get<Animator>(walk) = {.clip = "Walk", .playing = false, .time = phase * dw};
            rig.world.get<Animator>(survey)->playing = false;
            const ModelPose got = *rig.world.get<ModelPose>(blend);
            rig.animation->update(0.0);   // the two Animators show their times
            const ModelPose& a = *rig.world.get<ModelPose>(survey);
            const ModelPose& b = *rig.world.get<ModelPose>(walk);
            std::vector<glm::mat4> expected(data.nodes.size());
            for (size_t i = 0; i < data.nodes.size(); ++i) {
                const int parent = data.nodes[i].parent;
                const glm::mat4 la = parent < 0 ? a.nodes[i] : glm::inverse(a.nodes[size_t(parent)]) * a.nodes[i];
                const glm::mat4 lb = parent < 0 ? b.nodes[i] : glm::inverse(b.nodes[size_t(parent)]) * b.nodes[i];
                Local x = decompose(la), y = decompose(lb), mixed;
                if (glm::dot(x.r, y.r) < 0) y.r = -y.r;
                mixed.t = 0.5f * (x.t + y.t);
                mixed.s = 0.5f * (x.s + y.s);
                mixed.r = glm::normalize(glm::quat(
                    0.5f * (x.r.w + y.r.w), 0.5f * (x.r.x + y.r.x), 0.5f * (x.r.y + y.r.y), 0.5f * (x.r.z + y.r.z)));
                expected[i] = parent < 0 ? compose(mixed) : expected[size_t(parent)] * compose(mixed);
            }
            // Three joints both clips move.
            int compared = 0;
            for (size_t i = 0; i < data.nodes.size() && compared < 3; ++i) {
                if (difference(a.nodes[i], b.nodes[i]) < 1e-3f) continue;
                const float off = difference(got.nodes[i], expected[i]);
                check(
                    off <= 1e-4f,
                    "joint " + data.nodes[i].name + " is the 50/50 blend (off by " + std::to_string(off) + ")");
                ++compared;
            }
            check(compared == 3, "three joints differ between Survey and Walk");
        }
        std::cout << "blend: ok\n";

        // ---- 3. Transitions and cross-fades; 4. triggers ----
        {
            Rig rig(fox, content);
            const Entity e = rig.add("Animation/fox.swanim");
            rig.animation->update(1.0 / 60.0);
            check(rig.animation->state(e) == "Idle", "starts Idle");
            check(rig.animation->setFloat(e, "speed", 2.0f), "speed is a float parameter");
            check(!rig.animation->setFloat(e, "grounded", 1.0f), "grounded isn't a float");
            check(!rig.animation->setBool(e, "nope", true), "no such parameter");
            rig.animation->update(1.0 / 60.0);
            check(rig.animation->state(e) == "Move", "speed 2 moves Idle to Move within one update");
            check(rig.animation->stats().blending == 1, "the cross-fade is under way");
            for (int i = 0; i < 11; ++i) rig.animation->update(1.0 / 60.0);   // 12/60 s < 0.2 s
            check(rig.animation->stats().blending == 1, "still fading before 0.2 s");
            rig.animation->update(0.1);
            check(rig.animation->stats().blending == 0, "the cross-fade completes after blend seconds");

            check(rig.animation->trigger(e, "jump"), "jump is a trigger");
            rig.animation->update(0.05);
            check(rig.animation->state(e) == "Jump", "the trigger fires its transition");
            rig.animation->update(0.05);
            check(
                rig.animation->state(e) == "Jump" && std::abs(rig.animation->stateTime(e) - 0.1f) < 1e-5f,
                "and only once (Jump wasn't entered again)");
            check(rig.animation->param(e, "jump") == 0, "a trigger clears after one evaluation");
            rig.animation->setBool(e, "grounded", false);
            rig.animation->setFloat(e, "speed", 0.0f);
            rig.animation->update(0.05);
            check(rig.animation->state(e) == "Idle", "Jump leaves when not grounded");
            rig.animation->update(0.05);
            check(rig.animation->state(e) == "Idle", "a fired trigger doesn't fire again");
        }
        std::cout << "transitions: ok\n";

        // ---- 5. Same dt sequence, bit-identical poses ----
        {
            auto run = [&] {
                Rig rig(fox, content);
                const Entity e = rig.add("Animation/fox.swanim");
                for (int i = 0; i < 90; ++i) {
                    rig.animation->setFloat(e, "speed", float(i % 30) * 0.2f);
                    if (i == 40) rig.animation->trigger(e, "jump");
                    if (i == 50) rig.animation->setBool(e, "grounded", false);
                    if (i == 51) rig.animation->setBool(e, "grounded", true);
                    rig.animation->update(1.0 / 60.0 + double(i % 3) * 0.001);
                }
                return *rig.world.get<ModelPose>(e);
            };
            const ModelPose first = run(), second = run();
            check(first.nodes.size() == second.nodes.size(), "same pose size");
            for (size_t i = 0; i < first.nodes.size(); ++i)
                check(std::memcmp(&first.nodes[i], &second.nodes[i], sizeof(glm::mat4)) == 0, "bit-identical poses");
        }
        std::cout << "determinism: ok\n";

        // ---- 6. Off: an Animator-only pose, exactly ----
        {
            Rig rig(fox, content);
            const Entity off = rig.add("Animation/fox.swanim", false);
            const Entity plain = rig.add("");
            for (int i = 0; i < 20; ++i) rig.animation->update(1.0 / 60.0);
            check(rig.animation->state(off).empty(), "a disabled graph doesn't play");
            check(
                difference(*rig.world.get<ModelPose>(off), *rig.world.get<ModelPose>(plain)) == 0.0f,
                "a disabled graph leaves the Animator's pose exactly");
            // A graph without an Animator still animates.
            const Entity bare = rig.add("Animation/fox.swanim", true, false);
            rig.animation->update(1.0 / 60.0);
            check(rig.world.has<ModelPose>(bare) && rig.animation->state(bare) == "Idle", "a graph needs no Animator");
            check(rig.animation->stats().graphs == 1, "stats count graphs");
        }
        std::cout << "off switch: ok\n";

        std::error_code ec;
        fs::remove_all(content, ec);
        std::cout << "animation graph checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
