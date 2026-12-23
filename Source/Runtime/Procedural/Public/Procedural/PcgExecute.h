#pragma once

// Running a compiled procedural graph. It reads a world, never changes it: what it wants
// placed comes back as a list (bakePcgVolume in PcgComponents.h puts it in the world).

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
    JobSystem* jobs = nullptr;
};

struct PcgSpawn {
    std::string prefab;   // one of these is set: a Content path
    std::string model;
    glm::mat4 transform{1.0f};   // in the world
    uint32_t seed = 0;   // from its point and the output node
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
    std::vector<PcgDebugPoints> debug;
    std::vector<PcgProblem> problems;
    std::vector<PcgNodeRun> nodes;   // in running order
    size_t peakPoints = 0;   // the most alive at once
    double ms = 0.0;
    bool cancelled = false;
    // False: a node failed or it was cancelled, and there's nothing to place.
    bool ok = false;
};
struct PcgExecuteOptions {
    const std::atomic<bool>* cancel = nullptr;   // checked between nodes
    bool keepOutputs = false;   // every node's points, in PcgNodeRun::outputs
    bool runUnused = false;   // nodes that lead to no output too
};

// Runs the nodes in order on the calling thread. paramOverrides are name and literal text
// (parsePcgParams). The same program, context and overrides give the same result.
PcgResult executePcg(
    const PcgProgram& program, const PcgContext& context,
    const std::vector<std::pair<std::string, std::string>>& paramOverrides = {}, const PcgExecuteOptions& options = {});

}   // namespace shockwave
