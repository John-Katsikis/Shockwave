#pragma once

// What flows on a procedural graph's wires: points, and the named numbers they carry
// (docs/Procedural.md).

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shockwave {

// One point: a place, a frame, and what the graph has learned about it.
struct PcgPoint {
    glm::vec3 position{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
    float density = 1.0f;   // 0..1; filters and outputs treat it as a probability or weight
    uint32_t seed = 0;   // its own, from where it was made and the graph's seed (Random.h)
    glm::vec3 boundsMin{-0.5f}, boundsMax{0.5f};   // in the point's own space, for overlap tests

    glm::vec3 up() const { return rotation * glm::vec3(0.0f, 1.0f, 0.0f); }
    glm::mat4 matrix() const;
};

// Points plus named float attributes, stored by column (one std::vector<float> per name).
struct PcgPointSet {
    static constexpr size_t kMaxPoints = 2'000'000;
    static constexpr size_t kMaxAttributes = 16;

    std::vector<PcgPoint> points;
    std::vector<std::pair<std::string, std::vector<float>>> attributes;   // at most kMaxAttributes

    size_t size() const { return points.size(); }
    // Null if there's none with this name.
    float* attribute(std::string_view name);
    const float* attribute(std::string_view name) const;
    // Creates it (every point gets fill) or returns the one there. Null when the set
    // already has kMaxAttributes others.
    float* addAttribute(std::string_view name, float fill);
    // The points at these indices, in this order, with their attributes.
    PcgPointSet pick(const std::vector<uint32_t>& indices) const;
    // Adds others' points; attributes only one side has are 0 on the other's. False, with
    // nothing added, when that would be more than kMaxAttributes.
    bool append(const PcgPointSet& others);
};

}   // namespace shockwave
