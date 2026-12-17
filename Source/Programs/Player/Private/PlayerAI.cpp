// The player's AI tools (docs/AI.md): --ai-report runs a scene's AI for N fixed ticks
// without a window and prints what each agent knows; --check's AI rules for a scene.
#include "Player.h"

#include <AI/AICheck.h>
#include <AI/BehaviorTree.h>
#include <Core/SafePath.h>
#include <AI/AIWorld.h>
#include <Engine/Components.h>
#include <Engine/SceneFile.h>
#include <GameFramework/CoverBake.h>
#include <GameFramework/PlaySession.h>
#include <Navigation/NavMesh.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

void Player::checkAI(shockwave::World& world, const std::string& scene, std::vector<std::string>& problems) {
    std::vector<shockwave::Diagnostic> found;
    shockwave::validateAI(world, scene, found, m_project.assetFolder);
    for (const auto& d : found) {
        const std::string at = d.file != scene && !d.file.empty()
                                   ? d.file + (d.line ? ":" + std::to_string(d.line) : std::string()) + ": "
                                   : "";
        const std::string text = (d.object.empty() ? "" : "entity '" + d.object + "': ") + at + d.message;
        if (d.error())
            problems.push_back(scene + ": " + text);
        else
            std::printf("warning %s: %s\n", scene.c_str(), text.c_str());
    }
}

int Player::aiReport() {
    const fs::path scenePath = m_tool.scene.empty() ? m_project.startupScene : m_tool.scene;
    std::string error;
    std::vector<std::string> warnings;
    shockwave::SceneFileHooks hooks;
    hooks.readHeader = [](const std::string&, std::istream&) {};
    if (!shockwave::loadScene(m_world, engine().assets(), scenePath.string(), error, hooks, &warnings)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return 1;
    }
    for (const auto& warning : warnings) std::printf("warning: %s\n", warning.c_str());
    const std::string shown = m_project.relative(scenePath);
    std::vector<std::string> problems;
    checkAI(m_world, shown, problems);
    for (const auto& p : problems) std::printf("problem: %s\n", p.c_str());

    shockwave::PlaySession session(m_world, engine().jobs(), *m_instance, &engine());
    session.setAudioDevice(false);
    session.start();
    shockwave::AIWorld& ai = *session.ai();
    const double tick = 1.0 / engine().tickRate();
    int peakRays = 0, peakQueries = 0;
    double peakMs = 0;
    std::vector<std::pair<std::string, int>> eventCounts;
    for (int i = 0; i < m_tool.aiFrames; ++i) {
        session.update(tick);
        peakRays = std::max(peakRays, ai.stats().rays);
        peakQueries = std::max(peakQueries, ai.stats().queries);
        peakMs = std::max(peakMs, ai.stats().lastTickMs);
        for (const auto& e : ai.events()) {
            const std::string kind = shockwave::aiEventKindName(e.kind);
            auto it =
                std::find_if(eventCounts.begin(), eventCounts.end(), [&](const auto& c) { return c.first == kind; });
            if (it == eventCounts.end())
                eventCounts.push_back({kind, 1});
            else
                ++it->second;
        }
    }
    auto name = [&](shockwave::Entity e) -> std::string {
        if (!e.valid()) return "none";
        const auto* n = m_world.get<shockwave::Name>(e);
        return n ? n->value : "#" + std::to_string(e.index);
    };
    std::vector<shockwave::Entity> agents;
    m_world.forEachEntity([&](shockwave::Entity e) {
        if (m_world.has<shockwave::AISenses>(e) || m_world.has<shockwave::AIBrain>(e)) agents.push_back(e);
    });
    std::sort(agents.begin(), agents.end(), [](auto a, auto b) { return a.index < b.index; });
    const auto& stats = ai.stats();
    // Times vary from run to run, so they're only in the JSON; the text stays comparable.
    std::printf(
        "ai report: %s, %d ticks, AI %s, %zu agent%s, rays %d/%d last tick (peak %d), %llu in all\n", shown.c_str(),
        m_tool.aiFrames, ai.settings().enabled ? "on" : "off", agents.size(), agents.size() == 1 ? "" : "s", stats.rays,
        stats.raysBudget, peakRays, static_cast<unsigned long long>(stats.raysTotal));
    std::ostringstream json;
    json << "{\n  \"scene\": " << shockwave::diagnosticJsonString(shown) << ",\n  \"ticks\": " << m_tool.aiFrames
         << ",\n  \"enabled\": " << (ai.settings().enabled ? "true" : "false") << ",\n  \"agents\": [";
    for (size_t i = 0; i < agents.size(); ++i) {
        const shockwave::Entity e = agents[i];
        const auto* m = m_world.get<shockwave::AIMemory>(e);
        const char* state = m ? shockwave::aiAwarenessName(m->state) : "unaware";
        const std::string target = m ? name(m->target) : "none";
        const float awareness = m ? m->awareness : 0.0f;
        std::printf(
            "agent '%s': %s, target %s, awareness %.2f%s, rays %d last tick\n", name(e).c_str(), state, target.c_str(),
            double(awareness), m && m->visible ? ", in sight" : "", ai.raysUsed(e));
        json << (i ? ",\n    " : "\n    ") << "{\"name\": " << shockwave::diagnosticJsonString(name(e))
             << ", \"state\": \"" << state << "\", \"target\": " << shockwave::diagnosticJsonString(target)
             << ", \"awareness\": " << awareness << ", \"visible\": " << (m && m->visible ? "true" : "false")
             << ", \"rays\": " << ai.raysUsed(e);
        // Its brain: the Running path of its tree, or what a registered brain says it's doing.
        if (shockwave::AIWorld::BrainView brain; ai.brainView(e, brain)) {
            std::string doing = "running " + brain.running;
            if (brain.running.empty() && brain.tree && !brain.status.empty())
                doing = brain.status[0] == uint8_t(shockwave::AIStatus::Success)   ? "root succeeded last tick"
                        : brain.status[0] == uint8_t(shockwave::AIStatus::Failure) ? "root failed last tick"
                                                                                   : "not run yet";
            else if (brain.running.empty())
                doing = "nothing running";
            std::printf(
                "  brain %s: %s%s\n", brain.brain.c_str(), doing.c_str(),
                brain.problem.empty() ? "" : (" (" + brain.problem + ")").c_str());
            json << ", \"brain\": " << shockwave::diagnosticJsonString(brain.brain)
                 << ", \"running\": " << shockwave::diagnosticJsonString(brain.running)
                 << ", \"brain_problem\": " << shockwave::diagnosticJsonString(brain.problem);
        }
        json << "}";
    }
    json << (agents.empty() ? "]" : "\n  ]") << ",\n  \"rays_last_tick\": " << stats.rays
         << ",\n  \"rays_budget\": " << stats.raysBudget << ",\n  \"rays_peak\": " << peakRays
         << ",\n  \"rays_total\": " << stats.raysTotal << ",\n  \"queries_budget\": " << stats.queriesBudget
         << ",\n  \"queries_peak\": " << peakQueries << ",\n  \"ai_ms_average\": " << stats.averageTickMs
         << ",\n  \"ai_ms_peak\": " << peakMs << ",\n  \"events\": {";
    for (size_t i = 0; i < eventCounts.size(); ++i)
        json << (i ? ", " : "") << "\"" << eventCounts[i].first << "\": " << eventCounts[i].second;
    json << "},\n  \"problems\": " << problems.size() << "\n}\n";
    for (const auto& [kind, count] : eventCounts) std::printf("events %s: %d\n", kind.c_str(), count);
    session.stop();
    if (!m_tool.benchmarkJson.empty()) {
        if (m_tool.benchmarkJson == "-")
            std::fputs(json.str().c_str(), stdout);
        else
            std::ofstream(m_tool.benchmarkJson) << json.str();
    }
    return problems.empty() ? 0 : 1;
}

}   // namespace player

namespace player {

// --ai-tree <file.swbt> [--json out]: the tree as parsed, its values and its problems.
int Player::aiTree() {
    const fs::path content = m_project.assetFolder;
    std::string path = m_tool.aiTree;
    fs::path file = content / path;
    std::string why;
    if (!shockwave::checkRelativePath(path, why)) {
        // A path outside Content, as given.
        file = path;
        path = fs::path(path).filename().generic_string();
    }
    shockwave::AITree tree;
    std::vector<shockwave::Diagnostic> problems;
    shockwave::loadAITree(file, path, tree, problems);
    std::printf(
        "tree %s: %zu node%s, %zu value%s\n", path.c_str(), tree.nodes.size(), tree.nodes.size() == 1 ? "" : "s",
        tree.values.size(), tree.values.size() == 1 ? "" : "s");
    std::fputs(shockwave::describeAITree(tree).c_str(), stdout);
    for (const auto& d : problems) std::printf("%s %s\n", d.error() ? "problem" : "warning", d.text().c_str());
    if (problems.empty()) std::printf("ok %s\n", path.c_str());
    if (!m_tool.benchmarkJson.empty()) {
        std::ostringstream json;
        json << "{\n  \"tree\": " << shockwave::diagnosticJsonString(path) << ",\n  \"values\": [";
        for (size_t i = 0; i < tree.values.size(); ++i)
            json << (i ? ", " : "") << "{\"name\": " << shockwave::diagnosticJsonString(tree.values[i].name)
                 << ", \"type\": \"" << shockwave::aiValueTypeName(tree.values[i].initial.type) << "\"}";
        json << "],\n  \"nodes\": [";
        for (size_t i = 0; i < tree.nodes.size(); ++i) {
            const auto& n = tree.nodes[i];
            json << (i ? ",\n    " : "\n    ") << "{\"line\": " << n.line << ", \"depth\": " << n.depth
                 << ", \"kind\": \"" << shockwave::aiNodeKindName(n.kind)
                 << "\", \"text\": " << shockwave::diagnosticJsonString(shockwave::describeAINode(tree, n)) << "}";
        }
        json << (tree.nodes.empty() ? "]" : "\n  ]") << ",\n  \"problems\": [";
        for (size_t i = 0; i < problems.size(); ++i) json << (i ? ", " : "") << shockwave::diagnosticJson(problems[i]);
        json << "]\n}\n";
        if (m_tool.benchmarkJson == "-")
            std::fputs(json.str().c_str(), stdout);
        else
            std::ofstream(m_tool.benchmarkJson) << json.str();
    }
    return shockwave::hasErrors(problems) ? 1 : 0;
}

// Every .swbt in Content by itself (--check).
void Player::checkAITreeFiles(std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    for (const std::string& path : shockwave::aiTreeFiles(content)) {
        shockwave::AITree tree;
        std::vector<shockwave::Diagnostic> found;
        shockwave::loadAITree(content / path, folder + path, tree, found);
        for (const auto& d : found) problems.push_back(d.text());
        if (found.empty()) std::printf("ok %s\n", (folder + path).c_str());
    }
    // Difficulty levels (AI4): Config/AI.swai, when there is one.
    std::vector<shockwave::AIDifficulty> difficulties;
    std::vector<shockwave::Diagnostic> found;
    if (!shockwave::loadAIDifficulties(m_project.root, difficulties, found))
        for (const auto& d : found) problems.push_back(d.text());
    else if (fs::exists(shockwave::aiDifficultyPath(m_project.root)))
        std::printf("ok Config/AI.swai (%zu difficulties)\n", difficulties.size());
}

int Player::bakeCover() {
    int failures = 0;
    std::vector<fs::path> scenes = m_tool.scene.empty() ? projectScenes() : std::vector<fs::path>{m_tool.scene};
    for (const fs::path& scene : scenes) {
        const std::string shown = m_project.relative(scene);
        shockwave::World world;
        std::string error;
        shockwave::SceneFileHooks hooks;
        hooks.readHeader = [](const std::string&, std::istream&) {};
        if (!shockwave::loadScene(world, engine().assets(), scene.string(), error, hooks)) {
            std::printf("%s: %s\n", shown.c_str(), error.c_str());
            ++failures;
            continue;
        }
        if (!shockwave::sceneUsesNavigation(world)) {
            std::printf("%s: no NavMeshSettings or NavAgent; skipped\n", shown.c_str());
            continue;
        }
        (void)shockwave::loadSceneNavMesh(scene, error);   // a saved mesh with the same inputs isn't baked again
        shockwave::CoverBakeResult result;
        if (!shockwave::bakeCover(world, engine().jobs(), &engine().assets(), result, error)) {
            std::printf("%s: %s\n", shown.c_str(), error.c_str());
            ++failures;
            continue;
        }
        std::printf(
            "%s: %zu cover points (%d crouch, %d standing) in %.1f ms\n", shown.c_str(), result.points.size(),
            result.crouch, result.standing, result.ms);
        const fs::path file = shockwave::coverPathFor(scene);
        if (shockwave::writeCoverFile(file, result.points, result.navMeshHash, error)) {
            std::printf("  wrote %s\n", m_project.relative(file).c_str());
        } else {
            std::printf("  %s\n", error.c_str());
            ++failures;
        }
    }
    return failures ? 1 : 0;
}

int Player::aiSchema() {
    const std::string text = shockwave::aiSchemaText();
    if (m_tool.schemaOut == "-") {
        std::fputs(text.c_str(), stdout);
        return 0;
    }
    std::ofstream file(m_tool.schemaOut, std::ios::binary | std::ios::trunc);
    if (!file || !(file << text)) {
        std::fprintf(stderr, "Player: can't write %s\n", m_tool.schemaOut.string().c_str());
        return 1;
    }
    std::printf("Wrote %s\n", m_tool.schemaOut.string().c_str());
    return 0;
}

}   // namespace player
