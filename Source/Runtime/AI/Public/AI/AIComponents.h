#pragma once

// The components agents and what they notice are made of (docs/AI.md). Registered by
// registerAIComponents(); AIWorld (AIWorld.h) reads and writes them on the fixed tick.

#include <Engine/World.h>

#include <glm/vec3.hpp>

#include <string>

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

// What drives an agent (AI2). By default the behaviour tree `tree` (a .swbt in Content);
// `brain` names another brain a game or library registered instead (registerAIBrain,
// AIBrain.h): a learned policy, a state machine, anything. docs/AI.md.
struct AIBrain {
    std::string tree;   // Content path of a .swbt, such as AI/guard.swbt
    std::string brain;   // empty: the behaviour tree; else a registered brain's name
    bool enabled = true;
    std::string values;   // the tree's values, kept here so saves have them (written by AIWorld)
};

// The points the patrol action walks between, in order, then from the first again:
// entity names separated by commas, such as "Post A, Post B, Post C".
struct AIPatrol {
    std::string points;
    float wait = 0.0f;   // seconds to stand at each point
    bool enabled = true;
};

// A place an agent can take cover (AI3): stand here and the wall is behind `normal`'s back.
// `normal` is the direction the cover faces, away from the wall, in the entity's space.
// Height 1.0 is crouch cover; 1.8 or more is standing cover. Placed by hand, or baked into
// the scene's .swcover by player --bake-cover (docs/AI.md#cover).
struct CoverPoint {
    float height = 1.0f;
    glm::vec3 normal{0.0f, 0.0f, 1.0f};
    bool enabled = true;
};

// How an agent aims (AI4, docs/AI.md#combat). Each tick AIWorld turns yaw and pitch toward
// its target's chest at up to turn_speed, then adds an error inside the spread cone, drawn
// from the agent's random state every 0.25 s and blended between draws. The game fires
// along yaw and pitch: bots miss because of this, never because of a dice roll on damage.
struct AIAim {
    float reactionTime = 0.35f;   // seconds of sight before the first shot
    float turnSpeed = 240.0f;   // degrees per second
    float spreadNear = 1.0f;   // degrees of error at 5 m
    float spreadFar = 4.0f;   // degrees at 40 m, linear in between
    float movingPenalty = 1.5f;   // multiplies the spread while the target moves faster than 2 m/s
    float settleTime = 1.0f;   // seconds of continuous sight over which the spread shrinks to 60%
    // Written by AIWorld each tick:
    float yaw = 0, pitch = 0;   // radians: where it aims now (yaw around +Y from -Z, pitch up)
    bool onTarget = false;   // the aim has turned to within the current spread of the target
};

// What a behaviour tree's `fire` asks of the game, read where it reads a player's fire
// button. The game takes one off burstLeft per shot; the burst ends at 0.
struct AIFire {
    bool wantsFire = false;
    int burstLeft = 0;
};

// Agents with the same id are a squad: they share what one of them sees, and get roles
// (assault, flank, cover) when the squad is alerted.
struct AISquad {
    std::string id;
};

// A bot (AI5, docs/AI.md#bots): an agent whose body the game moves from a player's command,
// as it moves a person's, instead of a NavAgent steering it. Its brain sets the goal
// (move_to, patrol and stop do it for a bot without a NavAgent); AIWorld finds the path
// and works out each tick where it walks and looks (AIWorld::botIntent), and the game
// turns that into its input command (GameFramework/AIController.h).
struct AIBot {
    float arriveRadius = 0.6f;   // metres from the goal (across the floor) that count as there
    float sprintDistance = 12.0f;   // sprints while the path ahead is longer than this
    bool enabled = true;
    // Set by its brain or game code:
    glm::vec3 goal{0.0f};
    bool hasGoal = false;
    // Written by AIWorld each tick:
    bool arrived = false;
};

// Registers AIPerceivable, AISenses, AIMemory, AIBrain, AIPatrol, CoverPoint, AIAim, AIFire,
// AISquad and AIBot (category "Gameplay").
void registerAIComponents();

}   // namespace shockwave
