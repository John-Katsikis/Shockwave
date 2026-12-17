// Navigation without a GPU: baking a mesh from colliders, paths round a wall, incremental
// rebakes, saving and loading, input hashes, settings checks, and NavAgents walking
// during a PlaySession, alone and as a crowd.
#include <Navigation/Navigation.h>

#include <Core/Jobs.h>
#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/Terrain.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PlaySession.h>

#include <cmath>
#include <filesystem>
#include <functional>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

Entity box(World& w, const glm::vec3& position, const glm::vec3& size) {
    const Entity e = w.create();
    Transform t{position};
    t.scale = size;
    w.add<Transform>(e, t);
    w.add<Collider>(e, {});   // a unit box, scaled
    return e;
}

// A 20 x 20 floor with a wall across the middle that leaves a gap at x > 6.
struct Level {
    World world;
    Entity floor, wall;
    Level() {
        floor = box(world, {0, -0.25f, 0}, {20, 0.5f, 20});
        wall = box(world, {-2, 1, 0}, {16, 2, 0.5f});
        const Entity settings = world.create();
        NavMeshSettings s;
        s.tileSize = 32;
        world.add<NavMeshSettings>(settings, s);
    }
};

std::shared_ptr<const NavMesh> bake(const World& world, JobSystem& jobs, const NavMesh* previous = nullptr) {
    const NavMeshSettings settings = findNavMeshSettings(world);
    std::string error;
    auto mesh = bakeNavMesh(collectNavGeometry(world, nullptr, settings), settings, jobs, error, previous);
    check(mesh != nullptr, "bake: " + error);
    return mesh;
}

float pathLength(const std::vector<glm::vec3>& points) {
    float length = 0;
    for (size_t i = 1; i < points.size(); ++i) length += glm::length(points[i] - points[i - 1]);
    return length;
}

void bakingAndPaths(JobSystem& jobs) {
    Level level;
    const auto mesh = bake(level.world, jobs);
    const NavMeshStats& s = mesh->stats();
    check(!mesh->empty() && s.tiles > 1 && s.polygons > 0, "the floor bakes into several tiles");
    check(s.tilesRebuilt == s.tiles, "a first bake builds every tile");

    // Straight across the wall is 6 units; the path has to go round its end at x = 6.
    std::vector<glm::vec3> path;
    bool partial = true;
    check(mesh->findPath({-4, 0, -3}, {-4, 0, 3}, path, &partial), "a path is found");
    check(!partial && path.size() > 2, "the path is complete and turns corners");
    check(pathLength(path) > 20.0f, "the path goes round the wall");
    for (const glm::vec3& p : path) check(std::abs(p.y) < 0.5f, "the path stays on the floor");

    check(mesh->raycast({-4, 0, -3}, {-4, 0, 3}).has_value(), "a straight line hits the wall");
    check(!mesh->raycast({-4, 0, -3}, {4, 0, -3}).has_value(), "a line along the wall is clear");
    check(mesh->reachable({-4, 0, -3}, {-4, 0, 3}), "the far side is reachable");
    const auto snapped = mesh->nearestPoint({2, 3, 5});
    check(snapped && std::abs(snapped->y) < 0.5f, "nearestPoint drops onto the floor");
    check(!mesh->nearestPoint({100, 0, 100}).has_value(), "nothing near a point far off the mesh");
    check(!mesh->findPath({100, 0, 100}, {0, 0, 5}, path), "no path from off the mesh");

    // Close the gap: now the far side can't be reached, and paths come out partial.
    Transform& wall = *level.world.get<Transform>(level.wall);
    wall.position.x = 0;
    wall.scale.x = 21;
    const auto closed = bake(level.world, jobs, mesh.get());
    check(closed->stats().tilesRebuilt < closed->stats().tiles, "an edit rebuilds only the tiles it touched");
    check(!closed->reachable({-4, 0, -3}, {-4, 0, 3}), "a closed wall can't be walked round");
    check(closed->findPath({-4, 0, -3}, {-4, 0, 3}, path, &partial) && partial, "the path stops short");
}

void hashesAndFiles(JobSystem& jobs) {
    Level level;
    const NavMeshSettings settings = findNavMeshSettings(level.world);
    const uint64_t before = navInputHash(level.world, nullptr, settings);
    check(before == navInputHash(level.world, nullptr, settings), "the hash is stable");
    level.world.get<Transform>(level.wall)->position.z = 2;
    check(before != navInputHash(level.world, nullptr, settings), "moving a wall changes the hash");
    NavMeshSettings wider = settings;
    wider.agentRadius = 0.6f;
    check(
        navInputHash(level.world, nullptr, wider) != navInputHash(level.world, nullptr, settings),
        "the settings are part of the hash");

    // A dynamic body isn't walked on, so it doesn't change the bake.
    const uint64_t staticOnly = navInputHash(level.world, nullptr, settings);
    const Entity crate = box(level.world, {5, 3, 5}, {1, 1, 1});
    level.world.add<RigidBody>(crate, {});
    check(navInputHash(level.world, nullptr, settings) == staticOnly, "dynamic bodies are left out");
    // NavModifier Ignore leaves the wall out.
    level.world.add<NavModifier>(level.wall, {NavModifier::Mode::Ignore});
    const auto open = bake(level.world, jobs);
    std::vector<glm::vec3> path;
    check(
        open->findPath({-4, 0, -3}, {-4, 0, 3}, path) && pathLength(path) < 7.0f, "an ignored wall is walked through");

    const auto mesh = bake(level.world, jobs);
    const fs::path file = fs::temp_directory_path() / "shockwave-navigation-test.swnavmesh";
    std::string error;
    check(mesh->save(file, error), "save: " + error);
    const auto loaded = NavMesh::load(file, error);
    check(loaded != nullptr, "load: " + error);
    check(
        loaded->inputHash() == mesh->inputHash() && loaded->stats().polygons == mesh->stats().polygons,
        "a loaded mesh matches the saved one");
    check(loaded->findPath({-4, 0, -3}, {-4, 0, 3}, path), "a loaded mesh answers queries");
    fs::remove(file);
    check(navMeshPathFor("Scenes/level.swscene") == fs::path("Scenes/level.swnavmesh"), "mesh file sits by the scene");
    check(!NavMesh::load(file, error) && !error.empty(), "a missing file is an error");

    NavMeshSettings bad;
    bad.cellSize = 0;
    bad.agentRadius = -1;
    check(validateNavMeshSettings(bad).size() >= 2, "bad settings are reported");
    check(validateNavMeshSettings(NavMeshSettings{}).empty(), "the defaults are valid");
}

struct NoGame final : GameMode {};
struct TestInstance final : GameInstance {
    std::unique_ptr<GameMode> createGameMode(const World&) override { return std::make_unique<NoGame>(); }
};

void agentsWalk(JobSystem& jobs) {
    Level level;
    navcache::clear();
    TestInstance instance;
    const Entity agent = level.world.create();
    level.world.add<Transform>(agent, {glm::vec3(-4, 0, -3)});
    NavAgent a;
    a.destination = {-4, 0, 3};
    a.hasDestination = true;
    level.world.add<NavAgent>(agent, a);
    // A small crowd walking the other way through the same gap.
    for (int i = 0; i < 8; ++i) {
        const Entity e = level.world.create();
        level.world.add<Transform>(e, {glm::vec3(6.0f + float(i % 4), 0, 3.0f + float(i / 4))});
        NavAgent other;
        other.destination = {6.0f + float(i % 4), 0, -3.0f - float(i / 4)};
        other.hasDestination = true;
        level.world.add<NavAgent>(e, other);
    }
    // An agent standing far off the mesh is reported.
    const Entity lost = level.world.create();
    level.world.add<Transform>(lost, {glm::vec3(100, 0, 100)});
    level.world.add<NavAgent>(lost, {});

    PlaySession session(level.world, jobs, instance);
    session.start();
    NavigationWorld& navigation = *session.navigation();
    check(navigation.navMesh() && navigation.baked(), "Play bakes a mesh when none was saved");
    check(navigation.agentCount() == 10, "every agent joins the crowd");
    bool reportedLost = false;
    for (const NavDiagnostic& d : navigation.diagnostics()) reportedLost |= d.entity == lost;
    check(reportedLost, "an agent off the mesh is reported");

    std::vector<glm::vec3> path;
    bool sawPath = false;
    for (int i = 0; i < 60 * 20 && !level.world.get<NavAgent>(agent)->arrived; ++i) {
        session.update(1.0 / 60);
        sawPath |= navigation.agentPath(agent, path);
    }
    const glm::vec3 end = level.world.get<Transform>(agent)->position;
    check(level.world.get<NavAgent>(agent)->arrived, "the agent arrives");
    check(glm::length(end - glm::vec3(-4, 0, 3)) < 0.6f, "the agent ends at its destination");
    check(sawPath, "the agent's path can be read for drawing");
    check(navigation.averageStepMs() >= 0.0 && navigation.averageStepMs() < 5.0, "the crowd step is cheap");

    // Following a moving target, then stopping.
    const Entity target = level.world.create();
    level.world.add<Transform>(target, {glm::vec3(-6, 0, 6)});
    check(navigation.setTarget(agent, target), "setTarget");
    for (int i = 0; i < 60 * 5; ++i) session.update(1.0 / 60);
    check(glm::length(level.world.get<Transform>(agent)->position - glm::vec3(-6, 0, 6)) < 1.0f, "it follows a target");
    check(navigation.stop(agent) && !level.world.get<NavAgent>(agent)->hasDestination, "stop clears the goal");
    check(!navigation.setDestination(target, {0, 0, 0}), "setDestination needs a NavAgent");
    session.stop();

    // Play again with the same scene: the mesh comes from the cache, not a new bake.
    PlaySession again(level.world, jobs, instance);
    again.start();
    check(again.navigation()->navMesh() && !again.navigation()->baked(), "a second Play reuses the bake");
    again.stop();
}

void noNavigation(JobSystem& jobs) {
    World world;
    box(world, {0, 0, 0}, {10, 1, 10});
    TestInstance instance;
    PlaySession session(world, jobs, instance);
    session.start();
    check(session.navigation() && !session.navigation()->navMesh(), "scenes without navigation bake nothing");
    std::vector<glm::vec3> path;
    check(!session.navigation()->findPath({0, 0, 0}, {1, 0, 1}, path), "queries say no without a mesh");
    session.update(1.0 / 60);
    session.stop();
}

}   // namespace

// Terrain (W1a): a flat terrain with a steep ridge across it, open at one end. The path
// across goes round the ridge's end instead of over it.
void terrainPaths(JobSystem& jobs) {
    Assets assets;
    auto data = std::make_shared<TerrainData>(flatTerrain(65, 0.5f, 0.0f, 10.0f, 0.0f));
    for (uint32_t z = 30; z <= 34; ++z)
        for (uint32_t x = 0; x <= 48; ++x) data->heights[z * 65 + x] = data->value(3.0f);
    auto asset = std::make_shared<TerrainAsset>();
    asset->data = data;
    assets.addTerrain("terrain/ridge.swterrain", asset);
    World world;
    const Entity ground = world.create();
    world.add<Transform>(ground, {glm::vec3(-16.0f, 0.0f, -16.0f)});
    world.add<Terrain>(ground, {"terrain/ridge.swterrain"});
    Collider shape;
    shape.shape = Collider::Shape::Terrain;
    world.add<Collider>(ground, shape);
    const Entity settingsEntity = world.create();
    NavMeshSettings settings;
    settings.tileSize = 32;
    world.add<NavMeshSettings>(settingsEntity, settings);
    std::string error;
    const NavGeometry geometry = collectNavGeometry(world, &assets, settings);
    check(geometry.sources == 1 && !geometry.triangles.empty(), "the terrain is a navigation source");
    // Two triangles per quad at every 2nd point: 32 x 32 quads.
    check(geometry.triangles.size() == size_t(32 * 32 * 2 * 3), "terrain triangles at every 2nd point");
    auto mesh = bakeNavMesh(geometry, settings, jobs, error);
    check(mesh != nullptr, "bake: " + error);
    std::vector<glm::vec3> path;
    bool partial = true;
    check(mesh->findPath({-8, 0, -4}, {-8, 0, 4}, path, &partial), "a path across the terrain is found");
    check(!partial, "the path is complete");
    check(pathLength(path) > 30.0f, "the path goes round the ridge, not over it");
    for (const glm::vec3& p : path) check(p.y < 1.0f, "the path stays off the steep ridge");
    // Raising the terrain changes the navigation input.
    const uint64_t before = navInputHash(world, &assets, settings);
    auto raised = std::make_shared<TerrainData>(*data);
    raised->heights[0] = raised->value(1.0f);
    auto next = std::make_shared<TerrainAsset>();
    next->data = raised;
    assets.addTerrain("terrain/ridge.swterrain", next);
    check(navInputHash(world, &assets, settings) != before, "sculpting a terrain changes the input hash");
}

// Navigation links (AI6): two platforms with a gap a walker can't cross. A path exists
// only with a NavLink over the gap; the link changes the input hash; an agent walks
// across it, onLink reports its kind on the way, and it arrives.
void links(JobSystem& jobs) {
    auto build = [](World& world, bool withLink) {
        box(world, {-4, -0.25f, 0}, {6, 0.5f, 6});   // platform A: x -7..-1
        box(world, {4, -0.25f, 0}, {6, 0.5f, 6});   // platform B: x 1..7
        const Entity settings = world.create();
        NavMeshSettings s;
        s.tileSize = 32;
        world.add<NavMeshSettings>(settings, s);
        if (!withLink) return kNullEntity;
        const Entity end = world.create();
        world.add<Transform>(end, {glm::vec3(1.8f, 0, 0)});
        const Entity start = world.create();
        world.add<Transform>(start, {glm::vec3(-1.8f, 0, 0)});
        NavLink link;
        link.end = end;
        link.kind = 2;
        world.add<NavLink>(start, link);
        return start;
    };
    World without, with;
    build(without, false);
    const Entity link = build(with, true);
    const NavMeshSettings settings = findNavMeshSettings(with);
    check(
        navInputHash(without, nullptr, settings) != navInputHash(with, nullptr, settings),
        "a link changes the navigation input hash");
    const uint64_t before = navInputHash(with, nullptr, settings);
    with.get<NavLink>(link)->kind = 3;
    check(navInputHash(with, nullptr, settings) != before, "changing a link changes the hash");
    with.get<NavLink>(link)->kind = 2;

    const glm::vec3 from(-5, 0, 0), to(5, 0, 0);
    std::vector<glm::vec3> path;
    bool partial = false;
    const auto gap = bake(without, jobs);
    check(!gap->reachable(from, to), "without a link the far platform can't be reached");
    const auto linked = bake(with, jobs);
    check(linked->links().size() == 1 && linked->links()[0].kind == 2, "the link is baked into the mesh");
    check(linked->findPath(from, to, path, &partial) && !partial, "with the link a whole path exists");
    check(linked->reachable(from, to), "and the far platform is reachable");

    // An agent walks over it.
    navcache::clear();
    const Entity agent = with.create();
    with.add<Transform>(agent, {from});
    NavAgent a;
    a.destination = to;
    a.hasDestination = true;
    with.add<NavAgent>(agent, a);
    TestInstance instance;
    PlaySession session(with, jobs, instance);
    session.start();
    NavigationWorld& navigation = *session.navigation();
    bool crossed = false;
    int kind = -1;
    for (int i = 0; i < 60 * 20 && !with.get<NavAgent>(agent)->arrived; ++i) {
        session.update(1.0 / 60);
        int k = -1;
        if (navigation.onLink(agent, k)) {
            crossed = true;
            kind = k;
        }
    }
    check(crossed && kind == 2, "onLink reports the link's kind while the agent crosses");
    check(with.get<NavAgent>(agent)->arrived, "the agent arrives on the far platform");
    check(glm::length(with.get<Transform>(agent)->position - to) < 0.6f, "it ends at its destination");
    session.stop();

    // player --check's rules.
    World bad;
    const Entity good = bad.create();
    bad.add<Transform>(good);
    const Entity noEnd = bad.create();
    bad.add<Name>(noEnd, Name{"No end"});
    bad.add<Transform>(noEnd);
    bad.add<NavLink>(noEnd);
    const Entity self = bad.create();
    bad.add<Name>(self, Name{"Self"});
    bad.add<Transform>(self);
    bad.add<NavLink>(self, NavLink{self});
    const Entity fine = bad.create();
    bad.add<Name>(fine, Name{"Fine"});
    bad.add<Transform>(fine);
    bad.add<NavLink>(fine, NavLink{good});
    const Entity cost = bad.create();
    bad.add<Name>(cost, Name{"Cost"});
    bad.add<NavLink>(cost, NavLink{good, true, 0.0f});
    const std::vector<std::string> problems = navLinkProblems(bad);
    auto has = [&](const std::string& text) {
        return std::any_of(problems.begin(), problems.end(), [&](const std::string& p) { return p.find(text) == 0; });
    };
    check(problems.size() == 4, "four NavLink problems, got " + std::to_string(problems.size()));
    check(has("entity 'No end': NavLink has no end"), "a link without an end is reported");
    check(has("entity 'Self': NavLink ends where it starts"), "a link to itself is reported");
    check(
        has("entity 'Cost': NavLink needs a Transform") && has("entity 'Cost': NavLink cost must be positive"),
        "a link without a Transform and with cost 0 is reported");
    check(!has("entity 'Fine'"), "a good link has no problems");
    std::cout << "  links: a path only with the link, the hash follows it, an agent crosses it, --check rules\n";
}

int main() {
    try {
        registerNavigationComponents();
        JobSystem jobs(3);
        bakingAndPaths(jobs);
        hashesAndFiles(jobs);
        agentsWalk(jobs);
        noNavigation(jobs);
        terrainPaths(jobs);
        links(jobs);
    } catch (const std::exception& e) {
        std::cerr << "navigation test failed: " << e.what() << '\n';
        return 1;
    }
    std::cout << "navigation test passed\n";
    return 0;
}
