#pragma once

// What --check and the editor report about a scene's AI (docs/AI.md#checking).

#include <Engine/World.h>
#include <Projects/Diagnostic.h>

#include <filesystem>
#include <string>
#include <vector>

namespace shockwave {

// AISenses without a Transform (AISensesNoTransform); sight_angle outside 1..360
// (AISightAngle); sight_range or forget_time not positive (AISenseRange); a scene with
// AISenses but no enabled AIPerceivable on another team (AINothingToNotice, a warning).
// With a content folder, AIBrains too: no tree (AIBrainNoTree); a tree that doesn't load
// (its AITree... problems); a tree with move_to, patrol or stop on an agent without a
// NavAgent (AIBrainNeedsNavAgent); a brain no one registered (AIBrainUnknown, a warning:
// a library may register it at run time); AIPatrol points no entity is named
// (AIPatrolPoint).
void validateAI(
    const World& world, const std::string& file, std::vector<Diagnostic>& problems,
    const std::filesystem::path& contentRoot = {});

// Every .swbt under the content folder, as Content-relative paths, sorted.
std::vector<std::string> aiTreeFiles(const std::filesystem::path& contentRoot);

}   // namespace shockwave
