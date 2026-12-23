#include <Engine/SplineMath.h>

#include <Engine/Hierarchy.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>

namespace shockwave {

bool parseSplinePoints(std::string_view text, std::vector<glm::vec3>& points, std::string& error) {
    points.clear();
    const char* at = text.data();
    const char* const end = at + text.size();
    const auto skip = [&] {
        while (at != end && (*at == ' ' || *at == '\t')) ++at;
    };
    for (skip(); at != end; skip()) {
        glm::vec3 point(0.0f);
        for (int i = 0; i < 3; ++i) {
            skip();
            const auto [next, ec] = std::from_chars(at, end, point[i]);
            if (ec != std::errc{} || !std::isfinite(point[i])) {
                error = "point " + std::to_string(points.size() + 1) + " isn't three numbers (x y z; x y z; ...)";
                return false;
            }
            at = next;
        }
        points.push_back(point);
        skip();
        if (at == end) break;
        if (*at++ != ';') {
            error = "expected ; after point " + std::to_string(points.size());
            return false;
        }
    }
    if (points.size() < 2 || points.size() > kMaxSplinePoints) {
        error =
            "a spline has 2 to " + std::to_string(kMaxSplinePoints) + " points, not " + std::to_string(points.size());
        return false;
    }
    return true;
}

std::string formatSplinePoints(std::span<const glm::vec3> points) {
    std::string text;
    for (const glm::vec3& p : points) text += std::format("{}{} {} {}", text.empty() ? "" : "; ", p.x, p.y, p.z);
    return text;
}

SplineCurve::SplineCurve(std::vector<glm::vec3> points, bool closed) : m_points(std::move(points)), m_closed(closed) {
    if (!valid()) return;
    m_samples.reserve(spans() * kSegments + 1);
    m_boxes.reserve(spans());
    for (size_t span = 0; span < spans(); ++span) {
        for (size_t i = 0; i < kSegments; ++i)
            m_samples.push_back(at(span, static_cast<float>(i) / static_cast<float>(kSegments)));
        const glm::vec3 last = m_points[(span + 1) % m_points.size()];
        Box box{last, last};
        for (size_t i = m_samples.size() - kSegments; i < m_samples.size(); ++i) {
            box.min = glm::min(box.min, m_samples[i]);
            box.max = glm::max(box.max, m_samples[i]);
        }
        m_boxes.push_back(box);
    }
    m_samples.push_back(m_closed ? m_points.front() : m_points.back());
    m_table.resize(m_samples.size());
    double along = 0.0;   // summed in double: a long curve has thousands of short pieces
    for (size_t i = 1; i < m_samples.size(); ++i) {
        along += static_cast<double>(glm::distance(m_samples[i - 1], m_samples[i]));
        m_table[i] = static_cast<float>(along);
    }
}

glm::vec3 SplineCurve::at(size_t span, float u) const {
    const auto count = static_cast<std::ptrdiff_t>(m_points.size());
    const auto point = [&](std::ptrdiff_t i) {
        if (m_closed) return m_points[static_cast<size_t>((i + count) % count)];
        // Past the ends: the neighbour mirrored, which leaves two points a straight line.
        if (i < 0) return 2.0f * m_points[0] - m_points[1];
        if (i >= count) return 2.0f * m_points[size_t(count - 1)] - m_points[size_t(count - 2)];
        return m_points[static_cast<size_t>(i)];
    };
    const auto i = static_cast<std::ptrdiff_t>(span);
    const glm::vec3 p0 = point(i - 1), p1 = point(i), p2 = point(i + 1), p3 = point(i + 2);
    // Barry and Goldman's pyramid, with knots the square root of the distance apart. Points
    // on top of each other are kept a hair apart so nothing divides by zero.
    const auto knot = [](const glm::vec3& a, const glm::vec3& b) {
        return std::max(std::sqrt(glm::distance(a, b)), 1.0e-3f);
    };
    const float t1 = knot(p0, p1), t2 = t1 + knot(p1, p2), t3 = t2 + knot(p2, p3);
    const float t = t1 + (t2 - t1) * u;
    const glm::vec3 a1 = ((t1 - t) * p0 + t * p1) / t1;
    const glm::vec3 a2 = ((t2 - t) * p1 + (t - t1) * p2) / (t2 - t1);
    const glm::vec3 a3 = ((t3 - t) * p2 + (t - t2) * p3) / (t3 - t2);
    const glm::vec3 b1 = ((t2 - t) * a1 + t * a2) / t2;
    const glm::vec3 b2 = ((t3 - t) * a2 + (t - t1) * a3) / (t3 - t1);
    return ((t2 - t) * b1 + (t - t1) * b2) / (t2 - t1);
}

glm::vec3 SplineCurve::evaluate(float t) const {
    t = std::clamp(t, 0.0f, static_cast<float>(spans()));
    const size_t span = std::min(static_cast<size_t>(t), spans() - 1);
    const float u = t - static_cast<float>(span);
    if (u <= 0.0f) return m_points[span];   // exactly, not nearly
    if (u >= 1.0f) return m_points[(span + 1) % m_points.size()];
    return at(span, u);
}

glm::vec3 SplineCurve::tangent(float t) const {
    // Across a short piece: near enough to exact, and defined at every point.
    constexpr float kStep = 1.0f / 256.0f;
    const auto end = static_cast<float>(spans());
    t = std::clamp(t, 0.0f, end);
    float before = t - kStep, after = t + kStep;
    if (m_closed) {
        if (before < 0.0f) before += end;
        if (after > end) after -= end;
    }
    const glm::vec3 along = evaluate(after) - evaluate(before);
    const float length = glm::length(along);
    return length > 1.0e-9f ? along / length : glm::vec3(1.0f, 0.0f, 0.0f);
}

float SplineCurve::atDistance(float distance) const {
    if (!(distance > 0.0f)) return 0.0f;
    const auto it = std::lower_bound(m_table.begin(), m_table.end(), distance);
    if (it == m_table.end()) return static_cast<float>(spans());
    const auto i = static_cast<size_t>(it - m_table.begin());
    const float piece = m_table[i] - m_table[i - 1];
    const float u = piece > 0.0f ? (distance - m_table[i - 1]) / piece : 0.0f;
    return (static_cast<float>(i - 1) + u) / static_cast<float>(kSegments);
}

glm::vec3 SplineCurve::closestPoint(const glm::vec3& p, float& t, float& distance, bool flat) const {
    const glm::vec3 use(1.0f, flat ? 0.0f : 1.0f, 1.0f);
    float best = std::numeric_limits<float>::max();
    t = 0.0f;
    for (size_t span = 0; span < m_boxes.size(); ++span) {
        const glm::vec3 out = glm::max(glm::max(m_boxes[span].min - p, p - m_boxes[span].max), glm::vec3(0.0f)) * use;
        if (glm::dot(out, out) >= best) continue;
        for (size_t i = span * kSegments; i < (span + 1) * kSegments; ++i) {
            const glm::vec3 a = m_samples[i] * use, along = m_samples[i + 1] * use - a, to = p * use - a;
            const float squared = glm::dot(along, along);
            const float u = squared > 0.0f ? std::clamp(glm::dot(to, along) / squared, 0.0f, 1.0f) : 0.0f;
            const glm::vec3 off = to - along * u;
            const float d = glm::dot(off, off);
            if (d >= best) continue;
            best = d;
            t = (static_cast<float>(i) + u) / static_cast<float>(kSegments);
        }
    }
    // The straight pieces found it to within one; the curve itself is searched around there.
    const auto end = static_cast<float>(spans());
    float low = std::max(t - 1.0f / kSegments, 0.0f), high = std::min(t + 1.0f / kSegments, end);
    const auto squaredAt = [&](float at) {
        const glm::vec3 off = (evaluate(at) - p) * use;
        return glm::dot(off, off);
    };
    for (int i = 0; i < 16; ++i) {
        const float third = (high - low) / 3.0f;
        if (squaredAt(low + third) <= squaredAt(high - third))
            high -= third;
        else
            low += third;
    }
    if (const float middle = (low + high) * 0.5f; squaredAt(middle) < squaredAt(t)) t = middle;
    const glm::vec3 found = evaluate(t);
    distance = glm::length((found - p) * use);
    return found;
}

std::vector<SplineCurve::Sample> SplineCurve::sampleByDistance(float spacing, bool fit) const {
    std::vector<Sample> samples;
    if (!valid() || !(spacing > 0.0f)) return samples;
    const float whole = length();
    size_t count = 0;
    if (fit) {
        const float pieces = std::max(std::floor(whole / spacing + 0.5f), 1.0f);
        spacing = whole / pieces;
        count = static_cast<size_t>(pieces) + (m_closed ? 0 : 1);
    } else {
        count = static_cast<size_t>(whole / spacing * (1.0f + 1.0e-6f)) + 1;
        if (m_closed && count > 1 && whole - static_cast<float>(count - 1) * spacing < spacing * 0.5f) --count;
    }
    samples.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        Sample sample;
        sample.t = atDistance(static_cast<float>(i) * spacing);
        sample.position = evaluate(sample.t);
        sample.tangent = tangent(sample.t);
        samples.push_back(sample);
    }
    return samples;
}

SplineOutline::SplineOutline(const SplineCurve& curve) {
    for (const auto& sample : curve.sampleByDistance(0.5f, true))
        m_outline.emplace_back(sample.position.x, sample.position.z);
    if (m_outline.empty()) return;
    m_min = m_max = m_outline.front();
    for (const glm::vec2& p : m_outline) {
        m_min = glm::min(m_min, p);
        m_max = glm::max(m_max, p);
    }
}

bool SplineOutline::contains(const glm::vec2& p) const {
    bool inside = false;
    for (size_t i = 0, j = m_outline.size() - 1; i < m_outline.size(); j = i++) {
        const glm::vec2 &a = m_outline[i], &b = m_outline[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
    }
    return inside;
}

std::optional<SplineCurve> splineCurve(const World& world, Entity e, std::string* error) {
    const Spline* spline = world.get<Spline>(e);
    std::string why = "it has no Spline";
    std::vector<glm::vec3> points;
    if (!spline || !parseSplinePoints(spline->points, points, why)) {
        if (error) *error = why;
        return std::nullopt;
    }
    const glm::mat4 matrix = world.has<Transform>(e) ? worldMatrix(world, e) : glm::mat4(1.0f);
    for (glm::vec3& p : points) p = glm::vec3(matrix * glm::vec4(p, 1.0f));
    return SplineCurve(std::move(points), spline->closed);
}

}   // namespace shockwave
