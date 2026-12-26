// The trailer's game code. The shots are sequences (Content/Sequences); this does the few
// things a sequence can't: puts guns in hands, fires them, and shows the title cards.
// The character only has pistol clips, so a rifle pose stage holds the SMG properly: stock
// in the shoulder, both hands on it, low ready when not aiming, recoil, and a magazine change.
//
// Sequence events it hears (event <time> <verb>.<entity name>):
//   fire.Gun1     Gun1 (a Gun) fires one round at its target
//   break.Pillar  a Destructible breaks
//   push.Red1     a running ragdoll is thrown back, away from whoever's Gun aims at it
//   <verb>.<name> with a bundle set by a Cue entity called <verb>: plays that bundle there

#include <Animation/Animation.h>
#include <Animation/AnimationWorld.h>
#include <Animation/Ragdoll.h>
#include <Assets/Model.h>
#include <Engine/Destructible.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Surfaces.h>
#include <Engine/Systems.h>
#include <GameFramework/Destructibles.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/Surfaces.h>
#include <Sequencer/SequenceWorld.h>
#include <Shockwave/Game.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>

using namespace shockwave;

// Follows a joint of an animated character: a gun in a hand, a camera on a head.
struct HeldItem {
    Entity owner;
    std::string joint = "hand_r";
    glm::vec3 offset{0};   // in the joint's own axes, metres
    glm::vec3 rotation{0};   // degrees, X then Y then Z
};
SW_COMPONENT(HeldItem, SW_FIELD(owner), SW_FIELD(joint), SW_FIELD(offset, -10, 10), SW_FIELD(rotation, -360, 360))

// On a character holding a rifle (its gun is a HeldItem on spine_03). The rifle pose stage
// puts the right hand on the grip and the left on the handguard, so the pistol clips read as
// a two-handed SMG hold; a sequence keys `aim` and `reload`.
struct RifleHold {
    Entity gun;
    Entity magazine;   // a prop the reload carries (the gun's model without its magazine)
    float aim = -1;   // 1 shouldered, 0 low ready; below 0: shouldered while an Aim/Shoot clip plays
    float reload = 0;   // 0 to 1 through a magazine change
    float aimNow = 1, kick = 0;   // runtime
};
SW_COMPONENT(RifleHold, SW_FIELD(gun), SW_FIELD(magazine), SW_FIELD(aim, -1, 1), SW_FIELD(reload, 0, 1))

// Something that fires at `target` when its sequence says so.
struct Gun {
    Entity target;
    glm::vec3 muzzle{0, 0.05f, -0.4f};   // the barrel's end, in the gun's own axes
    glm::vec3 aim{0};   // added to the target's position
    float scatter = 0.02f;   // how far rounds stray, metres per metre
    float damage = 25;
    int shots = 0;   // runtime
};
SW_COMPONENT(
    Gun, SW_FIELD(target), SW_FIELD(muzzle, -10, 10), SW_FIELD(aim, -100, 100), SW_FIELD(scatter, 0, 1),
    SW_FIELD(damage, 0, 1000))

// What an event's verb plays, by the entity's name.
struct Cue {
    std::string bundle;
    float scale = 1;
};
SW_COMPONENT(Cue, SW_FIELD(bundle), SW_FIELD(scale, 0.01, 100))

// The words on screen (Content/UI/title.rml). A sequence keys these.
struct TitleCard {
    std::string heading, line;
    float opacity = 0;   // of the words
    float curtain = 0;   // black over the picture
    int style = 0;   // 0 the big title, 1 a caption low on the left, 2 the end card
};
SW_COMPONENT(
    TitleCard, SW_FIELD(heading), SW_FIELD(line), SW_FIELD(opacity, 0, 1), SW_FIELD(curtain, 0, 1),
    SW_FIELD(style, 0, 2))

namespace {

// A round on its way: a bright streak, then the hit.
struct Round {
    Entity streak;
    glm::vec3 at, direction, normal;
    float left = 0;
    Entity hit;
    float damage = 0;
    uint32_t seed = 0;
};

constexpr float kRoundSpeed = 140;   // m/s: slower than a real one, so the eye catches it
constexpr float kStreak = 1.6f;   // metres

float spread(uint32_t seed) {   // -1 to 1, the same for the same shot on every run
    seed = (seed ^ 61u) ^ (seed >> 16);
    seed *= 9u;
    seed ^= seed >> 4;
    seed *= 0x27d4eb2du;
    seed ^= seed >> 15;
    return float(seed & 0xffff) / 32767.5f - 1.0f;
}

// ---- The rifle hold ----
// Everything below is in the gun's own axes (barrel along -Z, grip at the origin, +X the
// holder's right) unless it says otherwise.

glm::mat4 rotateAbout(const glm::vec3& pivot, const glm::vec3& axis, float degrees) {
    return glm::translate(glm::mat4(1), pivot) * glm::rotate(glm::mat4(1), glm::radians(degrees), axis) *
           glm::translate(glm::mat4(1), -pivot);
}

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// How the gun moves from where its HeldItem puts it (shouldered): lowered to the ready,
// tipped toward the left hand for a reload, kicked back by a shot.
glm::mat4 rifleMotion(const RifleHold& rifle) {
    const glm::vec3 butt{0, 0.045f, 0.296f};
    const float low = 1 - std::clamp(rifle.aimNow, 0.0f, 1.0f);
    const float r = rifle.reload;
    const float tip = r > 0 && r < 1 ? smooth(0, 0.12f, r) * (1 - smooth(0.86f, 1, r)) : 0;
    return glm::translate(glm::mat4(1), glm::vec3(0, -0.13f * low, 0.06f * low)) *
           rotateAbout(butt, {1, 0, 0}, -26 * low) *   // stock under the arm, muzzle down
           glm::translate(glm::mat4(1), glm::vec3(0.02f, -0.05f, 0.07f) * tip) *
           rotateAbout({0, 0, 0}, {0, 0, 1}, -30 * tip) * rotateAbout({0, 0, 0}, {1, 0, 0}, -10 * tip) *
           glm::translate(glm::mat4(1), glm::vec3(0, 0, 0.028f * rifle.kick)) *
           rotateAbout({0, 0, 0}, {1, 0, 0}, 4.5f * rifle.kick);
}

// A hand placed on the gun: where the palm touches, which way the fingers and the palm face.
struct Palm {
    glm::vec3 at, fingers, normal;
};

glm::mat4 palmFrame(const Palm& palm) {
    const glm::vec3 n = glm::normalize(palm.normal);
    const glm::vec3 f = glm::normalize(palm.fingers - n * glm::dot(palm.fingers, n));
    glm::mat4 m(1);
    m[0] = glm::vec4(f, 0);
    m[1] = glm::vec4(n, 0);
    m[2] = glm::vec4(glm::cross(f, n), 0);
    m[3] = glm::vec4(palm.at, 1);
    return m;
}

const Palm kGrip{{0.022f, -0.02f, 0.04f}, {0, -0.3f, -0.95f}, {-1, 0, 0}};
const Palm kHandguard{{-0.012f, 0.03f, -0.36f}, {0.8f, -0.3f, -0.6f}, {0.35f, 0.94f, 0}};
const Palm kMagazine{{-0.004f, -0.17f, -0.145f}, {0, 0, -1}, {0, 1, 0}};
const Palm kBolt{{-0.045f, 0.1f, -0.11f}, {0, 0.2f, -1}, {1, 0, 0}};
constexpr float kGrab = 0.12f, kSeat = 0.8f;

// The left palm through a magazine change, in the gun's axes; `pouch` is the belt pouch.
glm::mat4 leftPalm(float r, const glm::mat4& pouch) {
    if (r <= 0 || r >= 1) return palmFrame(kHandguard);
    struct Key {
        float at;
        glm::mat4 frame;
    };
    const glm::mat4 mag = palmFrame(kMagazine);
    const glm::mat4 below = glm::translate(glm::mat4(1), glm::vec3(0, -0.15f, 0.04f)) * mag;
    const std::array<Key, 9> keys{
        {{0, palmFrame(kHandguard)},
         {kGrab, mag},
         {0.24f, below},
         {0.4f, pouch},
         {0.5f, pouch},
         {0.66f, below},
         {0.76f, mag},
         {0.86f, palmFrame(kBolt)},
         {1, palmFrame(kHandguard)}}};
    size_t k = 1;
    while (k + 1 < keys.size() && r > keys[k].at) ++k;
    const float t = smooth(keys[k - 1].at, keys[k].at, r);
    const glm::mat4 &a = keys[k - 1].frame, &b = keys[k].frame;
    glm::mat4 m = glm::mat4_cast(glm::slerp(glm::quat_cast(glm::mat3(a)), glm::quat_cast(glm::mat3(b)), t));
    m[3] = glm::vec4(glm::mix(glm::vec3(a[3]), glm::vec3(b[3]), t), 1);
    return m;
}

// The pouch on the left hip, in the character's model space, as a palm frame in the gun's axes.
glm::mat4 pouchInGun(const glm::mat4& gunToModel) {
    Palm pouch{{0.17f, 0.97f, 0.12f}, {0, -1, 0.2f}, {-1, 0, 0}};
    const glm::mat4 toGun = glm::inverse(gunToModel);
    return toGun * palmFrame(pouch);
}

// The joints the stage moves, by name, cached per model.
struct ArmJoints {
    std::array<int, 3> right{-1, -1, -1}, left{-1, -1, -1};   // upper arm, forearm, hand
    bool ok = false;
};

const ArmJoints& armJoints(const ModelData& model) {
    static std::mutex mutex;
    static std::unordered_map<const ModelData*, ArmJoints> cache;
    std::lock_guard lock(mutex);
    auto [it, added] = cache.try_emplace(&model);
    if (added) {
        const char* names[6] = {"upperarm_r", "lowerarm_r", "hand_r", "upperarm_l", "lowerarm_l", "hand_l"};
        for (int n = 0; n < 6; ++n)
            for (size_t i = 0; i < model.nodes.size(); ++i)
                if (model.nodes[i].name == names[n]) (n < 3 ? it->second.right[n] : it->second.left[n - 3]) = int(i);
        it->second.ok = true;
        for (int j : it->second.right) it->second.ok = it->second.ok && j >= 0;
        for (int j : it->second.left) it->second.ok = it->second.ok && j >= 0;
    }
    return it->second;
}

glm::quat rotationOf(const glm::mat4& m) {
    return glm::normalize(glm::quat_cast(
        glm::mat3(glm::normalize(glm::vec3(m[0])), glm::normalize(glm::vec3(m[1])), glm::normalize(glm::vec3(m[2])))));
}

// The shortest turn taking direction a to direction b (both unit length).
glm::quat between(const glm::vec3& a, const glm::vec3& b) {
    const float d = glm::dot(a, b);
    if (d < -0.9999f) {
        const glm::vec3 axis =
            std::abs(a.x) < 0.9f ? glm::cross(a, glm::vec3(1, 0, 0)) : glm::cross(a, glm::vec3(0, 1, 0));
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    const glm::vec3 c = glm::cross(a, b);
    return glm::normalize(glm::quat(1 + d, c.x, c.y, c.z));
}

glm::mat4 localMatrix(const JointPose& j) {
    return glm::translate(glm::mat4(1), j.translation) * glm::mat4_cast(j.rotation) * glm::scale(glm::mat4(1), j.scale);
}

// Puts an arm's hand at `wrist` facing `hand` (model space), the elbow toward `pole`.
void reach(
    AnimationPoseContext& pose, std::vector<glm::mat4>& models, const std::array<int, 3>& arm, const glm::vec3& wrist,
    const glm::quat& hand, const glm::vec3& pole) {
    auto position = [&](int j) { return glm::vec3(models[size_t(j)][3]); };
    auto turn = [&](int j, const glm::quat& global) {
        const int parent = pose.model.nodes[size_t(j)].parent;
        const glm::quat parentRotation = parent >= 0 ? rotationOf(models[size_t(parent)]) : glm::quat(1, 0, 0, 0);
        pose.locals[size_t(j)].rotation = glm::normalize(glm::inverse(parentRotation) * global);
        // Down the chain: this joint and the ones below it in the arm.
        for (int k : arm) {
            if (k < j) continue;
            const int p = pose.model.nodes[size_t(k)].parent;
            models[size_t(k)] = (p >= 0 ? models[size_t(p)] : glm::mat4(1)) * localMatrix(pose.locals[size_t(k)]);
        }
    };
    const glm::vec3 s = position(arm[0]), e = position(arm[1]), w = position(arm[2]);
    const float a = glm::length(e - s), b = glm::length(w - e);
    glm::vec3 to = wrist - s;
    const float distance = std::clamp(glm::length(to), 1e-4f, (a + b) * 0.9995f);
    to = glm::length(to) > 1e-5f ? glm::normalize(to) : glm::vec3(0, 0, 1);
    glm::vec3 side = pole - to * glm::dot(pole, to);
    side = glm::length(side) > 1e-5f ? glm::normalize(side) : glm::vec3(0, -1, 0);
    const float cosA = std::clamp((a * a + distance * distance - b * b) / (2 * a * distance), -1.0f, 1.0f);
    const glm::vec3 elbow = s + to * (a * cosA) + side * (a * std::sqrt(1 - cosA * cosA));
    turn(arm[0], between(glm::normalize(e - s), glm::normalize(elbow - s)) * rotationOf(models[size_t(arm[0])]));
    const glm::vec3 reached = s + to * distance, now = position(arm[2]);
    turn(
        arm[1],
        between(glm::normalize(now - elbow), glm::normalize(reached - elbow)) * rotationOf(models[size_t(arm[1])]));
    turn(arm[2], hand);
}

// The palm frame's rest axes for each hand: fingers, palm normal (model space, T pose).
const glm::mat3 kRightRest{
    glm::vec3(-1, 0, 0), glm::vec3(0, -1, 0), glm::cross(glm::vec3(-1, 0, 0), glm::vec3(0, -1, 0))};
const glm::mat3 kLeftRest{glm::vec3(1, 0, 0), glm::vec3(0, -1, 0), glm::cross(glm::vec3(1, 0, 0), glm::vec3(0, -1, 0))};

// The stage: both hands on the gun, wherever frame() put it this frame.
bool rifleStage(AnimationPoseContext& pose) {
    const RifleHold* rifle = pose.world.get<RifleHold>(pose.entity);
    if (!rifle || !pose.world.alive(rifle->gun) || !pose.world.has<Transform>(rifle->gun)) return false;
    if (const Ragdoll* ragdoll = pose.world.get<Ragdoll>(pose.entity); ragdoll && ragdoll->enabled && ragdoll->active)
        return false;
    const ArmJoints& joints = armJoints(pose.model);
    if (!joints.ok) return false;
    const glm::mat4 toModel = glm::inverse(worldMatrix(pose.world, pose.entity));
    glm::mat4 gun = toModel * worldMatrix(pose.world, rifle->gun);
    for (int i = 0; i < 3; ++i) gun[i] = glm::vec4(glm::normalize(glm::vec3(gun[i])), 0);
    std::vector<glm::mat4> models(pose.modelSpace.begin(), pose.modelSpace.end());
    const auto place = [&](const std::array<int, 3>& arm, const glm::mat4& palm, const glm::mat3& rest,
                           const glm::vec3& pole) {
        const glm::mat4 frame = gun * palm;   // model space
        const glm::vec3 f = glm::vec3(frame[0]), n = glm::vec3(frame[1]);
        const glm::vec3 wrist = glm::vec3(frame[3]) - f * 0.07f - n * 0.025f;
        const glm::mat3 target(f, n, glm::cross(f, n));
        const glm::quat restHand = rotationOf(pose.model.nodes[size_t(arm[2])].world);
        reach(pose, models, arm, wrist, glm::normalize(glm::quat_cast(target * glm::transpose(rest)) * restHand), pole);
    };
    place(joints.right, palmFrame(kGrip), kRightRest, {-0.7f, -0.7f, -0.2f});
    place(joints.left, leftPalm(rifle->reload, pouchInGun(gun)), kLeftRest, {0.8f, -0.6f, 0});
    return true;
}

class TrailerGame final : public GameMode {
public:
    void beginPlay(GameContext& game) override {
        game.animation().addPoseStage("rifle", rifleStage, 1);   // after the built-in IK
        // The first picture is taken before the first frame(): pose everyone once, put the guns
        // in their hands, and pose again so the hands find the guns.
        steadyRifles(game, 0);
        game.animation().update(0);
        holdItems(game);
        game.animation().update(0);
        showTitle(game);
    }

    void fixedUpdate(GameContext& game, double dt) override {
        holdItems(game);
        for (const SequenceWorld::Fired& event : game.sequences().events()) hear(game, event.name);
        fly(game, float(dt));
    }

    // The pose moves every frame, so what it holds does too.
    void frame(GameContext& game, double dt) override {
        steadyRifles(game, float(dt));
        holdItems(game);
        showTitle(game);
    }

private:
    std::vector<Round> m_rounds;

    // Shouldered while aiming, at the ready otherwise; a shot's kick dies away.
    static void steadyRifles(GameContext& game, float dt) {
        game.world.each<RifleHold>([&](Entity e, RifleHold& rifle) {
            float wanted = rifle.aim;
            if (wanted < 0) {
                const Animator* animator = game.world.get<Animator>(e);
                const std::string clip = animator ? animator->clip : "";
                wanted = clip.find("Aim") != std::string::npos || clip.find("Shoot") != std::string::npos ? 1.0f : 0.0f;
            }
            if (dt <= 0) {   // the first picture: already there
                rifle.aimNow = wanted;
                return;
            }
            rifle.aimNow += std::clamp(wanted - rifle.aimNow, -dt / 0.3f, dt / 0.3f);
            rifle.kick *= std::exp(-14.0f * dt);
        });
    }

    static void holdItems(GameContext& game) {
        game.world.each<HeldItem, Transform>([&](Entity self, HeldItem& item, Transform& transform) {
            std::string joint = item.joint;
            glm::vec3 offset = item.offset, rotation = item.rotation;
            const RifleHold* rifle = game.world.get<RifleHold>(item.owner);
            if (rifle && rifle->gun != self) rifle = nullptr;
            const Ragdoll* ragdoll = rifle ? game.world.get<Ragdoll>(item.owner) : nullptr;
            if (ragdoll && ragdoll->enabled && ragdoll->active) {   // falling: the gun stays in the hand
                joint = "hand_r";
                offset = {-0.038f, 0.0769f, 0.041f};
                rotation = {79.36f, -2.68f, -1.25f};
                rifle = nullptr;
            }
            glm::mat4 world;
            if (!item.owner.valid() || !game.animation().jointTransform(item.owner, joint, world)) return;
            for (int i = 0; i < 3; ++i) world[i] = glm::vec4(glm::normalize(glm::vec3(world[i])), 0);
            const glm::vec3 r = glm::radians(rotation);
            const glm::quat turn = glm::angleAxis(r.z, glm::vec3(0, 0, 1)) * glm::angleAxis(r.y, glm::vec3(0, 1, 0)) *
                                   glm::angleAxis(r.x, glm::vec3(1, 0, 0));
            glm::mat4 held = glm::translate(world, offset) * glm::mat4_cast(turn);
            if (rifle) {
                // At the chest, but square to the body: the offset and turn are in the character's
                // axes, so the gun points where the character faces whatever the clip does to the spine.
                glm::mat4 body = worldMatrix(game.world, item.owner);
                const glm::vec3 chest = glm::vec3(glm::inverse(body) * world[3]);
                for (int i = 0; i < 3; ++i) body[i] = glm::vec4(glm::normalize(glm::vec3(body[i])), 0);
                held = body * glm::translate(glm::mat4(1), chest + offset) * glm::mat4_cast(turn) * rifleMotion(*rifle);
            }
            transform.position = glm::vec3(held[3]);
            transform.rotation = rotationOf(held);
            if (rifle) carryMagazine(game, *rifle, item.owner, held);
        });
    }

    // Seated in the gun, except between taking it out and pushing it home: then in the left hand.
    static void carryMagazine(GameContext& game, const RifleHold& rifle, Entity owner, const glm::mat4& gun) {
        Transform* magazine = game.world.get<Transform>(rifle.magazine);
        if (!magazine) return;
        glm::mat4 at = gun;
        if (rifle.reload > kGrab && rifle.reload < kSeat) {
            const glm::mat4 toGun = glm::inverse(worldMatrix(game.world, owner)) * gun;
            at = gun * leftPalm(rifle.reload, pouchInGun(toGun)) * glm::inverse(palmFrame(kMagazine));
        }
        magazine->position = glm::vec3(at[3]);
        magazine->rotation = rotationOf(at);
    }

    void hear(GameContext& game, const std::string& event) {
        const size_t dot = event.find('.');
        if (dot == std::string::npos) return;
        const std::string verb = event.substr(0, dot), name = event.substr(dot + 1);
        const EntityRef on = game.find(name);
        if (!on || !on.has<Transform>()) {
            SW_LOG(LogGame, Warning, "sequence event {}: the scene has no {}", event, name);
            return;
        }
        const glm::vec3 at = glm::vec3(worldMatrix(game.world, on.entity())[3]);
        if (verb == "fire") {
            fire(game, on);
        } else if (verb == "break") {
            breakDestructible(game, on.entity(), at, {0.3f, 0.2f, -0.6f});
        } else if (verb == "push") {
            glm::vec3 away{0, 0, -1};
            game.world.each<Gun, Transform>([&](Entity, Gun& gun, Transform& from) {
                if (gun.target == on.entity()) away = at - from.position;
            });
            away.y = 0;
            away = glm::length(away) > 0.01f ? glm::normalize(away) : glm::vec3(0, 0, -1);
            game.animation().addRagdollImpulse(on.entity(), "spine_03", away * 90.0f + glm::vec3(0, 25, 0));
        } else if (const EntityRef cue = game.find(verb); cue.has<Cue>()) {
            BundlePlay play;
            play.position = at;
            play.scale = cue.get<Cue>().scale;
            play.source = on.entity();
            playBundle(game, cue.get<Cue>().bundle, play);
        }
    }

    void fire(GameContext& game, const EntityRef& entity) {
        Gun* gun = entity.find<Gun>();
        if (!gun || !game.world.alive(gun->target)) return;
        if (const HeldItem* held = entity.find<HeldItem>())
            if (RifleHold* rifle = game.world.get<RifleHold>(held->owner); rifle && rifle->gun == entity.entity())
                rifle->kick = std::min(rifle->kick + 1.0f, 2.0f);
        const glm::mat4 world = worldMatrix(game.world, entity.entity());
        const glm::vec3 muzzle = glm::vec3(world * glm::vec4(gun->muzzle, 1));
        glm::vec3 to = glm::vec3(worldMatrix(game.world, gun->target)[3]) + gun->aim - muzzle;
        if (glm::length(to) < 0.1f) return;
        to = glm::normalize(to);
        const uint32_t seed = uint32_t(entity.entity().index) * 7919u + uint32_t(++gun->shots) * 104729u;
        to = glm::normalize(to + gun->scatter * glm::vec3(spread(seed), spread(seed + 1), spread(seed + 2)));

        BundlePlay flash;
        flash.position = muzzle;
        flash.normal = to;
        flash.source = entity.entity();
        flash.seed = seed;
        playBundle(game, "Effects/Trailer/rifle.swfx", flash);

        Round round;
        round.at = muzzle;
        round.direction = to;
        round.left = 80;
        round.damage = gun->damage;
        round.seed = seed;
        if (const auto hit = game.physics().raycast(muzzle, to, 80)) {
            round.left = hit->distance;
            round.normal = hit->normal;
            round.hit = hit->entity;
        }
        const EntityRef streak(game.world, game.world.create());
        Transform along;
        along.position = muzzle;
        along.rotation = glm::quatLookAtRH(to, std::abs(to.y) > 0.95f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0));
        along.scale = {0.012f, 0.012f, 0.01f};
        streak.add(along);
        MeshRenderer mesh;
        if (game.engine) {
            mesh.mesh = game.engine->assets().findMesh("cube");
            mesh.texture = game.engine->assets().findTexture("white").value_or(TextureHandle{});
        }
        mesh.tint = {0, 0, 0, 1};
        mesh.emissive = {1.0f, 0.55f, 0.2f, 1};
        mesh.emissiveIntensity = 26;
        mesh.castShadows = false;
        streak.add(mesh);
        round.streak = streak.entity();
        m_rounds.push_back(round);
    }

    void fly(GameContext& game, float dt) {
        for (Round& round : m_rounds) {
            const float step = std::min(kRoundSpeed * dt, round.left);
            round.at += round.direction * step;
            round.left -= step;
            if (Transform* t = game.world.get<Transform>(round.streak)) {
                t->position = round.at - round.direction * (kStreak * 0.5f);
                t->scale.z = kStreak;
            }
            if (round.left > 0) continue;
            game.world.destroy(round.streak);
            round.streak = kNullEntity;
            if (!game.world.alive(round.hit)) continue;
            ImpactOptions options;
            options.receiver = round.hit;
            spawnImpact(
                game, round.at, round.normal,
                surfaceAt(game.world, game.engine ? &game.engine->assets() : nullptr, round.hit), options);
            if (game.world.has<Destructible>(round.hit))
                damageDestructible(game, round.hit, round.damage, round.at, round.direction);
        }
        std::erase_if(m_rounds, [](const Round& round) { return !round.streak.valid(); });
    }

    static void showTitle(GameContext& game) {
        TitleCard card;
        game.world.each<TitleCard>([&](Entity, TitleCard& c) { card = c; });
        game.ui().set("heading", card.heading);
        game.ui().set("line", card.line);
        game.ui().set("curtain", card.curtain);
        for (int i = 0; i < 3; ++i) game.ui().set("card" + std::to_string(i), card.style == i ? card.opacity : 0.0f);
    }
};

}   // namespace

SW_GAME("trailer", TrailerGame)
