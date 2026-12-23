// Procedural generation (PG1, docs/Procedural.md): --pcg-schema, --pcg --dump, --pcg-bake,
// --pcg-clean and what --check says about graphs and volumes.

#include "Player.h"

#include <Assets/TerrainData.h>
#include <Engine/Foliage.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/SplineMath.h>
#include <Engine/Terrain.h>
#include <GameFramework/PcgBake.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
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
         << ", \"spawns\": " << result.run.spawns.size()
         << ", \"instances\": " << result.run.placed() - result.run.spawns.size()
         << ", \"flatten\": " << result.run.flatten.size() << ", \"removed\": " << result.bake.removed
         << ", \"peak_points\": " << result.run.peakPoints << ", \"cells\": " << result.run.cells
         << ", \"cells_run\": " << result.run.cellsRun << ", \"ms\": " << result.run.ms << ", \"nodes\": [";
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
// Runs the volumes' graphs for what they'd level (Terrain.FlattenAlong) and levels it.
// Returns the terrain assets that changed.
std::vector<std::string> flattenTerrains(
    shockwave::Engine& engine, const shockwave::World& world, const std::vector<shockwave::Entity>& volumes,
    std::vector<std::string>& problems) {
    std::vector<std::string> changed;
    const shockwave::PcgSource source(world, engine.assets(), engine.jobs());
    std::vector<shockwave::PcgFlatten> flatten;
    for (const shockwave::Entity e : volumes) {
        const auto& volume = *world.get<shockwave::PcgVolume>(e);
        const auto program = volume.enabled ? shockwave::pcgLibrary().load(volume.graph) : nullptr;
        if (!program || !shockwave::pcgFlattens(*program)) continue;
        const auto run = shockwave::executePcg(*program, source.context(e), shockwave::parsePcgParams(volume.params));
        for (const auto& problem : run.problems)
            problems.push_back(volume.graph + ":" + std::to_string(problem.line) + ": " + problem.message);
        flatten.insert(flatten.end(), run.flatten.begin(), run.flatten.end());
    }
    if (flatten.empty()) return changed;
    world.forEachEntity([&](shockwave::Entity e) {
        const auto* terrain = world.get<shockwave::Terrain>(e);
        const auto asset = terrain ? engine.assets().terrain(terrain->asset) : nullptr;
        if (!asset || !asset->data || std::ranges::find(changed, terrain->asset) != changed.end()) return;
        const glm::vec3 corner(shockwave::worldMatrix(world, e)[3]);
        auto data = std::make_shared<shockwave::TerrainData>(*asset->data);
        glm::ivec4 rect{1, 1, 0, 0};
        for (const auto& each : flatten) {
            glm::ivec4 touched;
            if (shockwave::applyPcgFlatten(*data, corner, each, touched)) rect = shockwave::unionRect(rect, touched);
        }
        if (rect.x > rect.z) return;
        std::vector<shockwave::MeshHandle> retired;
        engine.assets().addTerrain(
            terrain->asset, shockwave::updateTerrain(engine.renderer(), *asset, std::move(data), rect, retired));
        for (const shockwave::MeshHandle mesh : retired) engine.renderer().destroyMesh(mesh);
        changed.push_back(terrain->asset);
    });
    return changed;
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
        if (m_tool.pcgApplyTerrain && !m_tool.dryRun) {
            std::vector<std::string> wrong;
            for (const std::string& name : flattenTerrains(engine(), world, chosen, wrong)) {
                if (!shockwave::writeTerrain(
                        m_project.assetFolder / name, m_project.assetFolder, *engine().assets().terrain(name)->data,
                        error))
                    wrong.push_back("can't save " + name + ": " + error);
                else if (print)
                    std::printf("%s: levelled %s\n", shown.c_str(), name.c_str());
            }
            for (const std::string& problem : wrong) std::fprintf(stderr, "%s\n", problem.c_str());
            if (!wrong.empty()) ++failures;
        }
        const shockwave::PcgSource source(world, engine().assets(), engine().jobs());
        // What large volumes' cells made last time, so only those that changed run.
        const fs::path cells = shockwave::PcgCellCache::fileFor(scene);
        shockwave::PcgCellCache cache;
        if (!m_tool.dryRun) cache.load(cells);
        bool changed = false;
        std::set<std::string> foliage;   // assets to save
        for (size_t i = 0; i < chosen.size(); ++i) {
            ++volumes;
            const std::string name = nameOf(world, chosen[i]);
            const auto result =
                shockwave::generatePcgVolume(world, engine().assets(), source, chosen[i], m_tool.dryRun, &cache);
            changed = changed || (result.run.ok && !m_tool.dryRun);
            for (const auto& [asset, data] : result.bake.foliage) {
                engine().assets().addFoliage(asset, data);
                foliage.insert(asset);
            }
            json << (i ? ",\n      " : "\n      ");
            writeVolumeJson(json, name, *world.get<shockwave::PcgVolume>(chosen[i]), result);
            for (const std::string& problem : result.problems) std::fprintf(stderr, "%s\n", problem.c_str());
            if (!result.ok) ++failures;
            if (!print) continue;
            if (result.skipped) {
                const bool off = !world.get<shockwave::PcgVolume>(chosen[i])->enabled;
                std::printf("%s: %s is %s; skipped\n", shown.c_str(), name.c_str(), off ? "off" : "made at play");
                continue;
            }
            std::printf(
                "%s: %s: %zu spawns in %.1f ms (at most %zu points at once)%s\n", shown.c_str(), name.c_str(),
                result.run.placed(), result.run.ms, result.run.peakPoints, result.ok ? "" : ": failed");
            if (result.run.cells > 1) std::printf("  ran %zu of %zu cells\n", result.run.cellsRun, result.run.cells);
            if (!result.run.together.empty())
                std::printf(
                    "  in one piece, not in cells: node '%s' needs all its points at once\n",
                    result.run.together.c_str());
            for (const auto& node : result.run.nodes)
                std::printf(
                    "  %-20s %-28s %8zu points  %7.2f ms\n", node.name.c_str(), node.type.c_str(), node.points,
                    node.ms);
        }
        json << "]}";
        if (!changed) continue;
        cache.prune(world);
        if (cache.size() > 0 && !cache.save(cells, error))
            std::fprintf(stderr, "Player: %s\n", error.c_str());   // only slower next time
        for (const std::string& asset : foliage) {
            if (!shockwave::writeFoliage(
                    m_project.assetFolder / asset, m_project.assetFolder, *engine().assets().foliage(asset), error)) {
                std::fprintf(stderr, "Player: can't save %s: %s\n", asset.c_str(), error.c_str());
                ++failures;
            } else if (print) {
                std::printf("  wrote %s\n", asset.c_str());
            }
        }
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

// Foliage assets with the volume ids of generated instances whose volume no scene has.
std::vector<std::pair<std::string, std::string>> Player::foliageOrphans() {
    std::vector<std::pair<std::string, std::string>> orphans;
    for (const std::string& asset : engine().assets().foliages())
        if (const auto data = engine().assets().foliage(asset))
            for (const std::string& file : data->generated)
                orphans.emplace_back(asset, shockwave::generatedFoliageVolume(file));
    if (orphans.empty()) return orphans;
    std::string text;   // every scene and layer
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(m_project.sceneFolder, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".swscene") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        // What's generated names its volume too, so only an entity's own id counts.
        for (std::string line; std::getline(in, line);)
            if (line.find("volume") == std::string::npos) text += line + "\n";
    }
    std::erase_if(orphans, [&](const auto& each) { return text.find(each.second) != std::string::npos; });
    return orphans;
}

int Player::pcgClean() {
    ToolScene loaded;
    std::string error;
    const std::string shown = m_project.relative(m_tool.scene);
    if (!shockwave::loadScene(loaded.world, engine().assets(), m_tool.scene.string(), error, loaded.hooks)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return 1;
    }
    // Foliage the scene shows, made by a volume that's in none of the project's scenes.
    std::set<std::string> gone;
    for (const auto& [asset, volume] : foliageOrphans()) {
        bool shows = false;
        loaded.world.each<const shockwave::Foliage>(
            [&](shockwave::Entity, const shockwave::Foliage& foliage) { shows = shows || foliage.asset == asset; });
        if (shows) gone.insert(volume);
    }
    size_t instances = 0;
    std::set<std::string> cleaned;
    for (const std::string& volume : gone) {
        instances += shockwave::pcgFoliageCount(engine().assets(), volume);
        for (const auto& [asset, data] : shockwave::clearPcgFoliage(engine().assets(), volume)) {
            engine().assets().addFoliage(asset, data);
            cleaned.insert(asset);
        }
    }
    for (const std::string& asset : cleaned)
        if (!shockwave::writeFoliage(
                m_project.assetFolder / asset, m_project.assetFolder, *engine().assets().foliage(asset), error)) {
            std::fprintf(stderr, "Player: can't save %s: %s\n", asset.c_str(), error.c_str());
            return 1;
        }
    if (instances > 0) std::printf("%s: removed %zu orphaned foliage instances\n", shown.c_str(), instances);
    const size_t removed = shockwave::removePcgOrphans(loaded.world);
    if (removed == 0 && instances > 0) return 0;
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
        if (volume.cellSize < shockwave::kPcgSmallestCell || volume.cellSize > shockwave::kPcgLargestCell)
            problems.push_back(where + "cell_size goes from 16 to 512 metres");
        for (const std::string& problem : shockwave::pcgAtPlayProblems(world, e)) problems.push_back(where + problem);
        std::string error;
        const std::string hash = shockwave::pcgVolumeHash(world, engine().assets(), e, error);
        if (!error.empty()) problems.push_back(where + error);
        if (problems.size() != before || !volume.enabled) continue;
        if (volume.mode == shockwave::PcgVolume::Mode::AtPlay) {
            size_t left = 0;
            world.forEachEntity([&](shockwave::Entity made) {
                const auto* generated = world.get<shockwave::PcgGenerated>(made);
                left += id && generated && generated->volume == id->id ? 1 : 0;
            });
            if (left > 0)
                std::printf(
                    "warning %sit's made at play, but %zu entities it was baked into are still in the scene; "
                    "Clear it in the editor\n",
                    where.c_str(), left);
            continue;
        }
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
    for (const auto& [asset, volume] : foliageOrphans())
        std::printf(
            "warning %s%s: %zu instances of a procedural volume that's in no scene; run --pcg-clean\n", folder.c_str(),
            asset.c_str(), shockwave::pcgFoliageCount(engine().assets(), volume));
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
