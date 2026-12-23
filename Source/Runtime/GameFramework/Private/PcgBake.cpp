#include <GameFramework/PcgBake.h>

#include <Assets/Assets.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Multiplayer/NetworkComponents.h>
#include <Physics/Physics.h>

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

PcgGenerateResult
generatePcgVolume(World& world, const Assets& assets, const PcgSource& source, Entity volume, bool dryRun) {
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
    result.run = executePcg(*program, source.context(volume), parsePcgParams(v->params));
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

}   // namespace shockwave
