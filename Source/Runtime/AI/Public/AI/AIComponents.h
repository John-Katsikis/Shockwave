#pragma once

// The components agents and what they notice are made of (docs/AI.md). Registered by
// registerAIComponents(); AIWorld (AIWorld.h) reads and writes them on the fixed tick.

#include <Engine/World.h>

#include <glm/vec3.hpp>

namespace shockwave {

// Something AI can notice. Put it on players, enemies, and anything worth reacting to.
struct AIPerceivable {
    int team = 0;   // agents ignore their own team
    float height = 1.7f;   // metres; sight rays aim at 0.5 and 0.9 of this above the feet
    float visibility = 1.0f;   // multiplies how fast it is noticed; 0 is invisible
    bool enabled = true;
};

// An agent's senses.
struct AISenses {
    int team = 1;
    float eyeHeight = 1.6f;   // metres above Transform.position
    float sightRange = 30.0f;   // metres
    float sightAngle = 110.0f;   // full cone, degrees, around the entity's forward (-Z)
    float nearRange = 2.5f;   // noticed at once inside this, in any direction
    float hearingRange = 20.0f;   // multiplies a noise's loudness radius (by hearingRange / 20)
    float noticeTime = 0.6f;   // seconds in plain view at half range before awareness reaches 1
    float forgetTime = 12.0f;   // seconds unseen before a memory is dropped
    bool enabled = true;
};

enum class AIAwareness : int { Unaware, Suspicious, Alerted };

// What the agent knows. Written by AIWorld; read by behaviour trees and game code. Added to
// an agent by AIWorld when it has none.
struct AIMemory {
    Entity target;   // the most threatening known enemy; none when there is none
    glm::vec3 lastKnown{0.0f};   // where the target was last seen or heard
    float secondsSinceSeen = 0.0f;
    float awareness = 0.0f;   // 0..1 for the target
    AIAwareness state = AIAwareness::Unaware;
    bool visible = false;   // the target is in sight this tick (not saved)
};

// Registers AIPerceivable, AISenses and AIMemory (category "Gameplay").
void registerAIComponents();

}   // namespace shockwave
