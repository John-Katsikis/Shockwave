// AIOverlay: see AIOverlay.h. Thin boxes stretched along segments, the way NavMeshOverlay
// draws paths, so the view costs a few dozen cube draws per agent.
#include <AI/AIOverlay.h>

#include <AI/AIComponents.h>
#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Renderer/Renderer.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

namespace {

DrawMaterial overlayMaterial(const glm::vec4& color) {
    DrawMaterial material;
    material.blend = color.a < 1.0f;
    material.doubleSided = true;
    material.castShadows = false;
    material.roughness = 1.0f;
    material.emissive = glm::vec3(color) * 0.35f;   // reads the same in shadow and sunlight
    return material;
}

void segment(
    Renderer& renderer, MeshHandle cube, const glm::vec3& a, const glm::vec3& b, float width, const glm::vec4& color,
    const DrawMaterial& material) {
    const glm::vec3 d = b - a;
    const float length = glm::length(d);
    if (length < 1e-3f) return;
    const glm::vec3 forward = d / length;
    const glm::vec3 side =
        glm::normalize(glm::cross(std::abs(forward.y) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0), forward));
    const glm::vec3 up = glm::cross(forward, side);
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(side * width, 0.0f);
    m[1] = glm::vec4(up * width, 0.0f);
    m[2] = glm::vec4(forward * length, 0.0f);
    m[3] = glm::vec4((a + b) * 0.5f, 1.0f);
    renderer.drawMesh(cube, m, {}, color, material);
}

}   // namespace

void drawAIOverlay(Renderer& renderer, const Assets& assets, const World& world, const AIOverlayStyle& style) {
    const MeshHandle cube = assets.findMesh("cube");
    const auto* pool = world.pool<AISenses>();
    if (!cube.valid() || !pool) return;
    constexpr float kWidth = 0.05f;
    for (Entity e : pool->entities()) {
        const AISenses* senses = world.get<AISenses>(e);
        if (!senses || !world.has<Transform>(e)) continue;
        const AIMemory* memory = world.get<AIMemory>(e);
        const AIAwareness state = memory ? memory->state : AIAwareness::Unaware;
        glm::vec4 color = state == AIAwareness::Alerted      ? style.alerted
                          : state == AIAwareness::Suspicious ? style.suspicious
                                                             : style.unaware;
        if (!senses->enabled) color.a *= 0.4f;
        const DrawMaterial material = overlayMaterial(color);

        const glm::mat4 m = worldMatrix(world, e);
        const glm::vec3 eyes = glm::vec3(m[3]) + glm::vec3(0, senses->eyeHeight, 0);
        glm::vec3 ahead = -glm::vec3(m[2]);
        ahead.y = 0;
        ahead = glm::dot(ahead, ahead) < 1e-8f ? glm::vec3(0, 0, -1) : glm::normalize(ahead);
        const float facing = std::atan2(ahead.z, ahead.x);
        const float half = glm::radians(std::clamp(senses->sightAngle, 0.0f, 360.0f)) * 0.5f;
        const float range = std::max(senses->sightRange, 0.0f);
        auto at = [&](float angle) { return eyes + glm::vec3(std::cos(angle), 0, std::sin(angle)) * range; };
        const bool full = half >= glm::pi<float>() - 1e-4f;
        const float from = full ? 0.0f : facing - half;
        const float to = full ? glm::two_pi<float>() : facing + half;
        const int steps = std::max(4, static_cast<int>(32.0f * (to - from) / glm::two_pi<float>()));
        glm::vec3 previous = at(from);
        for (int i = 1; i <= steps; ++i) {
            const glm::vec3 next = at(from + (to - from) * static_cast<float>(i) / static_cast<float>(steps));
            segment(renderer, cube, previous, next, kWidth, color, material);
            previous = next;
        }
        if (!full) {
            segment(renderer, cube, eyes, at(from), kWidth, color, material);
            segment(renderer, cube, eyes, at(to), kWidth, color, material);
        }
        if (!memory || !memory->target.valid()) continue;
        if (memory->visible && world.has<Transform>(memory->target)) {
            const glm::vec3 target = glm::vec3(worldMatrix(world, memory->target)[3]) + glm::vec3(0, 1.0f, 0);
            segment(renderer, cube, eyes, target, kWidth * 1.5f, color, material);
        } else {
            const glm::mat4 post = glm::scale(
                glm::translate(glm::mat4(1.0f), memory->lastKnown + glm::vec3(0, 0.4f, 0)),
                glm::vec3(0.15f, 0.8f, 0.15f));
            renderer.drawMesh(cube, post, {}, color, material);
        }
    }
}

}   // namespace shockwave
