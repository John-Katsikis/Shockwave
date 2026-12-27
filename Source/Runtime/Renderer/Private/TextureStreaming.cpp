#include <Renderer/TextureStreaming.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace shockwave {

float meshUvDensity(std::span<const Vertex> vertices, std::span<const uint32_t> indices) {
    double worldArea = 0.0, uvArea = 0.0;
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        if (indices[i] >= vertices.size() || indices[i + 1] >= vertices.size() || indices[i + 2] >= vertices.size())
            continue;
        const Vertex& a = vertices[indices[i]];
        const Vertex& b = vertices[indices[i + 1]];
        const Vertex& c = vertices[indices[i + 2]];
        worldArea += 0.5 * double(glm::length(glm::cross(b.position - a.position, c.position - a.position)));
        const glm::vec2 u = b.uv - a.uv, v = c.uv - a.uv;
        uvArea += 0.5 * std::abs(double(u.x) * v.y - double(u.y) * v.x);
    }
    if (worldArea <= 0.0 || uvArea <= 0.0) return 0.0f;
    return float(std::sqrt(uvArea / worldArea));
}

glm::vec4 meshBoundingSphere(std::span<const Vertex> vertices) {
    if (vertices.empty()) return glm::vec4(0.0f);
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (const Vertex& v : vertices) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    const glm::vec3 centre = (lo + hi) * 0.5f;
    float radius = 0.0f;
    for (const Vertex& v : vertices) radius = std::max(radius, glm::length(v.position - centre));
    return glm::vec4(centre, radius);
}

float streamingLodBias(float uvDensity, float uvScale, float worldScale, float pixelsPerMetre) {
    // Texels per metre on the surface (for a one-texel texture), over pixels per metre.
    // Bigger is coarser. No UVs: one texel shows everywhere, so the smallest level does.
    if (!(uvDensity > 0.0f) || !(uvScale > 0.0f) || !(worldScale > 0.0f)) return 1000.0f;
    if (!(pixelsPerMetre > 0.0f) || !std::isfinite(pixelsPerMetre)) return -1000.0f;   // inside it: every level
    return std::log2(uvDensity * uvScale / worldScale / pixelsPerMetre);
}

float perspectivePixelsPerMetre(float projectionY, float viewportHeight, float distance) {
    if (distance <= 0.0f) return std::numeric_limits<float>::infinity();
    return std::abs(projectionY) * viewportHeight * 0.5f / distance;
}

uint32_t streamingFirstMip(uint32_t width, uint32_t height, uint32_t levels, float lodBias) {
    if (levels <= 1) return 0;
    const float level = std::log2(float(std::max({width, height, 1u}))) + lodBias - float(kStreamingSafetyLevels);
    if (!(level > 0.0f)) return 0;
    return std::min(uint32_t(std::floor(std::min(level, 64.0f))), levels - 1);
}

}   // namespace shockwave
