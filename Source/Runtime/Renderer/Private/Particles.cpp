#include <Renderer/Particles.h>

#include <algorithm>
#include <cmath>

namespace shockwave {

const char* particleLightingName(ParticleLighting lighting) {
    return lighting == ParticleLighting::Simple ? "simple" : "scene";
}

const char* particleShadowsName(ParticleShadows shadows) {
    switch (shadows) {
    case ParticleShadows::Off: return "off";
    case ParticleShadows::Sun: return "sun";
    case ParticleShadows::All: return "all";
    }
    return "off";
}

bool parseParticleShadows(std::string_view text, ParticleShadows& out) {
    for (ParticleShadows s : {ParticleShadows::Off, ParticleShadows::Sun, ParticleShadows::All})
        if (text == particleShadowsName(s)) {
            out = s;
            return true;
        }
    return false;
}

const char* particleDetailName(ParticleDetail detail) { return detail == ParticleDetail::Basic ? "basic" : "full"; }

const char* particleQualityName(ParticleQuality quality) {
    return quality == ParticleQuality::Low ? "low" : quality == ParticleQuality::Medium ? "medium" : "high";
}

bool parseParticleQuality(std::string_view text, ParticleQuality& out) {
    for (ParticleQuality q : {ParticleQuality::Low, ParticleQuality::Medium, ParticleQuality::High})
        if (text == particleQualityName(q)) {
            out = q;
            return true;
        }
    return false;
}

bool parseParticleDetail(std::string_view text, ParticleDetail& out) {
    for (ParticleDetail d : {ParticleDetail::Basic, ParticleDetail::Full})
        if (text == particleDetailName(d)) {
            out = d;
            return true;
        }
    return false;
}

const char* particleResolutionName(ParticleResolution resolution) {
    return resolution == ParticleResolution::Half ? "half" : "full";
}

bool parseParticleResolution(std::string_view text, ParticleResolution& out) {
    for (ParticleResolution r : {ParticleResolution::Full, ParticleResolution::Half})
        if (text == particleResolutionName(r)) {
            out = r;
            return true;
        }
    return false;
}

float particleHalfDepth(float d00, float d10, float d01, float d11) {
    return std::min(std::min(d00, d10), std::min(d01, d11));
}

void particleUpsampleWeights(const float bilinear[4], float fullLinear, const float halfLinear[4], float out[4]) {
    float total = 0.0f;
    for (int i = 0; i < 4; ++i) {
        out[i] = bilinear[i] / (0.001f + std::abs(fullLinear - halfLinear[i]));
        total += out[i];
    }
    for (int i = 0; i < 4; ++i) out[i] = total > 0.0f ? out[i] / total : 0.25f;
}

glm::vec2 particleUVDistortionOffset(glm::vec2 redGreen, float intensity) {
    return glm::vec2(redGreen.x * 2.0f - 1.0f, -(redGreen.y * 2.0f - 1.0f)) * intensity;
}

glm::vec3 particleTextureBlend(glm::vec3 color, glm::vec4 blend, ParticleTextureBlend mode) {
    const glm::vec3 rgb(blend);
    switch (mode) {
    case ParticleTextureBlend::Alpha: return blend.a * rgb + (1.0f - blend.a) * color;
    case ParticleTextureBlend::Add: return color + rgb * blend.a;
    case ParticleTextureBlend::Subtract: return color - rgb * blend.a;
    case ParticleTextureBlend::Multiply: return color * (rgb * blend.a);
    }
    return color;
}

glm::vec4 particleFalloff(
    glm::vec4 color, glm::vec3 toCamera, glm::vec3 normal, glm::vec4 begin, glm::vec4 end, float power,
    ParticleFalloffBlend mode) {
    const float facing = glm::clamp(glm::dot(glm::normalize(toCamera), glm::normalize(normal)), 0.0f, 1.0f);
    const glm::vec4 f = glm::mix(end, begin, std::pow(facing, power));
    glm::vec3 rgb(color);
    switch (mode) {
    case ParticleFalloffBlend::Add: rgb += glm::vec3(f); break;
    case ParticleFalloffBlend::Subtract: rgb -= glm::vec3(f); break;
    case ParticleFalloffBlend::Multiply: rgb *= glm::vec3(f); break;
    }
    return {rgb, color.a * f.a};
}

glm::vec3 particleShadowPoint(glm::vec3 worldPosition, glm::vec3 toLight) {
    return worldPosition + toLight * kParticleShadowLift;
}

glm::vec3 particleMappedNormal(glm::vec3 normal, glm::vec3 tangent, glm::vec2 mapRedGreen) {
    const glm::vec3 n = glm::normalize(normal);
    // Gram-Schmidt: the tangent made perpendicular to the normal.
    glm::vec3 t = tangent - n * glm::dot(n, tangent);
    if (glm::dot(t, t) <= 1e-12f) return n;   // no direction across the card: nothing to bend along
    t = glm::normalize(t);
    const glm::vec3 b = glm::cross(n, t);
    const glm::vec2 xy = mapRedGreen * 2.0f - 1.0f;
    const float z = std::sqrt(std::max(1.0f - glm::dot(xy, xy), 0.0f));
    return glm::normalize(t * xy.x + b * xy.y + n * z);
}

float softParticleFade(float gap, float z, float softDistance, float softNear, float softNearOffset) {
    float fade = 1.0f;
    if (softDistance > 0.0f) fade = std::min(fade, gap / softDistance);   // gap = inf: 1
    if (softNear > 0.0f) fade = std::min(fade, (z - softNearOffset) / softNear);
    return std::isnan(fade) ? 1.0f : std::clamp(fade, 0.0f, 1.0f);
}

}   // namespace shockwave

namespace shockwave {

void particleSpriteAxes(const glm::mat4& view, float rotation, glm::vec3& right, glm::vec3& up) {
    const glm::vec3 front = glm::vec3(view[0][2], view[1][2], view[2][2]);
    const glm::vec3 r0 = glm::normalize(glm::cross(glm::vec3(0, 1, 0), front));
    const glm::vec3 u0 = glm::normalize(glm::cross(front, r0));
    const float c = std::cos(rotation), s = std::sin(rotation);
    right = r0 * c + u0 * s;
    up = u0 * c - r0 * s;
}

void expandParticleSprite(const ParticleSprite& sprite, const glm::mat4& view, ParticleVertex out[4]) {
    glm::vec3 right, up;
    particleSpriteAxes(view, sprite.rotation, right, up);
    // Effekseer's corner order and uvs: lower left (min u, max v), lower right, upper left,
    // upper right (max u, min v).
    const float sx[4] = {-1, 1, -1, 1}, sy[4] = {-1, -1, 1, 1};
    for (int i = 0; i < 4; ++i) {
        ParticleVertex& v = out[i];
        v = {};
        v.position = sprite.center + right * (sx[i] * sprite.halfSize.x) + up * (sy[i] * sprite.halfSize.y);
        v.color = sprite.color;
        const bool maxU = sx[i] > 0, maxV = sy[i] < 0;
        v.uv = {maxU ? sprite.uvRect.z : sprite.uvRect.x, maxV ? sprite.uvRect.w : sprite.uvRect.y};
        v.nextUV = {maxU ? sprite.nextUvRect.z : sprite.nextUvRect.x, maxV ? sprite.nextUvRect.w : sprite.nextUvRect.y};
        // The triangle path's defaults for an unlit vertex: normal +Y, tangent +X (unorm8).
        v.normal = 128u | 255u << 8 | 128u << 16 | 255u << 24;
        v.tangent = 255u | 128u << 8 | 128u << 16 | 255u << 24;
        v.params = sprite.params;
    }
}

}   // namespace shockwave
