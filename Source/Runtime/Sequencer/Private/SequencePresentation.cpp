// What a sequence does besides writing fields and firing events: camera cuts and blends,
// and the letterbox. Sound, subtitles and the input lock arrive with CN3. See SequenceWorld.h.
#include <Sequencer/SequenceWorld.h>

#include "SequenceRuntime.h"

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Systems.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

namespace {

constexpr const char* kBlendAlias = "(camera)";

float smooth(float u) {
    u = std::clamp(u, 0.0f, 1.0f);
    return u * u * (3 - 2 * u);
}

struct Pose {
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
    float fov = 60.0f;
};

// A camera's view in world space, without scale.
Pose poseOf(const World& world, Entity camera) {
    Pose pose;
    const glm::mat4 m = worldMatrix(world, camera);
    pose.position = glm::vec3(m[3]);
    glm::mat3 r;
    for (int i = 0; i < 3; ++i) {
        const glm::vec3 axis(m[i]);
        const float length = glm::length(axis);
        r[i] = length > 1e-8f ? axis / length : glm::vec3(i == 0, i == 1, i == 2);
    }
    pose.rotation = glm::normalize(glm::quat_cast(r));
    if (const Camera* c = world.get<Camera>(camera)) pose.fov = c->fov;
    return pose;
}

}   // namespace

float letterboxAt(const SequenceData& data, float time) {
    float level = 0;   // where the bars are when the next line starts
    for (size_t i = 0; i < data.letterbox.size(); ++i) {
        const SequenceLetterbox& l = data.letterbox[i];
        if (l.time > time) break;
        const float target = l.on ? 1.0f : 0.0f;
        // Until the next line takes over (or now), the bars move from `level` to target.
        const float until = i + 1 < data.letterbox.size() ? std::min(time, data.letterbox[i + 1].time) : time;
        const float u = l.fade > 0 ? std::clamp((until - l.time) / l.fade, 0.0f, 1.0f) : 1.0f;
        level = level + (target - level) * u;
    }
    return level;
}

int cameraCueAt(const SequenceData& data, float time) {
    int cue = -1;
    for (size_t i = 0; i < data.cameras.size() && data.cameras[i].time <= time; ++i) cue = int(i);
    return cue;
}

Entity SequenceWorld::findBlendCamera(Entity player) const {
    Entity found = kNullEntity;
    m_world.each<const SequenceSpawned>([&](Entity e, const SequenceSpawned& s) {
        if (s.player == player && s.alias == kBlendAlias) found = e;
    });
    return found;
}

void SequenceWorld::destroyBlendCamera(Entity player) {
    const Entity camera = findBlendCamera(player);
    if (camera.valid()) destroyWithChildren(m_world, camera);
}

// Puts back the primary flags the sequence changed.
void SequenceWorld::restoreCameras(Entity player) {
    std::vector<Entity> changed;
    m_world.each<const SequenceCameraRestore>([&](Entity e, const SequenceCameraRestore& r) {
        if (r.player == player) changed.push_back(e);
    });
    for (const Entity e : changed) {
        const bool primary = m_world.get<SequenceCameraRestore>(e)->primary;
        if (Camera* camera = m_world.get<Camera>(e)) camera->primary = primary;
        m_world.remove<SequenceCameraRestore>(e);
    }
}

void SequenceWorld::applyCamera(Entity player, Instance& instance, int cue) {
    const SequenceData& data = instance.sequence->data;
    if (cue < 0) return;
    const SequenceCamera& line = data.cameras[size_t(cue)];
    Entity target = kNullEntity;
    for (size_t i = 0; i < data.bindings.size(); ++i)
        if (data.bindings[i].alias == line.alias) target = instance.bound[i];
    if (!line.alias.empty() && (!target.valid() || !m_world.alive(target) || !m_world.has<Camera>(target))) {
        warn(
            "camera line " + std::to_string(line.line) + ": " + line.alias +
            " isn't bound to an entity with a Camera; skipped");
        return;
    }
    const Entity blend = findBlendCamera(player);
    // Note what every camera's primary flag was, the first time this sequence changes them.
    std::vector<Entity> cameras;
    m_world.each<const Camera>([&](Entity e, const Camera&) { cameras.push_back(e); });
    for (const Entity e : cameras) {
        if (e == blend) continue;
        if (const SequenceCameraRestore* r = m_world.get<SequenceCameraRestore>(e); r) continue;
        m_world.add<SequenceCameraRestore>(e, {player, m_world.get<Camera>(e)->primary});
    }
    if (line.blend <= 0) {   // a cut
        destroyBlendCamera(player);
        if (target.valid()) {
            for (const Entity e : cameras)
                if (Camera* c = m_world.get<Camera>(e)) c->primary = e == target;
            // Rendering mustn't blend the new view from where this camera was last tick.
            if (PreviousTransform* previous = m_world.get<PreviousTransform>(target))
                if (const Transform* now = m_world.get<Transform>(target)) previous->value = *now;
        } else {
            restoreCameras(player);
        }
        if (m_cutCamera && !instance.skipping) m_cutCamera();
        return;
    }
    // A blend: from the view as it is now, on a camera of the sequence's own.
    const Entity viewing = primaryCamera(m_world);
    Pose from = viewing.valid() ? poseOf(m_world, viewing) : (target.valid() ? poseOf(m_world, target) : Pose{});
    Entity camera = blend;
    if (!camera.valid()) {
        camera = m_world.create();
        m_world.add<Name>(camera, {"(sequence camera)"});
        Transform t;
        t.position = from.position;
        t.rotation = from.rotation;
        m_world.add<Transform>(camera, t);
        Camera c;
        c.fov = from.fov;
        if (const Camera* source = viewing.valid() ? m_world.get<Camera>(viewing) : nullptr)
            c.nearPlane = source->nearPlane;
        m_world.add<Camera>(camera, c);
        m_world.add<SequenceSpawned>(camera, {player, kBlendAlias});
        m_world.add<SequenceBlend>(camera);
    }
    SequenceBlend& start = *m_world.get<SequenceBlend>(camera);
    start.fromPosition = from.position;
    start.fromRotation = from.rotation;
    start.fromFov = from.fov;
    m_world.each<Camera>([&](Entity e, Camera& c) { c.primary = e == camera; });
}

// Moves the blend camera along the blend in force at `time`, and hands over at its end.
void SequenceWorld::blendCamera(Entity player, Instance& instance, float time) {
    const SequenceData& data = instance.sequence->data;
    if (instance.cameraCue < 0) return;
    const SequenceCamera& line = data.cameras[size_t(instance.cameraCue)];
    if (line.blend <= 0) return;
    const Entity camera = findBlendCamera(player);
    const SequenceBlend* start = camera.valid() ? m_world.get<SequenceBlend>(camera) : nullptr;
    if (!start) return;
    Entity target = kNullEntity;
    for (size_t i = 0; i < data.bindings.size(); ++i)
        if (data.bindings[i].alias == line.alias) target = instance.bound[i];
    const float u = (time - line.time) / line.blend;
    if (u >= 1.0f) {   // there: the target (or the game's own camera) takes the view
        destroyBlendCamera(player);
        if (target.valid() && m_world.alive(target))
            m_world.each<Camera>([&](Entity e, Camera& c) { c.primary = e == target; });
        else
            restoreCameras(player);
        return;
    }
    Pose to;
    if (target.valid() && m_world.alive(target)) {
        to = poseOf(m_world, target);
    } else {
        // "none": towards the camera the game will have once its flags are back.
        Entity game = kNullEntity, first = kNullEntity;
        m_world.each<const Camera>([&](Entity e, const Camera& c) {
            if (e == camera || !m_world.has<Transform>(e)) return;
            const SequenceCameraRestore* r = m_world.get<SequenceCameraRestore>(e);
            const bool primary = r && r->player == player ? r->primary : c.primary;
            if (!first.valid() || e.index < first.index) first = e;
            if (primary && (!game.valid() || e.index < game.index)) game = e;
        });
        if (!game.valid()) game = first;
        if (!game.valid()) return;
        to = poseOf(m_world, game);
    }
    const float s = smooth(u);
    Transform& t = *m_world.get<Transform>(camera);
    t.position = glm::mix(start->fromPosition, to.position, s);
    t.rotation = glm::normalize(glm::slerp(start->fromRotation, to.rotation, s));
    if (Camera* c = m_world.get<Camera>(camera)) c->fov = start->fromFov + (to.fov - start->fromFov) * s;
}

void SequenceWorld::onBegin(Entity, const SequencePlayer&, Instance& instance, bool fromStart) {
    // From the start the line at 0 is applied by the first evaluation; resuming a save,
    // the line in force already was.
    instance.cameraCue = fromStart ? -1 : cameraCueAt(instance.sequence->data, instance.time);
}

void SequenceWorld::onEvaluate(Entity player, Instance& instance, float, float to) {
    const SequenceData& data = instance.sequence->data;
    if (data.cameras.empty()) return;
    const int cue = cameraCueAt(data, to);
    if (cue != instance.cameraCue) {
        instance.cameraCue = cue;
        applyCamera(player, instance, cue);
    }
    blendCamera(player, instance, to);
}

void SequenceWorld::onEnd(Entity player, Instance& instance) {
    if (instance.sequence->data.cameras.empty()) return;
    destroyBlendCamera(player);
    restoreCameras(player);
}

Entity SequenceWorld::viewCamera() const {
    for (const auto& [index, instance] : m_instances)
        if (instance->cameraCue >= 0 && instance->sequence &&
            !instance->sequence->data.cameras[size_t(instance->cameraCue)].alias.empty())
            return primaryCamera(m_world);
    for (const auto& [index, instance] : m_instances)
        if (findBlendCamera(instance->player).valid()) return primaryCamera(m_world);
    return kNullEntity;
}

float SequenceWorld::letterbox() const {
    float level = 0;
    for (const auto& [index, instance] : m_instances)
        if (instance->sequence) level = std::max(level, letterboxAt(instance->sequence->data, instance->time));
    return level;
}

}   // namespace shockwave
