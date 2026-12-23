#include <Procedural/PointSet.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>

namespace shockwave {

glm::mat4 PcgPoint::matrix() const {
    return glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
}

float* PcgPointSet::attribute(std::string_view name) {
    const auto it =
        std::find_if(attributes.begin(), attributes.end(), [&](const auto& column) { return column.first == name; });
    return it == attributes.end() ? nullptr : it->second.data();
}

const float* PcgPointSet::attribute(std::string_view name) const {
    return const_cast<PcgPointSet*>(this)->attribute(name);
}

float* PcgPointSet::addAttribute(std::string_view name, float fill) {
    const auto it =
        std::find_if(attributes.begin(), attributes.end(), [&](const auto& column) { return column.first == name; });
    if (it != attributes.end()) return it->second.data();
    if (attributes.size() >= kMaxAttributes) return nullptr;
    attributes.emplace_back(std::string(name), std::vector<float>(points.size(), fill));
    return attributes.back().second.data();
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
