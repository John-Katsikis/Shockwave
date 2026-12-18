// Kill cam (RP3, docs/Replays.md#kill-cam) without a GPU, in a two-peer loopback match. The
// client (and separately the host) starts a kill cam of the killer at a scripted "kill";
// while it plays, the killer is presented where this machine showed it at the same point
// of the original time, the window's events come again through their own queue, and an
// object that didn't exist then is hidden. The live Transforms stay bit-identical to a run
// without a kill cam, and when it ends presentation is live again within one frame. With
// killcam_seconds 0 no ring is allocated and startKillCam refuses.
#include <Engine/Components.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replication.h>
#include <Network/Loopback.h>
#include <Network/LoopbackServices.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

using namespace shockwave;
using namespace shockwave::net;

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

constexpr uint16_t kCrate = 1;
constexpr int kTicks = 800;
constexpr int kKillTick = 500;   // the "kill": 3 s of kill cam from here
constexpr float kSeconds = 3;
constexpr int kCamTicks = 180;
constexpr int kCrateTick = 420;   // spawned inside the window: hidden during the kill cam

Entity makeCrate(World& world, const NetworkPrefab& prefab, const Transform& at) {
    const Entity e = world.create();
    world.add<Transform>(e, at);
    world.add<MeshRenderer>(e, {});
    NetworkObject n;
    n.profile = prefab.profile;
    world.add<NetworkObject>(e, n);
    return e;
}

NetworkStart startFor(NetworkRole role, float killCamSeconds) {
    NetworkStart s;
    s.role = role;
    s.settings.tickRate = 60;
    s.settings.snapshotRate = 20;
    s.settings.maxPlayers = 8;
    s.compatibility.gameProtocol = "kill-cam-test";
    s.compatibility.schemaDigest = registry().schemaDigest();
    s.address = {TransportAddress::Loopback, 4, 0};
    s.authenticate = false;
    s.registry = &registry();
    s.prefabs = {{kCrate, "Prefabs/Crate.swprefab", "engine.pose.v1"}};
    s.spawnPrefab = makeCrate;
    s.killCamSeconds = killCamSeconds;
    return s;
}

struct Machine {
    World world;
    std::unique_ptr<LoopbackOnlineServices> services;
    std::unique_ptr<NetworkWorld> net;
    Machine(LoopbackHub& hub, uint64_t identity, const NetworkStart& start) {
        for (const char* key : {"killer", "victim"}) {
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
    Entity byKey(const char* key) {
        Entity found = kNullEntity;
        world.each<const NetworkObject>([&](Entity e, const NetworkObject& n) {
            if (n.key == key) found = e;
        });
        return found;
    }
};

// Every object's live Transform, by network ID.
std::map<uint64_t, Transform> live(World& world) {
    std::map<uint64_t, Transform> out;
    world.each<const NetworkIdentity, const Transform>(
        [&](Entity, const NetworkIdentity& id, const Transform& t) { out[id.id] = t; });
    return out;
}

bool identical(const std::map<uint64_t, Transform>& a, const std::map<uint64_t, Transform>& b) {
    if (a.size() != b.size()) return false;
    for (const auto& [id, t] : a) {
        const auto it = b.find(id);
        if (it == b.end() || it->second.position != t.position || it->second.rotation != t.rotation ||
            it->second.scale != t.scale)
            return false;
    }
    return true;
}

glm::vec3 shownPosition(World& world, Entity e) {
    const auto* p = world.get<PresentationTransform>(e);
    return p ? p->value.position : world.get<Transform>(e)->position;
}

struct Run {
    std::vector<std::map<uint64_t, Transform>> clientLive, hostLive;   // after each tick
    std::vector<glm::vec3> clientShownKiller, hostShownKiller;   // after each present
    int eventsSent = 0;
};

// One scripted match. who: 0 no kill cam, 1 the client's, 2 the host's.
Run play(int who, float killCamSeconds) {
    LoopbackHub hub;
    Machine host(hub, 100, startFor(NetworkRole::Authority, killCamSeconds));
    Machine client(hub, 200, startFor(NetworkRole::Client, killCamSeconds));
    check(bool(host.net->begin()) && bool(client.net->begin()), "both begin");
    Run r;
    std::vector<uint64_t> camEvents;
    uint64_t liveCursor = 0;
    uint64_t liveEvents = 0;
    for (int tick = 0; tick < kTicks; ++tick) {
        const double now = double(hub.nowUs()) / 1e6;
        for (Machine* m : {&host, &client}) {
            m->net->pump(now);
            m->net->drain(uint32_t(tick));
        }
        host.world.get<Transform>(host.byKey("killer"))->position = {
            4 * std::sin(tick * 0.03f), 0, 4 * std::cos(tick * 0.03f)};
        host.world.get<Transform>(host.byKey("victim"))->position = {float(tick) * 0.01f, 0, 1};
        if (tick == kCrateTick) {
            Transform at;
            at.position = {2, 0, 2};
            check(bool(host.net->spawn(kCrate, at, 0)), "the crate spawns");
        }
        // Two shots inside the kill cam's window, one before it.
        if ((tick == 250 || tick == 380 || tick == 450) &&
            host.net->sendEvent(kEventDestructibleBroken, kNullEntity, {}))
            ++r.eventsSent;
        for (Machine* m : {&host, &client}) m->net->endTick(uint32_t(tick));
        Machine& cam = who == 2 ? host : client;
        if (who && tick == kKillTick) {
            const auto* id = cam.world.get<NetworkIdentity>(cam.byKey("killer"));
            check(id && cam.net->startKillCam(id->id, kSeconds), "the kill cam starts");
            check(cam.net->killCamActive() && cam.net->killCamTarget() == id->id, "and follows the killer");
        }
        host.net->present(1.0f);
        client.net->present(1.0f);
        ReceivedGameEvent e;
        while (client.net->readGameEvent(liveCursor, e)) ++liveEvents;
        if (who) {
            while (cam.net->readKillCamEvent(e)) camEvents.push_back(e.sequence);
            if (tick > kKillTick && tick < kKillTick + kCamTicks - 1)
                check(
                    cam.net->killCamActive(), "the kill cam plays for its seconds (tick " + std::to_string(tick) + ")");
        }
        if (who && tick == kKillTick + 60) {
            Entity crateHere = kNullEntity;
            cam.world.each<const NetworkIdentity, const MeshRenderer>(
                [&](Entity e2, const NetworkIdentity&, const MeshRenderer&) { crateHere = e2; });
            check(
                crateHere.valid() && !cam.world.get<MeshRenderer>(crateHere)->visible,
                "an object that didn't exist then is hidden");
        }
        if (who && tick == kKillTick + kCamTicks + 2) {
            check(!cam.net->killCamActive(), "the kill cam ends after its seconds");
            cam.world.each<const NetworkIdentity, const MeshRenderer>(
                [&](Entity, const NetworkIdentity&, const MeshRenderer& m) {
                    check(m.visible, "the hidden object shows again at the end");
                });
            if (who == 2)
                check(
                    !host.world.has<PresentationTransform>(host.byKey("killer")),
                    "the host's Transforms are drawn again at the end");
        }
        r.clientLive.push_back(live(client.world));
        r.hostLive.push_back(live(host.world));
        r.clientShownKiller.push_back(shownPosition(client.world, client.byKey("killer")));
        r.hostShownKiller.push_back(shownPosition(host.world, host.byKey("killer")));
        hub.advance(16667);
    }
    check(client.net->state() == NetworkState::Active, "the client played the whole match");
    if (who) {
        check(
            camEvents.size() == 2,
            "the window's two events come again, once each (got " + std::to_string(camEvents.size()) + ")");
        check(camEvents.size() == 2 && camEvents[0] < camEvents[1], "in order");
    }
    if (who == 1) check(liveEvents == uint64_t(r.eventsSent), "the live queue counts each event once");
    host.net->close();
    client.net->close();
    return r;
}

}   // namespace

int main() {
    const Run plain = play(0, 6);
    for (const int who : {1, 2}) {
        const char* name = who == 1 ? "client" : "host";
        const Run cam = play(who, 6);
        const auto& shown = who == 1 ? cam.clientShownKiller : cam.hostShownKiller;
        const auto& before = who == 1 ? plain.clientShownKiller : plain.hostShownKiller;
        // At kill cam time t (kSeconds before), the killer stands where this machine showed it then.
        float worst = 0;
        for (int tick = kKillTick + 1; tick < kKillTick + kCamTicks - 1; ++tick)
            worst = std::max(worst, glm::length(shown[size_t(tick)] - before[size_t(tick - kCamTicks)]));
        std::printf("%s kill cam: killer within %.4f m of what was shown then\n", name, double(worst));
        check(worst < 0.05f, std::string(name) + ": the kill cam shows the killer where it was shown then");
        // The live game never saw it.
        bool same = true;
        for (size_t i = 0; i < plain.clientLive.size(); ++i)
            same = same && identical(plain.clientLive[i], cam.clientLive[i]) &&
                   identical(plain.hostLive[i], cam.hostLive[i]);
        check(same, std::string(name) + ": live Transforms are bit-identical to a run without a kill cam");
        // One frame after the end, presentation is live again.
        const size_t after = size_t(kKillTick + kCamTicks + 1);
        check(
            glm::length(shown[after] - before[after]) < 1e-5f,
            std::string(name) + ": presentation is live again after it");
    }
    // killcam_seconds 0: no ring, no kill cam.
    {
        LoopbackHub hub;
        Machine host(hub, 100, startFor(NetworkRole::Authority, 0));
        check(bool(host.net->begin()), "an off host begins");
        host.net->pump(0);
        host.net->drain(0);
        host.net->endTick(0);
        host.net->present(1.0f);
        check(host.net->stats().killCamRingBytes == 0, "killcam_seconds 0 allocates no ring");
        const auto* id = host.world.get<NetworkIdentity>(host.byKey("killer"));
        check(id && !host.net->startKillCam(id->id, 3), "and startKillCam refuses");
        host.net->close();
    }
    {
        LoopbackHub hub;
        Machine host(hub, 100, startFor(NetworkRole::Authority, 6));
        check(bool(host.net->begin()), "an on host begins");
        check(
            host.net->stats().killCamRingBytes > 0 && host.net->stats().killCamRingBytes < 2u * 1024 * 1024,
            "killcam_seconds 6 allocates its ring once, under 2 MB");
        host.net->close();
    }
    if (failures) {
        std::fprintf(stderr, "kill_cam: %d check(s) failed\n", failures);
        return 1;
    }
    std::printf("kill_cam: all checks passed\n");
    return 0;
}
