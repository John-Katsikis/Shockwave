#include "PcgSpace.h"

#include <cmath>
#include <limits>

namespace shockwave::pcg {

NearestPoints::NearestPoints(const PcgPointSet& set, bool flat) : m_axis(set.size()), m_flat(flat) {
    m_points.reserve(set.size());
    for (const PcgPoint& point : set.points)
        m_points.push_back(flat ? glm::vec3(point.position.x, 0.0f, point.position.z) : point.position);
    build(0, m_points.size());
}

void NearestPoints::build(size_t begin, size_t end) {
    if (end - begin < 2) return;
    glm::vec3 low = m_points[begin], high = low;
    for (size_t i = begin; i < end; ++i) {
        low = glm::min(low, m_points[i]);
        high = glm::max(high, m_points[i]);
    }
    const glm::vec3 size = high - low;
    const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
    const size_t middle = begin + (end - begin) / 2;
    const auto first = m_points.begin();
    std::nth_element(
        first + static_cast<std::ptrdiff_t>(begin), first + static_cast<std::ptrdiff_t>(middle),
        first + static_cast<std::ptrdiff_t>(end),
        [axis](const glm::vec3& a, const glm::vec3& b) { return a[axis] < b[axis]; });
    m_axis[middle] = static_cast<uint8_t>(axis);
    build(begin, middle);
    build(middle + 1, end);
}

void NearestPoints::search(size_t begin, size_t end, const glm::vec3& p, float& best) const {
    if (begin == end) return;
    const size_t middle = begin + (end - begin) / 2;
    const glm::vec3 d = p - m_points[middle];
    best = std::min(best, glm::dot(d, d));
    if (end - begin == 1) return;
    const float across = d[m_axis[middle]];
    const bool left = across < 0.0f;
    left ? search(begin, middle, p, best) : search(middle + 1, end, p, best);
    if (across * across >= best) return;
    left ? search(middle + 1, end, p, best) : search(begin, middle, p, best);
}

float NearestPoints::distance(glm::vec3 p) const {
    if (m_flat) p.y = 0.0f;
    float best = std::numeric_limits<float>::infinity();
    search(0, m_points.size(), p, best);
    return std::sqrt(best);
}

OrientedBox::OrientedBox(const PcgPoint& point) {
    const glm::mat3 turn = glm::mat3_cast(point.rotation);
    centre = point.position + turn * ((point.boundsMin + point.boundsMax) * 0.5f * point.scale);
    half = glm::abs((point.boundsMax - point.boundsMin) * 0.5f * point.scale);
    for (int i = 0; i < 3; ++i) axes[i] = turn[i];
}

bool overlaps(const OrientedBox& a, const OrientedBox& b) {
    const glm::vec3 between = b.centre - a.centre;
    auto apart = [&](const glm::vec3& axis) {
        float reach = 0.0f;
        for (int i = 0; i < 3; ++i)
            reach += std::abs(glm::dot(a.axes[i], axis)) * a.half[i] + std::abs(glm::dot(b.axes[i], axis)) * b.half[i];
        return std::abs(glm::dot(between, axis)) >= reach - 1e-5f;
    };
    for (int i = 0; i < 3; ++i)
        if (apart(a.axes[i]) || apart(b.axes[i])) return false;
    for (const glm::vec3& u : a.axes)
        for (const glm::vec3& v : b.axes) {
            const glm::vec3 axis = glm::cross(u, v);
            const float length = glm::length(axis);
            if (length > 1e-4f && apart(axis / length)) return false;   // parallel edges add nothing
        }
    return true;
}

glm::ivec2 BoxGrid::cellOf(const glm::vec3& p) const {
    auto cell = [&](float v) { return static_cast<int>(std::clamp(std::floor(v / m_cell), -1e9f, 1e9f)); };
    return {cell(p.x), cell(p.z)};
}

uint64_t BoxGrid::key(glm::ivec2 cell) {
    return uint64_t(static_cast<uint32_t>(cell.x)) << 32u | static_cast<uint32_t>(cell.y);
}

void BoxGrid::add(const OrientedBox& box) {
    const auto [last, made] = m_last.try_emplace(key(cellOf(box.centre)), kNone);
    m_next.push_back(last->second);
    last->second = static_cast<uint32_t>(m_boxes.size());
    m_boxes.push_back(box);
}

bool BoxGrid::hits(const OrientedBox& box, bool round) const {
    const glm::ivec2 at = cellOf(box.centre);
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y) {
            const auto last = m_last.find(key(at + glm::ivec2(x, y)));
            if (last == m_last.end()) continue;
            for (uint32_t i = last->second; i != kNone; i = m_next[i]) {
                const float reach = box.radius() + m_boxes[i].radius();
                const glm::vec3 d = box.centre - m_boxes[i].centre;
                if (glm::dot(d, d) >= reach * reach) continue;
                if (round || overlaps(box, m_boxes[i])) return true;
            }
        }
    return false;
}

}   // namespace shockwave::pcg
