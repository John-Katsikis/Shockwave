#pragma once

// Cover and position queries (AI3, docs/AI.md#cover-and-positions).
//
// Cover points come from two places: entities with a CoverPoint (placed by hand) and the
// scene's .swcover file, baked by player --bake-cover or the Navigation panel's
// "Bake cover" from the navigation mesh's wall edges and physics rays. AIWorld::findCover
// picks a point between an agent and a threat; AIWorld::findPosition scores points on a
// ring or a grid for flanking, retreating and searching. Both count against
// ai_queries_per_tick.
//
//     if (auto spot = game.ai().findCover(guard, threat, 15.0f)) game.navigation().setDestination(guard, *spot);

#include <Engine/World.h>

#include <glm/vec3.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class NavMesh;

struct AIRayHit {
    Entity entity;
    float distance = 0;
};
// The first thing hit from origin along a unit direction within distance, not counting
// `ignore`. AI reaches physics only through one of these.
using AIRaycast = std::function<std::optional<AIRayHit>(
    const glm::vec3& origin, const glm::vec3& direction, float distance, Entity ignore)>;

// One cover point in world space.
struct AICover {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};   // the way the cover faces, away from the wall
    float height = 1.0f;   // 1.0 crouch cover, 1.8 standing cover
    bool operator==(const AICover&) const = default;
};

// ---- Generation ----

// Cover along the mesh's wall edges: a candidate every 1.5 m, 0.4 m in from the edge,
// tested with two rays toward the wall at 0.6 m and 1.5 m. A hit low only is crouch cover,
// both is standing cover, neither (an open drop) is no cover. Candidates within 1.0 m of
// one already kept are dropped. The same mesh and rays give the same points in the same
// order.
std::vector<AICover> generateCover(const NavMesh& mesh, const AIRaycast& raycast);

// ---- The .swcover file ----
//
//     swcover 1
//     navmesh 0123456789abcdef
//     point 2.000 0.100 -3.250 0.000 0.000 1.000 1.0
//
// "navmesh" is the inputHash of the mesh the points were baked from, so Play finds the
// file's points for the mesh it uses without knowing the scene's path.

// Scenes/level.swscene -> Scenes/level.swcover.
std::filesystem::path coverPathFor(const std::filesystem::path& scene);
std::string coverText(std::span<const AICover> points, uint64_t navMeshHash);
bool parseCover(std::string_view text, std::vector<AICover>& points, uint64_t& navMeshHash, std::string& error);
bool writeCoverFile(
    const std::filesystem::path& file, std::span<const AICover> points, uint64_t navMeshHash, std::string& error);
// Reads the scene's .swcover, if it has one, into the cache below. Returns its points, or
// null when there's no file (error empty) or it can't be read (error says why).
std::shared_ptr<const std::vector<AICover>> loadSceneCover(const std::filesystem::path& scene, std::string& error);

// Baked cover by the inputHash of the mesh it was baked from. Thread-safe. AIWorld looks
// its mesh's points up here once the navigation mesh is ready.
namespace aicover {
void put(uint64_t navMeshHash, std::shared_ptr<const std::vector<AICover>> points);
std::shared_ptr<const std::vector<AICover>> find(uint64_t navMeshHash);
void clear();
}   // namespace aicover

// ---- Position queries ----

struct AIPositionScorer {
    enum class Kind : int {
        // weight * (1 - min(1, |distance to point - preferred| / max(preferred, 1)))
        DistanceTo,
        // weight when a ray from 1.5 m above the candidate to 1.5 m above point is clear
        VisibleFrom,
        // weight when that ray is blocked
        HiddenFrom,
        // weight * (1 - min(1, walking distance from the agent / (2 * the query's extent)))
        PathLength,
    };
    Kind kind = Kind::DistanceTo;
    glm::vec3 point{0.0f};
    float preferred = 0.0f;
    float weight = 1.0f;
};

struct AIPositionQuery {
    Entity agent;   // paths are walked from it; rays ignore it
    glm::vec3 centre{0.0f};
    enum class Shape : int { Ring, Grid };
    Shape shape = Shape::Ring;
    float radius = 8.0f;   // Ring
    int count = 12;   // Ring: points on it, 1..32
    float size = 12.0f;   // Grid: the side of the square
    float spacing = 3.0f;   // Grid: at most 6 x 6 points
    std::vector<AIPositionScorer> scorers;
};

}   // namespace shockwave
