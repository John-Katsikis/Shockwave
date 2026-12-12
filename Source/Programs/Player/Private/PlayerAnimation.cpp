// The player's skeletal animation tools: --animations lists what each model can play,
// --animations --graph describes an animation graph, and --check validates every
// Animator and AnimationGraph in a scene and every .swanim in Content. See docs/Animation.md.
#include "Player.h"

#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <Animation/Ragdoll.h>
#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/SceneFile.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

namespace {

std::string json(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) {
            char code[8];
            std::snprintf(code, sizeof code, "\\u%04x", c);
            out += code;
            continue;
        }
        out += c;
    }
    return out + "\"";
}

const char* typeName(shockwave::GraphParamType type) {
    switch (type) {
    case shockwave::GraphParamType::Float: return "float";
    case shockwave::GraphParamType::Bool: return "bool";
    case shockwave::GraphParamType::Trigger: return "trigger";
    }
    return "?";
}

std::string conditionText(const shockwave::AnimationGraphData& graph, const shockwave::GraphTransition& t) {
    if (t.atEnd) return "at_end";
    std::string text;
    for (const auto& c : t.conditions) {
        if (!text.empty()) text += " and ";
        const std::string& name = graph.params[size_t(c.param)].name;
        char value[32];
        std::snprintf(value, sizeof value, "%g", static_cast<double>(c.value));
        switch (c.op) {
        case shockwave::GraphOp::True: text += name; break;
        case shockwave::GraphOp::False: text += "not " + name; break;
        case shockwave::GraphOp::Greater: text += name + " > " + value; break;
        case shockwave::GraphOp::Less: text += name + " < " + value; break;
        case shockwave::GraphOp::GreaterEqual: text += name + " >= " + value; break;
        case shockwave::GraphOp::LessEqual: text += name + " <= " + value; break;
        }
    }
    return text;
}

}   // namespace

// --animations --graph Content/Animation/x.swanim [--json out]: its parameters, states and
// transitions, and what's wrong with it for the model it names.
int Player::describeAnimationGraph() {
    std::string path = m_tool.animationGraph;
    const std::string prefix = m_project.relative(m_project.assetFolder) + "/";
    if (path.rfind(prefix, 0) == 0) path = path.substr(prefix.size());   // "Content/..." is fine too
    const fs::path file = m_project.assetFolder / path;
    shockwave::AnimationGraphData graph;
    shockwave::Diagnostic error;
    if (!shockwave::readAnimationGraph(file, prefix + path, graph, error)) {
        std::fprintf(stderr, "%s\n", error.text().c_str());
        return 1;
    }
    std::vector<shockwave::AnimationProblem> problems;
    const shockwave::Assets& assets = engine().assets();
    if (graph.model.empty()) {
        problems.push_back({"no model line, so the clips can't be checked", true});
    } else if (const auto asset = assets.model(assets.findModel(graph.model))) {
        problems = shockwave::validateAnimationGraph(graph, asset->data);
    } else {
        problems.push_back(
            {"line " + std::to_string(graph.modelLine) + ": no model \"" + graph.model + "\" in Content"});
    }
    const shockwave::ModelData* modelData = nullptr;
    if (!graph.model.empty())
        if (const auto asset = assets.model(assets.findModel(graph.model))) modelData = &asset->data;
    std::printf(
        "%s%s: %zu parameters, %zu states, %zu transitions\n", prefix.c_str(), path.c_str(), graph.params.size(),
        graph.states.size(), graph.transitions.size());
    if (!graph.model.empty()) std::printf("  model %s\n", graph.model.c_str());
    for (const auto& param : graph.params) std::printf("  param %s %s\n", param.name.c_str(), typeName(param.type));
    auto printStates = [&](const std::vector<shockwave::GraphState>& states, int start,
                           const std::vector<shockwave::GraphTransition>& transitions, const char* indent) {
        for (size_t i = 0; i < states.size(); ++i) {
            const auto& state = states[i];
            std::printf("%sstate %s%s: ", indent, state.name.c_str(), int(i) == start ? " (start)" : "");
            if (state.blendParam < 0) {
                std::printf("clip \"%s\" %s", state.clip.c_str(), state.loop ? "loop" : "once");
            } else {
                std::printf("blend on %s:", graph.params[size_t(state.blendParam)].name.c_str());
                for (const auto& point : state.points)
                    std::printf(" %g \"%s\"", static_cast<double>(point.value), point.clip.c_str());
            }
            if (!state.reference.empty()) std::printf(", reference \"%s\"", state.reference.c_str());
            std::printf("\n");
        }
        for (const auto& t : transitions)
            std::printf(
                "%stransition %s -> %s when %s, blend %g s\n", indent,
                t.from < 0 ? "any" : states[size_t(t.from)].name.c_str(), states[size_t(t.to)].name.c_str(),
                conditionText(graph, t).c_str(), static_cast<double>(t.blend));
    };
    printStates(graph.states, graph.start, graph.transitions, "  ");
    // How many joints a mask covers (weight above 0), or -1 without the model.
    auto maskJoints = [&](const shockwave::GraphMask& mask) {
        if (!modelData) return -1;
        int count = 0;
        for (const float w : shockwave::maskWeights(mask, *modelData)) count += w > 0;
        return count;
    };
    for (const auto& mask : graph.masks) {
        const int joints = maskJoints(mask);
        if (joints < 0)
            std::printf(
                "  mask %s: %zu lines (joints unknown without the model)\n", mask.name.c_str(), mask.entries.size());
        else
            std::printf("  mask %s: %d joints\n", mask.name.c_str(), joints);
    }
    auto weightText = [&](const shockwave::GraphLayer& layer) {
        if (layer.weightParam >= 0) return graph.params[size_t(layer.weightParam)].name;
        char value[32];
        std::snprintf(value, sizeof value, "%g", static_cast<double>(layer.weight));
        return std::string(value);
    };
    if (!graph.rootMotion.empty()) std::printf("  root_motion \"%s\"\n", graph.rootMotion.c_str());
    for (const auto& event : graph.events)
        std::printf(
            "  event %s on \"%s\" at %g s\n", event.name.c_str(), event.clip.c_str(), static_cast<double>(event.time));
    for (const auto& layer : graph.layers) {
        std::printf(
            "  layer %s: %s, mask %s, weight %s\n", layer.name.c_str(), layer.additive ? "additive" : "override",
            layer.mask >= 0 ? graph.masks[size_t(layer.mask)].name.c_str() : "(whole body)", weightText(layer).c_str());
        printStates(layer.states, layer.start, layer.transitions, "    ");
    }
    bool failed = false;
    for (const auto& problem : problems) {
        std::printf(
            "%s %s%s: %s\n", problem.warning ? "warning" : "error", prefix.c_str(), path.c_str(),
            problem.message.c_str());
        failed = failed || !problem.warning;
    }
    if (problems.empty()) std::printf("ok\n");
    if (!m_tool.benchmarkJson.empty()) {
        std::ostringstream out;
        out << "{\n  \"file\": " << json(prefix + path) << ",\n  \"model\": " << json(graph.model)
            << ",\n  \"params\": [";
        for (size_t i = 0; i < graph.params.size(); ++i)
            out << (i ? ", " : "") << "{\"name\": " << json(graph.params[i].name) << ", \"type\": \""
                << typeName(graph.params[i].type) << "\"}";
        auto statesJson = [&](const std::vector<shockwave::GraphState>& states, int start) {
            out << "[";
            for (size_t i = 0; i < states.size(); ++i) {
                const auto& state = states[i];
                out << (i ? ", " : "") << "{\"name\": " << json(state.name)
                    << ", \"start\": " << (int(i) == start ? "true" : "false");
                if (!state.reference.empty()) out << ", \"reference\": " << json(state.reference);
                if (state.blendParam < 0) {
                    out << ", \"clip\": " << json(state.clip) << ", \"loop\": " << (state.loop ? "true" : "false")
                        << "}";
                } else {
                    out << ", \"blend\": " << json(graph.params[size_t(state.blendParam)].name) << ", \"points\": [";
                    for (size_t k = 0; k < state.points.size(); ++k)
                        out << (k ? ", " : "") << "{\"value\": " << state.points[k].value
                            << ", \"clip\": " << json(state.points[k].clip) << "}";
                    out << "]}";
                }
            }
            out << "]";
        };
        auto transitionsJson = [&](const std::vector<shockwave::GraphState>& states,
                                   const std::vector<shockwave::GraphTransition>& transitions) {
            out << "[";
            for (size_t i = 0; i < transitions.size(); ++i) {
                const auto& t = transitions[i];
                out << (i ? ", " : "") << "{\"from\": " << json(t.from < 0 ? "any" : states[size_t(t.from)].name)
                    << ", \"to\": " << json(states[size_t(t.to)].name)
                    << ", \"when\": " << json(conditionText(graph, t)) << ", \"blend\": " << t.blend << "}";
            }
            out << "]";
        };
        out << "],\n  \"states\": ";
        statesJson(graph.states, graph.start);
        out << ",\n  \"transitions\": ";
        transitionsJson(graph.states, graph.transitions);
        if (!graph.masks.empty()) {
            out << ",\n  \"masks\": [";
            for (size_t i = 0; i < graph.masks.size(); ++i) {
                const int joints = maskJoints(graph.masks[i]);
                out << (i ? ", " : "") << "{\"name\": " << json(graph.masks[i].name) << ", \"joints\": ";
                if (joints < 0)
                    out << "null}";
                else
                    out << joints << "}";
            }
            out << "]";
        }
        if (!graph.layers.empty()) {
            out << ",\n  \"layers\": [";
            for (size_t i = 0; i < graph.layers.size(); ++i) {
                const auto& layer = graph.layers[i];
                out << (i ? ", " : "") << "{\"name\": " << json(layer.name)
                    << ", \"additive\": " << (layer.additive ? "true" : "false") << ", \"mask\": "
                    << (layer.mask >= 0 ? json(graph.masks[size_t(layer.mask)].name) : std::string("null"))
                    << ", \"weight\": " << json(weightText(layer)) << ", \"states\": ";
                statesJson(layer.states, layer.start);
                out << ", \"transitions\": ";
                transitionsJson(layer.states, layer.transitions);
                out << "}";
            }
            out << "]";
        }
        if (!graph.rootMotion.empty()) out << ",\n  \"root_motion\": " << json(graph.rootMotion);
        if (!graph.events.empty()) {
            out << ",\n  \"events\": [";
            for (size_t i = 0; i < graph.events.size(); ++i)
                out << (i ? ", " : "") << "{\"name\": " << json(graph.events[i].name)
                    << ", \"clip\": " << json(graph.events[i].clip) << ", \"time\": " << graph.events[i].time << "}";
            out << "]";
        }
        out << ",\n  \"problems\": [";
        for (size_t i = 0; i < problems.size(); ++i)
            out << (i ? ", " : "") << "{\"message\": " << json(problems[i].message)
                << ", \"warning\": " << (problems[i].warning ? "true" : "false") << "}";
        out << "]\n}\n";
        if (m_tool.benchmarkJson == "-") {
            std::fputs(out.str().c_str(), stdout);
        } else {
            std::ofstream(m_tool.benchmarkJson) << out.str();
        }
    }
    return failed ? 1 : 0;
}

// --animations --scene x.swscene: each entity's FootIK, HandIK, LookAt and Ragdoll, and their problems.
int Player::listSceneIK() {
    shockwave::World world;
    std::string error;
    std::vector<std::string> warnings;
    shockwave::SceneFileHooks hooks;
    hooks.readHeader = [](const std::string&, std::istream&) {};
    if (!shockwave::loadScene(world, engine().assets(), m_tool.scene.string(), error, hooks, &warnings)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return 1;
    }
    const std::string shown = m_project.relative(m_tool.scene);
    int listed = 0;
    bool failed = false;
    world.each<const shockwave::Transform>([&](shockwave::Entity e, const shockwave::Transform&) {
        const auto* foot = world.get<shockwave::FootIK>(e);
        const auto* hand = world.get<shockwave::HandIK>(e);
        const auto* look = world.get<shockwave::LookAt>(e);
        const auto* ragdoll = world.get<shockwave::Ragdoll>(e);
        if (!foot && !hand && !look && !ragdoll) return;
        ++listed;
        const auto* name = world.get<shockwave::Name>(e);
        std::printf("%s: entity '%s'\n", shown.c_str(), name ? name->value.c_str() : "?");
        auto onOff = [](bool on) { return on ? "" : " (off)"; };
        if (foot)
            std::printf(
                "  FootIK%s: legs %s-%s-%s and %s-%s-%s, pelvis %s, rays %g m up %g m down, pelvis drop up to %g m\n",
                onOff(foot->enabled), foot->leftHip.c_str(), foot->leftKnee.c_str(), foot->leftFoot.c_str(),
                foot->rightHip.c_str(), foot->rightKnee.c_str(), foot->rightFoot.c_str(), foot->pelvis.c_str(),
                static_cast<double>(foot->rayUp), static_cast<double>(foot->rayDown),
                static_cast<double>(foot->maxPelvisDrop));
        if (hand) {
            const auto* target = world.alive(hand->target) ? world.get<shockwave::Name>(hand->target) : nullptr;
            std::printf(
                "  HandIK%s: %s-%s-%s to '%s', weight %g\n", onOff(hand->enabled), hand->shoulder.c_str(),
                hand->elbow.c_str(), hand->hand.c_str(), target ? target->value.c_str() : "(none)",
                static_cast<double>(hand->weight));
        }
        if (look)
            std::printf(
                "  LookAt%s: %s to (%g, %g, %g), weight %g, up to %g degrees\n", onOff(look->enabled),
                look->head.c_str(), static_cast<double>(look->target.x), static_cast<double>(look->target.y),
                static_cast<double>(look->target.z), static_cast<double>(look->weight),
                static_cast<double>(look->maxAngle));
        if (ragdoll)
            std::printf(
                "  Ragdoll%s: %s, %s\n", onOff(ragdoll->enabled), ragdoll->ragdoll.c_str(),
                ragdoll->active ? "active" : "animated");
        auto report = [&](const std::vector<shockwave::AnimationProblem>& found) {
            for (const auto& problem : found) {
                std::printf("  %s %s\n", problem.warning ? "warning" : "error", problem.message.c_str());
                failed = failed || !problem.warning;
            }
        };
        report(shockwave::validateIK(world, e, engine().assets()));
        report(shockwave::validateRagdollComponent(world, e, engine().assets()));
    });
    if (listed == 0) std::printf("%s: no FootIK, HandIK, LookAt or Ragdoll\n", shown.c_str());
    return failed ? 1 : 0;
}

int Player::listAnimations() {
    if (!m_tool.animationGraph.empty()) return describeAnimationGraph();
    if (!m_tool.scene.empty()) return listSceneIK();
    const shockwave::Assets& assets = engine().assets();
    auto models = assets.models();
    std::sort(models.begin(), models.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    int shown = 0;
    for (const auto& [name, handle] : models) {
        const bool asked = std::find(m_tool.animationModels.begin(), m_tool.animationModels.end(), name) !=
                           m_tool.animationModels.end();
        if (!m_tool.animationModels.empty() && !asked) continue;
        const auto asset = assets.model(handle);
        if (!asset) continue;
        const auto& data = asset->data;
        size_t skinned = 0, joints = 0;
        for (const auto& mesh : data.meshes)
            if (mesh.skinned()) {
                ++skinned;
                joints = std::max(joints, mesh.bones.size());
            }
        // Without a request, only models that can animate.
        if (m_tool.animationModels.empty() && skinned == 0 && data.animations.empty()) continue;
        ++shown;
        std::printf(
            "%s: %zu nodes, %zu skinned mesh%s (up to %zu joints each), %zu clip%s\n", name.c_str(), data.nodes.size(),
            skinned, skinned == 1 ? "" : "es", joints, data.animations.size(), data.animations.size() == 1 ? "" : "s");
        for (const auto& clip : data.animations)
            std::printf(
                "  clip \"%s\" %.3f s, %zu animated nodes\n", clip.name.c_str(), static_cast<double>(clip.duration),
                clip.channels.size());
    }
    for (const std::string& name : m_tool.animationModels) {
        if (!assets.findModel(name).valid()) {
            std::fprintf(stderr, "no model \"%s\" in %s\n", name.c_str(), m_project.relative(m_project.assetFolder).c_str());
            return 1;
        }
    }
    if (shown == 0) std::printf("no animated models in %s\n", m_project.relative(m_project.assetFolder).c_str());
    return 0;
}

void Player::checkAnimators(shockwave::World& world, const std::string& scene, std::vector<std::string>& problems) {
    world.each<const shockwave::Animator>([&](shockwave::Entity e, const shockwave::Animator&) {
        const auto* name = world.get<shockwave::Name>(e);
        const std::string where = scene + ": entity '" + (name ? name->value : "?") + "': ";
        for (const auto& problem : shockwave::validateAnimator(world, e, engine().assets())) {
            if (problem.warning)
                std::printf("warning %s%s\n", where.c_str(), problem.message.c_str());
            else
                problems.push_back(where + problem.message);
        }
    });
    world.each<const shockwave::Transform>([&](shockwave::Entity e, const shockwave::Transform&) {
        const auto* name = world.get<shockwave::Name>(e);
        const std::string where = scene + ": entity '" + (name ? name->value : "?") + "': ";
        for (const auto& problem : shockwave::validateIK(world, e, engine().assets())) {
            if (problem.warning)
                std::printf("warning %s%s\n", where.c_str(), problem.message.c_str());
            else
                problems.push_back(where + problem.message);
        }
        for (const auto& problem : shockwave::validateRagdollComponent(world, e, engine().assets())) {
            if (problem.warning)
                std::printf("warning %s%s\n", where.c_str(), problem.message.c_str());
            else
                problems.push_back(where + problem.message);
        }
    });
    world.each<const shockwave::AnimationGraph>([&](shockwave::Entity e, const shockwave::AnimationGraph&) {
        const auto* name = world.get<shockwave::Name>(e);
        const std::string where = scene + ": entity '" + (name ? name->value : "?") + "': ";
        for (const auto& problem : shockwave::validateAnimationGraphComponent(world, e, engine().assets())) {
            if (problem.warning)
                std::printf("warning %s%s\n", where.c_str(), problem.message.c_str());
            else
                problems.push_back(where + problem.message);
        }
    });
}

// Every .swanim in Content by itself, as prefabs are: it parses, and fits the model it names.
void Player::checkAnimationGraphFiles(std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(content, ec))
        if (entry.is_regular_file(ec) && entry.path().extension() == ".swanim")
            files.push_back(entry.path().lexically_relative(content).generic_string());
    std::sort(files.begin(), files.end());
    const shockwave::Assets& assets = engine().assets();
    for (const std::string& path : files) {
        shockwave::AnimationGraphData graph;
        shockwave::Diagnostic error;
        if (!shockwave::readAnimationGraph(content / path, folder + path, graph, error)) {
            problems.push_back(error.text());
            continue;
        }
        const size_t before = problems.size();
        if (!graph.model.empty()) {
            if (const auto asset = assets.model(assets.findModel(graph.model))) {
                for (const auto& problem : shockwave::validateAnimationGraph(graph, asset->data)) {
                    if (problem.warning)
                        std::printf("warning %s%s: %s\n", folder.c_str(), path.c_str(), problem.message.c_str());
                    else
                        problems.push_back(folder + path + ": " + problem.message);
                }
            } else {
                problems.push_back(
                    folder + path + ":" + std::to_string(graph.modelLine) + ": no model \"" + graph.model +
                    "\" in Content");
            }
        }
        if (problems.size() == before) std::printf("ok %s%s\n", folder.c_str(), path.c_str());
    }
}

}   // namespace player
