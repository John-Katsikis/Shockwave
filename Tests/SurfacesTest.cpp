// DS1 without a GPU (docs/Surfaces.md): the Config/Surfaces.swsurfaces parser and its
// problems by line; surfaceAt's lookup order (PhysicsSurface, on the entity or a parent,
// beats the material, which beats default); spawnImpact during Play makes exactly one decal
// with the row's size and lifetime, none for a row without a decal, falls back to default
// (warning once per name) for an unknown surface, and does nothing without a table; the
// .swmaterial surface key round-trips; checkSurfaceFiles finds missing files.
#include <Assets/Assets.h>
#include <Assets/Material.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Surfaces.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/Surfaces.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

const char* kTable = R"(swsurfaces 1
# a comment
surface default decal Decals/hole.swmaterial size 0.08 life 20 effect Effects/dust.efkefc sound Audio/thud.wav
surface metal decal Decals/scuff.swmaterial size 0.06 life 30
surface flesh effect Effects/blood.efkefc sound Audio/slap.wav
)";

SurfaceTable parsed(const std::string& text, std::vector<Diagnostic>& problems) {
    SurfaceTable table;
    parseSurfaces(text, "Config/Surfaces.swsurfaces", table, problems);
    return table;
}

bool hasProblem(const std::vector<Diagnostic>& problems, const std::string& code, int line) {
    for (const auto& p : problems)
        if (p.code == code && p.line == line) return true;
    return false;
}

void parser() {
    std::vector<Diagnostic> problems;
    SurfaceTable table = parsed(kTable, problems);
    check(problems.empty() && table.loaded && table.surfaces.size() == 3, "the table parses");
    const SurfaceResponse* metal = table.exact("metal");
    check(
        metal && metal->decal == "Decals/scuff.swmaterial" && metal->size == 0.06f && metal->life == 30.0f &&
            metal->effect.empty() && metal->line == 4,
        "a row keeps its fields and line");
    const SurfaceResponse* flesh = table.exact("flesh");
    check(
        flesh && flesh->decal.empty() && flesh->size == 0.08f && flesh->life == 20.0f, "fields left out keep defaults");

    auto fails = [](const std::string& text, const std::string& code, int line) {
        std::vector<Diagnostic> found;
        SurfaceTable t;
        const bool ok = parseSurfaces(text, "Config/Surfaces.swsurfaces", t, found);
        check(!ok && hasProblem(found, code, line), "expected " + code + " on line " + std::to_string(line));
        for (const auto& d : found)
            check(
                d.file == "Config/Surfaces.swsurfaces" && d.text().rfind("Config/Surfaces.swsurfaces:", 0) == 0,
                "problems name the file and line");
    };
    fails("surface default\n", "SurfacesHeader", 1);
    fails("swsurfaces 2\n", "SurfacesHeader", 1);
    fails("swsurfaces 1\nmaterial default\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\nsurface Metal\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\nsurface metal colour red\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\nsurface metal size\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\nsurface metal size 0.1 size 0.2\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\n\nsurface metal size 0\n", "SurfacesRange", 3);
    fails("swsurfaces 1\nsurface metal life -1\n", "SurfacesRange", 2);
    fails("swsurfaces 1\nsurface metal decal ../outside.swmaterial\n", "SurfacesSyntax", 2);
    fails("swsurfaces 1\nsurface metal\nsurface metal\n", "SurfacesDuplicate", 3);
}

void lookupOrder() {
    Assets assets;
    auto withSurface = [&](const std::string& name, const std::string& surface) {
        auto material = std::make_shared<MaterialAsset>();
        material->desc.surface = surface;
        return assets.addMaterial(name, material);
    };
    const MaterialHandle wood = withSurface("wood.swmaterial", "wood");
    const MaterialHandle plain = withSurface("plain.swmaterial", "");

    World world;
    const Entity crate = world.create();
    world.add<Transform>(crate);
    world.add<MeshRenderer>(crate, {.material = wood});
    check(surfaceAt(world, &assets, crate) == "wood", "the material's surface");
    world.add<PhysicsSurface>(crate, {"metal"});
    check(surfaceAt(world, &assets, crate) == "metal", "PhysicsSurface beats the material");

    const Entity body = world.create();
    world.add<Transform>(body);
    world.add<PhysicsSurface>(body, {"flesh"});
    const Entity arm = world.create();
    world.add<Transform>(arm);
    world.add<Parent>(arm, {body});
    world.add<MeshRenderer>(arm, {.material = wood});
    check(surfaceAt(world, &assets, arm) == "flesh", "a parent's PhysicsSurface counts too");

    const Entity wall = world.create();
    world.add<Transform>(wall);
    world.add<MeshRenderer>(wall, {.material = plain});
    check(surfaceAt(world, &assets, wall) == "default", "a material naming none is default");
    check(surfaceAt(world, nullptr, crate) == "metal", "no assets still reads the component");
    world.remove<PhysicsSurface>(crate);
    check(surfaceAt(world, nullptr, crate) == "default", "no assets and no component is default");
    check(surfaceAt(world, &assets, kNullEntity) == "default", "nothing hit is default");
}

// Runs fn once inside Play, with the session's GameContext.
struct Once final : GameMode {
    std::function<void(GameContext&)> fn;
    void fixedUpdate(GameContext& game, double) override {
        if (fn) fn(game);
        fn = nullptr;
    }
};
struct TestInstance final : GameInstance {
    std::function<void(GameContext&)> fn;
    std::unique_ptr<GameMode> createGameMode(const World&) override {
        auto mode = std::make_unique<Once>();
        mode->fn = fn;
        return mode;
    }
};

size_t decals(World& world) {
    size_t n = 0;
    world.each<const Decal, const DecalLifetime>([&](Entity, const Decal&, const DecalLifetime&) { ++n; });
    return n;
}

void impacts(JobSystem& jobs) {
    std::vector<Diagnostic> problems;
    projectSurfaces() = parsed(kTable, problems);
    World world;
    Entity mark;
    TestInstance instance;
    instance.fn = [&](GameContext& game) { mark = spawnImpact(game, {1, 2, 3}, {0, 0, 1}, "metal"); };
    {
        PlaySession session(world, jobs, instance);
        session.start();
        session.update(1.0 / 60);
        check(mark.valid() && decals(world) == 1, "one impact makes exactly one decal");
        const Decal* d = world.get<Decal>(mark);
        const DecalLifetime* life = world.get<DecalLifetime>(mark);
        check(
            d && std::abs(d->size.x - 0.06f) < 1e-6f && std::abs(d->size.y - 0.06f) < 1e-6f,
            "the decal has the row's size");
        check(life && life->seconds == 30.0f && life->fade == 2.0f, "the decal has the row's life");
        const Transform* at = world.get<Transform>(mark);
        check(at && glm::length(at->position - glm::vec3(1, 2, 3)) < 1e-4f, "the decal sits at the hit");
        session.stop();
    }

    World second;
    instance.fn = [&](GameContext& game) { mark = spawnImpact(game, {0, 0, 0}, {0, 1, 0}, "flesh"); };
    {
        PlaySession session(second, jobs, instance);
        session.start();
        session.update(1.0 / 60);
        check(!mark.valid() && decals(second) == 0, "a row without a decal makes none");
        session.stop();
    }

    World third;
    instance.fn = [&](GameContext& game) {
        spawnImpact(game, {0, 0, 0}, {0, 1, 0}, "plastic");
        mark = spawnImpact(game, {1, 0, 0}, {0, 1, 0}, "plastic");
    };
    {
        PlaySession session(third, jobs, instance);
        session.start();
        session.update(1.0 / 60);
        const Decal* d = mark.valid() ? third.get<Decal>(mark) : nullptr;
        check(decals(third) == 2 && d && std::abs(d->size.x - 0.08f) < 1e-6f, "an unknown surface uses default");
        check(projectSurfaces().warnings() == 1, "an unknown surface warns once");
        session.stop();
    }

    projectSurfaces() = {};
    World fourth;
    instance.fn = [&](GameContext& game) { mark = spawnImpact(game, {0, 0, 0}, {0, 1, 0}, "metal"); };
    {
        PlaySession session(fourth, jobs, instance);
        session.start();
        session.update(1.0 / 60);
        check(!mark.valid() && decals(fourth) == 0 && fourth.entityCount() == 0, "no table: spawnImpact does nothing");
        session.stop();
    }
}

void files() {
    const fs::path root =
        fs::temp_directory_path() /
        ("shockwave-surfaces-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content" / "Decals");
    SurfaceTable none;
    std::vector<Diagnostic> problems;
    check(loadSurfaces(root, none, problems) && !none.loaded && problems.empty(), "no file: an empty, unloaded table");

    fs::create_directories(root / "Config");
    std::ofstream(root / "Config" / "Surfaces.swsurfaces") << kTable;
    std::ofstream(root / "Content" / "Decals" / "hole.swmaterial") << "swmaterial 1\n";
    SurfaceTable table;
    check(loadSurfaces(root, table, problems) && table.loaded && problems.empty(), "the file loads");
    checkSurfaceFiles(table, root / "Content", "Config/Surfaces.swsurfaces", problems);
    size_t missing = 0;
    for (const auto& p : problems) missing += p.code == "SurfacesMissingFile" && p.error();
    check(missing == 5, "every missing file is an error (5 of 6 are missing)");
    fs::remove_all(root);

    // The material's key.
    MaterialFile file;
    std::string error;
    check(parseMaterial("swmaterial 1\nsurface metal\n", file, error) && file.surface == "metal", "surface parses");
    check(writeMaterial(file).find("surface metal") != std::string::npos, "surface is written back");
    MaterialFile bad;
    check(!parseMaterial("swmaterial 1\nsurface Metal!\n", bad, error), "a bad surface name fails");
    check(!parseMaterial("swmaterial 1\nsurface metal\nsurface wood\n", bad, error), "surface given twice fails");
    check(materialSchemaMarkdown().find("surface") != std::string::npos, "the material schema has surface");
    check(surfaceSchemaText().find("SurfacesMissingFile") != std::string::npos, "the schema lists the codes");
}

}   // namespace

int main() {
    try {
        JobSystem jobs(2);
        parser();
        lookupOrder();
        impacts(jobs);
        files();
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << "\n";
        return 1;
    }
    std::cout << "surfaces: all checks passed\n";
    return 0;
}
