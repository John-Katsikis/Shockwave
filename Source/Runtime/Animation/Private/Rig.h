#pragma once

// A model made ready for ozz-animation: its nodes as an ozz skeleton (joint i is model
// node i) and its clips as ozz animations. Built once per loaded model and shared.

#include <Assets/Model.h>
#include <Core/Log.h>

#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/memory/unique_ptr.h>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace shockwave {
SW_LOG_CATEGORY(LogAnimation);
}

namespace shockwave::animation {

struct Rig {
    ozz::unique_ptr<ozz::animation::Skeleton> skeleton;   // null: see error
    std::vector<ozz::unique_ptr<ozz::animation::Animation>> clips;   // ModelData::animations order; null: see clipErrors
    std::vector<std::string> clipErrors;
    std::string error;
    float buildMs = 0;
    // Additive versions of clips (AN2), made when a graph first needs them: by clip index
    // and the index of the clip whose first frame is the reference pose.
    mutable std::mutex additiveMutex;
    mutable std::map<std::pair<int, int>, std::shared_ptr<const ozz::animation::Animation>> additive;
};

// The additive version of model clip `clip`: its difference from the first frame of clip
// `reference` (often itself). Built once per rig and kept. Null if either is missing.
std::shared_ptr<const ozz::animation::Animation>
additiveClip(const Rig& rig, const ModelData& model, int clip, int reference);

// The rig of a loaded model, built on first use. Thread-safe. A reloaded model is a new
// ModelAsset and gets a new rig; old ones go when their model does.
std::shared_ptr<const Rig> rigFor(const std::shared_ptr<const ModelAsset>& model);
uint32_t rigCount();

}   // namespace shockwave::animation
