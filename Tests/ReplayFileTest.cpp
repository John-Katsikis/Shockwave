// Match recording (RP1, docs/Replays.md) without a GPU or Steam: the .swreplay writer and
// reader on synthetic objects (round trip, seek, files cut short, wrong files), then a
// real host over a LoopbackHub whose recording holds, tick by tick, the very bytes the
// host's objects encode to, its spawns, despawns, events and markers, and a recording that
// doesn't change what the host sends.
#include <Engine/Components.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>
#include <Multiplayer/Replication.h>
#include <Network/Loopback.h>
#include <Network/LoopbackServices.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

using namespace shockwave;
using namespace shockwave::net;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

fs::path tempFolder() {
    const fs::path folder =
        fs::temp_directory_path() /
        ("shockwave-replay-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    return folder;
}

std::vector<uint8_t> readFile(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeFile(const fs::path& file, const std::vector<uint8_t>& bytes, size_t length) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(length));
}

// ---- Synthetic objects ------------------------------------------------------------------

using Snapshot = std::map<uint64_t, ReplayObject>;

ReplayHeader testHeader() {
    ReplayHeader h;
    h.tickRate = 60;
    h.maxPlayers = 8;
    h.schemaDigest.fill(0x5A);
    h.project = "ReplayTest";
    h.level = "Scenes/test.swscene";
    h.buildVersion = "test";
    h.startUnixSeconds = 1700000000;
    h.keyframeInterval = 120;
    return h;
}

// 600 ticks of 16 objects where 3 change each tick; every tick's full state.
std::map<uint32_t, Snapshot> writeSynthetic(const fs::path& file) {
    std::vector<ReplayObject> objects(16);
    for (size_t i = 0; i < objects.size(); ++i) {
        objects[i].id = i + 1;
        objects[i].incarnation = 1;
        objects[i].owner = uint16_t(i % 4);
        objects[i].prefabId = i < 8 ? 0 : 2;
        objects[i].key = i < 8 ? "authored_" + std::to_string(i) : "";
        objects[i].profileId = 1;
        objects[i].state.assign(53, uint8_t(i));
    }
    std::map<uint32_t, Snapshot> expected;
    ReplayWriter writer;
    std::string error;
    check(writer.open(file, testHeader(), error), "the writer opens: " + error);
    std::mt19937 random(7);
    for (uint32_t tick = 1000; tick < 1600; ++tick) {
        for (int c = 0; c < 3; ++c) {
            ReplayObject& o = objects[random() % objects.size()];
            o.state[random() % o.state.size()] = uint8_t(random());
        }
        writer.tick(tick, objects);
        if (tick == 1300) writer.marker({1300, ReplayMarkerType::Kill, 3, 4});
        Snapshot& s = expected[tick];
        for (const ReplayObject& o : objects) s[o.id] = o;
    }
    writer.close();
    check(writer.stopped() == ReplayError::None, "the writer didn't stop by itself");
    check(writer.keyframes() == 5, "a keyframe every 120 ticks (600 ticks: 5)");
    return expected;
}

// Reads records and checks the state at the end of each tick.
struct TickChecker {
    const std::map<uint32_t, Snapshot>& expected;
    ReplayState state;
    bool haveTick = false;
    uint32_t ticks = 0, mismatches = 0;
    void finishTick() {
        if (!haveTick) return;
        ++ticks;
        const auto it = expected.find(state.tick);
        if (it == expected.end() || it->second != state.objects) ++mismatches;
    }
    void apply(const ReplayRecord& r) {
        if (haveTick && r.tick != state.tick) finishTick();
        haveTick = true;
        if (!state.apply(r)) ++mismatches;
    }
};

void roundTrip(const fs::path& folder) {
    const fs::path file = folder / "synthetic.swreplay";
    const auto expected = writeSynthetic(file);
    ReplayReader reader;
    std::string error;
    check(reader.open(file, error) == ReplayError::None, "the reader opens: " + error);
    check(reader.hasFooter(), "a closed file has its index");
    check(reader.header().project == "ReplayTest" && reader.header().level == "Scenes/test.swscene", "header strings");
    check(reader.header().schemaDigest == testHeader().schemaDigest, "header digest");
    check(reader.firstTick() == 1000 && reader.lastTick() == 1600 - 1, "first and last ticks");
    check(reader.keyframes().size() == 5, "five keyframes in the index");
    TickChecker all{expected, {}};
    ReplayRecord r;
    std::vector<ReplayRecord> records;
    while (reader.next(r)) {
        all.apply(r);
        records.push_back(r);
    }
    all.finishTick();
    check(reader.error() == ReplayError::None, "the whole file reads");
    check(
        all.ticks == 600 && all.mismatches == 0, "every tick's full state equals what was written (" +
                                                     std::to_string(all.ticks) + " ticks, " +
                                                     std::to_string(all.mismatches) + " wrong)");
    check(all.state.markers.size() == 1 && all.state.markers[0].tick == 1300, "the marker comes back");
    // Only changes are stored: deltas are far smaller than keyframes.
    size_t keyBytes = 0, deltaBytes = 0, keys = 0, deltas = 0;
    for (const ReplayRecord& rec : records) {
        if (rec.kind == ReplayRecordKind::Keyframe) keyBytes += rec.bytes.size(), ++keys;
        if (rec.kind == ReplayRecordKind::Delta) deltaBytes += rec.bytes.size(), ++deltas;
    }
    check(keys == 5 && deltas == 595, "a keyframe or a delta per tick");
    check(deltas && keys && deltaBytes / deltas * 4 < keyBytes / keys, "a delta is much smaller than a keyframe");

    // Seek, then read forward: the same as reading from the start.
    for (const uint32_t target : {1000u, 1119u, 1120u, 1345u, 1599u}) {
        check(reader.seek(target), "seek works");
        ReplayState state;
        while (reader.next(r) && r.tick <= target) state.apply(r);
        check(
            state.objects == expected.at(target),
            "seek to " + std::to_string(target) + " gives the state a read from the start gives");
    }

    // Cut short at ten places: every complete record before the cut, then Truncated.
    const std::vector<uint8_t> bytes = readFile(file);
    const uint64_t recordsStart = records.front().offset;
    const uint64_t recordsEnd = records.back().offset + 9 + records.back().bytes.size();
    std::mt19937_64 random(11);
    for (int i = 0; i < 10; ++i) {
        const uint64_t cut = recordsStart + random() % (recordsEnd - recordsStart);
        const fs::path cutFile = folder / ("cut" + std::to_string(i) + ".swreplay");
        writeFile(cutFile, bytes, size_t(cut));
        ReplayReader cutReader;
        std::string cutError;
        if (cutReader.open(cutFile, cutError) != ReplayError::None) {
            check(false, "a cut file still opens: " + cutError);
            continue;
        }
        size_t complete = 0;
        bool onBoundary = false;
        for (const ReplayRecord& rec : records) {
            const uint64_t end = rec.offset + 9 + rec.bytes.size();
            complete += end <= cut;
            onBoundary |= end == cut;
        }
        size_t read = 0;
        bool same = true;
        while (cutReader.next(r)) {
            same = same && read < records.size() && r.offset == records[read].offset && r.bytes == records[read].bytes;
            ++read;
        }
        check(!cutReader.hasFooter(), "a cut file has no index");
        check(read == complete && same, "a cut file gives every complete record before the cut");
        check(
            cutReader.error() == (onBoundary ? ReplayError::None : ReplayError::Truncated),
            "then Truncated (cut at " + std::to_string(cut) + ")");
        check(cutReader.seek(1100) == (cutReader.keyframes().size() > 0), "a cut file seeks by scanned keyframes");
    }

    // Wrong files, each with its own error.
    std::vector<uint8_t> wrong = bytes;
    wrong[0] = 'X';
    writeFile(folder / "magic.swreplay", wrong, wrong.size());
    ReplayReader bad;
    check(bad.open(folder / "magic.swreplay", error) == ReplayError::NotAReplay, "wrong magic: NotAReplay");
    wrong = bytes;
    wrong[4] = uint8_t(kReplayVersion + 1);
    writeFile(folder / "newer.swreplay", wrong, wrong.size());
    check(bad.open(folder / "newer.swreplay", error) == ReplayError::NewerVersion, "a newer version: NewerVersion");
    Digest other{};
    other.fill(0x11);
    check(bad.open(file, error, &other) == ReplayError::SchemaMismatch, "a different digest: SchemaMismatch");
    check(
        error.find("5a5a5a") != std::string::npos && error.find("111111") != std::string::npos,
        "the mismatch names both digests: " + error);
    const Digest same = testHeader().schemaDigest;
    check(bad.open(file, error, &same) == ReplayError::None, "the same digest opens");
    check(bad.open(folder / "missing.swreplay", error) == ReplayError::Io, "a missing file: Io");
}

// ---- A real host ------------------------------------------------------------------------

const ReplicationRegistry& registry() {
    static const ReplicationRegistry frozen = [] {
        ReplicationRegistry r;
        registerEngineReplication(r);
        std::vector<std::string> problems;
        r.freeze(problems);
        return r;
    }();
    return frozen;
}

constexpr uint16_t kCrate = 1;

Entity makeCrate(World& world, const NetworkPrefab& prefab, const Transform& at) {
    const Entity e = world.create();
    world.add<Transform>(e, at);
    world.add<Name>(e, {"crate"});
    NetworkObject n;
    n.profile = prefab.profile;
    world.add<NetworkObject>(e, n);
    return e;
}

NetworkStart startFor(NetworkRole role) {
    NetworkStart s;
    s.role = role;
    s.settings.tickRate = 60;
    s.settings.snapshotRate = 20;
    s.settings.maxPlayers = 8;
    s.compatibility.gameProtocol = "replay-test";
    s.compatibility.schemaDigest = registry().schemaDigest();
    s.address = {TransportAddress::Loopback, 3, 0};
    s.authenticate = false;
    s.registry = &registry();
    s.prefabs = {{kCrate, "Prefabs/Crate.swprefab", "engine.pose.v1"}};
    s.spawnPrefab = makeCrate;
    return s;
}

struct Machine {
    World world;
    std::unique_ptr<LoopbackOnlineServices> services;
    std::unique_ptr<NetworkWorld> net;
    Machine(LoopbackHub& hub, uint64_t identity, const NetworkStart& start) {
        for (const char* key : {"alpha", "bravo", "charlie"}) {
            const Entity e = world.create();
            world.add<Name>(e, {key});
            world.add<Transform>(e, {});
            NetworkObject n;
            n.key = key;
            n.profile = "engine.pose.v1";
            world.add<NetworkObject>(e, n);
        }
        services = std::make_unique<LoopbackOnlineServices>(hub, PeerId{identity});
        net = std::make_unique<NetworkWorld>(start, services.get(), &world);
    }
};

Entity byKey(World& world, const char* key) {
    Entity found = kNullEntity;
    world.each<const NetworkObject>([&](Entity e, const NetworkObject& n) {
        if (n.key == key) found = e;
    });
    return found;
}

struct MatchResult {
    std::map<uint32_t, Snapshot> states;   // what the host's objects encoded to, per tick
    NetworkWorldStats hostStats;
    uint64_t clientRecords = 0;
};

// A scripted 10 s match: a client joins, objects move, a crate spawns and goes, an event.
MatchResult playMatch(const fs::path& record) {
    LoopbackHub hub;
    NetworkStart hostStart = startFor(NetworkRole::Authority);
    hostStart.record = record;
    hostStart.recordInfo.project = "ReplayTest";
    hostStart.recordInfo.level = "Scenes/match.swscene";
    Machine host(hub, 100, hostStart), client(hub, 200, startFor(NetworkRole::Client));
    check(bool(host.net->begin()) && bool(client.net->begin()), "both begin");
    check(host.net->recording() == !record.empty(), "the host records only when asked");
    MatchResult result;
    Entity crate = kNullEntity;
    for (uint32_t tick = 0; tick < 600; ++tick) {
        const double now = double(hub.nowUs()) / 1e6;
        for (Machine* m : {&host, &client}) {
            m->net->pump(now);
            m->net->drain(tick);
        }
        host.world.get<Transform>(byKey(host.world, "bravo"))->position = {float(tick) * 0.01f, 1, 2};
        if (tick % 3 == 0)
            host.world.get<Transform>(byKey(host.world, "charlie"))->position = {0, float(tick) * 0.02f, 0};
        if (tick == 200) {
            Transform at;
            at.position = {5, 0, 5};
            if (auto spawned = host.net->spawn(kCrate, at, 0)) crate = spawned.value();
        }
        if (tick == 300 && crate.valid()) {
            check(bool(host.net->sendEvent(kEventDestructibleBroken, crate, ProfileValue{})), "the event is sent");
            host.net->addReplayMarker(ReplayMarkerType::Kill, host.net->networkId(crate), 0);
        }
        if (tick == 400 && crate.valid()) check(bool(host.net->despawn(crate)), "the crate goes");
        // What the host's objects encode to this tick, as a snapshot would carry them.
        Snapshot& s = result.states[tick];
        host.world.each<const NetworkIdentity>([&](Entity e, const NetworkIdentity& id) {
            const ReplicationProfile* profile = registry().profile("engine.pose.v1");
            ProfileValue value;
            if (const char* why = captureProfile(*profile, host.world, e, {60}, value)) {
                check(false, std::string("capture: ") + why);
                return;
            }
            ReplayObject o;
            o.id = id.id;
            o.incarnation = id.incarnation;
            o.owner = id.ownerSlot;
            o.profileId = profile->id;
            o.state.resize(profile->encodedBytes);
            uint32_t written = 0;
            check(bool(encodeProfile(*profile, value, o.state, written)), "the state encodes");
            s[o.id] = o;
        });
        for (Machine* m : {&host, &client}) m->net->endTick(tick);
        hub.advance(16667);
    }
    check(client.net->state() == NetworkState::Active, "the client played the match");
    result.hostStats = host.net->stats();
    result.clientRecords = client.net->stats().recordsApplied;
    host.net->close();
    client.net->close();
    return result;
}

void loopbackMatch(const fs::path& folder) {
    const fs::path file = folder / "match.swreplay";
    const MatchResult recorded = playMatch(file);
    ReplayReader reader;
    std::string error;
    const Digest digest = registry().schemaDigest();
    check(reader.open(file, error, &digest) == ReplayError::None, "the match replay opens: " + error);
    check(reader.hasFooter(), "close() wrote the index");
    check(reader.header().level == "Scenes/match.swscene" && reader.header().tickRate == 60, "the match header");
    check(reader.firstTick() == 0 && reader.lastTick() == 599, "every tick of the match");
    check(reader.duration() > 9.9f && reader.duration() < 10.1f, "ten seconds");
    ReplayState state;
    ReplayRecord r;
    uint32_t ticks = 0, mismatches = 0, spawns = 0, despawns = 0;
    bool have = false;
    auto finish = [&] {
        if (!have) return;
        ++ticks;
        const Snapshot& want = recorded.states.at(state.tick);
        bool same = want.size() == state.objects.size();
        for (const auto& [id, o] : want) {
            const auto it = state.objects.find(id);
            same = same && it != state.objects.end() && it->second.state == o.state &&
                   it->second.incarnation == o.incarnation && it->second.owner == o.owner;
        }
        if (!same) {
            if (mismatches == 0) std::fprintf(stderr, "first mismatch at tick %u\n", state.tick);
            ++mismatches;
        }
    };
    while (reader.next(r)) {
        if (have && r.tick != state.tick) finish();
        have = true;
        spawns += r.kind == ReplayRecordKind::Spawn;
        despawns += r.kind == ReplayRecordKind::Despawn;
        check(state.apply(r), "every record parses");
    }
    finish();
    check(ticks == 600 && mismatches == 0, "every tick's states equal what the host's objects encoded to");
    check(spawns == 1 && despawns == 1, "the crate's spawn and despawn are recorded");
    check(
        state.events.size() == 1 && state.events[0].eventId == kEventDestructibleBroken, "the game event is recorded");
    check(state.markers.size() == 1 && state.markers[0].tick == 300, "the marker is recorded");

    // Recording changes nothing the host sends.
    const MatchResult plain = playMatch({});
    check(
        plain.hostStats.messagesSent == recorded.hostStats.messagesSent &&
            plain.hostStats.snapshotBytesSent == recorded.hostStats.snapshotBytesSent &&
            plain.hostStats.controlBytesSent == recorded.hostStats.controlBytesSent,
        "a recording host sends the same messages and bytes");
    check(plain.clientRecords == recorded.clientRecords, "and its client applies the same records");

    // Only a host records.
    LoopbackHub hub;
    Machine lone(hub, 300, startFor(NetworkRole::Client));
    check(!lone.net->startRecording(folder / "client.swreplay"), "a client can't record");
}

}   // namespace

int main() {
    const fs::path folder = tempFolder();
    try {
        roundTrip(folder);
        loopbackMatch(folder);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        ++failures;
    }
    std::error_code ec;
    fs::remove_all(folder, ec);
    if (failures) return 1;
    std::printf("replay_file: all checks passed\n");
    return 0;
}
