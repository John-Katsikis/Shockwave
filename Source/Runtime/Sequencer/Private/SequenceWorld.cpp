// SequenceWorld: plays .swsequence files on the fixed tick. See SequenceWorld.h and
// docs/Sequences.md.
#include <Sequencer/SequenceWorld.h>

#include "SequenceRuntime.h"

#include <Assets/Assets.h>
#include <Core/Log.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace shockwave {

namespace {

bool numericType(FieldType type) {
    return type == FieldType::Float || type == FieldType::Vec2 || type == FieldType::Vec3 || type == FieldType::Color ||
           type == FieldType::Rotation;
}

// Strings and asset names: written on the tick a key is passed, so game code can still
// change them afterwards.
bool writtenOnPass(FieldType type) {
    return type == FieldType::String || type == FieldType::AudioClip || type == FieldType::UIDocument ||
           type == FieldType::Mesh || type == FieldType::Texture || type == FieldType::Model ||
           type == FieldType::Material;
}

int componentsOf(FieldType type) {
    switch (type) {
    case FieldType::Float: return 1;
    case FieldType::Vec2: return 2;
    case FieldType::Vec3: return 3;
    case FieldType::Color: return 4;
    default: return 0;
    }
}

}   // namespace

std::shared_ptr<const SequenceWorld::Compiled>
compileSequence(SequenceData data, const Assets* assets, std::vector<std::string>& warnings) {
    auto compiled = std::make_shared<SequenceWorld::Compiled>();
    static const Assets none;
    for (const SequenceTrack& t : data.tracks) {
        const ComponentInfo* info = trackComponent(t);
        const Field* f = trackField(t);
        const std::string what = t.alias + " " + t.component + "." + t.field;
        if (!info || !f || !keyableField(*f)) {
            warnings.push_back("track " + what + " names nothing that can be keyed; skipped");
            continue;
        }
        SequenceWorld::Compiled::Track track;
        track.component = t.component;
        track.field = *f;
        track.binding = -1;
        for (size_t i = 0; i < data.bindings.size(); ++i)
            if (data.bindings[i].alias == t.alias) track.binding = int(i);
        bool ok = true;
        for (const SequenceKey& k : t.keys) {
            SequenceWorld::Compiled::Key key;
            key.time = k.time;
            key.interp = resolvedInterp(k.interp, *f);
            // Every value is parsed once, here, into a component of its own in the scratch world.
            key.scratch = compiled->scratch.create();
            info->add(compiled->scratch, key.scratch);
            char* component = static_cast<char*>(info->get(compiled->scratch, key.scratch));
            std::vector<std::string> ignored;
            if (!parseFieldValue(*f, k.value, component + f->offset, assets ? *assets : none, ignored)) {
                warnings.push_back("track " + what + ": \"" + k.value + "\" isn't a value for it; skipped");
                ok = false;
                break;
            }
            const char* value = component + f->offset;
            if (f->type == FieldType::Rotation)
                key.rotation = *reinterpret_cast<const glm::quat*>(value);
            else if (const int n = componentsOf(f->type))
                for (int c = 0; c < n; ++c) key.numbers[c] = reinterpret_cast<const float*>(value)[c];
            track.keys.push_back(key);
        }
        if (ok) compiled->tracks.push_back(std::move(track));
    }
    compiled->events = data.events;
    std::stable_sort(
        compiled->events.begin(), compiled->events.end(),
        [](const SequenceEvent& a, const SequenceEvent& b) { return a.time < b.time; });
    compiled->data = std::move(data);
    return compiled;
}

void writeTrack(
    World& world, Entity target, const ComponentInfo& info, const SequenceWorld::Compiled& compiled,
    const SequenceWorld::Compiled::Track& track, float from, float to) {
    const auto& keys = track.keys;
    if (keys.empty() || to < keys.front().time) return;   // before the first key: untouched
    char* component = static_cast<char*>(info.get(world, target));
    if (!component) return;
    void* field = component + track.field.offset;
    const ComponentInfo& scratchInfo = info;
    auto copyKey = [&](const SequenceWorld::Compiled::Key& key) {
        const char* source = static_cast<const char*>(scratchInfo.getConst(compiled.scratch, key.scratch));
        copyFieldValue(track.field, field, source + track.field.offset);
    };
    // The key at or before `to`, and the next one.
    size_t b = 0;
    while (b < keys.size() && keys[b].time <= to) ++b;
    const auto& a = keys[b - 1];
    if (writtenOnPass(track.field.type)) {
        if (a.time > from) copyKey(a);   // only on the tick its key is passed
        return;
    }
    if (b == keys.size() || keys[b].interp == SequenceInterp::Step || !numericType(track.field.type)) {
        copyKey(a);
        return;
    }
    const auto& next = keys[b];
    float u = (to - a.time) / (next.time - a.time);
    if (next.interp == SequenceInterp::Smooth) u = u * u * (3 - 2 * u);
    if (track.field.type == FieldType::Rotation) {
        *static_cast<glm::quat*>(field) = glm::slerp(a.rotation, next.rotation, u);
        return;
    }
    float* out = static_cast<float*>(field);
    for (int c = 0; c < componentsOf(track.field.type); ++c)
        out[c] = a.numbers[c] + (next.numbers[c] - a.numbers[c]) * u;
}

SequenceWorld::SequenceWorld(World& world, const Assets* assets) : m_world(world), m_assets(assets) {}
SequenceWorld::~SequenceWorld() = default;

void SequenceWorld::warn(std::string message) {
    SW_LOG(LogGame, Warning, "Sequence: {}", message);
    m_warnings.push_back(std::move(message));
    if (m_warnings.size() > 64) m_warnings.erase(m_warnings.begin());
}

std::shared_ptr<const SequenceWorld::Compiled> SequenceWorld::load(const std::string& path) {
    if (auto it = m_files.find(path); it != m_files.end()) return it->second;
    std::shared_ptr<const Compiled> compiled;
    if (!m_assets) {
        warn(path + ": no content folder to read it from");
    } else {
        SequenceData data;
        Diagnostic error;
        if (!readSequence(m_assets->contentRoot() / path, path, data, error)) {
            warn(error.text());
        } else {
            std::vector<std::string> problems;
            compiled = compileSequence(std::move(data), m_assets, problems);
            for (std::string& p : problems) warn(path + ": " + p);
        }
    }
    m_files[path] = compiled;
    return compiled;
}

void SequenceWorld::reloadFiles() { m_files.clear(); }

SequenceWorld::Instance* SequenceWorld::instanceFor(Entity player, bool create) {
    auto it = m_instances.find(player.index);
    if (it != m_instances.end() && it->second->player != player) {   // the slot went to another entity
        m_instances.erase(it);
        it = m_instances.end();
    }
    if (it != m_instances.end()) return it->second.get();
    if (!create) return nullptr;
    auto instance = std::make_unique<Instance>();
    instance->player = player;
    return m_instances.emplace(player.index, std::move(instance)).first->second.get();
}

// Binds the sequence's aliases and readies an instance at `tick`: 0 starts it, more picks
// up a sequence a save left playing (its spawned entities are found, not made again).
bool SequenceWorld::begin(Entity player, SequencePlayer& component, int tick) {
    const auto compiled = load(component.sequence);
    if (!compiled) {
        component.playing = false;
        return false;
    }
    Instance& instance = *instanceFor(player, true);
    instance = Instance{};
    instance.player = player;
    instance.sequence = compiled;
    const SequenceData& data = compiled->data;
    instance.bound.assign(data.bindings.size(), kNullEntity);
    std::vector<Entity> named;
    for (size_t i = 0; i < data.bindings.size(); ++i) {
        const SequenceBinding& b = data.bindings[i];
        if (b.kind == SequenceBinding::Kind::Entity) {
            m_world.forEachEntity([&](Entity e) {
                const Name* n = m_world.get<Name>(e);
                if (!instance.bound[i].valid() && n && n->value == b.target) instance.bound[i] = e;
            });
            if (!instance.bound[i].valid())
                warn(component.sequence + ": no entity is named \"" + b.target + "\"; its tracks are skipped");
            continue;
        }
        if (tick > 0)
            m_world.each<const SequenceSpawned>([&](Entity e, const SequenceSpawned& s) {
                if (s.player == player && s.alias == b.alias) instance.bound[i] = e;
            });
        if (!instance.bound[i].valid()) {
            Transform at;
            at.position = b.at;
            const Entity spawned = spawnPrefab(m_world, b.target, b.hasAt ? &at : nullptr);
            if (!spawned.valid()) {
                warn(component.sequence + ": the prefab " + b.target + " can't be spawned; its tracks are skipped");
                continue;
            }
            m_world.add<SequenceSpawned>(spawned, {player, b.alias});
            instance.bound[i] = spawned;
        }
        instance.spawned.push_back(instance.bound[i]);
    }
    instance.infos.clear();
    for (const Compiled::Track& track : compiled->tracks) {
        const ComponentInfo* info = findComponent(track.component);
        instance.infos.push_back(info);
        const Entity target = track.binding >= 0 ? instance.bound[size_t(track.binding)] : kNullEntity;
        if (info && target.valid() && !info->has(m_world, target))
            warn(
                component.sequence + ": the entity bound to a " + track.component + "." + track.field.name +
                " track has no " + track.component + "; skipped");
    }
    component.playing = true;
    component.tick = tick;
    instance.time = float(std::min(double(tick) * m_dt, double(data.duration)));
    instance.nextEvent = 0;
    while (instance.nextEvent < compiled->events.size() && compiled->events[instance.nextEvent].time <= instance.time &&
           tick > 0)
        ++instance.nextEvent;
    onBegin(player, component, instance, tick == 0);
    if (tick == 0) evaluate(instance, -1.0f, 0.0f, true, player);
    return true;
}

void SequenceWorld::evaluate(Instance& instance, float from, float to, bool fireEvents, Entity player) {
    const Compiled& compiled = *instance.sequence;
    for (size_t i = 0; i < compiled.tracks.size(); ++i) {
        const Compiled::Track& track = compiled.tracks[i];
        const ComponentInfo* info = instance.infos[i];
        if (!info || track.binding < 0) continue;
        const Entity target = instance.bound[size_t(track.binding)];
        if (!target.valid() || !m_world.alive(target)) continue;
        writeTrack(m_world, target, *info, compiled, track, from, to);
    }
    while (instance.nextEvent < compiled.events.size() && compiled.events[instance.nextEvent].time <= to) {
        if (fireEvents) m_fired.push_back({player, compiled.events[instance.nextEvent].name});
        ++instance.nextEvent;
    }
    onEvaluate(player, instance, from, to);
    instance.time = to;
}

void SequenceWorld::advance(Entity player, SequencePlayer& component, Instance& instance, int tick, bool fireEvents) {
    const float duration = instance.sequence->data.duration;
    const float from = instance.time;
    const float to = float(std::min(double(tick) * m_dt, double(duration)));
    component.tick = tick;
    evaluate(instance, from, to, fireEvents, player);
    if (to >= duration) {
        if (component.loop) {
            component.tick = 0;
            instance.nextEvent = 0;
            instance.time = 0;
            evaluate(instance, -1.0f, 0.0f, fireEvents, player);
        } else {
            finish(player, component, instance);
        }
    }
}

void SequenceWorld::finish(Entity player, SequencePlayer& component, Instance& instance) {
    component.playing = false;
    onEnd(player, instance);
    for (const Entity e : instance.spawned)
        if (m_world.alive(e)) destroyWithChildren(m_world, e);
    m_instances.erase(player.index);
}

void SequenceWorld::fixedTick(double dt) {
    if (dt > 0 && std::isfinite(dt)) m_dt = dt;
    m_fired.clear();
    std::vector<Entity> players;
    m_world.each<const SequencePlayer>([&](Entity e, const SequencePlayer&) { players.push_back(e); });
    if (players.empty()) {
        if (!m_instances.empty()) m_instances.clear();
        return;
    }
    for (const Entity e : players) {
        SequencePlayer* component = m_world.get<SequencePlayer>(e);
        if (!component) continue;
        Instance* instance = instanceFor(e, false);
        if (!component->playing) {
            if (instance) finish(e, *component, *instance);   // turned off by a write or a load
            if (component->playOnStart && component->tick == 0 && !m_started.contains(e.index)) {
                m_started.insert(e.index);
                begin(e, *component, 0);
            }
            continue;
        }
        if (!instance) {   // playing as saved (or authored): pick it up where it was
            if (!begin(e, *component, component->tick)) continue;
            instance = instanceFor(e, false);
        }
        advance(e, *component, *instance, component->tick + 1, true);
    }
}

bool SequenceWorld::play(Entity player) {
    SequencePlayer* component = m_world.get<SequencePlayer>(player);
    if (!component) return false;
    if (Instance* instance = instanceFor(player, false)) finish(player, *component, *instance);
    m_started.insert(player.index);
    return begin(player, *component, 0);
}

bool SequenceWorld::stop(Entity player) {
    SequencePlayer* component = m_world.get<SequencePlayer>(player);
    Instance* instance = component ? instanceFor(player, false) : nullptr;
    if (!component || !component->playing) return false;
    if (instance) {
        stopSounds(*instance);
        finish(player, *component, *instance);
    } else
        component->playing = false;
    return true;
}

bool SequenceWorld::skip(Entity player) {
    SequencePlayer* component = m_world.get<SequencePlayer>(player);
    if (!component || !component->playing) return false;
    Instance* instance = instanceFor(player, false);
    if (!instance) {
        if (!begin(player, *component, component->tick)) return false;
        instance = instanceFor(player, false);
    }
    // The remaining ticks, one by one, exactly as playing them would: then the world is
    // what it would have been. Camera cuts don't reset rendering on the way (one reset
    // at the end does), sound is held back and the loop isn't taken.
    const bool loop = component->loop;
    const bool cameras = !instance->sequence->data.cameras.empty();
    component->loop = false;
    instance->skipping = true;
    stopSounds(*instance);
    while (component->playing) {
        advance(player, *component, *instance, component->tick + 1, true);
        if (component->playing) instance = instanceFor(player, false);
        if (!instance) break;
    }
    component->loop = loop;
    if (m_present.cutCamera && cameras) m_present.cutCamera();   // the view after the jump starts afresh
    return true;
}

bool SequenceWorld::playing(Entity player) const {
    const SequencePlayer* component = m_world.get<SequencePlayer>(player);
    return component && component->playing;
}

float SequenceWorld::time(Entity player) const {
    const SequencePlayer* component = m_world.get<SequencePlayer>(player);
    if (!component) return 0;
    const float t = float(double(component->tick) * m_dt);
    const float d = duration(player);
    return d > 0 ? std::min(t, d) : t;
}

float SequenceWorld::duration(Entity player) const {
    if (auto it = m_instances.find(player.index); it != m_instances.end() && it->second->player == player)
        return it->second->sequence->data.duration;
    const SequencePlayer* component = m_world.get<SequencePlayer>(player);
    if (!component) return 0;
    const auto compiled = const_cast<SequenceWorld*>(this)->load(component->sequence);
    return compiled ? compiled->data.duration : 0;
}

void SequenceWorld::afterLoad() {
    m_instances.clear();   // their entities went with the old world
    m_started.clear();
    m_fired.clear();
}

}   // namespace shockwave
