#pragma once

// Drives a character's animation graph from what the game already knows about it, so
// every machine in a network game computes the same parameters locally and nothing new
// goes over the wire (docs/Animation.md, "Characters in network games").
//
//     CharacterAnimationInput in;
//     in.velocity = (feet - lastFeet) / frameDt;   // from the drawn position
//     in.yaw = fighter.yaw;  in.pitch = fighter.pitch;
//     in.firing = shotThisFrame;
//     driveCharacterGraph(game.animation(), pawn, in);

#include <Engine/World.h>

#include <glm/vec3.hpp>

namespace shockwave {

class AnimationWorld;

struct CharacterAnimationInput {
    glm::vec3 velocity{0.0f};   // world space, metres per second
    // Radians: where the character aims. Yaw turns about +Y, 0 facing -Z (the camera's
    // convention); pitch is up positive.
    float yaw = 0, pitch = 0;
    bool grounded = true, alive = true;
    bool firing = false, reloading = false;   // true on the frame a shot or a reload starts
};

// Sets the conventional parameters on e's graph, each only if the graph declares it:
// speed (horizontal, m/s), move_x and move_z (velocity in the character's own space:
// right and forward), aim_pitch (degrees), grounded, alive, and the triggers fire and
// reload. Does nothing for an entity without a playing graph.
void driveCharacterGraph(AnimationWorld& animation, Entity e, const CharacterAnimationInput& in);

}   // namespace shockwave
