#include <GameFramework/PcgBake.h>

#include <Assets/Assets.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/LightFlash.h>
#include <Engine/Prefab.h>
#include <Multiplayer/NetworkComponents.h>
#include <Physics/Physics.h>
#include <Procedural/Random.h>

#include <algorithm>
#include <chrono>

namespace shockwave {

namespace {
PhysicsConfig raysOnly() {
    PhysicsConfig config;
    config.cosmeticBodies = 0;
    return config;
}
}   // namespace

struct PcgSource::Impl {
    World world;
    const Assets& assets;
    JobSystem& jobs;
    PhysicsWorld physics;
    std::vector<PcgTerrain> terrains;   // as they were: sculpting goes on while a graph runs
    std::vector<PcgFoliage> foliages;

    Impl(const World& from, const Assets& a, JobSystem& j)
        : world(pcgSourceWorld(from)), assets(a), jobs(j), physics(world, j, &a, raysOnly()),
          terrains(pcgTerrains(world, a)), foliages(pcgFoliages(world, a)) {
        physics.synchronize();
    }
};

PcgSource::PcgSource(const World& world, const Assets& assets, JobSystem& jobs)
    : m_impl(std::make_unique<Impl>(world, assets, jobs)) {}
PcgSource::~PcgSource() = default;

PcgContext PcgSource::context(Entity volume) const {
    PcgContext context;
    context.world = &m_impl->world;
    context.assets = &m_impl->assets;
    context.content = prefabs().contentFolder();
    context.volume = volume;
    context.volumeTransform = worldMatrix(m_impl->world, volume);
    if (const PcgVolume* v = m_impl->world.get<PcgVolume>(volume)) {
        context.volumeHalfExtents = v->halfExtents;
        context.seed = static_cast<uint32_t>(v->seed);
        context.cellSize = v->cellSize;
    }
    context.jobs = &m_impl->jobs;
    context.terrains = m_impl->terrains;
    context.foliages = m_impl->foliages;
    context.raycast = [physics = &m_impl->physics](
                          const glm::vec3& origin, const glm::vec3& direction, float distance, glm::vec3& point,
                          glm::vec3& normal, Entity& hit) {
        const auto found = physics->raycast(origin, direction, distance);
        if (!found) return false;
        point = found->point;
        normal = found->normal;
        hit = found->entity;
        return true;
    };
    return context;
}

namespace {
PcgGenerateResult generate(
    World& world, const Assets& assets, const PcgSource& source, Entity volume, bool dryRun, PcgCellCache* cache,
    std::optional<uint32_t> seed) {
    PcgGenerateResult result;
    const PcgVolume* v = world.get<PcgVolume>(volume);
    if (!v) return result;
    if (!v->enabled) {
        result.skipped = result.ok = true;
        return result;
    }
    if (v->graph.empty()) {
        result.problems.push_back("the volume names no graph");
        return result;
    }
    const auto program = pcgLibrary().load(v->graph, &result.problems);
    if (!program) return result;
    PcgContext context = source.context(volume);
    if (seed) context.seed = *seed;
    PcgExecuteOptions options;
    const PersistentIdentity* identity = world.get<PersistentIdentity>(volume);
    if (cache && !dryRun && identity && !identity->id.empty() && PcgCellGrid(context).count() > 1) {
        options.cells = &cache->volume(identity->id);
        options.cellsHash = pcgCellsHash(world, assets, volume);
    }
    result.run = executePcg(*program, context, parsePcgParams(v->params), options);
    for (const PcgProblem& problem : result.run.problems)
        result.problems.push_back(v->graph + ":" + std::to_string(problem.line) + ": " + problem.message);
    result.ok = result.run.ok;
    if (!result.ok || dryRun) return result;
    result.bake = bakePcgVolume(world, assets, volume, result.run);
    result.problems.insert(result.problems.end(), result.bake.problems.begin(), result.bake.problems.end());
    result.ok = result.bake.problems.empty();
    const std::string id = world.get<PersistentIdentity>(volume)->id;
    world.each<net::NetworkObject, const PcgGenerated, const PersistentIdentity>(
        [&](net::NetworkObject& object, const PcgGenerated& generated, const PersistentIdentity& own) {
            if (generated.volume == id && object.key.empty()) object.key = own.id;
        });
    return result;
}

}   // namespace

PcgGenerateResult generatePcgVolume(
    World& world, const Assets& assets, const PcgSource& source, Entity volume, bool dryRun, PcgCellCache* cache) {
    const PcgVolume* v = world.get<PcgVolume>(volume);
    if (v && v->mode == PcgVolume::Mode::AtPlay && !dryRun) {
        PcgGenerateResult result;
        result.skipped = result.ok = true;
        return result;
    }
    return generate(world, assets, source, volume, dryRun, cache, std::nullopt);
}

std::vector<std::string> pcgAtPlayProblems(const World& world, Entity volume) {
    std::vector<std::string> problems;
    const PcgVolume* v = world.get<PcgVolume>(volume);
    if (!v || v->mode != PcgVolume::Mode::AtPlay) return problems;
    const PersistentIdentity* identity = world.get<PersistentIdentity>(volume);
    if (!identity || identity->id.empty())
        problems.push_back("it has no PersistentIdentity, so what it makes would differ every time");
    const auto program = pcgLibrary().load(v->graph);
    if (!program) return problems;   // said elsewhere
    std::vector<PcgValue> params;
    for (const PcgProgram::Param& param : program->params) params.push_back(param.value);
    for (const auto& [name, text] : parsePcgParams(v->params)) {
        const PcgProgram::Param* param = program->findParam(name);
        if (!param || param->value.type != PcgType::Asset) continue;
        // Packages take what files name, and this one is only named in the volume.
        problems.push_back(
            "it changes the asset param '" + name + "', which at_play can't: name the asset in the graph");
    }
    std::vector<std::string> prefabFiles;
    for (const PcgProgram::Step& step : program->steps) {
        if (!step.used) continue;
        if (step.node->id == "Output.Foliage")
            problems.push_back("node '" + step.name + "' adds foliage, which only a baked volume can");
        if (!step.node->output) continue;
        for (const PcgProgram::Input& input : step.inputs) {
            const PcgValue* value = input.kind == PcgProgram::Input::Kind::Constant ? &program->constants[input.index]
                                    : input.kind == PcgProgram::Input::Kind::Param  ? &params[input.index]
                                                                                    : nullptr;
            if (value && value->type == PcgType::Asset && value->text.ends_with(".swprefab") &&
                std::ranges::find(prefabFiles, value->text) == prefabFiles.end())
                prefabFiles.push_back(value->text);
        }
    }
    for (const std::string& file : prefabFiles) {
        const auto prefab = prefabs().load(file);
        if (prefab && prefab->world.count<net::NetworkObject>() > 0)
            problems.push_back(
                file + " has a NetworkObject: every machine makes at_play entities for itself, so the host can't "
                       "share them. Use a prefab without one, or bake the volume");
    }
    return problems;
}

PcgPlayReport
generatePcgAtPlay(World& world, const Assets& assets, JobSystem& jobs, std::optional<uint32_t> levelSeed) {
    PcgPlayReport report;
    std::vector<Entity> volumes;
    world.each<const PcgVolume>([&](Entity e, const PcgVolume& volume) {
        if (volume.mode == PcgVolume::Mode::AtPlay && volume.enabled) volumes.push_back(e);
    });
    if (volumes.empty()) return report;
    const auto start = std::chrono::steady_clock::now();
    const PcgSource source(world, assets, jobs);
    for (const Entity e : volumes) {
        const Name* name = world.get<Name>(e);
        const std::string where = "Procedural volume '" + (name ? name->value : std::string("?")) + "': ";
        const std::vector<std::string> wrong = pcgAtPlayProblems(world, e);
        for (const std::string& problem : wrong) report.problems.push_back(where + problem);
        if (!wrong.empty()) continue;
        const PcgVolume before = *world.get<PcgVolume>(e);
        std::optional<uint32_t> seed;   // the level's, and still another for each volume
        if (levelSeed)
            seed =
                static_cast<uint32_t>(PcgHash().number(*levelSeed).number(static_cast<uint32_t>(before.seed)).value());
        const PcgGenerateResult result = generate(world, assets, source, e, false, nullptr, seed);
        world.get<PcgVolume>(e)->bakedHash = before.bakedHash;
        for (const std::string& problem : result.problems)
            if (problem.find(": warning: ") == std::string::npos) report.problems.push_back(where + problem);
        if (!result.run.ok) continue;
        ++report.volumes;
        report.made += result.bake.made;
        const std::string id = world.get<PersistentIdentity>(e)->id;
        std::vector<Entity> made;
        world.each<const PcgGenerated>([&](Entity each, const PcgGenerated& generated) {
            if (generated.volume == id) made.push_back(each);
        });
        for (const Entity root : made)
            for (const Entity part : subtree(world, root)) world.add<NotSaved>(part);
    }
    report.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return report;
}

}   // namespace shockwave
