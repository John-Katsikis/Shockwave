// The trailer's game code. The shots are sequences (Content/Sequences); this does the few
// things a sequence can't: puts guns in hands, fires them, and shows the title cards.
//
// Sequence events it hears (event <time> <verb>.<entity name>):
//   fire.Gun1     Gun1 (a Gun) fires one round at its target
//   break.Pillar  a Destructible breaks
//   push.Red1     a running ragdoll is thrown back, away from whoever's Gun aims at it
//   <verb>.<name> with a bundle set by a Cue entity called <verb>: plays that bundle there

#include <Animation/AnimationWorld.h>
#include <Engine/Destructible.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Surfaces.h>
#include <Engine/Systems.h>
#include <GameFramework/Destructibles.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/Surfaces.h>
#include <Sequencer/SequenceWorld.h>
#include <Shockwave/Game.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

using namespace shockwave;

// Follows a joint of an animated character: a gun in a hand, a camera on a head.
struct HeldItem {
    Entity owner;
    std::string joint = "hand_r";
    glm::vec3 offset{0};   // in the joint's own axes, metres
    glm::vec3 rotation{0};   // degrees, X then Y then Z
};
SW_COMPONENT(HeldItem, SW_FIELD(owner), SW_FIELD(joint), SW_FIELD(offset, -10, 10), SW_FIELD(rotation, -360, 360))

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

class TrailerGame final : public GameMode {
public:
    void beginPlay(GameContext& game) override { showTitle(game); }

    void fixedUpdate(GameContext& game, double dt) override {
        holdItems(game);
        for (const SequenceWorld::Fired& event : game.sequences().events()) hear(game, event.name);
        fly(game, float(dt));
    }

    // The pose moves every frame, so what it holds does too.
    void frame(GameContext& game, double) override {
        holdItems(game);
        showTitle(game);
    }

private:
    std::vector<Round> m_rounds;

    static void holdItems(GameContext& game) {
        game.world.each<HeldItem, Transform>([&](Entity, HeldItem& item, Transform& transform) {
            glm::mat4 joint;
            if (!item.owner.valid() || !game.animation().jointTransform(item.owner, item.joint, joint)) return;
            for (int i = 0; i < 3; ++i) joint[i] = glm::vec4(glm::normalize(glm::vec3(joint[i])), 0);
            const glm::vec3 r = glm::radians(item.rotation);
            const glm::quat turn = glm::angleAxis(r.z, glm::vec3(0, 0, 1)) * glm::angleAxis(r.y, glm::vec3(0, 1, 0)) *
                                   glm::angleAxis(r.x, glm::vec3(1, 0, 0));
            transform.position = glm::vec3(joint * glm::vec4(item.offset, 1));
            transform.rotation = glm::normalize(glm::quat_cast(glm::mat3(joint)) * turn);
        });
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
