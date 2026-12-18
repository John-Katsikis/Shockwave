// Replay playback's camera (RP2, docs/Replays.md#watching-a-replay): a camera entity of the session's
// own that wins over the game's while a replay plays. Free: the engine's FlyCamera.
// Following: the GameMode's replayView, else a third-person view behind the object.
#include <GameFramework/PlaySession.h>

#include <Engine/Engine.h>
#include <Engine/Systems.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

namespace {

Transform viewBehind(const Transform& target) {
    glm::vec3 forward = target.rotation * glm::vec3(0, 0, -1);
    forward.y = 0;
    forward = glm::length(forward) > 1e-4f ? glm::normalize(forward) : glm::vec3(0, 0, -1);
    const glm::vec3 look = target.position + glm::vec3(0, 1.5f, 0);
    Transform view;
    view.position = target.position - forward * 4.0f + glm::vec3(0, 2.2f, 0);
    view.rotation = glm::quatLookAt(glm::normalize(look - view.position), glm::vec3(0, 1, 0));
    return view;
}

}   // namespace

// The view of a followed network object: the game's, else from behind it.
void PlaySession::followView(uint64_t networkId, Transform& shown, float& fov) {
    World& world = m_context.world;
    if (m_mode && m_mode->replayView(m_context, networkId, shown, fov)) return;
    const Entity target = network()->entity(networkId);
    const PresentationTransform* p = world.alive(target) ? world.get<PresentationTransform>(target) : nullptr;
    const Transform* t = world.alive(target) ? world.get<Transform>(target) : nullptr;
    shown = viewBehind(p ? p->value : (t ? *t : Transform{}));
}

// Kill cam (RP3, docs/Replays.md#kill-cam): while one plays, a camera of the session's own
// follows the killer and the game's cameras step aside; at the end they come back.
void PlaySession::updateKillCamCamera() {
    World& world = m_context.world;
    const uint64_t target = network()->killCamTarget();
    if (!target) {
        if (world.alive(m_killCamCamera)) {
            world.destroy(m_killCamCamera);
            for (const Entity e : m_killCamPrimaries)
                if (Camera* c = world.alive(e) ? world.get<Camera>(e) : nullptr) c->primary = true;
            m_context.cutCamera();
        }
        m_killCamCamera = kNullEntity;
        m_killCamPrimaries.clear();
        return;
    }
    if (!world.alive(m_killCamCamera)) {
        m_killCamPrimaries.clear();
        world.each<Camera>([&](Entity e, Camera& c) {
            if (c.primary) m_killCamPrimaries.push_back(e);
        });
        m_killCamCamera = world.create();
        world.add<Name>(m_killCamCamera, {"Kill cam camera"});
        world.add<Transform>(m_killCamCamera, {});
        Camera camera;
        camera.primary = true;
        world.add<Camera>(m_killCamCamera, camera);
        m_context.cutCamera();
    }
    world.each<Camera>([&](Entity e, Camera& c) {
        if (e != m_killCamCamera) c.primary = false;
    });
    Transform shown;
    float fov = 70.0f;
    followView(target, shown, fov);
    Transform& view = *world.get<Transform>(m_killCamCamera);
    view.position = shown.position;
    view.rotation = shown.rotation;
    world.get<Camera>(m_killCamCamera)->fov = fov;
}

void PlaySession::updateReplayCamera(double dt) {
    net::ReplayControl* replay = network()->replay();
    World& world = m_context.world;
    if (!world.alive(m_replayCamera)) {
        // Starts where the game's camera was, so the first picture isn't somewhere random.
        const Entity game = primaryCamera(world);
        Transform start;
        if (const Transform* t = game.valid() ? world.get<Transform>(game) : nullptr) start = *t;
        m_replayCamera = world.create();
        world.add<Name>(m_replayCamera, {"Replay camera"});
        world.add<Transform>(m_replayCamera, start);
        Camera camera;
        camera.fov = 70.0f;
        camera.primary = true;
        world.add<Camera>(m_replayCamera, camera);
        m_replayFly.position = start.position;
        const glm::vec3 f = start.rotation * glm::vec3(0, 0, -1);
        m_replayFly.yaw = std::atan2(-f.x, -f.z);
        m_replayFly.pitch = std::asin(std::clamp(f.y, -1.0f, 1.0f));
        m_replayFlyPlaced = true;
        m_replayCuts = replay->cuts();
        if (m_context.engine) FlyCamera::bindDefaultControls(m_context.engine->input());
    }
    // Only this camera looks: the game's are put aside while the replay plays.
    world.each<Camera>([&](Entity e, Camera& c) {
        if (e != m_replayCamera) c.primary = false;
    });
    Transform& view = *world.get<Transform>(m_replayCamera);
    Camera& camera = *world.get<Camera>(m_replayCamera);
    const uint64_t followed = replay->followed();
    const Entity target = followed ? network()->entity(followed) : kNullEntity;
    if (target.valid() && world.alive(target)) {
        Transform shown;
        float fov = 70.0f;
        followView(followed, shown, fov);
        view.position = shown.position;
        view.rotation = shown.rotation;
        camera.fov = fov;
        // The free camera takes over from here when following stops.
        m_replayFly.position = shown.position;
        const glm::vec3 f = shown.rotation * glm::vec3(0, 0, -1);
        m_replayFly.yaw = std::atan2(-f.x, -f.z);
        m_replayFly.pitch = std::asin(std::clamp(f.y, -1.0f, 1.0f));
    } else {
        if (m_context.engine) m_replayFly.update(m_context.engine->input(), dt);
        view.position = m_replayFly.position;
        view.rotation = glm::quat_cast(glm::inverse(m_replayFly.view()));
        camera.fov = glm::degrees(m_replayFly.fovY);
    }
    if (replay->cuts() != m_replayCuts) {   // a seek or a new followed player
        m_replayCuts = replay->cuts();
        m_context.cutCamera();
    }
}

}   // namespace shockwave
