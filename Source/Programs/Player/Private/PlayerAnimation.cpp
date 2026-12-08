// The player's skeletal animation tools: --animations lists what each model can play,
// --animations --graph describes an animation graph, and --check validates every
// Animator and AnimationGraph in a scene and every .swanim in Content. See docs/Animation.md.
#include "Player.h"

#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <Assets/Assets.h>
#include <Engine/Components.h>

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
    std::printf(
        "%s%s: %zu parameters, %zu states, %zu transitions\n", prefix.c_str(), path.c_str(), graph.params.size(),
        graph.states.size(), graph.transitions.size());
    if (!graph.model.empty()) std::printf("  model %s\n", graph.model.c_str());
    for (const auto& param : graph.params) std::printf("  param %s %s\n", param.name.c_str(), typeName(param.type));
    for (size_t i = 0; i < graph.states.size(); ++i) {
        const auto& state = graph.states[i];
        std::printf("  state %s%s: ", state.name.c_str(), int(i) == graph.start ? " (start)" : "");
        if (state.blendParam < 0) {
            std::printf("clip \"%s\" %s\n", state.clip.c_str(), state.loop ? "loop" : "once");
        } else {
            std::printf("blend on %s:", graph.params[size_t(state.blendParam)].name.c_str());
            for (const auto& point : state.points)
                std::printf(" %g \"%s\"", static_cast<double>(point.value), point.clip.c_str());
            std::printf("\n");
        }
    }
    for (const auto& t : graph.transitions)
        std::printf(
            "  transition %s -> %s when %s, blend %g s\n",
            t.from < 0 ? "any" : graph.states[size_t(t.from)].name.c_str(), graph.states[size_t(t.to)].name.c_str(),
            conditionText(graph, t).c_str(), static_cast<double>(t.blend));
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
        out << "],\n  \"states\": [";
        for (size_t i = 0; i < graph.states.size(); ++i) {
            const auto& state = graph.states[i];
            out << (i ? ", " : "") << "{\"name\": " << json(state.name)
                << ", \"start\": " << (int(i) == graph.start ? "true" : "false");
            if (state.blendParam < 0) {
                out << ", \"clip\": " << json(state.clip) << ", \"loop\": " << (state.loop ? "true" : "false") << "}";
            } else {
                out << ", \"blend\": " << json(graph.params[size_t(state.blendParam)].name) << ", \"points\": [";
                for (size_t k = 0; k < state.points.size(); ++k)
                    out << (k ? ", " : "") << "{\"value\": " << state.points[k].value
                        << ", \"clip\": " << json(state.points[k].clip) << "}";
                out << "]}";
            }
        }
        out << "],\n  \"transitions\": [";
        for (size_t i = 0; i < graph.transitions.size(); ++i) {
            const auto& t = graph.transitions[i];
            out << (i ? ", " : "") << "{\"from\": " << json(t.from < 0 ? "any" : graph.states[size_t(t.from)].name)
                << ", \"to\": " << json(graph.states[size_t(t.to)].name)
                << ", \"when\": " << json(conditionText(graph, t)) << ", \"blend\": " << t.blend << "}";
        }
        out << "],\n  \"problems\": [";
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

int Player::listAnimations() {
    if (!m_tool.animationGraph.empty()) return describeAnimationGraph();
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
