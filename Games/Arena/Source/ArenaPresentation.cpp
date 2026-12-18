#include "ArenaPresentation.h"

#include "ArenaSimulation.h"

#include <Animation/AnimationGraph.h>
#include <Animation/AnimationWorld.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Surfaces.h>
#include <Engine/Systems.h>
#include <GameFramework/CharacterAnimation.h>
#include <GameFramework/Surfaces.h>
#include <Shockwave/Game.h>

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace arena {
using namespace shockwave;

namespace {

void useCurrentPose(World& world, Entity entity) {
    if (auto* previous = world.get<PreviousTransform>(entity)) previous->value = *world.get<Transform>(entity);
}

const glm::vec4 kTeamColour[2] = {{0.08f, 0.5f, 0.7f, 1}, {0.9f, 0.32f, 0.06f, 1}};

bool animated(World& world, Entity e) {
    const AnimationGraph* graph = world.get<AnimationGraph>(e);
    return graph && graph->enabled && world.has<ModelRenderer>(e);
}

// A fighter's animated body: the fighter itself, or a part parented to it (the prefabs'
// "Body"). Null when it has none, or its AnimationGraph is switched off: the fighter is
// then drawn with its cube parts, as before animated bodies.
Entity bodyOf(World& world, Entity fighter) {
    if (animated(world, fighter)) return fighter;
    Entity body;
    world.each<const Parent>([&](Entity part, const Parent& p) {
        if (!body.valid() && p.entity == fighter && animated(world, part)) body = part;
    });
    return body;
}

}   // namespace

void updateView(
    World& world, Entity player, Entity camera, Entity gun, float yaw, float pitch, float recoil, float reloadLowering,
    float alpha) {
    // Where the body is drawn: blended between ticks, or a network client's presentation
    // pose (the prediction with any correction smoothed out).
    const glm::vec3 feet = presentedTransform(world, player, alpha).position;
    auto& view = *world.get<Transform>(camera);
    view.position = feet + glm::vec3(0, kPlayerEye, 0);
    view.rotation = glm::quat(glm::vec3(pitch, yaw, 0));
    // cameraMatrices uses the current pose. renderWorld must use that exact same
    // pose when walking the rifle's parents, rather than interpolating it again.
    useCurrentPose(world, camera);
    if (auto* weapon = world.get<Transform>(gun)) {
        weapon->position = {0.26f, -0.24f - reloadLowering * 0.18f, -0.55f + recoil * 0.06f};
        useCurrentPose(world, gun);
    }
}

void ArenaPresentation::begin(GameContext& game, Entity camera, Entity gun, Entity flash) {
    m_camera = camera;
    m_gun = gun;
    m_flash = flash;
    if (!game.engine) return;
    // Fixed pool: firing never creates entities or loads resources mid-match.
    for (auto& tracer : m_tracers) {
        tracer = game.world.create();
        game.world.add<Transform>(tracer);
        MeshRenderer mesh;
        mesh.mesh = game.engine->assets().findMesh("cube");
        mesh.texture = game.engine->assets().findTexture("white").value_or(TextureHandle{});
        mesh.tint = {1, 0.7f, 0.18f, 1};
        mesh.emissive = mesh.tint;
        mesh.emissiveIntensity = 2;
        mesh.visible = false;
        mesh.castShadows = false;
        game.world.add<MeshRenderer>(tracer, mesh);
    }
}

void ArenaPresentation::reset(GameContext& game) {
    m_recoil = m_reloadLowering = m_hit = m_hurt = 0;
    m_traceLife.fill(0);
    for (const auto e : m_tracers)
        if (auto* mesh = game.world.get<MeshRenderer>(e)) mesh->visible = false;
}

void ArenaPresentation::tick(GameContext& game, float dt, bool finished) {
    if (finished) {
        for (const auto e : m_tracers)
            if (auto* mesh = game.world.get<MeshRenderer>(e)) mesh->visible = false;
        return;
    }
    m_hit = std::max(0.0f, m_hit - dt);
    m_hurt = std::max(0.0f, m_hurt - dt);
    for (size_t i = 0; i < m_tracers.size(); ++i) {
        m_traceLife[i] -= dt;
        if (auto* mesh = game.world.get<MeshRenderer>(m_tracers[i])) mesh->visible = m_traceLife[i] > 0;
    }
}

void ArenaPresentation::shot(GameContext& game, glm::vec3 origin, glm::vec3 end, bool local, Entity shooter) {
    if (shooter.valid()) m_fired.push_back(shooter);
    const size_t slot = m_nextTracer++ % m_tracers.size();
    if (auto* t = game.world.get<Transform>(m_tracers[slot])) {
        const auto delta = end - origin;
        const glm::vec3 direction = glm::length(delta) > 0.001f ? glm::normalize(delta) : glm::vec3(0, 0, -1);
        t->position = (origin + end) * 0.5f;
        t->scale = {0.018f, 0.018f, std::max(glm::length(delta), 0.01f)};
        if (glm::length(delta) > 0.001f)
            t->rotation =
                glm::quatLookAtRH(direction, std::abs(direction.y) > 0.99f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0));
        game.world.get<MeshRenderer>(m_tracers[slot])->visible = true;
        m_traceLife[slot] = 0.055f;
    }
    impact(game, origin, end, shooter);
    if (local) {
        m_recoil = 1;
        game.audio().playClip("Audio/arena-shot.wav", {.volume = 0.35f});
    } else {
        game.audio().playAt("Audio/arena-shot.wav", origin, {.volume = 0.13f, .maxDistance = 35});
    }
}

// Where the shot landed (DS1, docs/Surfaces.md): the hit's surface makes its mark, effect
// and sound. A client is told only where a shot ended, so the ray is cast again here for the
// normal and what was hit; a shot that hit nothing within range leaves nothing. Fighters
// are flesh. A project without Config/Surfaces.swsurfaces makes no impacts.
void ArenaPresentation::impact(GameContext& game, glm::vec3 origin, glm::vec3 end, Entity shooter) {
    if (!projectSurfaces().loaded) return;
    const glm::vec3 delta = end - origin;
    const float distance = glm::length(delta);
    if (distance < 0.01f) return;
    const auto hit = game.physics().raycast(origin, delta / distance, distance + 0.05f, shooter);
    if (!hit || hit->distance < distance - 0.25f) return;   // the shot ended in the air
    // What a hit on a fighter's part lands on is the fighter.
    Entity fighter = hit->entity;
    for (int depth = 0; depth < 8 && fighter.valid() && !game.world.has<ArenaFighter>(fighter); ++depth) {
        const Parent* p = game.world.get<Parent>(fighter);
        fighter = p ? p->entity : Entity{};
    }
    const bool flesh = fighter.valid() && game.world.has<ArenaFighter>(fighter);
    const std::string surface =
        flesh ? std::string("flesh")
              : surfaceAt(game.world, game.engine ? &game.engine->assets() : nullptr, hit->entity);
    spawnImpact(game, hit->point, hit->normal, surface, ImpactOptions{.receiver = hit->entity});
}

void ArenaPresentation::showBodies(World& world, Entity localPawn, bool fromState) {
    world.each<const ArenaFighter>([&](Entity pawn, const ArenaFighter& f) {
        if (!ArenaSim::isPawn(f) || f.player) return;
        const bool visible = pawn != localPawn && (!fromState || f.health > 0);
        const glm::vec4& colour = kTeamColour[std::clamp(f.team, 0, 1)];
        // An animated body replaces the cube parts; a model whose graph is off stays hidden.
        const bool hasBody = bodyOf(world, pawn).valid();
        auto shown = [&](Entity part) { return world.has<AnimationGraph>(part) ? animated(world, part) : true; };
        if (auto* body = world.get<ModelRenderer>(pawn); body && (fromState || pawn == localPawn))
            body->visible = visible && shown(pawn);
        world.each<const Parent, ModelRenderer>([&](Entity part, const Parent& p, ModelRenderer& model) {
            if (p.entity == pawn && (fromState || pawn == localPawn)) model.visible = visible && shown(part);
        });
        world.each<const Parent, MeshRenderer>([&](Entity part, const Parent& p, MeshRenderer& mesh) {
            if (p.entity != pawn) return;
            if (fromState || pawn == localPawn) mesh.visible = visible && !hasBody;
            if (const Name* name = world.get<Name>(part); name && (name->value == "Vest" || name->value == "Visor"))
                mesh.tint = colour;
        });
    });
}

void ArenaPresentation::animateBodies(GameContext& game, double frameDt) {
    AnimationWorld* animation = game.subsystems.find<AnimationWorld>();
    const float dt = float(frameDt);
    const float alpha = game.engine ? float(game.engine->interpolationAlpha()) : 1.0f;
    std::vector<uint32_t> present;
    World& world = game.world;
    world.each<const ArenaFighter>([&](Entity pawn, const ArenaFighter& f) {
        const Entity body = bodyOf(world, pawn);
        if (!body.valid()) return;
        // The body turns with the fighter's aim (the fighter's own Transform never turns)
        // and wears its team's colour; its cube parts make way for it.
        if (body != pawn) {
            if (auto* t = world.get<Transform>(body)) {
                // The model faces +Z; a yaw of 0 faces -Z.
                t->rotation = glm::angleAxis(f.yaw + glm::pi<float>(), glm::vec3(0, 1, 0));
                useCurrentPose(world, body);
            }
        }
        world.get<ModelRenderer>(body)->tint = kTeamColour[std::clamp(f.team, 0, 1)];
        world.each<const Parent, MeshRenderer>([&](const Parent& p, MeshRenderer& mesh) {
            if (p.entity == pawn) mesh.visible = false;
        });
        present.push_back(pawn.index);
        const glm::vec3 feet = presentedTransform(world, pawn, alpha).position;
        const auto* weapon = world.get<ArenaWeapon>(pawn);
        const bool reloading = weapon && weapon->reloadTicks > 0;
        auto [it, fresh] = m_seen.try_emplace(pawn.index, Seen{pawn, feet, reloading});
        Seen& seen = it->second;
        if (seen.entity != pawn) {   // the slot went to another entity
            seen = Seen{pawn, feet, reloading};
            fresh = true;
        }
        CharacterAnimationInput in;
        if (!fresh && dt > 0) in.velocity = (feet - seen.feet) / dt;
        in.yaw = f.yaw;
        in.pitch = f.pitch;
        in.alive = f.health > 0;
        in.grounded = std::abs(in.velocity.y) < 1.0f;
        in.firing = std::find(m_fired.begin(), m_fired.end(), pawn) != m_fired.end();
        in.reloading = reloading && !seen.reloading;
        seen.feet = feet;
        seen.reloading = reloading;
        if (animation && dt > 0) driveCharacterGraph(*animation, body, in);
    });
    m_fired.clear();
    for (auto it = m_seen.begin(); it != m_seen.end();)
        it = std::find(present.begin(), present.end(), it->first) == present.end() ? m_seen.erase(it) : std::next(it);
}

void ArenaPresentation::frame(
    GameContext& game, double frameDt, Entity pawn, float yaw, float pitch, bool active, const ArenaHud& hud) {
    animateBodies(game, frameDt);
    if (active) {
        const float dt = float(std::clamp(frameDt, 0.0, 0.1));
        m_recoil = std::max(0.0f, m_recoil - dt * 8);
        const float target = hud.reloading ? 1.0f : 0.0f;
        m_reloadLowering += (target - m_reloadLowering) * (1.0f - std::exp(-16.0f * dt));
    }
    if (game.world.alive(pawn))
        updateView(
            game.world, pawn, m_camera, m_gun, yaw, pitch, m_recoil, m_reloadLowering,
            game.engine ? float(game.engine->interpolationAlpha()) : 1.0f);
    game.ui().set("arena_blue", hud.blue);
    game.ui().set("arena_orange", hud.orange);
    game.ui().set("arena_health", hud.health);
    game.ui().set("arena_ammo", hud.ammo);
    game.ui().set("arena_magazine", hud.magazine);
    game.ui().set("arena_time", hud.seconds);
    game.ui().set("arena_kills", hud.kills);
    game.ui().set("arena_deaths", hud.deaths);
    game.ui().set("arena_feed", m_feed);
    game.ui().set("arena_status", hud.status);
    game.ui().setClass("Arena HUD", "crosshair", "hit", m_hit > 0);
    game.ui().setClass("Arena HUD", "damage", "hurt", m_hurt > 0);
    if (auto* flash = game.world.get<MeshRenderer>(m_flash)) flash->visible = m_recoil > 0.65f && active && hud.alive;
}

}   // namespace arena
