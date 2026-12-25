#include <Engine/LightFlash.h>

#include <Engine/Components.h>

#include <algorithm>
#include <vector>

namespace shockwave {

float lightFlashIntensity(const LightFlash& flash, float age) {
    if (age <= flash.time) return flash.peak;
    if (flash.fade <= 0.0f) return 0.0f;
    const float t = (age - flash.time) / flash.fade;
    return t >= 1.0f ? 0.0f : flash.peak * (1.0f - t);
}

Entity spawnLightFlash(World& world, const glm::vec3& position, const LightFlashDesc& desc, uint32_t budget) {
    if (budget == 0) return kNullEntity;
    std::vector<std::pair<float, Entity>> alive;
    world.each<const LightFlash>(
        [&](Entity e, const LightFlash& f) { alive.push_back({lightFlashIntensity(f, f.age), e}); });
    if (alive.size() >= budget) {
        // Full: the dimmest go, so the newest flash always shows.
        std::sort(alive.begin(), alive.end(), [](const auto& a, const auto& b) {
            return a.first < b.first || (a.first == b.first && a.second.index < b.second.index);
        });
        for (size_t i = 0; i + budget <= alive.size(); ++i) world.destroy(alive[i].second);
    }
    const Entity e = world.create();
    Transform t;
    t.position = position;
    world.add<Transform>(e, t);
    Light light;
    light.type = Light::Type::Point;
    light.color = glm::vec4(desc.color, 1.0f);
    light.intensity = desc.intensity;
    light.range = desc.range;
    light.castShadows = false;
    world.add<Light>(e, light);
    LightFlash flash;
    flash.peak = desc.intensity;
    flash.time = std::max(desc.time, 0.0f);
    flash.fade = std::max(desc.fade, 0.0f);
    world.add<LightFlash>(e, flash);
    world.add<NotSaved>(e);
    return e;
}

void updateLightFlashes(World& world, float dt) {
    std::vector<Entity> over;
    world.each<LightFlash>([&](Entity e, LightFlash& f) {
        f.age += dt;
        if (f.age >= f.time + f.fade) {
            over.push_back(e);
            return;
        }
        if (Light* light = world.get<Light>(e)) light->intensity = lightFlashIntensity(f, f.age);
    });
    for (Entity e : over) world.destroy(e);
}

uint32_t lightFlashCount(const World& world) { return uint32_t(world.count<LightFlash>()); }

}   // namespace shockwave
