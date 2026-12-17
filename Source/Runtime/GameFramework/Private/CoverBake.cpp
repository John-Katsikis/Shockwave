#include <GameFramework/CoverBake.h>

#include <Navigation/NavMesh.h>
#include <Physics/Physics.h>

#include <chrono>

namespace shockwave {

bool bakeCover(World& world, JobSystem& jobs, const Assets* assets, CoverBakeResult& out, std::string& error) {
    const auto started = std::chrono::steady_clock::now();
    out = {};
    if (!sceneUsesNavigation(world)) {
        error = "the scene has no NavMeshSettings or NavAgent, so no navigation mesh to find cover on";
        return false;
    }
    const NavMeshSettings settings = findNavMeshSettings(world);
    const uint64_t hash = navInputHash(world, assets, settings);
    std::shared_ptr<const NavMesh> mesh = navcache::find(hash);
    if (!mesh) {
        const NavGeometry geometry = collectNavGeometry(world, assets, settings);
        mesh = bakeNavMesh(geometry, settings, jobs, error);
        if (!mesh) return false;
    }
    // Physics only for its rays: no step, nothing written back to the world.
    PhysicsConfig config;
    config.cosmeticBodies = 0;
    PhysicsWorld physics(world, jobs, assets, config);
    physics.synchronize();
    out.points = generateCover(
        *mesh,
        [&](const glm::vec3& origin, const glm::vec3& direction, float distance,
            Entity ignore) -> std::optional<AIRayHit> {
            if (const auto hit = physics.raycast(origin, direction, distance, ignore))
                return AIRayHit{hit->entity, hit->distance};
            return std::nullopt;
        });
    out.navMeshHash = mesh->inputHash();
    for (const AICover& c : out.points) ++(c.height >= 1.8f ? out.standing : out.crouch);
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return true;
}

}   // namespace shockwave
