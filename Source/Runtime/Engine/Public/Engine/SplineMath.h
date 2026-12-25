#pragma once

// Curves through points (docs/Procedural.md#splines): what a Spline component means. Only
// adds, multiplies, divides and takes square roots, so every machine gets the same curve.

#include <Engine/Components.h>
#include <Engine/World.h>

#include <glm/glm.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

inline constexpr size_t kMaxSplinePoints = 256;

// Spline::points: "x y z; x y z; ...". Fewer than two points, or more than
// kMaxSplinePoints, is an error too.
bool parseSplinePoints(std::string_view text, std::vector<glm::vec3>& points, std::string& error);
std::string formatSplinePoints(std::span<const glm::vec3> points);

// Centripetal Catmull-Rom: through every point, without loops or cusps between them.
// A place on it is t, from 0 to spans(): t = 2 is point 2, 2.5 is part way to the next.
class SplineCurve {
public:
    SplineCurve() = default;   // empty: use nothing but valid()
    SplineCurve(std::vector<glm::vec3> points, bool closed);   // two points or more

    bool valid() const { return m_points.size() >= 2; }
    bool closed() const { return m_closed; }
    const std::vector<glm::vec3>& points() const { return m_points; }
    size_t spans() const { return m_closed ? m_points.size() : m_points.size() - 1; }

    glm::vec3 evaluate(float t) const;
    glm::vec3 tangent(float t) const;   // unit length, the way t grows
    float length() const { return m_table.back(); }
    float atDistance(float distance) const;   // the t this far along
    // The nearest place on the curve. flat measures across the ground, ignoring height.
    glm::vec3 closestPoint(const glm::vec3& p, float& t, float& distance, bool flat = false) const;

    struct Sample {
        float t = 0.0f;
        glm::vec3 position{0.0f}, tangent{0.0f};
    };
    // Every spacing metres from the start; a closed curve's last isn't on top of its first.
    // fit changes the spacing as little as it takes for the last to be at the end.
    std::vector<Sample> sampleByDistance(float spacing, bool fit = false) const;
    // How many that would be, without making them.
    double sampleCount(float spacing) const {
        return static_cast<double>(length()) / static_cast<double>(spacing) + 1.0;
    }

private:
    static constexpr size_t kSegments = 64;   // of each span, for lengths and searching
    glm::vec3 at(size_t span, float u) const;   // u from 0 to 1

    std::vector<glm::vec3> m_points;
    bool m_closed = false;
    std::vector<glm::vec3> m_samples;   // kSegments a span, and the end
    std::vector<float> m_table;   // how far along each of those is
    struct Box {
        glm::vec3 min, max;
    };
    std::vector<Box> m_boxes;   // of each span's samples, to skip spans that are too far
};

// Whether a place on the ground is inside a closed curve, seen from above: its outline is
// sampled every half metre.
class SplineOutline {
public:
    explicit SplineOutline(const SplineCurve& curve);
    bool contains(const glm::vec2& xz) const;
    glm::vec2 min() const { return m_min; }
    glm::vec2 max() const { return m_max; }

private:
    std::vector<glm::vec2> m_outline;
    glm::vec2 m_min{0.0f}, m_max{0.0f};
};

// An entity's spline in the world: the curve through its points where they are there.
// Empty, with error, when it has none or its points don't read.
std::optional<SplineCurve> splineCurve(const World& world, Entity e, std::string* error = nullptr);

}   // namespace shockwave
