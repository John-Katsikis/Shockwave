#include <Engine/FogVolumes.h>

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>

namespace shockwave {

namespace {
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
}   // namespace

std::string fogVolumeProblem(const FogVolume& volume) {
    if (!finite(volume.size) || volume.size.x <= 0.0f || volume.size.y <= 0.0f || volume.size.z <= 0.0f)
        return "size must be above 0 on every axis";
    if (!std::isfinite(volume.density) || volume.density < 0.0f || volume.density > 100.0f)
        return "density must be 0..100 (1/m)";
    if (!finite(volume.albedo) || glm::any(glm::lessThan(volume.albedo, glm::vec3(0.0f))) ||
        glm::any(glm::greaterThan(volume.albedo, glm::vec3(1.0f))))
        return "albedo must be 0..1 on each channel";
    if (!finite(volume.emissiveColor) || glm::any(glm::lessThan(volume.emissiveColor, glm::vec3(0.0f))) ||
        !std::isfinite(volume.emissiveStrength) || volume.emissiveStrength < 0.0f)
        return "emissive_color and emissive_strength can't be negative";
    if (!std::isfinite(volume.edgeFade) || volume.edgeFade < 0.0f || volume.edgeFade > 1.0f)
        return "edge_fade must be 0..1";
    if (volume.density == 0.0f) return "density is 0, so it draws nothing (its glow is per unit density)";
    return {};
}

std::optional<FogVolumeDesc> fogVolumeDesc(const FogVolume& volume, const glm::mat4& worldMatrix) {
    if (!fogVolumeProblem(volume).empty()) return std::nullopt;
    FogVolumeDesc desc;
    desc.localToWorld = glm::scale(worldMatrix, volume.size);
    desc.shape = volume.shape == FogVolume::Shape::Sphere ? FogVolumeShape::Sphere : FogVolumeShape::Box;
    desc.density = volume.density;
    desc.albedo = volume.albedo;
    desc.emissive = volume.emissiveColor * volume.emissiveStrength;
    desc.edgeFade = volume.edgeFade;
    if (!validFogVolume(desc)) return std::nullopt;   // a Transform scaled to nothing
    return desc;
}

}   // namespace shockwave
