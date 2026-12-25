#pragma once

// Running a compiled procedural graph. It reads a world, never changes it: what it wants
// placed comes back as a list (bakePcgVolume in PcgComponents.h puts it in the world).

#include <Assets/FoliageData.h>
#include <Assets/TerrainData.h>
#include <Engine/World.h>
#include <Procedural/PcgProgram.h>

#include <glm/glm.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace shockwave {

class Assets;
class JobSystem;
struct PcgReads;
struct PcgVolumeCells;

// A Terrain in the scene, and a Foliage: what their assets held when the run began.
struct PcgTerrain {
    glm::vec3 corner{0.0f};   // where its lowest X and Z are; terrains are never turned or scaled
    std::shared_ptr<const TerrainData> data;
};
struct PcgFoliage {
    std::string asset;
    std::shared_ptr<const FoliageData> data;
};

struct PcgContext {
    const World* world = nullptr;   // the scene being generated into, without generated entities
    const Assets* assets = nullptr;
    std::filesystem::path content;   // for assets named by params
    Entity volume;   // the PcgVolume entity
    glm::mat4 volumeTransform{1.0f};
    glm::vec3 volumeHalfExtents{5.0f};
    uint32_t seed = 0;
    // Installed by the host (editor, player): what a ray meets first. direction is unit length.
    std::function<bool(
        const glm::vec3& origin, const glm::vec3& direction, float distance, glm::vec3& point, glm::vec3& normal,
        Entity& hit)>
        raycast;
    std::vector<PcgTerrain> terrains;
    std::vector<PcgFoliage> foliages;
    // The highest terrain at x, z in the world: its height, normal, and which (into terrains).
    // False where there's none.
    bool terrainHeight(float x, float z, float& height, glm::vec3& normal, size_t* which = nullptr) const;
    JobSystem* jobs = nullptr;   // runs a large volume's cells; null: one after another
    float cellSize = 0.0f;   // a volume wider than this runs in cells; 0: never
    PcgReads* reads = nullptr;   // a running cell's: what it asks the terrain is noted there
};

struct PcgSpawn {
    std::string prefab;   // one of these is set: a Content path
    std::string model;
    glm::mat4 transform{1.0f};   // in the world
    uint32_t seed = 0;   // from its point and the output node
};
// Foliage instances one Output.Foliage node made, placed in the world.
struct PcgInstances {
    std::string foliage;   // the .swfoliage asset
    std::vector<FoliageInstance> instances;
};
// Ground a Terrain.FlattenAlong node would level. Generating leaves the terrain alone:
// applyPcgFlatten (PcgComponents.h) does it, when asked to.
struct PcgFlatten {
    std::shared_ptr<const PcgSpline> spline;
    float width = 0.0f, falloff = 0.0f;   // metres: level across width, back to the old ground over falloff
};
// Points an Output.Debug node was given, for the editor to draw.
struct PcgDebugPoints {
    glm::vec3 color{1.0f};
    std::shared_ptr<const PcgPointSet> points;
};
struct PcgNodeRun {
    std::string name, type;
    size_t points = 0;   // on its outputs together
    double ms = 0.0;
    std::vector<PcgValue> outputs;   // with PcgExecuteOptions::keepOutputs
};
struct PcgResult {
    std::vector<PcgSpawn> spawns;
    std::vector<PcgInstances> instances;
    std::vector<PcgFlatten> flatten;
    std::vector<PcgDebugPoints> debug;
    std::vector<PcgProblem> problems;
    std::vector<PcgNodeRun> nodes;   // in running order
    size_t peakPoints = 0;   // the most alive at once
    double ms = 0.0;
    bool cancelled = false;
    // Volumes that run in cells: how many there are and how many ran, the others being as
    // they were. together says why a large one ran in one piece: the node that needs all points.
    size_t cells = 1, cellsRun = 1;
    std::string together;
    size_t placed() const;   // spawns and foliage instances together
    // False: a node failed or it was cancelled, and there's nothing to place.
    bool ok = false;
};
struct PcgExecuteOptions {
    const std::atomic<bool>* cancel = nullptr;   // checked between nodes
    bool keepOutputs = false;   // every node's points, in PcgNodeRun::outputs
    bool runUnused = false;   // nodes that lead to no output too
    // What the volume's cells made last time, to run only those that would differ, and
    // where to keep what they make now. Needs cellsHash (pcgCellsHash).
    PcgVolumeCells* cells = nullptr;
    std::string cellsHash;
};

// Runs the nodes in order on the calling thread, with help from context.jobs in a volume
// with cells. paramOverrides are name and literal text
// (parsePcgParams). The same program, context and overrides give the same result.
PcgResult executePcg(
    const PcgProgram& program, const PcgContext& context,
    const std::vector<std::pair<std::string, std::string>>& paramOverrides = {}, const PcgExecuteOptions& options = {});

}   // namespace shockwave
