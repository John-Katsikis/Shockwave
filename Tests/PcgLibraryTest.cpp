// The starter graphs (PG6, docs/Procedural.md#the-starter-library): every one compiles without
// a problem and is described, and those for a volume fill a flat scene, on what they should
// and off what they shouldn't, the same way twice and within two seconds.
//   pcg_library_test <Templates/Procedural>
#include <Assets/Assets.h>

#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SplineMath.h>
#include <GameFramework/PcgBake.h>
#include <Procedural/PcgComponents.h>
#include <Renderer/Mesh.h>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

struct Scene {
    Assets assets;
    JobSystem jobs{2};
    World world;
    Entity volume, road, fence;

    Entity box(const char* name, const glm::vec3& at, const glm::vec3& size) {
        const Entity e = world.create();
        world.add<Name>(e, {name});
        world.add<Transform>(e, {.position = at, .scale = size});
        MeshRenderer renderer;
        renderer.mesh = assets.findMesh("cube");
        world.add<MeshRenderer>(e, renderer);
        world.add<Collider>(e);
        return e;
    }
    Entity spline(const char* name, const char* points) {
        const Entity e = world.create();
        world.add<Name>(e, {name});
        world.add<Transform>(e);
        world.add<Spline>(e, {points, false, 4.0f});
        return e;
    }
    explicit Scene(const fs::path& content) {
        assets.addMesh("cube", MeshHandle{1}, std::make_shared<const MeshData>(makeCube(1)));
        assets.addMesh("sphere", MeshHandle{2}, std::make_shared<const MeshData>(makeSphere(0.5f)));
        prefabs().setup(content, &assets);
        box("Floor", {0, -0.5f, 0}, {60, 1, 60});
        box("Wall 1", {0, 1.5f, -8}, {24, 3, 0.4f});
        box("Ruin", {12, 1, 12}, {2, 2, 2});
        box("Building", {-14, 1, 14}, {3, 2, 3});
        road = spline("Road", "-28 0 -6; -8 0 6; 10 0 -4; 28 0 8");
        fence = spline("Fence", "-20 0 -20; 0 0 -16; 20 0 -20");
        volume = world.create();
        world.add<Name>(volume, {"Volume"});
        world.add<Transform>(volume, {glm::vec3(0, 2, 0)});
        world.add<PersistentIdentity>(volume, {"11111111-2222-4333-8444-555555555555"});
        world.add<PcgVolume>(volume);
        world.get<PcgVolume>(volume)->halfExtents = {24, 4, 24};
    }
    ~Scene() {
        prefabs().setup({}, nullptr);
        pcgLibrary().clear();
    }
    // Where it put each kind of thing.
    std::map<std::string, std::vector<glm::vec3>> bake(const std::string& graph) {
        world.get<PcgVolume>(volume)->graph = graph;
        const PcgSource source(world, assets, jobs);
        const auto result = generatePcgVolume(world, assets, source, volume);
        for (const std::string& problem : result.problems) std::cerr << problem << "\n";
        check(result.ok && result.problems.empty(), graph + " doesn't run cleanly");
        check(result.run.ms < 2000.0, graph + " took " + std::to_string(result.run.ms) + " ms");
        check(result.bake.made == result.run.spawns.size() && result.bake.made > 0, graph + " places what it made");
        std::map<std::string, std::vector<glm::vec3>> placed;
        for (const PcgSpawn& spawn : result.run.spawns)
            placed[fs::path(spawn.prefab).stem().string()].push_back(glm::vec3(spawn.transform[3]));
        std::cout << graph << ": " << result.run.ms << " ms;";
        for (const auto& [name, at] : placed) std::cout << " " << at.size() << " " << name;
        std::cout << "\n";
        return placed;
    }
};

void run(const fs::path& content) {
    Scene scene(content);
    size_t graphs = 0;
    for (const auto& entry : fs::recursive_directory_iterator(content)) {
        const std::string name = entry.path().lexically_relative(content).generic_string();
        if (entry.path().extension() == ".swprefab") check(prefabs().load(name) != nullptr, name + " doesn't load");
        if (entry.path().extension() != ".swpcg") continue;
        ++graphs;
        std::vector<std::string> problems;
        const auto program = pcgLibrary().load(name, &problems);
        check(program && problems.empty(), problems.empty() ? name : problems[0]);
        PcgDocument::Node node;
        node.type = kPcgGraphNode;
        node.graph = name;
        std::string error;
        check(pcgNodeDesc(node, content, error)->description.size() > 60, name + " says little of what it's for");
        for (const auto& param : program->params)
            check(
                !param.comment.empty() || param.value.type == PcgType::Asset || param.hasRange ||
                    param.value.type == PcgType::Vec3,
                name + ": what's " + param.name + "?");
        if (!program->inputs.empty()) continue;   // only a node in others
        scene.bake(name);
        check(!scene.bake(name).empty(), name + " twice");
    }
    check(graphs == 8, "eight graphs, not " + std::to_string(graphs));

    const std::string library = "Procedural/Library/";
    const auto near = [&](Entity e, const glm::vec3& p) {
        float t = 0, distance = 0;
        splineCurve(scene.world, e)->closestPoint(p, t, distance, true);
        return distance;
    };
    auto forest = scene.bake(library + "Forest.swpcg");
    check(forest["Tree"].size() > 20 && forest["Bush"].size() > 20 && forest["Grass"].size() > 200, "a forest");
    check(forest["Grass"].size() > forest["Tree"].size(), "more grass than trees");

    auto rocks = scene.bake(library + "Rocks.swpcg");
    check(rocks["Pebble"].size() > rocks["Rock"].size() && !rocks["Rock"].empty(), "more small rocks than large");
    for (const auto& [name, at] : rocks)
        for (const glm::vec3& p : at) check(glm::distance(p, {-14, p.y, 14}) >= 2.0f, "a rock at the building");

    auto clutter = scene.bake(library + "Clutter.swpcg");
    check(clutter["Crate"].size() > 20 && clutter["Carton"].size() > 20, "clutter");
    for (const auto& [name, at] : clutter)
        for (const glm::vec3& p : at) {
            check(std::abs(p.y) < 0.01f, name + " isn't on the floor");
            check(std::abs(p.x) > 12.0f || std::abs(p.z + 8) > 0.5f, name + " is in the wall");
        }

    auto fence = scene.bake(library + "Fence.swpcg");
    const float length = splineCurve(scene.world, scene.fence)->length();
    check(std::abs(float(fence["Fence"].size()) - (length / 2 + 1)) <= 1, "a section every 2 m");
    for (const glm::vec3& p : fence["Fence"]) check(near(scene.fence, p) < 0.05f, "on its line");

    auto road = scene.bake(library + "Road.swpcg");
    check(road["Kerb"].size() > 100 && road["Grass"].size() > 200, "a road");
    for (const glm::vec3& p : road["Kerb"]) check(std::abs(near(scene.road, p) - 2) < 0.1f, "kerbs down its sides");
    for (const glm::vec3& p : road["Grass"]) check(near(scene.road, p) >= 2.5f, "grass on the road");

    auto debris = scene.bake(library + "Debris.swpcg");
    size_t all = 0;
    for (const auto& [name, at] : debris)
        for (const glm::vec3& p : at) {
            const float distance = glm::distance(p, {12, p.y, 12});
            check(distance < 5.0f, "debris far from the ruin");
            ++all;
        }
    check(all > 5, "debris round the ruin");
}

}   // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: pcg_library_test <Templates/Procedural>");
        registerProceduralComponents();
        run(fs::absolute(argv[1]));
        std::cout << "pcg library: ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
