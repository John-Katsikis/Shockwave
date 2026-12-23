// Procedural generation (PG1, docs/Procedural.md): --pcg-schema, --pcg --dump, --pcg-bake,
// --pcg-clean and what --check says about graphs and volumes.

#include "Player.h"

#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/SplineMath.h>
#include <GameFramework/PcgBake.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

namespace {
bool isWarning(const std::string& problem) { return problem.find(": warning: ") != std::string::npos; }

std::string nameOf(const shockwave::World& world, shockwave::Entity e) {
    const auto* name = world.get<shockwave::Name>(e);
    return name && !name->value.empty() ? name->value : "?";
}

std::vector<shockwave::Entity> volumesIn(const shockwave::World& world) {
    std::vector<shockwave::Entity> volumes;
    world.forEachEntity([&](shockwave::Entity e) {
        if (world.has<shockwave::PcgVolume>(e)) volumes.push_back(e);
    });
    return volumes;
}

void writeVolumeJson(
    std::ostream& json, const std::string& name, const shockwave::PcgVolume& volume,
    const shockwave::PcgGenerateResult& result) {
    using shockwave::diagnosticJsonString;
    json << "{\"volume\": " << diagnosticJsonString(name) << ", \"graph\": " << diagnosticJsonString(volume.graph)
         << ", \"ok\": " << (result.ok ? "true" : "false") << ", \"skipped\": " << (result.skipped ? "true" : "false")
         << ", \"spawns\": " << result.run.spawns.size() << ", \"removed\": " << result.bake.removed
         << ", \"peak_points\": " << result.run.peakPoints << ", \"ms\": " << result.run.ms << ", \"nodes\": [";
    for (size_t i = 0; i < result.run.nodes.size(); ++i) {
        const auto& node = result.run.nodes[i];
        json << (i ? ", " : "") << "{\"name\": " << diagnosticJsonString(node.name)
             << ", \"type\": " << diagnosticJsonString(node.type) << ", \"points\": " << node.points
             << ", \"ms\": " << node.ms << "}";
    }
    json << "], \"problems\": [";
    for (size_t i = 0; i < result.problems.size(); ++i)
        json << (i ? ", " : "") << diagnosticJsonString(result.problems[i]);
    json << "]}";
}
}   // namespace

int Player::pcgSchema() {
    std::ostringstream out;
    shockwave::writePcgSchema(out);
    if (m_tool.schemaOut == "-") {
        std::fputs(out.str().c_str(), stdout);
        return 0;
    }
    std::ofstream file(m_tool.schemaOut, std::ios::binary | std::ios::trunc);
    if (!file || !(file << out.str())) {
        std::fprintf(stderr, "Player: can't write %s\n", m_tool.schemaOut.string().c_str());
        return 1;
    }
    std::printf("Wrote %s\n", m_tool.schemaOut.string().c_str());
    return 0;
}

int Player::dumpPcgGraph() {
    // A name inside Content, or a file path from the working folder or the project's.
    std::string path = m_tool.pcgGraph;
    std::error_code ec;
    if (!fs::is_regular_file(shockwave::pcgLibrary().file(path), ec)) {
        for (const fs::path& candidate : {fs::absolute(path, ec), m_project.root / path}) {
            const fs::path file = candidate.lexically_normal();
            if (!fs::is_regular_file(file, ec)) continue;
            const fs::path inside = file.lexically_relative(m_project.assetFolder);
            if (!inside.empty() && *inside.begin() != "..") path = inside.generic_string();
            break;
        }
    }
    std::vector<std::string> problems;
    const auto program = shockwave::pcgLibrary().load(path, &problems);
    for (const std::string& problem : problems) std::fprintf(stderr, "%s\n", problem.c_str());
    if (!program) return 1;
    std::fputs(shockwave::dumpPcg(*program).c_str(), stdout);
    return 0;
}

int Player::pcgBake() {
    const bool print = m_tool.benchmarkJson != "-";
    const std::vector<fs::path> scenes = m_tool.scene.empty() ? projectScenes() : std::vector<fs::path>{m_tool.scene};
    std::ostringstream json;
    json << "{\n  \"scenes\": [";
    int failures = 0;
    size_t volumes = 0, scenesWithVolumes = 0;
    for (const fs::path& scene : scenes) {
        const std::string shown = m_project.relative(scene);
        ToolScene loaded;
        shockwave::World& world = loaded.world;
        std::string error;
        if (!shockwave::loadScene(world, engine().assets(), scene.string(), error, loaded.hooks)) {
            std::fprintf(stderr, "Player: %s\n", error.c_str());
            ++failures;
            continue;
        }
        std::vector<shockwave::Entity> chosen = volumesIn(world);
        if (!m_tool.pcgVolume.empty())
            std::erase_if(chosen, [&](shockwave::Entity e) { return nameOf(world, e) != m_tool.pcgVolume; });
        if (chosen.empty()) continue;
        json << (scenesWithVolumes++ ? "," : "") << "\n    {\"scene\": " << shockwave::diagnosticJsonString(shown)
             << ", \"volumes\": [";
        const shockwave::PcgSource source(world, engine().assets(), engine().jobs());
        bool changed = false;
        for (size_t i = 0; i < chosen.size(); ++i) {
            ++volumes;
            const std::string name = nameOf(world, chosen[i]);
            const auto result =
                shockwave::generatePcgVolume(world, engine().assets(), source, chosen[i], m_tool.dryRun);
            changed = changed || (result.run.ok && !m_tool.dryRun);
            json << (i ? ",\n      " : "\n      ");
            writeVolumeJson(json, name, *world.get<shockwave::PcgVolume>(chosen[i]), result);
            for (const std::string& problem : result.problems) std::fprintf(stderr, "%s\n", problem.c_str());
            if (!result.ok) ++failures;
            if (!print) continue;
            if (result.skipped) {
                std::printf("%s: %s is off; skipped\n", shown.c_str(), name.c_str());
                continue;
            }
            std::printf(
                "%s: %s: %zu spawns in %.1f ms (at most %zu points at once)%s\n", shown.c_str(), name.c_str(),
                result.run.spawns.size(), result.run.ms, result.run.peakPoints, result.ok ? "" : ": failed");
            for (const auto& node : result.run.nodes)
                std::printf(
                    "  %-20s %-28s %8zu points  %7.2f ms\n", node.name.c_str(), node.type.c_str(), node.points,
                    node.ms);
        }
        json << "]}";
        if (!changed) continue;
        if (!shockwave::saveScene(world, engine().assets(), scene.string(), error, loaded.hooks)) {
            std::fprintf(stderr, "Player: %s\n", error.c_str());
            ++failures;
        } else if (print) {
            std::printf("  wrote %s\n", shown.c_str());
        }
    }
    json << (scenesWithVolumes ? "\n  ]\n}\n" : "]\n}\n");
    if (volumes == 0) {
        if (!m_tool.pcgVolume.empty()) {
            std::fprintf(stderr, "Player: there's no procedural volume called \"%s\"\n", m_tool.pcgVolume.c_str());
            ++failures;
        } else if (print) {
            std::printf("no procedural volumes\n");
        }
    }
    if (print && m_tool.dryRun) std::printf("dry run: nothing changed\n");
    if (!print)
        std::fputs(json.str().c_str(), stdout);
    else if (!m_tool.benchmarkJson.empty())
        std::ofstream(m_tool.benchmarkJson, std::ios::binary) << json.str();
    return failures ? 1 : 0;
}

int Player::pcgClean() {
    ToolScene loaded;
    std::string error;
    const std::string shown = m_project.relative(m_tool.scene);
    if (!shockwave::loadScene(loaded.world, engine().assets(), m_tool.scene.string(), error, loaded.hooks)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return 1;
    }
    const size_t removed = shockwave::removePcgOrphans(loaded.world);
    if (removed == 0) {
        std::printf("%s: no orphaned generated entities; unchanged\n", shown.c_str());
        return 0;
    }
    if (!shockwave::saveScene(loaded.world, engine().assets(), m_tool.scene.string(), error, loaded.hooks)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return 1;
    }
    std::printf("%s: removed %zu orphaned generated entities\n", shown.c_str(), removed);
    return 0;
}

void Player::checkPcgVolumes(
    const shockwave::World& world, const std::string& scene, std::vector<std::string>& problems) {
    for (const shockwave::Entity e : volumesIn(world)) {
        const auto& volume = *world.get<shockwave::PcgVolume>(e);
        const std::string where = scene + ": entity '" + nameOf(world, e) + "': PcgVolume: ";
        const auto* id = world.get<shockwave::PersistentIdentity>(e);
        if (!id || id->id.empty())
            problems.push_back(where + "it has no PersistentIdentity, which what it makes refers to");
        if (volume.graph.empty()) {
            problems.push_back(where + "it names no graph");
            continue;
        }
        const auto program = shockwave::pcgLibrary().load(volume.graph);
        if (!program) {
            problems.push_back(where + "its graph " + volume.graph + " is missing or doesn't compile");
            continue;
        }
        const size_t before = problems.size();
        for (const auto& [name, value] : shockwave::parsePcgParams(volume.params))
            if (!program->findParam(name)) problems.push_back(where + volume.graph + " has no param '" + name + "'");
        std::string error;
        const std::string hash = shockwave::pcgVolumeHash(world, e, error);
        if (!error.empty()) problems.push_back(where + error);
        if (problems.size() != before || !volume.enabled) continue;
        if (volume.bakedHash.empty())
            std::printf("warning %snothing is generated yet; run --pcg-bake\n", where.c_str());
        else if (hash != volume.bakedHash)
            std::printf("warning %svolume out of date; run --pcg-bake\n", where.c_str());
    }
    world.forEachEntity([&](shockwave::Entity e) {
        if (!world.has<shockwave::Spline>(e)) return;
        const auto& spline = *world.get<shockwave::Spline>(e);
        std::vector<glm::vec3> points;
        std::string error;
        if (!shockwave::parseSplinePoints(spline.points, points, error))
            problems.push_back(scene + ": entity '" + nameOf(world, e) + "': Spline: " + error);
        else if (spline.closed && points.size() < 3)
            problems.push_back(
                scene + ": entity '" + nameOf(world, e) + "': Spline: a closed spline needs 3 points or more");
    });
    if (const size_t orphans = shockwave::pcgOrphans(world).size())
        std::printf("warning %s: %zu orphaned generated entities; run --pcg-clean\n", scene.c_str(), orphans);
}

void Player::checkPcgGraphs(std::vector<std::string>& problems) {
    const fs::path content = m_project.assetFolder;
    const std::string folder = m_project.relative(content) + "/";
    std::vector<std::string> graphs;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(content, ec))
        if (entry.is_regular_file(ec) && entry.path().extension() == ".swpcg")
            graphs.push_back(entry.path().lexically_relative(content).generic_string());
    std::sort(graphs.begin(), graphs.end());
    for (const std::string& path : graphs) {
        std::vector<std::string> found;
        const auto program = shockwave::pcgLibrary().load(path, &found);
        for (const std::string& problem : found)
            if (isWarning(problem))
                std::printf("%s%s\n", folder.c_str(), problem.c_str());
            else
                problems.push_back(folder + problem);
        if (program) std::printf("ok %s%s (%zu nodes)\n", folder.c_str(), path.c_str(), program->steps.size());
    }
}

}   // namespace player
