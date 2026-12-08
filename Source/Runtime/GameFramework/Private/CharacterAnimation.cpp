// The conventional character graph parameters. See CharacterAnimation.h.
#include <GameFramework/CharacterAnimation.h>

#include <Animation/AnimationWorld.h>

#include <glm/glm.hpp>

#include <cmath>

namespace shockwave {

void driveCharacterGraph(AnimationWorld& animation, Entity e, const CharacterAnimationInput& in) {
    if (!animation.graph(e)) return;
    const glm::vec3 flat(in.velocity.x, 0.0f, in.velocity.z);
    const bool finite = std::isfinite(flat.x) && std::isfinite(flat.z);
    const glm::vec3 forward(-std::sin(in.yaw), 0.0f, -std::cos(in.yaw));
    const glm::vec3 right(std::cos(in.yaw), 0.0f, -std::sin(in.yaw));
    // Each call is false (and harmless) when the graph doesn't declare the parameter.
    animation.setFloat(e, "speed", finite ? glm::length(flat) : 0.0f);
    animation.setFloat(e, "move_x", finite ? glm::dot(flat, right) : 0.0f);
    animation.setFloat(e, "move_z", finite ? glm::dot(flat, forward) : 0.0f);
    if (std::isfinite(in.pitch)) animation.setFloat(e, "aim_pitch", glm::degrees(in.pitch));
    animation.setBool(e, "grounded", in.grounded);
    animation.setBool(e, "alive", in.alive);
    if (in.firing) animation.trigger(e, "fire");
    if (in.reloading) animation.trigger(e, "reload");
}

}   // namespace shockwave
