#pragma once

// What --check and the editor report about a scene's AI (docs/AI.md#checking).

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <string>
#include <vector>

namespace shockwave {

// AISenses without a Transform (AISensesNoTransform); sight_angle outside 1..360
// (AISightAngle); sight_range or forget_time not positive (AISenseRange); a scene with
// AISenses but no enabled AIPerceivable on another team (AINothingToNotice, a warning).
void validateAI(const World& world, const std::string& file, std::vector<Diagnostic>& problems);

}   // namespace shockwave
