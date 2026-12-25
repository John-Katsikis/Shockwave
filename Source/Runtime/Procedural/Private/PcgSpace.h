#pragma once

// Nearest-point and box-overlap searches for the core nodes.

#include <Procedural/PointSet.h>

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace shockwave::pcg {

// A k-d tree over points, for the distance to the nearest one.
class NearestPoints {
public:
    // flat ignores height.
    NearestPoints(const PcgPointSet& set, bool flat);
    // Infinity when there are none.
    float distance(glm::vec3 p) const;

private:
    void build(size_t begin, size_t end);
    void search(size_t begin, size_t end, const glm::vec3& p, float& best) const;
    std::vector<glm::vec3> m_points;   // the middle of each range splits it
    std::vector<uint8_t> m_axis;
    bool m_flat;
};

// A point's bounds in the world: a box that can be turned.
struct OrientedBox {
    glm::vec3 centre{0.0f};
    glm::vec3 axes[3]{};   // unit length
    glm::vec3 half{0.0f};

    explicit OrientedBox(const PcgPoint& point);
    float radius() const { return glm::length(half); }
};
// Boxes that only touch don't overlap.
bool overlaps(const OrientedBox& a, const OrientedBox& b);

// Finds boxes near a box: a level grid whose cells are as wide as two of the largest radii,
// so whatever overlaps is in the nine cells around.
class BoxGrid {
public:
    explicit BoxGrid(float largestRadius) : m_cell(std::max(largestRadius * 2.0f, 1e-3f)) {}
    void add(const OrientedBox& box);
    // Any box added that overlaps this one; round compares spheres around them instead.
    bool hits(const OrientedBox& box, bool round = false) const;

private:
    static constexpr uint32_t kNone = UINT32_MAX;
    glm::ivec2 cellOf(const glm::vec3& p) const;
    static uint64_t key(glm::ivec2 cell);
    float m_cell;
    std::vector<OrientedBox> m_boxes;
    std::vector<uint32_t> m_next;   // the box before in the same cell
    std::unordered_map<uint64_t, uint32_t> m_last;   // only looked up, never walked: its order doesn't matter
};

}   // namespace shockwave::pcg
