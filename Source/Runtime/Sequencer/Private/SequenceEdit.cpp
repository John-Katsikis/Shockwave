// The Sequencer panel's pure half: key edits, snapping, the ruler's mapping and scrub
// preview. See SequenceEdit.h.
#include <Sequencer/SequenceEdit.h>

#include "SequenceRuntime.h"

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Prefab.h>
#include <Engine/Systems.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

float snapTime(float t, float step) {
    if (step <= 0) return t;
    return std::round(t / step) * step;
}

float timeToPixel(const SequenceView& view, float time) {
    return view.left + (time - view.start) * view.pixelsPerSecond;
}

float pixelToTime(const SequenceView& view, float x) {
    if (view.pixelsPerSecond <= 0) return view.start;
    return view.start + (x - view.left) / view.pixelsPerSecond;
}

float rulerStep(float pixelsPerSecond, float minPixels) {
    if (pixelsPerSecond <= 0) return 1;
    const float wanted = minPixels / pixelsPerSecond;   // seconds
    float power = std::pow(10.0f, std::floor(std::log10(wanted)));
    for (int guard = 0; guard < 40; ++guard) {
        for (const float m : {1.0f, 2.0f, 5.0f})
            if (m * power >= wanted * 0.9999f) return m * power;
        power *= 10;
    }
    return wanted;
}

size_t insertKey(SequenceTrack& track, SequenceKey key) {
    auto& keys = track.keys;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (std::abs(keys[i].time - key.time) < kSequenceSameTime) {
            key.time = keys[i].time;
            keys[i] = std::move(key);
            return i;
        }
        if (keys[i].time > key.time) {
            keys.insert(keys.begin() + std::ptrdiff_t(i), std::move(key));
            return i;
        }
    }
    keys.push_back(std::move(key));
    return keys.size() - 1;
}

bool moveKey(SequenceTrack& track, size_t index, float time, float duration, size_t* newIndex) {
    auto& keys = track.keys;
    if (index >= keys.size()) return false;
    time = std::clamp(time, 0.0f, std::max(duration, 0.0f));
    for (size_t i = 0; i < keys.size(); ++i)
        if (i != index && std::abs(keys[i].time - time) < kSequenceSameTime) return false;
    SequenceKey key = std::move(keys[index]);
    keys.erase(keys.begin() + std::ptrdiff_t(index));
    key.time = time;
    const size_t at = insertKey(track, std::move(key));
    if (newIndex) *newIndex = at;
    return true;
}

bool deleteKey(SequenceTrack& track, size_t index) {
    if (index >= track.keys.size()) return false;
    track.keys.erase(track.keys.begin() + std::ptrdiff_t(index));
    return true;
}

SequencePreview previewSequence(World& world, const SequenceData& data, float time, const Assets* assets) {
    SequencePreview result;
    // Compiling parses every key's value once, as playing does; a track that can't be
    // compiled is reported and left out.
    const auto compiled = compileSequence(data, assets, result.warnings);
    std::vector<Entity> bound(data.bindings.size(), kNullEntity);
    for (size_t i = 0; i < data.bindings.size(); ++i) {
        const SequenceBinding& b = data.bindings[i];
        if (b.kind == SequenceBinding::Kind::Entity) {
            world.forEachEntity([&](Entity e) {
                const Name* n = world.get<Name>(e);
                if (!bound[i].valid() && n && n->value == b.target) bound[i] = e;
            });
            if (!bound[i].valid()) result.warnings.push_back("no entity is named \"" + b.target + "\"");
            continue;
        }
        Transform at;
        at.position = b.at;
        bound[i] = spawnPrefab(world, b.target, b.hasAt ? &at : nullptr);
        if (!bound[i].valid()) result.warnings.push_back("the prefab " + b.target + " can't be spawned");
    }
    for (const auto& track : compiled->tracks) {
        const ComponentInfo* info = findComponent(track.component);
        if (!info || track.binding < 0) continue;
        const Entity target = bound[size_t(track.binding)];
        if (!target.valid() || !info->has(world, target)) continue;
        // From before the start, so string and asset keys at or before `time` are written.
        writeTrack(world, target, *info, *compiled, track, -1.0f, time);
        ++result.tracks;
    }
    result.letterbox = letterboxAt(data, time);

    const int cue = cameraCueAt(data, time);
    if (cue < 0) return result;
    auto cameraOf = [&](const std::string& alias) {
        for (size_t i = 0; i < data.bindings.size(); ++i)
            if (data.bindings[i].alias == alias && bound[i].valid() && world.has<Camera>(bound[i])) return bound[i];
        return kNullEntity;
    };
    const SequenceCamera& line = data.cameras[size_t(cue)];
    const Entity target = cameraOf(line.alias);
    if (!target.valid()) return result;   // "none", or not a camera: the scene's own view
    // A blend in progress: the target camera is moved from the previous line's view (or
    // the scene's camera) towards its own. Only a camera without a parent is moved.
    if (line.blend > 0 && time < line.time + line.blend && !parentOf(world, target).valid()) {
        Entity from = cue > 0 ? cameraOf(data.cameras[size_t(cue) - 1].alias) : kNullEntity;
        if (!from.valid()) from = primaryCamera(world);
        if (from.valid() && from != target) {
            const SequencePose a = sequencePoseOf(world, from);
            const SequencePose b = sequencePoseOf(world, target);
            float u = std::clamp((time - line.time) / line.blend, 0.0f, 1.0f);
            u = u * u * (3 - 2 * u);
            if (Transform* t = world.get<Transform>(target)) {
                t->position = glm::mix(a.position, b.position, u);
                t->rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, u));
            }
            world.get<Camera>(target)->fov = a.fov + (b.fov - a.fov) * u;
        }
    }
    world.each<Camera>([&](Entity e, Camera& c) { c.primary = e == target; });
    result.camera = target;
    return result;
}

}   // namespace shockwave
