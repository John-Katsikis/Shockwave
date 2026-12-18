// Replay playback (RP2, docs/Replays.md) without a GPU: a 20 s loopback match with a real
// client is recorded, then played in the Replay role. Every tick the replay's objects
// stand where the host's stood; its presented poses follow the real client's; seeking
// (forwards, backwards, or straight to a time) gives the same objects as playing there;
// game events arrive once each and never during a seek; a replay from another schema is
// refused naming both digests.
#include <Engine/Components.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>
#include <Multiplayer/Replication.h>
#include <Network/Loopback.h>
#include <Network/LoopbackServices.h>
#include <Network/Sha256.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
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

// Another game's registry: one more profile, so another digest.
const ReplicationRegistry& otherRegistry() {
    static const ReplicationRegistry frozen = [] {
        ReplicationRegistry r;
        registerEngineReplication(r);
        ReplicationProfile extra;
        extra.id = 40;
        extra.name = "test.other.v1";
        extra.fields = poseFields();
        extra.capture = [](const World& w, Entity e, const ReplicationContext&, ProfileValue& out) {
            return capturePoseFields(w, e, out);
        };
        extra.apply = [](World& w, Entity e, const ReplicationContext&, const ProfileValue& v) {
            applyPoseFields(w, e, v);
        };
        std::string why;
        r.addProfile(extra, why);
        std::vector<std::string> problems;
        r.freeze(problems);
        return r;
    }();
    return frozen;
}

constexpr uint16_t kCrate = 1;
constexpr int kTicks = 1200;   // 20 s at 60 Hz

Entity makeCrate(World& world, const NetworkPrefab& prefab, const Transform& at) {
    const Entity e = world.create();
    world.add<Transform>(e, at);
    world.add<Name>(e, {"crate"});
    NetworkObject n;
    n.profile = prefab.profile;
    world.add<NetworkObject>(e, n);
    return e;
}

NetworkStart startFor(NetworkRole role, const ReplicationRegistry& reg = registry()) {
    NetworkStart s;
    s.role = role;
    s.settings.tickRate = 60;
    s.settings.snapshotRate = 20;
    s.settings.maxPlayers = 8;
    s.compatibility.gameProtocol = "replay-playback-test";
    s.compatibility.schemaDigest = reg.schemaDigest();
    s.address = {TransportAddress::Loopback, 4, 0};
    s.authenticate = false;
    s.registry = &reg;
    s.prefabs = {{kCrate, "Prefabs/Crate.swprefab", "engine.pose.v1"}};
    s.spawnPrefab = makeCrate;
    return s;
}

struct Machine {
    World world;
    std::unique_ptr<LoopbackOnlineServices> services;
    std::unique_ptr<NetworkWorld> net;
    uint64_t eventCursor = 0;
    std::vector<uint64_t> events;   // sequences read
    Machine(LoopbackHub* hub, uint64_t identity, const NetworkStart& start) {
        for (const char* key : {"alpha", "bravo", "charlie"}) {
            const Entity e = world.create();
            world.add<Name>(e, {key});
            world.add<Transform>(e, {});
            NetworkObject n;
            n.key = key;
            n.profile = "engine.pose.v1";
            world.add<NetworkObject>(e, n);
        }
        if (hub) services = std::make_unique<LoopbackOnlineServices>(*hub, PeerId{identity});
        net = std::make_unique<NetworkWorld>(start, services.get(), &world);
    }
    void readEvents() {
        ReceivedGameEvent e;
        while (net->readGameEvent(eventCursor, e)) events.push_back(e.sequence);
    }
};

Entity byKey(World& world, const char* key) {
    Entity found = kNullEntity;
    world.each<const NetworkObject>([&](Entity e, const NetworkObject& n) {
        if (n.key == key) found = e;
    });
    return found;
}

// What every object is, by network ID: identity and pose.
struct Seen {
    uint32_t incarnation = 0;
    uint16_t owner = 0;
    glm::vec3 position{0.0f};
    glm::quat rotation{1, 0, 0, 0};
};
using Table = std::map<uint64_t, Seen>;

Table tableOf(World& world) {
    Table t;
    world.each<const NetworkIdentity, const Transform>([&](Entity, const NetworkIdentity& id, const Transform& tr) {
        t[id.id] = {id.incarnation, id.ownerSlot, tr.position, tr.rotation};
    });
    return t;
}

float tableError(const Table& a, const Table& b) {
    if (a.size() != b.size()) return 1e9f;
    float worst = 0;
    for (const auto& [id, s] : a) {
        const auto it = b.find(id);
        if (it == b.end() || it->second.incarnation != s.incarnation || it->second.owner != s.owner) return 1e9f;
        worst = std::max(worst, glm::length(it->second.position - s.position));
        worst = std::max(worst, 1.0f - std::abs(glm::dot(it->second.rotation, s.rotation)));
    }
    return worst;
}

std::map<uint64_t, glm::vec3> presented(World& world) {
    std::map<uint64_t, glm::vec3> out;
    world.each<const NetworkIdentity, const PresentationTransform>(
        [&](Entity, const NetworkIdentity& id, const PresentationTransform& p) { out[id.id] = p.value.position; });
    return out;
}

struct Recording {
    std::vector<Table> host;   // after each tick
    std::map<int, std::map<uint64_t, glm::vec3>> clientShown;   // at ticks 100, 600, 1100
    std::vector<uint64_t> clientEvents;
    uint32_t eventsSent = 0;
};

Recording record(const fs::path& file) {
    LoopbackHub hub;
    NetworkStart hostStart = startFor(NetworkRole::Authority);
    hostStart.record = file;
    Machine host(&hub, 100, hostStart), client(&hub, 200, startFor(NetworkRole::Client));
    check(bool(host.net->begin()) && bool(client.net->begin()), "both begin");
    Recording r;
    Entity crate = kNullEntity, second = kNullEntity;
    for (int tick = 0; tick < kTicks; ++tick) {
        const double now = double(hub.nowUs()) / 1e6;
        for (Machine* m : {&host, &client}) {
            m->net->pump(now);
            m->net->drain(uint32_t(tick));
        }
        host.world.get<Transform>(byKey(host.world, "bravo"))->position = {float(tick) * 0.01f, 1, 2};
        host.world.get<Transform>(byKey(host.world, "charlie"))->position = {
            3 * std::sin(tick * 0.02f), 0, 3 * std::cos(tick * 0.02f)};
        Transform at;
        at.position = {5, 0, 5};
        if (tick == 200) crate = host.net->spawn(kCrate, at, 0).value();
        if (tick == 700) second = host.net->spawn(kCrate, at, 2).value();
        if (crate.valid() && tick > 200 && tick < 400)
            host.world.get<Transform>(crate)->position.y = (tick - 200) * 0.02f;
        // Events at 5 s, 10 s and 16.7 s.
        if ((tick == 300 || tick == 600 || tick == 1000) &&
            host.net->sendEvent(kEventDestructibleBroken, kNullEntity, {}))
            ++r.eventsSent;
        if (tick == 400) check(bool(host.net->despawn(crate)), "the crate goes");
        if (tick == 900) {
            Transform there;
            there.position = {-4, 0, 1};
            check(bool(host.net->respawn(second, &there)), "the second crate respawns");
        }
        if (tick == 950) check(bool(host.net->setOwner(second, 3)), "and changes hands");
        if (second.valid() && tick > 700) host.world.get<Transform>(second)->position.x += 0.01f;
        for (Machine* m : {&host, &client}) m->net->endTick(uint32_t(tick));
        client.net->present(1.0f);
        client.readEvents();
        r.host.push_back(tableOf(host.world));
        if (tick == 100 || tick == 600 || tick == 1100) r.clientShown[tick] = presented(client.world);
        hub.advance(16667);
    }
    check(client.net->state() == NetworkState::Active, "the client played the whole match");
    r.clientEvents = client.events;
    host.net->close();
    client.net->close();
    return r;
}

std::unique_ptr<Machine> player(const fs::path& file) {
    NetworkStart start = startFor(NetworkRole::Replay);
    start.replay = file;
    auto m = std::make_unique<Machine>(nullptr, 0, start);
    if (auto begun = m->net->begin(); !begun) check(false, std::string("replay begin: ") + begun.error().message);
    return m;
}

// One fixed tick of playback, then a rendered frame.
void step(Machine& m, uint32_t tick) {
    m.net->pump(0);
    m.net->drain(tick);
    m.net->endTick(tick);
    m.net->present(1.0f);
    m.readEvents();
}

void playback(const fs::path& file, const Recording& rec) {
    auto m = player(file);
    check(m->net->role() == NetworkRole::Replay && m->net->state() == NetworkState::Active, "the replay is Active");
    check(!m->net->authority(), "a replay has no authority");
    check(m->net->localPlayer() == 0, "and no local player");
    ReplayControl* control = m->net->replay();
    check(control != nullptr, "game.network().replay() is there");
    if (!control) return;
    check(std::abs(control->duration() - (kTicks - 1) / 60.0f) < 1e-3f, "duration: the recorded match");
    check(control->markers().empty(), "no markers in this match");
    // Tick 0's keyframe goes in on the first tick (after the game's beginPlay).
    check(tableOf(m->world).empty(), "before the first tick nothing is bound");
    step(*m, 0);
    check(tableError(tableOf(m->world), rec.host[0]) < 1e-3f, "after it the objects stand as at tick 0");
    float worstPose = 0, worstShown = 0;
    uint32_t wrongTicks = 0, ownerCrateRight = 0;
    for (int tick = 1; tick < kTicks; ++tick) {
        step(*m, uint32_t(tick));
        const float error = tableError(tableOf(m->world), rec.host[size_t(tick)]);
        worstPose = std::max(worstPose, error);
        if (error > 1e-3f) ++wrongTicks;
        for (const auto& [id, s] : tableOf(m->world)) ownerCrateRight += s.owner == 3;
        if (const auto it = rec.clientShown.find(tick); it != rec.clientShown.end()) {
            const auto shown = presented(m->world);
            for (const auto& [id, p] : it->second) {
                const auto mine = shown.find(id);
                worstShown = std::max(worstShown, mine == shown.end() ? 1e9f : glm::length(mine->second - p));
            }
        }
        check(!m->net->isLocallyControlled(m->net->entity(4)), "nothing is locally controlled");
    }
    check(
        wrongTicks == 0, "every tick the replay's objects stand where the host's did (worst " +
                             std::to_string(worstPose) + ", " + std::to_string(wrongTicks) + " ticks wrong)");
    // The real client sees the host a few ticks later than the replay does (the trip over
    // the hub): at charlie's 3.6 m/s, four ticks is 0.24 m.
    check(worstShown < 0.25f, "presented poses follow the real client's (worst " + std::to_string(worstShown) + " m)");
    check(ownerCrateRight > 0, "the owner change plays");
    check(control->finished(), "it plays to the end");
    check(m->events == rec.clientEvents, "the replay delivers the events the client got, once each, in order");
    check(m->events.size() == rec.eventsSent, "every event the host sent");
    check(!m->net->submitCommand(1, 0, {}), "a replay sends no commands");
}

void seeking(const fs::path& file, const Recording& rec) {
    // Played from 0 to 15 s, and straight to 15 s.
    auto played = player(file);
    for (int tick = 0; tick <= 900; ++tick) step(*played, uint32_t(tick));
    auto direct = player(file);
    direct->net->replay()->seek(15.0f);
    check(std::abs(direct->net->replay()->time() - 15.0f) < 1e-4f, "seek lands on 15 s");
    check(tableError(tableOf(direct->world), tableOf(played->world)) < 1e-5f, "a seek to 15 s = playing to 15 s");
    check(tableError(tableOf(direct->world), rec.host[900]) < 1e-3f, "and = the host at 15 s");
    check(direct->events.empty(), "a seek delivers no events");
    step(*direct, 901);
    check(direct->events.empty(), "nor does the tick after it (the events were before 15 s)");
    // Backwards: 15 s to 5 s equals a direct seek to 5 s.
    auto five = player(file);
    five->net->replay()->seek(5.0f);
    direct->net->replay()->seek(5.0f);
    check(tableError(tableOf(direct->world), tableOf(five->world)) < 1e-5f, "15 s back to 5 s = straight to 5 s");
    check(tableError(tableOf(direct->world), rec.host[300]) < 1e-3f, "= the host at 5 s");
    // From 5 s on, the events after it play (once each), including the one at 10 s.
    for (int tick = 301; tick < kTicks; ++tick) step(*direct, uint32_t(tick));
    check(direct->events.size() == 2, "after seeking back to 5 s, the 10 s and 16.7 s events play once");
    std::set<uint64_t> unique(direct->events.begin(), direct->events.end());
    check(unique.size() == direct->events.size(), "no event twice");
    // Pause and speed.
    auto paused = player(file);
    paused->net->replay()->setPaused(true);
    for (int tick = 0; tick < 60; ++tick) step(*paused, uint32_t(tick));
    check(paused->net->replay()->time() == 0.0f, "paused: time stands");
    paused->net->replay()->setPaused(false);
    paused->net->replay()->setSpeed(2.0f);
    for (int tick = 60; tick < 120; ++tick) step(*paused, uint32_t(tick));   // 60 ticks at 2x
    check(std::abs(paused->net->replay()->time() - 2.0f) < 1e-3f, "2x: 60 ticks play 2 s");
    check(tableError(tableOf(paused->world), rec.host[120]) < 1e-3f, "and the objects are at 2 s");
    paused->net->replay()->setSpeed(9.0f);
    check(paused->net->replay()->speed() == 4.0f, "speed is clamped to 4x");
    const uint32_t cuts = paused->net->replay()->cuts();
    paused->net->replay()->follow(2);
    check(paused->net->replay()->followed() == 2 && paused->net->replay()->cuts() == cuts + 1, "follow cuts");
}

void refused(const fs::path& folder, const fs::path& file) {
    // Another game's schema.
    NetworkStart start = startFor(NetworkRole::Replay, otherRegistry());
    start.replay = file;
    Machine m(nullptr, 0, start);
    check(!m.net->begin(), "a replay from another schema doesn't start");
    const std::string text = m.net->failureText();
    check(text.find("SchemaMismatch") != std::string::npos, "it says SchemaMismatch: " + text);
    const std::string a = toHex(registry().schemaDigest()), b = toHex(otherRegistry().schemaDigest());
    check(text.find(a) != std::string::npos && text.find(b) != std::string::npos, "naming both digests");
    check(m.net->replay() == nullptr, "and has no controls");
    // A missing file.
    NetworkStart missing = startFor(NetworkRole::Replay);
    missing.replay = folder / "none.swreplay";
    Machine gone(nullptr, 0, missing);
    check(!gone.net->begin() && gone.net->state() == NetworkState::Failed, "a missing replay fails to start");
    // Outside the Replay role there are no controls.
    Machine offline(nullptr, 0, startFor(NetworkRole::Offline));
    check(offline.net->replay() == nullptr, "offline: no replay controls");
}

}   // namespace

int main() {
    const fs::path folder =
        fs::temp_directory_path() /
        ("shockwave-playback-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    const fs::path file = folder / "match.swreplay";
    try {
        const Recording rec = record(file);
        playback(file, rec);
        seeking(file, rec);
        refused(folder, file);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        ++failures;
    }
    std::error_code ec;
    fs::remove_all(folder, ec);
    if (failures) return 1;
    std::printf("replay_playback: all checks passed\n");
    return 0;
}
