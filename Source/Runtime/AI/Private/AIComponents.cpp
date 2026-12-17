#include <AI/AIComponents.h>

#include <Assets/AssetGraph.h>
#include <Engine/AssetReferences.h>
#include <Engine/Components.h>

namespace shockwave {

void registerAIComponents() {
    registerComponent<AIPerceivable>(
        "AIPerceivable",
        {
            field("team", &AIPerceivable::team),
            field("height", &AIPerceivable::height, 0.01f, 0.05f, 20.0f),
            field("visibility", &AIPerceivable::visibility, 0.01f, 0.0f, 10.0f),
            field("enabled", &AIPerceivable::enabled),
        },
        "Gameplay");
    registerComponent<AISenses>(
        "AISenses",
        {
            field("team", &AISenses::team),
            field("eye_height", &AISenses::eyeHeight, 0.01f, 0.0f, 20.0f),
            field("sight_range", &AISenses::sightRange, 0.1f, 0.1f, 1000.0f),
            field("sight_angle", &AISenses::sightAngle, 1.0f, 1.0f, 360.0f),
            field("near_range", &AISenses::nearRange, 0.05f, 0.0f, 100.0f),
            field("hearing_range", &AISenses::hearingRange, 0.1f, 0.0f, 1000.0f),
            field("notice_time", &AISenses::noticeTime, 0.01f, 0.01f, 60.0f),
            field("forget_time", &AISenses::forgetTime, 0.1f, 0.1f, 3600.0f),
            field("enabled", &AISenses::enabled),
        },
        "Gameplay");
    // Saved: what matters after a load. `visible` is worked out again on the next tick.
    registerComponent<AIMemory>(
        "AIMemory",
        {
            field("target", &AIMemory::target),
            field("last_known", &AIMemory::lastKnown, 0.05f),
            field("seconds_since_seen", &AIMemory::secondsSinceSeen, 0.01f),
            field("awareness", &AIMemory::awareness, 0.01f, 0.0f, 1.0f),
            enumField("state", &AIMemory::state, {"Unaware", "Suspicious", "Alerted"}),
        },
        "Gameplay");
    registerComponent<AIBrain>(
        "AIBrain",
        {
            field("tree", &AIBrain::tree),
            field("brain", &AIBrain::brain),
            field("enabled", &AIBrain::enabled),
            field("values", &AIBrain::values),
        },
        "Gameplay");
    registerAssetPathField("AIBrain", "tree", AssetKind::Other);
    registerComponent<AIPatrol>(
        "AIPatrol",
        {
            field("points", &AIPatrol::points),
            field("wait", &AIPatrol::wait, 0.05f, 0.0f, 600.0f),
            field("enabled", &AIPatrol::enabled),
        },
        "Gameplay");
    registerComponent<AIAim>(
        "AIAim",
        {
            field("reaction_time", &AIAim::reactionTime, 0.01f, 0.0f, 10.0f),
            field("turn_speed", &AIAim::turnSpeed, 1.0f, 1.0f, 3600.0f),
            field("spread_near", &AIAim::spreadNear, 0.05f, 0.0f, 45.0f),
            field("spread_far", &AIAim::spreadFar, 0.05f, 0.0f, 45.0f),
            field("moving_penalty", &AIAim::movingPenalty, 0.05f, 1.0f, 10.0f),
            field("settle_time", &AIAim::settleTime, 0.05f, 0.0f, 30.0f),
        },
        "Gameplay");
    registerComponent<AIFire>(
        "AIFire",
        {field("wants_fire", &AIFire::wantsFire), field("burst_left", &AIFire::burstLeft, 1.0f, 0.0f, 1000.0f)},
        "Gameplay");
    registerComponent<AISquad>("AISquad", {field("id", &AISquad::id)}, "Gameplay");
    registerComponent<AIBot>(
        "AIBot",
        {field("arrive_radius", &AIBot::arriveRadius, 0.05f, 0.1f, 10.0f),
         field("sprint_distance", &AIBot::sprintDistance, 0.5f, 0.0f, 1000.0f), field("enabled", &AIBot::enabled)},
        "Gameplay");
    registerComponent<CoverPoint>(
        "CoverPoint",
        {
            field("height", &CoverPoint::height, 0.05f, 0.1f, 5.0f),
            field("normal", &CoverPoint::normal, 0.05f),
            field("enabled", &CoverPoint::enabled),
        },
        "Gameplay");
}

}   // namespace shockwave
