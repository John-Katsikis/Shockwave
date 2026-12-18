// Replay playback (RP2, docs/Replays.md): NetworkRole::Replay. A session with no transport
// whose objects come from a .swreplay instead of a host. The records go through the same
// steps a client's messages do once decoded: objects bound by key or spawned from the
// manifest, states applied with their profile and pushed into interpolation, game events
// into the queue readGameEvent serves. Nothing is predicted and no slot is the local one.
#include <Multiplayer/NetworkWorld.h>

#include "NetworkWorldImpl.h"

#include <Core/Log.h>
#include <Engine/Hierarchy.h>
#include <Engine/Prefab.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace shockwave::net {

namespace {

// Little-endian reads of a record body; ok turns false past the end.
struct Body {
    std::span<const uint8_t> bytes;
    size_t at = 0;
    bool ok = true;
    bool need(size_t n) {
        ok = ok && at + n <= bytes.size();
        return ok;
    }
    uint64_t le(size_t n) {
        if (!need(n)) return 0;
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= uint64_t(bytes[at + i]) << (8 * i);
        at += n;
        return v;
    }
    uint16_t u16() { return uint16_t(le(2)); }
    uint32_t u32() { return uint32_t(le(4)); }
    uint64_t u64() { return le(8); }
};

const NetworkPrefab* findPrefab(const NetworkStart& start, uint16_t id) {
    for (const NetworkPrefab& p : start.prefabs)
        if (p.id == id) return &p;
    return nullptr;
}

}   // namespace

NetResult<void> NetworkWorld::Impl::beginReplay() {
    const ReplicationRegistry* registry = w.m_start.registry;
    if (!registry || !registry->frozen()) {
        replayError = "a replay plays only with the game's replication registry";
        return NetError{NetErrorCode::InvalidState, "a replay needs the game's replication registry"};
    }
    auto p = std::make_unique<Playback>();
    const Digest digest = registry->schemaDigest();
    const ReplayError opened = p->reader.open(w.m_start.replay, replayError, &digest);
    if (opened != ReplayError::None) {
        replayError = std::string(replayErrorName(opened)) + ": " + replayError;
        SW_LOG(LogNetwork, Warning, "The replay can't play: {}", replayError);
        return NetError{
            opened == ReplayError::SchemaMismatch ? NetErrorCode::InvalidArgument : NetErrorCode::Io,
            opened == ReplayError::SchemaMismatch ? "the replay was recorded with a different schema"
                                                  : "the replay file can't be read"};
    }
    if (p->reader.keyframes().empty()) {
        replayError = "the replay has no keyframe";
        return NetError{NetErrorCode::InvalidArgument, "the replay has no keyframe"};
    }
    // Ticks and interpolation run at the recording's rate.
    w.m_start.settings.tickRate = p->reader.header().tickRate;
    // The markers, for the replay bar, from one pass over the file.
    {
        ReplayReader scan;
        std::string ignored;
        if (scan.open(w.m_start.replay, ignored) == ReplayError::None) {
            ReplayRecord r;
            ReplayMarker m;
            while (scan.next(r))
                if (r.kind == ReplayRecordKind::Marker && parseReplayMarker(r.bytes, r.tick, m))
                    p->markers.push_back(m);
        }
    }
    playback = std::move(p);
    replayControl = std::make_unique<ReplayControl>(w);
    baselineBegun = baselineEnded = committed = activated = true;
    controlled = 0;
    w.m_localSlot = 0;   // nobody's: every object is a remote proxy
    // The first keyframe goes in on the first tick, as a client's baseline arrives after the
    // game's beginPlay: the game starts from the authored scene, as it would on a client.
    SW_LOG(
        LogNetwork, Info, "Playing replay {} ({:.1f} s, {} keyframes)", w.m_start.replay.string(),
        playback->reader.duration(), playback->reader.keyframes().size());
    return {};
}

void NetworkWorld::Impl::replayRemove(uint64_t id) {
    NetObject* o = object(id);
    if (!o) return;
    if (w.m_world && w.m_world->alive(o->entity)) destroyWithChildren(*w.m_world, o->entity);
    erase(id);
    ++stats.despawns;
}

void NetworkWorld::Impl::replayObjectState(const ReplayObject& r, bool interpolate, uint32_t tick) {
    const ReplicationRegistry* registry = w.m_start.registry;
    const ReplicationProfile* profile = registry->profile(r.profileId);
    if (!profile || !validState(*profile, r.state)) {
        ++playback->badRecords;
        return;
    }
    NetObject* o = object(r.id);
    if (o && (o->prefabId != r.prefabId || o->profile != profile || (r.prefabId == 0 && o->key != r.key))) {
        replayRemove(r.id);   // the same ID as something else: never in a good file
        o = nullptr;
    }
    World* world = w.m_world;
    if (!o) {
        Entity e = kNullEntity;
        std::string prefabPath;
        if (r.prefabId == 0) {
            auto it = localKeys.find(r.key);
            if (it != localKeys.end()) e = it->second;
        } else if (const NetworkPrefab* prefab = findPrefab(w.m_start, r.prefabId); prefab && world) {
            if (prefab->profile == profile->name) {
                const Transform at;
                e = w.m_start.spawnPrefab ? w.m_start.spawnPrefab(*world, *prefab, at)
                                          : spawnPrefab(*world, prefab->path, &at);
                prefabPath = prefab->path;
            }
        }
        if (!world || !world->alive(e)) {
            // An authored object a backward seek wants back after it was despawned, or a
            // prefab this build lacks: shown without it (docs/Replays.md#limits).
            ++playback->badRecords;
            return;
        }
        if (r.prefabId != 0) {
            NetworkObject* n = world->get<NetworkObject>(e);
            if (!n) n = &world->add<NetworkObject>(e);
            n->profile = profile->name;
            n->prefab = prefabPath;
        }
        NetObject fresh;
        fresh.id = r.id;
        fresh.prefabId = r.prefabId;
        fresh.key = r.key;
        fresh.profile = profile;
        fresh.entity = e;
        fresh.incarnation = r.incarnation;
        auto at = std::lower_bound(
            objects.begin(), objects.end(), r.id, [](const NetObject& a, uint64_t id) { return a.id < id; });
        const size_t index = size_t(at - objects.begin());
        objects.insert(at, std::move(fresh));
        for (size_t i = index; i < objects.size(); ++i) byId[objects[i].id] = uint32_t(i);
        o = &objects[index];
        highestId = std::max(highestId, r.id);
        ++stats.spawns;
    }
    const bool newIncarnation = o->incarnation != r.incarnation || !o->haveTick;
    o->incarnation = r.incarnation;
    o->owner = r.owner;
    std::memcpy(o->state.data(), r.state.data(), r.state.size());
    o->stateBytes = uint16_t(r.state.size());
    o->lastTick = tick;
    o->haveTick = true;
    writeIdentity(*o);
    applyState(*o);
    if (newIncarnation) newLife(*o);
    if (interpolate) pushInterpolation(*o, tick);
}

void NetworkWorld::Impl::replayKeyframe(std::span<const uint8_t> body, bool interpolate, uint32_t tick) {
    Body b{body};
    const uint16_t n = b.u16();
    std::vector<ReplayObject> all;
    all.reserve(n);
    size_t at = b.at;
    for (uint16_t i = 0; i < n && b.ok; ++i) {
        ReplayObject r;
        if (!parseReplayObject(body, at, r)) {
            ++playback->badRecords;
            return;
        }
        all.push_back(std::move(r));
    }
    std::unordered_set<uint64_t> present;
    for (const ReplayObject& r : all) present.insert(r.id);
    std::vector<uint64_t> gone;
    for (const NetObject& o : objects)
        if (!present.count(o.id)) gone.push_back(o.id);
    for (uint64_t id : gone) replayRemove(id);
    for (const ReplayObject& r : all) replayObjectState(r, interpolate, tick);
    // Authored objects the recording doesn't have were despawned before it began.
    if (World* world = w.m_world)
        for (const auto& [key, e] : localKeys)
            if (world->alive(e) && !world->has<NetworkIdentity>(e)) destroyWithChildren(*world, e);
}

bool NetworkWorld::Impl::applyReplayRecord(const ReplayRecord& r, bool suppressEvents, bool interpolate) {
    Body b{r.bytes};
    switch (r.kind) {
    case ReplayRecordKind::Keyframe: replayKeyframe(r.bytes, interpolate, r.tick); break;
    case ReplayRecordKind::Delta: {
        const uint16_t n = b.u16();
        for (uint16_t i = 0; i < n && b.ok; ++i) {
            const uint64_t id = b.u64();
            const uint32_t incarnation = b.u32();
            const uint16_t profileId = b.u16();
            const uint16_t bytes = b.u16();
            if (!b.need(bytes)) break;
            const std::span<const uint8_t> state = std::span<const uint8_t>(r.bytes).subspan(b.at, bytes);
            b.at += bytes;
            NetObject* o = object(id);
            if (!o || o->incarnation != incarnation || !o->profile || o->profile->id != profileId ||
                !validState(*o->profile, state)) {
                ++stats.staleRecords;
                continue;
            }
            std::memcpy(o->state.data(), state.data(), state.size());
            o->stateBytes = uint16_t(state.size());
            o->lastTick = r.tick;
            o->haveTick = true;
            applyState(*o);
            if (interpolate) pushInterpolation(*o, r.tick);
            ++stats.recordsApplied;
        }
        break;
    }
    case ReplayRecordKind::Spawn: {
        ReplayObject o;
        size_t at = 0;
        if (!parseReplayObject(r.bytes, at, o)) return false;
        replayObjectState(o, interpolate, r.tick);
        break;
    }
    case ReplayRecordKind::Despawn: replayRemove(b.u64()); break;
    case ReplayRecordKind::Ownership: {
        const uint64_t id = b.u64();
        const uint32_t incarnation = b.u32();
        const uint16_t owner = b.u16();
        if (NetObject* o = b.ok ? object(id) : nullptr) {
            o->incarnation = incarnation;
            o->owner = owner;
            writeIdentity(*o);
            ++stats.ownershipChanges;
        }
        break;
    }
    case ReplayRecordKind::GameEvent: {
        ReplayEvent e;
        if (!parseReplayEvent(r.bytes, e)) return false;
        if (suppressEvents) {   // skipped over by a seek: never delivered later either
            gameEventSeq = uint32_t(e.sequence);
            haveGameEventSeq = true;
            break;
        }
        GameEvent m;
        m.eventSeq = uint32_t(e.sequence);
        m.eventTick = r.tick;
        m.subject = e.subject;
        m.eventId = e.eventId;
        m.payload = e.payload;
        gameEventMessage(m);
        break;
    }
    case ReplayRecordKind::Marker: break;   // read once at the start (markers())
    }
    return b.ok;
}

void NetworkWorld::Impl::advanceReplay() {
    Playback& p = *playback;
    if (!p.started) {
        seekReplay(0);
        return;
    }
    const uint32_t rate = std::max<uint32_t>(1, settings().tickRate);
    if (!p.paused && !p.ended) p.clock += double(p.speed) / rate;
    const uint32_t target = p.reader.firstTick() + uint32_t(std::floor(p.clock * rate + 1e-6));
    while (!p.ended) {
        if (!p.havePending) {
            if (!p.reader.next(p.pending)) {
                p.ended = true;
                if (p.reader.error() == ReplayError::Truncated)
                    SW_LOG(LogNetwork, Warning, "The replay ends in a broken record: played up to there");
                break;
            }
            p.havePending = true;
        }
        if (newer(p.pending.tick, target)) break;
        if (!applyReplayRecord(p.pending, false, true)) ++p.badRecords;
        p.appliedTick = p.pending.tick;
        p.havePending = false;
    }
    if (p.ended) p.clock = std::min<double>(p.clock, p.reader.duration());
    now = p.clock;
    if (interpolation) interpolation->observeServerTick(p.appliedTick, now);
}

void NetworkWorld::Impl::seekReplay(double seconds) {
    Playback& p = *playback;
    p.started = true;
    const uint32_t rate = std::max<uint32_t>(1, settings().tickRate);
    const uint32_t first = p.reader.firstTick(), last = p.reader.lastTick();
    const uint32_t target = std::clamp<uint32_t>(
        first + uint32_t(std::llround(std::max(0.0, seconds) * rate)), first, std::max(first, last));
    p.reader.seek(target);
    p.havePending = false;
    p.ended = false;
    // Interpolation starts again from the target; events skipped over stay unheard.
    for (NetObject& o : objects) o.slot = NetObject::kNoSlot;
    startInterpolation();
    haveGameEventSeq = false;
    p.appliedTick = target;
    while (true) {
        if (!p.reader.next(p.pending)) {
            p.ended = true;
            break;
        }
        if (newer(p.pending.tick, target)) {
            p.havePending = true;
            break;
        }
        if (!applyReplayRecord(p.pending, true, false)) ++p.badRecords;
    }
    p.clock = double(target - first) / rate;
    now = p.clock;
    for (NetObject& o : objects) pushInterpolation(o, target);
    if (interpolation) interpolation->observeServerTick(target, now);
    ++p.cuts;
}

// ---- ReplayControl ------------------------------------------------------------------------

ReplayControl* NetworkWorld::replay() { return m_impl->replayControl.get(); }
const ReplayControl* NetworkWorld::replay() const { return m_impl->replayControl.get(); }

const ReplayHeader& ReplayControl::header() const { return m_world.m_impl->playback->reader.header(); }
float ReplayControl::duration() const { return m_world.m_impl->playback->reader.duration(); }
float ReplayControl::time() const { return float(m_world.m_impl->playback->clock); }
bool ReplayControl::finished() const {
    const auto& p = *m_world.m_impl->playback;
    return p.ended && !p.havePending;
}
void ReplayControl::setPaused(bool paused) { m_world.m_impl->playback->paused = paused; }
bool ReplayControl::paused() const { return m_world.m_impl->playback->paused; }
void ReplayControl::setSpeed(float speed) {
    m_world.m_impl->playback->speed = std::isfinite(speed) ? std::clamp(speed, 0.25f, 4.0f) : 1.0f;
}
float ReplayControl::speed() const { return m_world.m_impl->playback->speed; }
void ReplayControl::seek(float seconds) {
    if (std::isfinite(seconds)) m_world.m_impl->seekReplay(seconds);
}
std::span<const ReplayMarker> ReplayControl::markers() const { return m_world.m_impl->playback->markers; }
float ReplayControl::markerTime(const ReplayMarker& marker) const {
    const auto& reader = m_world.m_impl->playback->reader;
    return float(marker.tick - reader.firstTick()) / float(std::max<uint32_t>(1, reader.header().tickRate));
}
void ReplayControl::follow(uint64_t networkId) {
    auto& p = *m_world.m_impl->playback;
    if (p.follow != networkId) ++p.cuts;
    p.follow = networkId;
}
uint64_t ReplayControl::followed() const { return m_world.m_impl->playback->follow; }
uint32_t ReplayControl::cuts() const { return m_world.m_impl->playback->cuts; }

}   // namespace shockwave::net
