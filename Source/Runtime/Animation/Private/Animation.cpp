#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <Animation/Ragdoll.h>

#include "Rig.h"

#include <Assets/Assets.h>
#include <Engine/AssetReferences.h>
#include <Engine/Components.h>

#include <cmath>

namespace shockwave {

void registerAnimationComponents() {
    registerComponent<Animator>(
        "Animator",
        {field("clip", &Animator::clip), field("playing", &Animator::playing), field("loop", &Animator::loop),
         field("speed", &Animator::speed, .01f, -10, 10), field("time", &Animator::time, .01f, 0, 3600),
         field("blend_time", &Animator::blendTime, .01f, 0, 10)},
        "Animation");
    registerComponent<AnimationGraph>(
        "AnimationGraph",
        {field("graph", &AnimationGraph::graph), field("enabled", &AnimationGraph::enabled),
         field("apply_root_motion", &AnimationGraph::applyRootMotion)},
        "Animation");
    registerAssetPathField("AnimationGraph", "graph", AssetKind::Other);
    registerComponent<FootIK>(
        "FootIK",
        {field("left_foot", &FootIK::leftFoot), field("left_knee", &FootIK::leftKnee),
         field("left_hip", &FootIK::leftHip), field("right_foot", &FootIK::rightFoot),
         field("right_knee", &FootIK::rightKnee), field("right_hip", &FootIK::rightHip),
         field("pelvis", &FootIK::pelvis), field("ray_up", &FootIK::rayUp, .01f, 0, 5),
         field("ray_down", &FootIK::rayDown, .01f, 0, 5), field("max_pelvis_drop", &FootIK::maxPelvisDrop, .01f, 0, 2),
         field("smoothing", &FootIK::smoothing, .1f, 0, 100), field("enabled", &FootIK::enabled)},
        "Animation");
    registerComponent<HandIK>(
        "HandIK",
        {field("hand", &HandIK::hand), field("elbow", &HandIK::elbow), field("shoulder", &HandIK::shoulder),
         field("target", &HandIK::target), field("weight", &HandIK::weight, .01f, 0, 1),
         field("enabled", &HandIK::enabled)},
        "Animation");
    registerComponent<LookAt>(
        "LookAt",
        {field("head", &LookAt::head), field("target", &LookAt::target), field("weight", &LookAt::weight, .01f, 0, 1),
         field("max_angle", &LookAt::maxAngle, 1, 0, 180), field("enabled", &LookAt::enabled)},
        "Animation");
    registerComponent<Ragdoll>(
        "Ragdoll",
        {field("ragdoll", &Ragdoll::ragdoll), field("active", &Ragdoll::active), field("enabled", &Ragdoll::enabled)},
        "Animation");
    registerAssetPathField("Ragdoll", "ragdoll", AssetKind::Other);
}

std::vector<AnimationProblem> validateIK(const World& world, Entity e, const Assets& assets) {
    std::vector<AnimationProblem> problems;
    const FootIK* foot = world.get<FootIK>(e);
    const HandIK* hand = world.get<HandIK>(e);
    const LookAt* look = world.get<LookAt>(e);
    if (!foot && !hand && !look) return problems;
    const ModelRenderer* renderer = world.get<ModelRenderer>(e);
    if (!renderer) {
        problems.push_back({"FootIK, HandIK and LookAt need a ModelRenderer on the same entity: they bend its model"});
        return problems;
    }
    if (hand && (!hand->target.valid() || !world.alive(hand->target)))
        problems.push_back({"HandIK has no target entity, so the hand has nowhere to go"});
    const auto asset = assets.model(renderer->model);
    if (!asset) return problems;
    const ModelData& model = asset->data;
    std::string some;
    for (size_t i = 0, shown = 0; i < model.nodes.size() && shown < 8; ++i)
        if (!model.nodes[i].name.empty()) {
            some += (some.empty() ? "" : ", ") + model.nodes[i].name;
            if (++shown == 8 && i + 1 < model.nodes.size()) some += ", ...";
        }
    auto joint = [&](const char* component, const char* fieldName, const std::string& name) {
        for (const ModelNode& node : model.nodes)
            if (node.name == name) return;
        problems.push_back(
            {std::string(component) + " " + fieldName + " \"" + name + "\" isn't a joint of " +
             assets.modelName(renderer->model) + "; it has: " + (some.empty() ? std::string("(none)") : some)});
    };
    if (foot) {
        joint("FootIK", "left_foot", foot->leftFoot);
        joint("FootIK", "left_knee", foot->leftKnee);
        joint("FootIK", "left_hip", foot->leftHip);
        joint("FootIK", "right_foot", foot->rightFoot);
        joint("FootIK", "right_knee", foot->rightKnee);
        joint("FootIK", "right_hip", foot->rightHip);
        joint("FootIK", "pelvis", foot->pelvis);
    }
    if (hand) {
        joint("HandIK", "hand", hand->hand);
        joint("HandIK", "elbow", hand->elbow);
        joint("HandIK", "shoulder", hand->shoulder);
    }
    if (look) joint("LookAt", "head", look->head);
    return problems;
}

std::vector<AnimationClipInfo> animationClips(const Assets& assets, std::string_view model) {
    std::vector<AnimationClipInfo> clips;
    if (const auto asset = assets.model(assets.findModel(model)))
        for (const auto& clip : asset->data.animations) clips.push_back({clip.name, clip.duration});
    return clips;
}

std::vector<AnimationProblem> validateAnimator(const World& world, Entity e, const Assets& assets) {
    std::vector<AnimationProblem> problems;
    const Animator* animator = world.get<Animator>(e);
    if (!animator) return problems;
    if (!std::isfinite(animator->speed) || !std::isfinite(animator->time) || !std::isfinite(animator->blendTime))
        problems.push_back({"Animator speed, time and blend_time must be numbers"});
    if (animator->blendTime < 0) problems.push_back({"Animator blend_time can't be negative"});
    if (animator->time < 0) problems.push_back({"Animator time can't be negative"});
    const ModelRenderer* renderer = world.get<ModelRenderer>(e);
    if (!renderer) {
        problems.push_back({"Animator needs a ModelRenderer on the same entity: it animates that model"});
        return problems;
    }
    const auto asset = assets.model(renderer->model);
    if (!asset) return problems;   // the ModelRenderer's own problem, reported elsewhere
    const std::string name = assets.modelName(renderer->model);
    const auto& clips = asset->data.animations;
    if (clips.empty()) {
        problems.push_back({"Model '" + name + "' has no animation clips, so the Animator has nothing to play"});
        return problems;
    }
    const ModelAnimation* clip = animator->clip.empty() ? &clips.front() : findAnimation(asset->data, animator->clip);
    if (!clip) {
        std::string list;
        for (const auto& each : clips) list += (list.empty() ? "" : ", ") + each.name;
        problems.push_back({"Model '" + name + "' has no clip '" + animator->clip + "'; it has: " + list});
    } else if (animator->time > clip->duration + 1e-3f) {
        problems.push_back(
            {"Animator time " + std::to_string(animator->time) + " is past the end of '" + clip->name + "' (" +
                 std::to_string(clip->duration) + " s)",
             true});
    }
    const auto rig = animation::rigFor(asset);
    if (rig && !rig->error.empty()) problems.push_back({"Model '" + name + "' can't be animated: " + rig->error});
    if (rig && clip)
        for (size_t i = 0; i < clips.size(); ++i)
            if (&clips[i] == clip && i < rig->clipErrors.size() && !rig->clipErrors[i].empty()) problems.push_back({rig->clipErrors[i]});
    return problems;
}

}   // namespace shockwave
