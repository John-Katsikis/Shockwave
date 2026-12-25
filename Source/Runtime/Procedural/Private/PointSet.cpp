#include <Procedural/PointSet.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>

namespace shockwave {

glm::mat4 PcgPoint::matrix() const {
    return glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
}

namespace {
// An empty column has no data() to point at, but it's there: null means there's none.
float* valuesOf(std::vector<float>& column) {
    static float none = 0.0f;
    return column.empty() ? &none : column.data();
}
}   // namespace

float* PcgPointSet::attribute(std::string_view name) {
    const auto it =
        std::find_if(attributes.begin(), attributes.end(), [&](const auto& column) { return column.first == name; });
    return it == attributes.end() ? nullptr : valuesOf(it->second);
}

const float* PcgPointSet::attribute(std::string_view name) const {
    return const_cast<PcgPointSet*>(this)->attribute(name);
}

float* PcgPointSet::addAttribute(std::string_view name, float fill) {
    const auto it =
        std::find_if(attributes.begin(), attributes.end(), [&](const auto& column) { return column.first == name; });
    if (it != attributes.end()) return valuesOf(it->second);
    if (attributes.size() >= kMaxAttributes) return nullptr;
    attributes.emplace_back(std::string(name), std::vector<float>(points.size(), fill));
    return valuesOf(attributes.back().second);
}

bool PcgPointSet::append(const PcgPointSet& others) {
    const size_t missing = static_cast<size_t>(
        std::ranges::count_if(others.attributes, [&](const auto& column) { return !attribute(column.first); }));
    if (attributes.size() + missing > kMaxAttributes) return false;
    const size_t first = size(), total = first + others.size();
    points.insert(points.end(), others.points.begin(), others.points.end());
    for (auto& [name, values] : attributes) values.resize(total, 0.0f);
    for (const auto& [name, values] : others.attributes)
        std::copy(values.begin(), values.end(), addAttribute(name, 0.0f) + first);
    return true;
}

PcgPointSet PcgPointSet::pick(const std::vector<uint32_t>& indices) const {
    PcgPointSet out;
    out.points.reserve(indices.size());
    for (const uint32_t i : indices) out.points.push_back(points[i]);
    out.attributes.reserve(attributes.size());
    for (const auto& [name, values] : attributes) {
        std::vector<float> column;
        column.reserve(indices.size());
        for (const uint32_t i : indices) column.push_back(values[i]);
        out.attributes.emplace_back(name, std::move(column));
    }
    return out;
}

}   // namespace shockwave
