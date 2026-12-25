#pragma once

// Short flashes of light (PT4, docs/EffectBundles.md): a muzzle flash or an explosion lights
// its surroundings for a moment. A flash is a runtime entity with a Transform, a point
// Light (no shadows), a LightFlash and NotSaved: its light is at the peak at once, holds
// for `time` seconds, fades linearly to 0 over `fade`, and then the entity is destroyed.
//
//     spawnLightFlash(world, position, flash, 8);   // at most 8 at once
//
// GameFramework's playBundle makes them; anything else may.

#include <Engine/World.h>

#include <glm/vec3.hpp>

#include <cstdint>

namespace shockwave {

// Marks an entity as made at runtime for presentation (flashes): saves leave it out.
// Not registered, so no scene file names it either.
struct NotSaved {};

struct LightFlash {
    float peak = 10.0f;   // the Light's intensity at first
    float time = 0.1f;   // seconds at the peak
    float fade = 0.1f;   // seconds from the peak to 0
    // Runtime:
    float age = 0.0f;
};

// The intensity a flash shows `age` seconds in: the peak, then a linear fade, then 0.
float lightFlashIntensity(const LightFlash& flash, float age);

struct LightFlashDesc {
    glm::vec3 color{1.0f};
    float intensity = 10.0f;
    float range = 6.0f;
    float time = 0.1f;
    float fade = 0.1f;
};

// Makes a flash at `position`. With `budget` flashes already alive, the one showing the
// least light goes first; a budget of 0 makes none (returns null). Changes the world's
// structure: call it outside the schedule or from an exclusive system.
Entity spawnLightFlash(World& world, const glm::vec3& position, const LightFlashDesc& desc, uint32_t budget);
// Ages every flash by dt, sets its Light's intensity, destroys the ones that are over.
void updateLightFlashes(World& world, float dt);
// How many flashes are alive.
uint32_t lightFlashCount(const World& world);

}   // namespace shockwave
