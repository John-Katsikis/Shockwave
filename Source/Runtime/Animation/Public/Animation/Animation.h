#pragma once

// Skeletal animation: characters and creatures that walk, run and wave, from the
// animation clips inside their model files (glTF, FBX, .blend...). ozz-animation samples
// and blends the clips; the renderer bends skinned meshes to the result on the GPU. See
// docs/Animation.md.
//
// A scene animates a model by giving the entity with its ModelRenderer an Animator.
// Game code switches clips through game.animation() (AnimationWorld.h), or by changing
// the Animator's fields.

#include <Engine/World.h>

#include <glm/vec3.hpp>

#include <string>
#include <vector>

namespace shockwave {

class Assets;

// Plays one of the clips of the entity's ModelRenderer model.
struct Animator {
    std::string clip;   // the clip's name, as in the model; empty plays its first clip
    bool playing = true;   // off holds the current pose
    bool loop = true;   // starts again at the end; off stops on the last frame
    float speed = 1.0f;   // 1 is as authored, 2 twice as fast, negative plays backwards
    // Seconds into the clip to start from. The editor shows this pose while not playing;
    // changing it during Play jumps there.
    float time = 0.0f;
    float blendTime = 0.2f;   // seconds to cross-fade from the previous clip when clip changes
};
// Inverse kinematics (AN4): each its own component so each can be switched off. They run
// after the clips and layers are blended, before ModelPose is written. Joint names are
// the model's node names.

// Keeps the feet on stairs and slopes: a ray down from each foot finds the ground, the
// pelvis drops for the lower foot and each leg bends to its target. Needs the game's
// physics (Play); the editor's preview leaves the feet alone.
struct FootIK {
    std::string leftFoot, leftKnee, leftHip, rightFoot, rightKnee, rightHip, pelvis;
    float rayUp = 0.5f, rayDown = 0.6f;   // metres above and below the foot to search
    float maxPelvisDrop = 0.35f;   // metres
    float smoothing = 12.0f;   // 1/seconds; higher follows the ground faster
    bool enabled = true;
};
// Puts a hand (the off hand on a weapon's grip, say) on another entity.
struct HandIK {
    std::string hand, elbow, shoulder;
    Entity target;   // an entity whose position is the grip
    float weight = 1.0f;
    bool enabled = true;
};
// Turns the head toward a point.
struct LookAt {
    std::string head;
    glm::vec3 target{0.0f};   // world space
    float weight = 1.0f, maxAngle = 70.0f;   // degrees: beyond it the head stops following
    bool enabled = true;
};
// A named moment in a clip (a footstep, a muzzle flash), from an animation graph's
// `event "<clip>" <seconds> <name>` lines: AnimationWorld::events lists the ones crossed in
// the last update.
struct AnimationEvent {
    std::string name;
    std::string clip;
    float time = 0;   // seconds into the clip
    int line = 0;   // in the .swanim
};

// Registers Animator for scenes, the Inspector and player --schema. The hosts call it at
// startup, like registerAudioComponents.
void registerAnimationComponents();

struct AnimationProblem {
    std::string message;
    bool warning = false;   // it still plays, perhaps not as intended
};
// What's wrong with the Animator on e: no ModelRenderer, a model without clips, a clip
// name the model doesn't have (the message lists the ones it has)...
std::vector<AnimationProblem> validateAnimator(const World& world, Entity e, const Assets& assets);
// What's wrong with e's FootIK, HandIK and LookAt: joints the model lacks, an empty
// HandIK target, no ModelRenderer.
std::vector<AnimationProblem> validateIK(const World& world, Entity e, const Assets& assets);

// The clips of a model, by name, in file order; empty if it has none or isn't loaded.
struct AnimationClipInfo {
    std::string name;
    float duration = 0;   // seconds
};
std::vector<AnimationClipInfo> animationClips(const Assets& assets, std::string_view model);

}   // namespace shockwave
