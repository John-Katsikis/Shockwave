#pragma once

// Large volumes run in cells (docs/Procedural.md, "Large volumes"): squares of the volume's
// floor that are worked on side by side and, when something changes, one by one. Points near
// an edge see those across it, so there are no seams, and the result is the same whether
// every cell ran or only those that had to.

#include <Procedural/PcgExecute.h>
#include <Procedural/PointSet.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace shockwave {

inline constexpr float kPcgSmallestCell = 16.0f, kPcgLargestCell = 512.0f, kPcgCellSize = 64.0f;

// How a volume's floor is divided. A point belongs to one cell: outside the volume, to the
// nearest one.
struct PcgCellGrid {
    static constexpr int kMostCells = 4096;

    int nx = 1, nz = 1;
    glm::vec2 side{0.0f};   // of a cell, in metres: at most the cell size asked for
    glm::vec2 half{0.0f};   // of the volume
    glm::mat4 toVolume{1.0f};   // from the world, without the volume's scale

    PcgCellGrid() = default;
    explicit PcgCellGrid(const PcgContext& context);   // by its volume and cellSize

    int count() const { return nx * nz; }
    int cellOf(const glm::vec3& world) const;
    glm::ivec2 place(int cell) const { return {cell % nx, cell / nx}; }
    // x0, z0, x1, z1 from the volume's middle; at the volume's edge it goes on far beyond.
    glm::vec4 rect(int cell) const;
    // Metres across the floor from a point to a cell; 0 for its own.
    float distance(int cell, const glm::vec3& world) const;
    // The cells around one, itself left out.
    std::vector<int> around(int cell) const;
    // 0 to 3. Cells of one colour never touch, so they can run together; higher ones see
    // what lower ones made.
    int colour(int cell) const { return (cell % nx & 1) + 2 * (cell / nx & 1); }
    // How far across an edge nodes see that keep points apart. Objects wider than this
    // can still overlap there.
    float seam() const { return std::min(side.x, side.y) * 0.25f; }
    // The same for nodes that measure distances.
    float reach() const { return std::min(side.x, side.y); }
};

// The cell a node is running for, when it's more than a matter of its own points.
struct PcgCell {
    const PcgCellGrid& grid;
    int index = 0;
    bool part = false;   // its input is the same in every cell: make what lies in this one
    const PcgPointSet* neighbours = nullptr;   // what this node made across the edges

    bool has(const glm::vec3& world) const { return grid.cellOf(world) == index; }
};

// Which part of the world a cell's nodes asked about: x0, z0, x1, z1.
struct PcgReads {
    glm::vec4 rect{
        std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest()};
    void add(float x, float z) {
        rect = {std::min(rect.x, x), std::min(rect.y, z), std::max(rect.z, x), std::max(rect.w, z)};
    }
};

// What one cell made, and enough to tell whether it would again.
struct PcgCellRecord {
    bool valid = false;
    uint64_t inputs = 0;   // the points it was given
    PcgReads reads;
    uint64_t scene = 0;   // what was in reads
    std::vector<PcgSpawn> spawns;
    std::vector<PcgInstances> instances;
    std::vector<uint32_t> points;   // per step, for the report
    std::vector<std::shared_ptr<const PcgPointSet>> seams;   // what cells around it look at
};
struct PcgVolumeCells {
    std::string made;   // from what, besides the scene (pcgCellsHash)
    int nx = 0, nz = 0;
    std::vector<PcgCellRecord> cells;
};

// Every volume's cells by its PersistentIdentity: a file beside the scene, <scene>.pcgcache.
// Only there to save time. Without it, or with one that's damaged or old, every cell runs.
class PcgCellCache {
public:
    static std::filesystem::path fileFor(const std::filesystem::path& scene);
    // False when there's none to use; the cache is empty then.
    bool load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file, std::string& error) const;   // removes it when empty
    PcgVolumeCells& volume(const std::string& id) { return m_volumes[id]; }
    void prune(const World& world);   // keeps only volumes that are in it
    void clear() { m_volumes.clear(); }
    size_t size() const { return m_volumes.size(); }

private:
    std::map<std::string, PcgVolumeCells> m_volumes;
};

}   // namespace shockwave
