// Animation graphs without a GPU (AN1 to AN3): the .swanim grammar and its line numbers, 1D
// blends that keep clips in phase, transitions and cross-fades, triggers, determinism, the
// off switch, layers with masks and additive clips, events and root motion. Uses the Sample's Fox.glb (clips Survey, Walk, Run),
// and the Sample's mannequin graph for a soldier that runs while firing.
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
#include <sstream>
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
    const glm::mat3 rotation{glm::vec3(m[0]) / l.s.x, glm::vec3(m[1]) / l.s.y, glm::vec3(m[2]) / l.s.z};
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

        // ---- 7. Layers, masks and additive clips (AN2) ----
        check(
            errorLine("swanim 1\nstate A clip \"Survey\" loop\nstart A\nlayer L\n") == 4,
            "a layer with no states: line 4");
        check(
            errorLine("swanim 1\nstate A clip \"Survey\" loop\nstart A\nlayer L\n  state B clip \"Walk\" loop\n  start "
                      "B\nstate C clip \"Run\" loop\n") == 7,
            "a base layer line after a layer: line 7");
        check(
            errorLine("swanim 1\nstate A clip \"Survey\" loop\nstart A\nlayer L mask M\n") == 4,
            "a layer naming an unknown mask: line 4");
        check(
            errorLine("swanim 1\nstate A clip \"Survey\" loop reference \"Walk\"\nstart A\n") == 2,
            "reference outside an additive layer: line 2");
        {
            const char* text = R"(swanim 1
mask M from "b_Nope"
state A clip "Survey" loop
start A
layer Add additive mask M
  state B clip "Walk" loop reference "Dance"
  start B
)";
            AnimationGraphData graph;
            Diagnostic error;
            check(parseAnimationGraph(text, "bad.swanim", graph, error), "parses: " + error.text());
            ModelData model;
            check(loadModel(fox, model, error.message), "loads");
            const auto problems = validateAnimationGraph(graph, model);
            bool joint = false, reference = false;
            for (const auto& p : problems) {
                joint = joint || (p.message.find("b_Nope") != std::string::npos &&
                                  p.message.find("b_Hip_01") != std::string::npos);
                reference = reference || p.message.find("\"Dance\"") != std::string::npos;
            }
            check(joint, "a mask joint the model lacks lists joints it has");
            check(reference, "a missing reference clip is reported");
        }
        const char* layered = R"(swanim 1
param upper float 1
param add float 0
mask Upper from "b_Spine01_02"
mask Upper also "b_Neck_04" 0.5
state Base clip "Survey" loop
start Base
layer Top mask Upper weight upper
  state Walking clip "Walk" loop
  start Walking
layer Delta additive weight add
  state Same clip "Run" loop speed 0 reference "Run"
  start Same
)";
        std::ofstream(content / "Animation/layers.swanim") << layered;
        {
            AnimationGraphData graph;
            Diagnostic error;
            check(parseAnimationGraph(layered, "layers.swanim", graph, error), "parses: " + error.text());
            check(graph.layers.size() == 2 && graph.masks.size() == 1, "two layers and a mask");
            ModelData model;
            check(loadModel(fox, model, error.message), "loads");
            check(validateAnimationGraph(graph, model).empty(), "the layered graph fits Fox.glb");
            const auto weights = maskWeights(graph.masks[0], model);
            int inside = 0;
            for (float w : weights) inside += w > 0;
            check(inside == 10, "Upper covers the spine, neck, head and arms (" + std::to_string(inside) + ")");
        }
        {
            auto local = [](const ModelPose& pose, const ModelData& data, size_t i) {
                const int parent = data.nodes[i].parent;
                return parent < 0 ? pose.nodes[i] : glm::inverse(pose.nodes[size_t(parent)]) * pose.nodes[i];
            };
            auto mix = [](const glm::mat4& la, const glm::mat4& lb, float w) {
                Local x = decompose(la), y = decompose(lb), m;
                if (glm::dot(x.r, y.r) < 0) y.r = -y.r;
                m.t = (1 - w) * x.t + w * y.t;
                m.s = (1 - w) * x.s + w * y.s;
                m.r = glm::normalize(glm::quat(
                    (1 - w) * x.r.w + w * y.r.w, (1 - w) * x.r.x + w * y.r.x, (1 - w) * x.r.y + w * y.r.y,
                    (1 - w) * x.r.z + w * y.r.z));
                return compose(m);
            };
            auto node = [](const ModelData& data, const std::string& name) {
                for (size_t i = 0; i < data.nodes.size(); ++i)
                    if (data.nodes[i].name == name) return i;
                throw std::runtime_error("Fox.glb has no " + name);
            };
            auto run = [&](float upper, float add, float layerSlider) {
                Rig rig(fox, content);
                const Entity e = rig.add("Animation/layers.swanim", true, false);
                const Entity survey = rig.add("");
                const Entity walk = rig.add("");
                rig.world.get<Animator>(walk)->clip = "Walk";
                rig.animation->update(0.0);
                rig.animation->setFloat(e, "upper", upper);
                rig.animation->setFloat(e, "add", add);
                if (layerSlider >= 0) rig.animation->setLayerWeight(e, 1, layerSlider);
                rig.animation->update(0.25);
                struct Out {
                    ModelPose graph, survey, walk;
                    uint32_t sampled;
                    std::string top;
                    float topWeight;
                };
                return Out{*rig.world.get<ModelPose>(e),    *rig.world.get<ModelPose>(survey),
                           *rig.world.get<ModelPose>(walk), rig.animation->stats().sampled - 2,
                           rig.animation->layerState(e, 1),   // less the two Animators
                           rig.animation->layerWeight(e, 1)};
            };
            ModelData data;
            std::string loadError;
            check(loadModel(fox, data, loadError), "loads");
            const size_t leg = node(data, "b_LeftLeg01_015"), hand = node(data, "b_RightHand_08"),
                         neck = node(data, "b_Neck_04"), spine = node(data, "b_Spine01_02");

            const auto full = run(1, 0, -1);
            check(full.top == "Walking" && full.topWeight == 1.0f, "layer Top plays Walking at weight 1");
            check(full.sampled == 2, "base and Top sampled, Delta (weight 0) skipped: " + std::to_string(full.sampled));
            check(
                difference(full.graph.nodes[leg], full.survey.nodes[leg]) <= 1e-5f,
                "a joint outside the mask is the base");
            check(
                difference(local(full.graph, data, hand), local(full.walk, data, hand)) <= 1e-4f,
                "a joint inside the mask is the layer's at weight 1");
            check(
                difference(local(full.graph, data, spine), local(full.walk, data, spine)) <= 1e-4f,
                "the mask's own joint is the layer's at weight 1");
            check(
                difference(
                    local(full.graph, data, neck),
                    mix(local(full.survey, data, neck), local(full.walk, data, neck), 0.5f)) <= 1e-4f,
                "an \"also\" joint at 0.5 is a 50/50 blend");
            check(difference(local(full.walk, data, hand), local(full.survey, data, hand)) > 1e-3f, "the clips differ");

            const auto half = run(0.5f, 0, -1);
            check(
                difference(
                    local(half.graph, data, hand),
                    mix(local(half.survey, data, hand), local(half.walk, data, hand), 0.5f)) <= 1e-4f,
                "a joint inside the mask at weight 0.5 is a 50/50 blend");

            const auto none = run(0, 0, -1);
            check(none.sampled == 1, "weight 0 layers sample nothing");
            check(difference(none.graph, none.survey) <= 1e-5f, "with every layer at 0 the pose is the base's");

            const auto added = run(0, 1, -1);
            check(added.sampled == 2, "the additive layer samples at weight 1");
            // Per joint, in the joint's own space: model space adds up float error over the
            // chain (Fox.glb is in centimetres).
            float most = 0;
            for (size_t i = 0; i < data.nodes.size(); ++i)
                most = std::max(most, difference(local(added.graph, data, i), local(added.survey, data, i)));
            check(most <= 1e-4f, "an additive clip equal to its reference changes nothing");

            const auto slider = run(1, 0, 0);
            check(slider.sampled == 1 && slider.topWeight == 0.0f, "the editor's weight slider replaces the file's");

            auto layeredRun = [&] {
                Rig rig(fox, content);
                const Entity e = rig.add("Animation/layers.swanim", true, false);
                for (int i = 0; i < 60; ++i) {
                    rig.animation->setFloat(e, "upper", float(i % 10) * 0.1f);
                    rig.animation->setFloat(e, "add", float(i % 4) * 0.25f);
                    rig.animation->update(1.0 / 60.0 + double(i % 3) * 0.001);
                }
                return *rig.world.get<ModelPose>(e);
            };
            const ModelPose first = layeredRun(), second = layeredRun();
            for (size_t i = 0; i < first.nodes.size(); ++i)
                check(
                    std::memcmp(&first.nodes[i], &second.nodes[i], sizeof(glm::mat4)) == 0,
                    "layered poses are bit-identical across runs");
        }
        std::cout << "layers: ok\n";

        // ---- 8. Events and root motion (AN3) ----
        {
            ModelData foxData;
            std::string loadError;
            check(loadModel(fox, foxData, loadError), "loads");
            const float d = findAnimation(foxData, "Survey")->duration;
            std::ostringstream text;
            text << "swanim 1\nmodel models/Fox.glb\nstate Idle clip \"Survey\" loop\nstart Idle\n"
                 << "event \"Survey\" " << 0.9f * d << " late\n"
                 << "event \"Survey\" " << 0.1f * d << " early\n";
            std::ofstream(content / "Animation/events.swanim") << text.str();
            check(
                errorLine("swanim 1\nevent \"Survey\" -1 x\nstate A clip \"Survey\" loop\nstart A\n") == 2,
                "a negative event time: line 2");
            {
                AnimationGraphData graph;
                Diagnostic error;
                check(
                    parseAnimationGraph(
                        text.str() + "event \"Dance\" 0 x\nroot_motion \"nope\"\n", "e.swanim", graph, error),
                    "parses: " + error.text());
                const auto problems = validateAnimationGraph(graph, foxData);
                bool clip = false, joint = false;
                for (const auto& p : problems) {
                    clip = clip || p.message.find("\"Dance\"") != std::string::npos;
                    joint = joint || (p.message.find("root_motion") != std::string::npos &&
                                      p.message.find("b_Hip_01") != std::string::npos);
                }
                check(clip && joint, "an event on a missing clip and a missing root_motion joint are reported");
            }
            Rig rig(fox, content);
            const Entity e = rig.add("Animation/events.swanim", true, false);
            auto names = [&] {
                std::string list;
                for (const AnimationEvent& event : rig.animation->events(e))
                    list += (list.empty() ? "" : ",") + event.name;
                return list;
            };
            rig.animation->update(0.0);
            check(names().empty(), "no events at dt 0");
            rig.animation->update(0.85 * d);
            check(names() == "early", "going 0 -> 0.85 crosses early: " + names());
            rig.animation->update(0.3 * d);
            check(names() == "late,early", "a loop wrap 0.85 -> 0.15 fires both, in order: " + names());
            rig.animation->update(0.0);
            check(names().empty(), "the list clears each update, and dt 0 fires nothing");
            int early = 0, late = 0;
            for (int i = 0; i < 300; ++i) {   // three more loops in small steps
                rig.animation->update(3.0 * d / 300.0);
                for (const AnimationEvent& event : rig.animation->events(e))
                    (event.name == "early" ? early : late) += 1;
            }
            check(
                early == 3 && late == 3,
                "each event fires once per loop: " + std::to_string(early) + ", " + std::to_string(late));
        }
        {
            // A three-node model whose root walks 2 m forward per 1 s loop.
            auto walker = std::make_shared<ModelAsset>();
            ModelData& data = walker->data;
            data.nodes.resize(3);
            data.nodes[0].name = "scene";
            data.nodes[1].name = "hips";
            data.nodes[1].parent = 0;
            data.nodes[1].local = glm::translate(glm::mat4(1.0f), {0, 1, 0});
            data.nodes[1].world = data.nodes[1].local;
            data.nodes[2].name = "spine";
            data.nodes[2].parent = 1;
            data.nodes[2].local = glm::translate(glm::mat4(1.0f), {0, 0.5f, 0});
            data.nodes[2].world = data.nodes[1].world * data.nodes[2].local;
            ModelAnimation walk;
            walk.name = "Walk";
            walk.duration = 1.0f;
            ModelChannel channel;
            channel.node = 1;
            channel.positions = {{0.0f, {0, 1, 0}}, {1.0f, {0, 1, 2}}};
            channel.rotations = {{0.0f, glm::quat(1, 0, 0, 0)}};
            channel.scales = {{0.0f, glm::vec3(1)}};
            walk.channels.push_back(channel);
            data.animations.push_back(walk);
            std::ofstream(content / "Animation/walker.swanim")
                << "swanim 1\nmodel models/Walker.glb\nroot_motion \"hips\"\nstate Walk clip \"Walk\" loop\nstart "
                   "Walk\n";

            Rig rig(fox, content);
            const ModelHandle model = rig.assets.addModel("models/Walker.glb", walker);
            const Entity e = rig.world.create();
            rig.world.add<Transform>(e);
            rig.world.add<ModelRenderer>(e, {model});
            rig.world.add<AnimationGraph>(e, {"Animation/walker.swanim", true, true});
            rig.animation->update(0.0);
            glm::vec3 total(0.0f), step;
            float yaw = 0, turned = 0;
            rig.animation->consumeRootMotion(e, step, yaw);
            check(!rig.animation->consumeRootMotion(e, step, yaw), "nothing to consume without an update");
            float drift = 0;
            for (int i = 0; i < 600; ++i) {   // ten loops
                rig.animation->update(1.0 / 60.0);
                check(rig.animation->consumeRootMotion(e, step, yaw), "root motion after an update");
                total += step;
                turned += yaw;
                // In the root's own (local) space: ozz stores even an identity rotation at
                // 16 bits, so model space is off by ~4e-5 through the parent anyway.
                const ModelPose& pose = *rig.world.get<ModelPose>(e);
                const glm::mat4 hips = glm::inverse(pose.nodes[0]) * pose.nodes[1];
                drift = std::max({drift, std::abs(hips[3].x), std::abs(hips[3].z)});
                check(std::abs(hips[3].y - 1.0f) <= 1e-3f, "the root keeps its height");
            }
            check(
                std::abs(total.z - 20.0f) <= 1e-3f && std::abs(total.x) <= 1e-3f && std::abs(total.y) <= 1e-3f,
                "ten 2 m loops move 20 m (moved " + std::to_string(total.z) + ")");
            check(std::abs(turned) <= 1e-5f, "no turn");
            check(drift <= 1e-5f, "the root stays over the entity in ModelPose (drift " + std::to_string(drift) + ")");

            // Rotated and scaled entity: the motion turns with it.
            rig.world.get<Transform>(e)->rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0));
            rig.world.get<Transform>(e)->scale = glm::vec3(2.0f);
            rig.animation->update(0.25);
            check(rig.animation->consumeRootMotion(e, step, yaw), "consumes");
            check(
                std::abs(step.x - 1.0f) <= 1e-3f && std::abs(step.z) <= 1e-3f,
                "a quarter loop at 90 degrees and scale 2 is 1 m along +x");

            // NetworkObject with apply_root_motion is an error (a stand-in component here).
            struct FakeNetworkObject {};
            registerComponent<FakeNetworkObject>("NetworkObject", {});
            bool flagged = false;
            for (const auto& p : validateAnimationGraphComponent(rig.world, e, rig.assets))
                flagged = flagged || (!p.warning && p.message.find("NetworkObject") != std::string::npos);
            check(!flagged, "no NetworkObject, no error");
            rig.world.add<FakeNetworkObject>(e);
            for (const auto& p : validateAnimationGraphComponent(rig.world, e, rig.assets))
                flagged = flagged || (!p.warning && p.message.find("NetworkObject") != std::string::npos);
            check(flagged, "apply_root_motion with a NetworkObject is an error");
        }
        std::cout << "events and root motion: ok\n";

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

        // ---- 9. The Sample soldier (AN2): runs while firing ----
        // Games/Sample/Content/Animation/mannequin.swanim on the CC0 mannequin, as the
        // Sample's Scenes/character.swscene plays it.
        {
            const fs::path sample = fs::path(argv[1]) / "Games/Sample/Content";
            auto asset = std::make_shared<ModelAsset>();
            std::string error;
            check(loadModel(sample / "models/Mannequin.glb", asset->data, error), "Mannequin.glb loads: " + error);
            const ModelData& data = asset->data;
            {
                std::ifstream in(sample / "Animation/mannequin.swanim");
                std::stringstream text;
                text << in.rdbuf();
                AnimationGraphData graph;
                Diagnostic parseError;
                check(
                    parseAnimationGraph(text.str(), "mannequin.swanim", graph, parseError),
                    "mannequin.swanim parses: " + parseError.text());
                check(validateAnimationGraph(graph, data).empty(), "mannequin.swanim fits Mannequin.glb");
            }
            Assets assets;
            const ModelHandle mannequin = assets.addModel("models/Mannequin.glb", asset);
            assets.setContentRoot(sample);
            JobSystem jobs(2);
            World world;
            AnimationWorld animation(world, &assets, jobs);
            auto soldier = [&] {
                const Entity e = world.create();
                world.add<Transform>(e);
                world.add<ModelRenderer>(e, {mannequin});
                world.add<AnimationGraph>(e, {"Animation/mannequin.swanim", true});
                return e;
            };
            // Same graph and dt sequence: one as authored, one with the upper body off, one
            // not firing, one aiming up.
            const Entity firing = soldier(), legsOnly = soldier(), holding = soldier(), aiming = soldier();
            animation.update(0.0);
            animation.setFloat(legsOnly, "upper_weight", 0);
            animation.setBool(holding, "firing", false);
            animation.setFloat(aiming, "aim_pitch", 60);
            auto node = [&](const std::string& name) {
                for (size_t i = 0; i < data.nodes.size(); ++i)
                    if (data.nodes[i].name == name) return i;
                throw std::runtime_error("Mannequin.glb has no " + name);
            };
            auto local = [&](Entity e, size_t i) {
                const ModelPose& pose = *world.get<ModelPose>(e);
                const int parent = data.nodes[i].parent;
                return parent < 0 ? pose.nodes[i] : glm::inverse(pose.nodes[size_t(parent)]) * pose.nodes[i];
            };
            const size_t foot = node("foot_l"), calf = node("calf_r"), hand = node("hand_r"), arm = node("upperarm_r"),
                         spine = node("spine_02");
            glm::vec3 lowest{1e9f}, highest{-1e9f};
            for (int i = 0; i < 90; ++i) {
                animation.update(1.0 / 60.0);
                if (i < 30) continue;   // past the cross-fades
                const glm::vec3 p = glm::vec3(world.get<ModelPose>(firing)->nodes[foot][3]);
                lowest = glm::min(lowest, p);
                highest = glm::max(highest, p);
            }
            check(animation.state(firing) == "Move", "the soldier runs (" + animation.state(firing) + ")");
            check(animation.layerState(firing, 1) == "Firing", "and fires (" + animation.layerState(firing, 1) + ")");
            check(animation.layerState(holding, 1) == "Relaxed", "firing false holds the pistol");
            check(
                highest.z - lowest.z > 0.3f && highest.y - lowest.y > 0.1f,
                "the left foot strides (" + std::to_string(highest.z - lowest.z) + " m forward and back, " +
                    std::to_string(highest.y - lowest.y) + " m up)");
            for (size_t leg : {foot, calf})
                check(
                    difference(local(firing, leg), local(legsOnly, leg)) <= 1e-5f &&
                        difference(local(aiming, leg), local(legsOnly, leg)) <= 1e-5f,
                    "the legs are the base layer's run, whatever the upper body does");
            check(
                difference(local(firing, arm), local(legsOnly, arm)) > 1e-2f, "the arms leave the run for the pistol");
            check(difference(local(firing, hand), local(holding, hand)) > 1e-3f, "firing moves the arm");
            check(difference(local(aiming, spine), local(firing, spine)) > 1e-2f, "aim_pitch leans the spine");
        }
        std::cout << "sample soldier: ok\n";

        std::error_code ec;
        fs::remove_all(content, ec);
        std::cout << "animation graph checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
}
