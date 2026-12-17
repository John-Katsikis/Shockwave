// What a sequence does besides writing fields and firing events: camera cuts and blends,
// the letterbox, sound and subtitles, the input lock and hold-to-skip. See SequenceWorld.h.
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

}   // namespace

// A camera's view in world space, without scale.
SequencePose sequencePoseOf(const World& world, Entity camera) {
    SequencePose pose;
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
        if (m_present.cutCamera && !instance.skipping) m_present.cutCamera();
        return;
    }
    // A blend: from the view as it is now, on a camera of the sequence's own.
    const Entity viewing = primaryCamera(m_world);
    SequencePose from = viewing.valid() ? sequencePoseOf(m_world, viewing)
                                        : (target.valid() ? sequencePoseOf(m_world, target) : SequencePose{});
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
    SequencePose to;
    if (target.valid() && m_world.alive(target)) {
        to = sequencePoseOf(m_world, target);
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
        to = sequencePoseOf(m_world, game);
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

void SequenceWorld::onEvaluate(Entity player, Instance& instance, float from, float to) {
    const SequenceData& data = instance.sequence->data;
    // Sound starts on the tick its time is reached; not while skipping. After a load,
    // sound that started before it isn't started again.
    if (!instance.skipping && m_present.playSound)
        for (const SequenceAudio& line : data.audio) {
            if (line.time <= from || line.time > to) continue;
            Entity on = kNullEntity;
            for (size_t i = 0; i < data.bindings.size(); ++i)
                if (data.bindings[i].alias == line.on) on = instance.bound[i];
            if (const uint64_t voice = m_present.playSound(line, on)) instance.voices.push_back(voice);
        }
    if (data.cameras.empty()) return;
    const int cue = cameraCueAt(data, to);
    if (cue != instance.cameraCue) {
        instance.cameraCue = cue;
        applyCamera(player, instance, cue);
    }
    blendCamera(player, instance, to);
}

void SequenceWorld::stopSounds(Instance& instance) {
    if (m_present.stopSound)
        for (const uint64_t voice : instance.voices) m_present.stopSound(voice);
    instance.voices.clear();
}

std::string SequenceWorld::subtitle() const {
    if (m_present.subtitles && !m_present.subtitles()) return {};
    // The line that started last among those showing, in any playing sequence.
    const std::string* key = nullptr;
    float started = -1;
    for (const auto& [index, instance] : m_instances) {
        if (!instance->sequence) continue;
        const SequenceData& data = instance->sequence->data;
        const float t = instance->time;
        auto consider = [&](float time, float duration, const std::string& k) {
            if (k.empty() || t < time || t >= time + duration || time < started) return;
            started = time;
            key = &k;
        };
        for (const SequenceAudio& a : data.audio) consider(a.time, a.subtitleFor, a.subtitle);
        for (const SequenceSubtitle& s : data.subtitles) consider(s.time, s.duration, s.key);
    }
    if (!key) return {};
    return m_present.text ? m_present.text(*key) : *key;
}

bool SequenceWorld::inputLocked() const {
    for (const auto& [index, instance] : m_instances) {
        const SequencePlayer* p = m_world.get<SequencePlayer>(instance->player);
        if (p && p->playing && p->lockInput) return true;
    }
    return false;
}

bool SequenceWorld::skippablePlaying() const {
    for (const auto& [index, instance] : m_instances) {
        const SequencePlayer* p = m_world.get<SequencePlayer>(instance->player);
        if (p && p->playing && p->skippable) return true;
    }
    return false;
}

bool SequenceWorld::holdSkip(bool held, double dt) {
    if (!held || !skippablePlaying()) {
        m_skipHeld = 0;
        return false;
    }
    m_skipHeld += dt;
    if (m_skipHeld + 1e-9 < kSequenceSkipHold) return false;
    m_skipHeld = 0;
    std::vector<Entity> players;
    for (const auto& [index, instance] : m_instances) {
        const SequencePlayer* p = m_world.get<SequencePlayer>(instance->player);
        if (p && p->playing && p->skippable) players.push_back(instance->player);
    }
    std::sort(players.begin(), players.end(), [](Entity a, Entity b) { return a.index < b.index; });
    for (const Entity e : players) skip(e);
    return true;
}

float SequenceWorld::skipProgress() const { return float(std::min(1.0, m_skipHeld / kSequenceSkipHold)); }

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
