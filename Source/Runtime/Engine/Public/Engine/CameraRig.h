#pragma once

// Camera helpers that work with or without a sequence (docs/Sequences.md#cameras):
// CameraTarget keeps a camera pointed at, or following, another entity; CameraShake adds
// trauma-based shake to what is drawn, never to the Transform. Both run on the fixed tick
// as built-in systems.

#include <Engine/World.h>

#include <glm/vec3.hpp>

namespace shockwave {

class Schedule;

// Keeps a camera (or anything) pointed at, or following, another entity. The follower
// should have no parent: its Transform is set in world space.
struct CameraTarget {
    Entity lookAt;   // rotate to face it; none: keep the rotation
    Entity follow;   // keep `offset` (world space) from it; none: keep the position
    glm::vec3 offset{0.0f, 1.5f, 4.0f};
    float damping = 8.0f;   // 1/seconds; 0 snaps
    bool enabled = true;
};

// Trauma-based shake. A sequence keys `trauma`; game code can set it after an explosion.
// The amount is trauma squared, times the player's camera shake preference (0 turns it
// off). Applied when the view matrix is built (cameraMatrices), so the Transform never
// moves.
struct CameraShake {
    float trauma = 0.0f;   // 0..1; decays by `decay` per second
    float decay = 1.2f;
    float maxAngle = 2.0f;   // degrees at trauma 1
    float maxOffset = 0.08f;   // metres at trauma 1
    float frequency = 14.0f;   // Hz
    // Runtime state, not saved:
    double time = 0.0;   // seconds of shake, for the noise
    glm::vec3 offsetNow{0.0f};   // metres, in the camera's own axes
    glm::vec3 anglesNow{0.0f};   // degrees: pitch, yaw, roll
};

void registerCameraRigComponents();
// CameraTarget, then CameraShake, as systems that run alone (they read other entities).
void addCameraRigSystems(Schedule& schedule);
// The same, called directly (tests, tools).
void updateCameraTargets(World& world, float dt);
void updateCameraShake(World& world, float dt);

// The player's camera shake preference (0..1), set by Preferences; 1 until then.
void setCameraShakeScale(float scale);
float cameraShakeScale();

}   // namespace shockwave
