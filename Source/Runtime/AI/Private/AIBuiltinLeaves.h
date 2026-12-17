#pragma once

// The behaviour tree's built-in conditions and actions (docs/AI.md#built-in-conditions-and-actions).

#include <AI/BehaviorTree.h>

#include <functional>
#include <vector>

namespace shockwave::ai {

// Calls back once per built-in leaf: a condition when `condition` isn't null.
void forEachBuiltinLeaf(
    const std::function<
        void(const char* name, std::vector<AIArgumentKind> args, AIActionFn action, AIConditionFn condition)>& add);

}   // namespace shockwave::ai
