// Arena over the network (plan Batch 6): a host and eleven clients, each a real Arena
// PlaySession with Jolt, on the multiplayer scene and Net Player prefab, over an
// in-process LoopbackHub. Checks six a side and one local camera per process, a match
// played from autoplay input commands, every client ending on the host's state, and a
// cheating client (its transport lets the test inject messages) that can't change damage,
// team, ownership, the round or its own speed. Animated bodies (AN6) follow a walking
// fighter on the other machine without sending anything new. Then the offline input path: ammo, cadence
// and button presses don't depend on the frame rate.
#include "ArenaGame.h"
#include "ArenaNetwork.h"
#include "ArenaSimulation.h"

#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <AI/AIComponents.h>
#include <AI/AIWorld.h>
#include <Animation/AnimationWorld.h>
#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Engine/Components.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/SimulationClock.h>
#include <GameFramework/AIController.h>
#include <GameFramework/CharacterAnimation.h>
#include <GameFramework/GameModule.h>
#include <GameFramework/InputSampler.h>
#include <GameFramework/NetworkPump.h>
#include <GameFramework/PlaySession.h>
#include <Navigation/NavComponents.h>
#include <Navigation/Navigation.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replication.h>
#include <Network/Loopback.h>
#include <Network/LoopbackServices.h>
#include <Network/Messages.h>
#include <Physics/Physics.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// The game module entry isn't linked into tests; ArenaNetwork.cpp's SW_NETWORK_TYPES
// registers into this list.
shockwave::detail::AutoNetworkTypes*& shockwave::detail::AutoNetworkTypes::gameNetworkTypes() {
    static AutoNetworkTypes* head = nullptr;
    return head;
}

using namespace shockwave;
using namespace arena;
namespace fs = std::filesystem;
using net::InputCommand;
using net::NetworkRole;
using net::NetworkState;
using net::ReasonCode;

namespace {

int failures = 0, checks = 0;
void check(bool value, const std::string& message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

const net::ReplicationRegistry& registry() {
    static const net::ReplicationRegistry frozen = [] {
        net::ReplicationRegistry r;
        net::registerEngineReplication(r);
        registerNetworkTypes(r);
        std::vector<std::string> problems;
        r.freeze(problems);
        for (const auto& p : problems) std::fprintf(stderr, "registry: %s\n", p.c_str());
        return r;
    }();
    return frozen;
}

// ---- A client whose transport the test controls ------------------------------------------

struct CheatTransport final : net::ITransport, net::TransportSink {
    std::unique_ptr<net::ITransport> inner;
    net::ConnectionId connection;
    net::Nonce session{};
    bool haveSession = false;
    net::TransportSink* outer = nullptr;
    // Outgoing messages from the client's own NetworkWorld: false drops one.
    std::function<bool(std::span<const uint8_t>)> filter;
    std::array<uint8_t, net::kMaxReliableMessageBytes> buffer{};

    net::PeerId localPeer() const override { return inner->localPeer(); }
    uint32_t endpointGeneration() const override { return inner->endpointGeneration(); }
    net::NetResult<void> listen(const net::TransportAddress& a, const net::TransportLimits& l) override {
        return inner->listen(a, l);
    }
    net::NetResult<net::ConnectionId> connect(const net::TransportAddress& address) override {
        auto c = inner->connect(address);
        if (c) connection = c.value();
        return c;
    }
    net::NetResult<void> accept(net::ConnectionId c) override { return inner->accept(c); }
    void close(net::ConnectionId c, ReasonCode r) override { inner->close(c, r); }
    void closeAll(ReasonCode r) override { inner->closeAll(r); }
    net::PollResult poll(net::TransportSink& sink, const net::ReceiveBudget& budget) override {
        outer = &sink;
        return inner->poll(*this, budget);
    }
    net::SendResult send(net::ConnectionId c, std::span<const uint8_t> bytes, net::Delivery d) override {
        if (filter && !filter(bytes)) return net::SendResult::Queued;
        return inner->send(c, bytes, d);
    }
    std::optional<net::ConnectionStats> stats(net::ConnectionId c) const override { return inner->stats(c); }
    void onEvent(const net::TransportEvent& event) override { outer->onEvent(event); }
    void onMessage(const net::ReceivedMessage& message) override {
        net::MessageHeader header;
        if (!haveSession && net::decodeHeader(message.bytes, header) && header.kind == net::MessageKind::Challenge) {
            session = header.session;
            haveSession = true;
        }
        outer->onMessage(message);
    }
    // Any message, encoded with the session's nonce, as if the client's game sent it.
    bool inject(const net::MessageBody& body) {
        uint32_t written = 0;
        if (!net::encodeMessage(body, session, 0, buffer, written)) return false;
        const net::MessageDescriptor* d = net::findMessage(uint8_t(net::kindOf(body)));
        return inner->send(connection, std::span(buffer.data(), written), d->delivery) == net::SendResult::Queued;
    }
};

struct CheatServices final : net::IOnlineServices {
    net::LoopbackOnlineServices inner;
    CheatTransport* transport = nullptr;
    CheatServices(net::LoopbackHub& hub, net::PeerId id) : inner(hub, id) {}
    net::OnlineCapabilities capabilities() const override { return inner.capabilities(); }
    net::PeerId localPeer() const override { return inner.localPeer(); }
    void pump() override { inner.pump(); }
    bool pollEvent(net::OnlineEvent& out) override { return inner.pollEvent(out); }
    void cancel(net::RequestId r) override { inner.cancel(r); }
    net::NetResult<net::RequestId> createLobby(const net::LobbyCreateRequest& r) override {
        return inner.createLobby(r);
    }
    net::NetResult<net::RequestId> findLobbies(const net::LobbyQuery& q) override { return inner.findLobbies(q); }
    net::NetResult<net::RequestId> joinLobby(net::LobbyId l) override { return inner.joinLobby(l); }
    net::NetResult<void> leaveLobby(net::LobbyId l) override { return inner.leaveLobby(l); }
    net::NetResult<void> inviteFriend(net::LobbyId l) override { return inner.inviteFriend(l); }
    net::NetResult<void> setLobbyJoinable(net::LobbyId l, bool j) override { return inner.setLobbyJoinable(l, j); }
    net::NetResult<void> setLobbyMetadata(net::LobbyId l, const std::string& k, const std::string& v) override {
        return inner.setLobbyMetadata(l, k, v);
    }
    net::NetResult<std::vector<net::PeerId>> lobbyMembers(net::LobbyId l) const override {
        return inner.lobbyMembers(l);
    }
    net::NetResult<net::LobbySummary> lobbyInfo(net::LobbyId l) const override { return inner.lobbyInfo(l); }
    net::NetResult<std::unique_ptr<net::ITransport>> createTransport() override {
        auto t = inner.createTransport();
        if (!t) return t;
        auto wrapper = std::make_unique<CheatTransport>();
        wrapper->inner = std::move(t.value());
        transport = wrapper.get();
        return std::unique_ptr<net::ITransport>(std::move(wrapper));
    }
    net::NetResult<net::RequestId> requestAuthTicket(net::PeerId p) override { return inner.requestAuthTicket(p); }
    net::NetResult<std::span<const uint8_t>> authTicket(net::RequestId r) const override { return inner.authTicket(r); }
    net::NetResult<void> beginAuthSession(net::PeerId p, std::span<const uint8_t> t) override {
        return inner.beginAuthSession(p, t);
    }
    void endAuthSession(net::PeerId p) override { inner.endAuthSession(p); }
};

// ---- Machines ------------------------------------------------------------------------------

struct Instance final : GameInstance {
    std::unique_ptr<GameMode> createGameMode(const World&) override { return createGame(); }
};

net::NetworkStart startFor(NetworkRole role) {
    net::NetworkStart start;
    start.role = role;
    start.settings.tickRate = 60;
    start.settings.snapshotRate = 20;
    start.settings.inputRate = 60;
    start.settings.maxPlayers = 12;
    start.compatibility.gameProtocol = "arena.v1";
    start.compatibility.schemaDigest = registry().schemaDigest();
    start.compatibility.contentDigest[0] = 6;
    start.compatibility.sceneId = 2;
    start.registry = &registry();
    start.prefabs = {{1, kNetPlayerPrefab, "arena.player.v1"}};
    start.address = {net::TransportAddress::Loopback, 27015, 0};
    return start;
}

struct Machine {
    World world;
    Instance instance;
    std::unique_ptr<net::IOnlineServices> services;
    CheatServices* cheat = nullptr;
    std::unique_ptr<PlaySession> session;
    NetworkPumpCounters counters;

    Machine(net::LoopbackHub& hub, uint64_t identity, JobSystem& jobs, const World& scene, bool cheater)
        : world(scene) {
        if (cheater) {
            auto c = std::make_unique<CheatServices>(hub, net::PeerId{identity});
            cheat = c.get();
            services = std::move(c);
        } else {
            services = std::make_unique<net::LoopbackOnlineServices>(hub, net::PeerId{identity});
        }
        session = std::make_unique<PlaySession>(world, jobs, instance);
        session->setAudioDevice(false);
    }
    void go(NetworkRole role) {
        session->setNetworkStart(startFor(role), services.get());
        session->start();
    }
    net::NetworkWorld& net() { return *session->network(); }
    ArenaRules& rules() {
        ArenaRules* found = nullptr;
        world.each<ArenaRules>([&](ArenaRules& r) { found = &r; });
        return *found;
    }
    Entity pawn(uint16_t slot) {
        Entity found;
        world.each<const ArenaFighter>([&](Entity e, const ArenaFighter& f) {
            if (f.slot == slot) found = e;
        });
        return found;
    }
    int pawns() {
        int n = 0;
        world.each<const ArenaFighter>([&](const ArenaFighter& f) { n += f.slot != 0; });
        return n;
    }
};

struct Loop {
    net::LoopbackHub& hub;
    std::vector<Machine*> machines;
    void frame() {
        const double now = double(hub.nowUs()) / 1e6;
        for (Machine* m : machines) {
            pumpNetworkFrame(m->services.get(), m->session.get(), {now, 1.0 / 60, false}, &m->counters);
            m->session->update(1.0 / 60);
            m->session->frame(1.0 / 60);
        }
        hub.advance(16667);
    }
    bool until(const std::function<bool()>& done, int frames) {
        for (int i = 0; i < frames; ++i) {
            if (done()) return true;
            frame();
        }
        return done();
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) frame();
    }
};

bool loadArenaScene(const fs::path& game, const char* name, Assets& assets, World& out) {
    std::string error;
    std::vector<std::string> warnings;
    if (!loadScene(out, assets, (game / "Scenes" / name).string(), error, {}, &warnings)) {
        std::fprintf(stderr, "%s\n", error.c_str());
        return false;
    }
    return true;
}

int primaryCameras(World& world) {
    int n = 0;
    world.each<const Camera>([&](const Camera& c) { n += c.primary; });
    return n;
}

// ---- Host and eleven clients ---------------------------------------------------------------

void twelvePlayers(const World& scene) {
    net::LoopbackHubConfig config;
    config.seed = 6;
    config.faults.latencyUs = 15000;
    config.faults.jitterUs = 3000;
    config.faults.unreliableLoss = 0.01;
    net::LoopbackHub hub(config);
    JobSystem jobs(2);
    std::vector<std::unique_ptr<Machine>> machines;
    machines.push_back(std::make_unique<Machine>(hub, 100, jobs, scene, false));
    for (int i = 0; i < 11; ++i)
        machines.push_back(std::make_unique<Machine>(hub, 200 + uint64_t(i), jobs, scene, i == 10));
    Machine& host = *machines[0];
    Machine& cheater = *machines[11];
    Loop loop{hub, {}};
    for (auto& m : machines) loop.machines.push_back(m.get());

    host.go(NetworkRole::Authority);
    check(host.pawns() == 1 && host.world.alive(host.pawn(1)), "the host has its own pawn in slot 1");
    for (size_t i = 1; i < machines.size(); ++i) machines[i]->go(NetworkRole::Client);
    const bool joined = loop.until(
        [&] {
            for (auto& m : machines)
                if (m->net().state() != NetworkState::Active || m->pawns() != 12) return false;
            return true;
        },
        600);
    check(joined, "eleven clients join and every machine has twelve pawns");
    check(teamCount(host.world, 0) == 6 && teamCount(host.world, 1) == 6, "the host puts six on each team");
    for (size_t i = 1; i < machines.size(); ++i) {
        Machine& m = *machines[i];
        const uint16_t slot = m.net().localPlayer();
        const Entity mine = m.pawn(slot);
        check(m.world.alive(mine) && m.net().isLocallyControlled(mine), "each client finds the pawn it controls");
        check(
            m.session->physics()->networkMode() == PhysicsNetworkMode::Client && m.net().predicting() &&
                m.session->physics()->predicted(mine),
            "a client predicts only its own pawn and simulates nothing else");
    }
    for (auto& m : machines) {
        check(primaryCameras(m->world) == 1, "one primary camera per process");
        int cameras = 0;
        m->world.each<const ArenaFighter>([&](Entity e, const ArenaFighter&) { cameras += m->world.has<Camera>(e); });
        check(cameras == 0, "no pawn carries a camera");
        // The camera sits at the local pawn's eye after a frame.
        const Entity camera = findEntity(m->world, "Arena Camera").entity();
        const Entity mine = m->pawn(m->net().localPlayer());
        const glm::vec3 eye = m->world.get<Transform>(mine)->position + glm::vec3(0, kPlayerEye, 0);
        check(
            glm::length(m->world.get<Transform>(camera)->position - eye) < 0.05f, "the camera follows the local pawn");
    }
    check(host.rules().phase == ArenaRules::Waiting, "the round waits for players");

    // ---- Spoofing before the round starts ----
    const uint16_t cheatSlot = cheater.net().localPlayer();
    const Entity cheatPawnHost = host.pawn(cheatSlot);
    const int cheatTeam = host.world.get<ArenaFighter>(cheatPawnHost)->team;
    net::ProfileValue other;
    other.fields[0].u = uint64_t(1 - cheatTeam);
    check(bool(cheater.net().submitCommand(kRequestTeam, 0, other)), "the cheater asks for the other (full) team");
    check(
        !cheater.net().submitCommand(kRequestRoundRestart, 0, {}), "a client's own world refuses a host-only command");
    {
        // Straight onto the wire: restart, and a command this game doesn't have.
        net::Command restart;
        restart.commandSeq = 1000;
        restart.commandId = kRequestRoundRestart;
        check(cheater.cheat->transport->inject(restart), "the cheater sends a restart anyway");
    }
    const uint64_t refusedBefore = host.net().stats().commandsRefused;
    loop.run(30);
    check(host.world.get<ArenaFighter>(cheatPawnHost)->team == cheatTeam, "a full team stays full");
    check(host.net().stats().commandsRefused > refusedBefore, "the host refused the host-only command");
    check(host.rules().phase == ArenaRules::Waiting, "and the round didn't move");

    // Damage, ownership and state can only come from the host.
    const Entity victim = host.pawn(2);
    const uint32_t victimLife = host.net().identity(victim)->incarnation;

    // ---- The round ----
    for (auto& m : machines) m->rules().autoPlay = true;   // everyone aims and holds fire
    net::ProfileValue yes;
    yes.fields[0].u = 1;
    for (auto& m : machines)
        if (m.get() != &cheater) check(bool(m->net().submitCommand(kReadyToPlay, 0, yes)), "every player says ready");
    {
        // The cheater's injected restart took sequence 1000, so its world's next command
        // would look like a replay: it says ready on the wire too.
        std::array<uint8_t, net::kMaxCommandPayloadBytes> payload{};
        uint32_t written = 0;
        check(
            bool(net::encodeFields(registry().command(kReadyToPlay)->payload, yes, payload, written)),
            "encode a ready payload");
        net::Command ready;
        ready.commandSeq = 1001;
        ready.commandId = kReadyToPlay;
        ready.payload = std::span(payload.data(), written);
        check(cheater.cheat->transport->inject(ready), "the cheater says ready");
    }
    check(
        loop.until([&] { return host.rules().phase == ArenaRules::Playing; }, 120),
        "the round starts once all are ready");
    check(host.rules().roundSerial >= 1, "a new round serial");
    // Fake inputs: speed hacking by sending four commands a tick, all sprinting forward,
    // plus a burst for the victim's life.
    const Entity cheatPawn = host.pawn(cheatSlot);
    check(host.world.alive(cheatPawn) && cheater.net().state() == NetworkState::Active, "the cheater is still playing");
    if (!host.world.alive(cheatPawn)) return;
    cheater.cheat->transport->filter = [](std::span<const uint8_t>) { return true; };
    const glm::vec3 cheatStart = host.world.get<Transform>(cheatPawn)->position;
    const uint32_t startTick = host.net().tick();
    for (int frame = 0; frame < 60; ++frame) {
        net::Inputs fake;
        fake.count = 4;
        const uint32_t life = host.net().identity(cheatPawn)->incarnation;
        for (uint32_t k = 0; k < 4; ++k) {
            InputCommand& c = fake.commands[k];
            c.targetTick = host.net().tick() + 2 + k;
            c.incarnation = life;
            c.moveZ = -127;
            c.heldBits = InputCommand::kHeldSprint;
        }
        cheater.cheat->transport->inject(fake);
        net::Inputs other;
        other.count = 1;
        other.commands[0].targetTick = host.net().tick() + 3;
        other.commands[0].incarnation = victimLife;
        other.commands[0].moveX = 127;
        cheater.cheat->transport->inject(other);
        loop.frame();
    }
    const uint32_t ticks = host.net().tick() - startTick;
    const auto& cheatFighter = *host.world.get<ArenaFighter>(cheatPawn);
    const float moved = glm::length(host.world.get<Transform>(cheatPawn)->position - cheatStart);
    check(
        moved <= cheatFighter.speed * kSprint * float(ticks + 2) / 60 + 0.25f,
        "four inputs a tick move a pawn no faster");
    check(cheater.net().state() == NetworkState::Active, "a fast sender of in-range inputs isn't punished");

    loop.run(600);   // ten seconds of autoplay
    const auto& r = host.rules();
    check(r.shots > 50 && r.hits > 10, "players fire and hit through Jolt");
    check(r.blue + r.orange > 0, "players are eliminated and score");
    check(host.net().stats().inputsUsed > 1000, "the host simulated the clients' inputs");
    // Lag compensation: the clients' shots are tested where they saw their targets.
    const auto& hs = host.net().stats();
    check(hs.shotsRewound + hs.shotsClamped > 50, "clients' shots are rewound to their view time");
    check(hs.playerHits > 10, "and hit players there");
    check(hs.shotsRefused == 0, "an honest client's view times are never refused");
    // Every shot, kill and round change reaches every client once.
    for (size_t i = 1; i < machines.size(); ++i) {
        const auto& cs = machines[i]->net().stats();
        check(cs.gameEventsReceived >= uint64_t(r.shots), "client " + std::to_string(i) + " heard every shot");
        check(cs.duplicateEvents == 0, "client " + std::to_string(i) + " got no event twice");
    }
    // Clients run no rules; after a quiet moment they show the host's state.
    for (auto& m : machines) m->rules().autoPlay = false;
    loop.run(90);
    for (size_t i = 1; i < machines.size(); ++i) {
        Machine& m = *machines[i];
        check(m.rules().blue == host.rules().blue && m.rules().orange == host.rules().orange, "clients show the score");
        bool same = true;
        for (uint16_t slot = 1; slot <= 12; ++slot) {
            const Entity a = host.pawn(slot), b = m.pawn(slot);
            if (!host.world.alive(a) || !m.world.alive(b)) {
                same = false;
                continue;
            }
            const auto& fa = *host.world.get<ArenaFighter>(a);
            const auto& fb = *m.world.get<ArenaFighter>(b);
            const auto& wa = *host.world.get<ArenaWeapon>(a);
            const auto& wb = *m.world.get<ArenaWeapon>(b);
            same = same && fa.team == fb.team && fa.kills == fb.kills && fa.deaths == fb.deaths && wa.ammo == wb.ammo &&
                   std::abs(fa.health - fb.health) < 0.5f &&
                   glm::length(host.world.get<Transform>(a)->position - m.world.get<Transform>(b)->position) < 0.05f;
        }
        check(same, "client " + std::to_string(i) + " ends on the host's state: teams, ammo, health, kills");
    }

    // ---- Spoofing that gets a client sent away ----
    {
        const float before = host.world.get<ArenaFighter>(victim)->health;
        net::GameEvent shot;
        shot.eventSeq = 1;
        shot.eventId = 32;   // arena.shot_resolved, host to client only
        shot.subject = host.net().networkId(victim);
        std::array<uint8_t, 64> payload{};
        shot.payload = std::span(payload.data(), payload.size());
        cheater.cheat->transport->inject(shot);
        loop.run(10);
        check(cheater.net().state() == NetworkState::Failed, "a client claiming a shot is sent away");
        check(
            std::abs(host.world.get<ArenaFighter>(victim)->health - before) < 0.001f ||
                host.world.get<ArenaFighter>(victim)->health > before,
            "and does no damage");
        check(!host.world.alive(host.pawn(cheatSlot)), "the cheater's pawn is gone");
    }
    // A second cheater: ownership claims, then an unknown command.
    {
        Machine late(hub, 300, jobs, scene, true);
        loop.machines.push_back(&late);
        late.go(NetworkRole::Client);
        check(
            loop.until([&] { return late.net().state() == NetworkState::Active && late.pawns() == 12; }, 300),
            "a late joiner takes the free slot");
        const uint16_t lateSlot = late.net().localPlayer();
        const Entity target = host.pawn(2);
        net::Ownership take;
        take.controlSerial = 999;
        take.entity = host.net().networkId(target);
        take.ownerSlot = lateSlot;
        take.incarnation = 99;
        late.cheat->transport->inject(take);
        loop.run(10);
        check(late.net().state() == NetworkState::Failed, "a client claiming ownership is sent away");
        check(host.net().identity(target)->ownerSlot == 2, "and the pawn keeps its owner");
        loop.machines.pop_back();
    }
    {
        Machine late(hub, 301, jobs, scene, true);
        loop.machines.push_back(&late);
        late.go(NetworkRole::Client);
        loop.until([&] { return late.net().state() == NetworkState::Active; }, 300);
        net::Command unknown;
        unknown.commandSeq = 1;
        unknown.commandId = 77;
        late.cheat->transport->inject(unknown);
        loop.run(10);
        check(late.net().state() == NetworkState::Failed, "a command this game doesn't have is a protocol error");
        loop.machines.pop_back();
    }
    {
        // Inputs far in the future, every frame for a second: disconnected.
        Machine late(hub, 302, jobs, scene, true);
        loop.machines.push_back(&late);
        late.go(NetworkRole::Client);
        loop.until([&] { return late.net().state() == NetworkState::Active; }, 300);
        for (int frame = 0; frame < 120 && late.net().state() == NetworkState::Active; ++frame) {
            net::Inputs far;
            far.count = 4;
            for (uint32_t k = 0; k < 4; ++k) far.commands[k].targetTick = host.net().tick() + 1000 + k;
            late.cheat->transport->inject(far);
            loop.frame();
        }
        check(
            late.net().state() == NetworkState::Failed && late.net().failure() == ReasonCode::RateLimited,
            "inputs kept far ahead get the sender sent away");
        check(host.net().stats().inputsAhead > 120, "and none of them were used");
        loop.machines.pop_back();
    }
    {
        // A diagonal longer than the wire allows.
        Machine late(hub, 303, jobs, scene, true);
        loop.machines.push_back(&late);
        late.go(NetworkRole::Client);
        loop.until([&] { return late.net().state() == NetworkState::Active; }, 300);
        net::Inputs bad;
        bad.commands[0].targetTick = host.net().tick() + 3;
        bad.commands[0].moveX = 127;
        bad.commands[0].moveZ = 127;
        if (late.cheat->transport->inject(bad)) {
            loop.run(10);
            check(late.net().state() == NetworkState::Failed, "an over-long move is a protocol error");
        }
        loop.machines.pop_back();
    }
    for (auto& m : machines) m->session->stop();
}

// ---- Soaks (plan Batch 10) -----------------------------------------------------------------

struct Spread {
    std::vector<double> values;
    double at(double q) {
        if (values.empty()) return 0;
        std::sort(values.begin(), values.end());
        return values[std::min(values.size() - 1, size_t(q * double(values.size())))];
    }
    double max() { return values.empty() ? 0 : *std::max_element(values.begin(), values.end()); }
};

// Every client shows the host's teams, ammo, health, kills and positions (after a quiet
// moment): the plan's "all surviving peers converge".
bool sameAsHost(Machine& host, Machine& m, float positionTolerance) {
    if (m.rules().blue != host.rules().blue || m.rules().orange != host.rules().orange) return false;
    for (uint16_t slot = 1; slot <= net::kMaxPlayers; ++slot) {
        const Entity a = host.pawn(slot), b = m.pawn(slot);
        if (host.world.alive(a) != m.world.alive(b)) return false;
        if (!host.world.alive(a)) continue;
        const auto& fa = *host.world.get<ArenaFighter>(a);
        const auto& fb = *m.world.get<ArenaFighter>(b);
        const auto& wa = *host.world.get<ArenaWeapon>(a);
        const auto& wb = *m.world.get<ArenaWeapon>(b);
        if (fa.team != fb.team || fa.kills != fb.kills || fa.deaths != fb.deaths || wa.ammo != wb.ammo ||
            std::abs(fa.health - fb.health) >= 0.5f ||
            glm::length(host.world.get<Transform>(a)->position - m.world.get<Transform>(b)->position) >=
                positionTolerance)
            return false;
    }
    return true;
}

struct SoakOptions {
    std::string name;
    net::FaultProfile faults;
    int seconds = 20;   // of play after everyone joined
    uint64_t seed = 10;
};

// A host and eleven clients play Arena by autoplay through the preset's faults for
// `seconds`: a 500 ms outage for everyone at a quarter, a player leaving at half and a
// new one joining in its place, rounds restarted by the host as they finish. Checked
// every second: at most twelve players and six a side, every client still connected
// (or, for the one that left, explicitly gone), nothing replayed from an old life.
// After the faults are cleared, every client ends on the host's state. Prints what it
// measured: network time per tick, corrections, traffic.
void soak(const World& scene, const SoakOptions& o) {
    const std::string tag = "soak " + o.name + ": ";
    net::LoopbackHubConfig config;
    config.seed = o.seed;
    config.faults = o.faults;
    net::LoopbackHub hub(config);
    JobSystem jobs(2);
    std::vector<std::unique_ptr<Machine>> machines;
    machines.push_back(std::make_unique<Machine>(hub, 100, jobs, scene, false));
    for (int i = 0; i < 11; ++i)
        machines.push_back(std::make_unique<Machine>(hub, 200 + uint64_t(i), jobs, scene, false));
    Machine& host = *machines[0];
    Loop loop{hub, {}};
    for (auto& m : machines) loop.machines.push_back(m.get());
    host.go(NetworkRole::Authority);
    for (size_t i = 1; i < machines.size(); ++i) machines[i]->go(NetworkRole::Client);
    auto allActive = [&] {
        for (Machine* m : loop.machines)
            if (m->net().state() != NetworkState::Active || m->pawns() != 12) return false;
        return true;
    };
    if (!loop.until(allActive, 1800)) {
        check(false, tag + "eleven clients join");
        return;
    }
    net::ProfileValue yes;
    yes.fields[0].u = 1;
    for (Machine* m : loop.machines) {
        m->rules().autoPlay = true;
        (void)m->net().submitCommand(kReadyToPlay, 0, yes);
    }
    check(loop.until([&] { return host.rules().phase == ArenaRules::Playing; }, 600), tag + "the round starts");

    const int frames = o.seconds * 60;
    const int outageAt = frames / 4, leaveAt = frames / 2, joinAt = frames / 2 + 180;
    std::unique_ptr<Machine> late;
    Machine* leaver = machines[5].get();
    int joinFrames = -1, rounds = 0, finishedFor = 0, shots = 0, hits = 0;   // shots and hits of past rounds
    uint64_t lastHostWork = host.net().stats().workNanos;
    Machine* watched = machines[1].get();
    uint64_t lastClientWork = watched->net().stats().workNanos, lastClientReplay = watched->net().stats().replayNanos;
    Spread hostWork, clientWork, clientReplay;
    bool capsOk = true, connectedOk = true, teamsOk = true;
    for (int frame = 0; frame < frames; ++frame) {
        if (frame == outageAt) hub.addOutage(hub.nowUs(), 500000);
        if (frame == leaveAt) {
            leaver->session->stop();
            loop.machines.erase(std::find(loop.machines.begin(), loop.machines.end(), leaver));
        }
        if (frame == joinAt) {
            late = std::make_unique<Machine>(hub, 400, jobs, scene, false);
            loop.machines.push_back(late.get());
            late->go(NetworkRole::Client);
        }
        if (late && joinFrames < 0 && late->net().state() == NetworkState::Active && late->pawns() == 12) {
            joinFrames = frame - joinAt;
            late->rules().autoPlay = true;
        }
        if (host.rules().finished && ++finishedFor == 180) {
            ++rounds;
            shots += host.rules().shots;   // a restart starts the counts again
            hits += host.rules().hits;
            (void)host.net().submitCommand(kRequestRoundRestart, 0, {});
        }
        if (!host.rules().finished) finishedFor = 0;
        loop.frame();
        const auto& hs = host.net().stats();
        hostWork.values.push_back(double(hs.workNanos - lastHostWork) / 1000);
        lastHostWork = hs.workNanos;
        const auto& cs = watched->net().stats();
        clientWork.values.push_back(double(cs.workNanos - lastClientWork - (cs.replayNanos - lastClientReplay)) / 1000);
        clientReplay.values.push_back(double(cs.replayNanos - lastClientReplay) / 1000);
        lastClientWork = cs.workNanos;
        lastClientReplay = cs.replayNanos;
        if (frame % 60 != 59) continue;
        teamsOk = teamsOk && host.pawns() <= 12 && teamCount(host.world, 0) <= kTeamSize &&
                  teamCount(host.world, 1) <= kTeamSize;
        for (Machine* m : loop.machines) {
            if (m == &host) continue;
            capsOk = capsOk && m->pawns() <= 12;
            // Joining takes a few seconds at most; after that a client is connected.
            const bool joining = m == late.get() && joinFrames < 0 && frame - joinAt < 1800;
            connectedOk = connectedOk && (joining || m->net().state() == NetworkState::Active);
        }
        capsOk = capsOk && hs.admitted <= 11 && hub.stats().poolExhausted == 0;
    }
    check(teamsOk, tag + "never more than twelve players or six a side");
    check(connectedOk, tag + "every client stays connected through the faults and the outage");
    check(capsOk, tag + "no client has more than twelve pawns; the hub's packet pools never run out");
    check(joinFrames >= 0, tag + "a new player joins in the leaver's place");
    check(
        host.net().stats().admitted == 11 && host.pawns() == 12, tag + "the leaver's slot is taken by the new player");
    const auto& hs = host.net().stats();
    check(hs.shotsRefused == 0, tag + "no honest shot is refused");
    check(hs.malformed == 0 && hs.rejected == 0, tag + "nothing malformed, nobody rejected");

    // Traffic recovers: every client converges on the host's state.
    hub.setFaults({});
    for (Machine* m : loop.machines) m->rules().autoPlay = false;
    loop.run(240);
    for (Machine* m : loop.machines) {
        if (m == &host) continue;
        check(
            sameAsHost(host, *m, 0.05f), tag + "client " + std::to_string(m->net().localPlayer()) +
                                             " ends on the host's state once traffic recovers");
        check(m->net().stats().duplicateEvents == 0, tag + "no event shown twice");
    }
    if (late)
        check(late->net().stats().gameEventsReceived < hs.gameEventsSent, tag + "the late joiner gets no old events");

    // Traffic: what the host sent each client over the run.
    std::vector<net::NetworkPeerInfo> peers;
    host.net().peerInfo(peers);
    const double seconds = double(hub.nowUs()) / 1e6;
    double sentHigh = 0, sentSum = 0;
    for (const auto& p : peers) {
        const double kib = double(p.bytesSent) / 1024 / seconds;
        sentHigh = std::max(sentHigh, kib);
        sentSum += kib;
    }
    const auto& cs = watched->net().stats();
    const auto hubStats = hub.stats();
    std::printf(
        "%s%d s, %d rounds restarted, shots %d hits %d | host network p50 %.0f p95 %.0f p99 %.0f max %.0f us/frame | "
        "client network p50 %.0f p95 %.0f p99 %.0f max %.0f us, replay p95 %.0f max %.0f us | client corrections %llu "
        "(max %.3f m, %llu resets) | host out per client %.1f KiB/s (max), %.1f KiB/s total | late join %.2f s | "
        "control queue high %u B | hub packets in flight high %u | memory host %.2f MiB, client %.2f MiB, %u objects\n",
        tag.c_str(), o.seconds, rounds, shots + host.rules().shots, hits + host.rules().hits, hostWork.at(0.5),
        hostWork.at(0.95), hostWork.at(0.99), hostWork.max(), clientWork.at(0.5), clientWork.at(0.95),
        clientWork.at(0.99), clientWork.max(), clientReplay.at(0.95), clientReplay.max(),
        (unsigned long long)cs.corrections, cs.maxCorrection, (unsigned long long)cs.predictionResets, sentHigh,
        sentSum, joinFrames / 60.0, hs.controlQueueHigh, hubStats.packetsInFlightHigh,
        double(host.net().memoryBytes()) / 1048576, double(watched->net().memoryBytes()) / 1048576,
        host.net().objectCount());
    check(
        host.net().memoryBytes() <= 32u << 20 && watched->net().memoryBytes() <= 32u << 20,
        tag + "the session's buffers stay under 32 MiB");
    for (Machine* m : loop.machines) m->session->stop();
}

// Twelve seconds of no traffic at all: every client gives up with Timeout (no endless
// connecting screen), the host lets every slot go and keeps listening, and new players
// join and play again.
void severeOutage(const World& scene) {
    net::LoopbackHubConfig config;
    config.seed = 12;
    config.faults = net::findFaultPreset("cafe")->profile;
    net::LoopbackHub hub(config);
    JobSystem jobs(2);
    Machine host(hub, 100, jobs, scene, false);
    std::vector<std::unique_ptr<Machine>> clients;
    for (int i = 0; i < 3; ++i)
        clients.push_back(std::make_unique<Machine>(hub, 200 + uint64_t(i), jobs, scene, false));
    Loop loop{hub, {&host}};
    for (auto& c : clients) loop.machines.push_back(c.get());
    host.go(NetworkRole::Authority);
    for (auto& c : clients) c->go(NetworkRole::Client);
    check(
        loop.until(
            [&] {
                for (auto& c : clients)
                    if (c->net().state() != NetworkState::Active || c->pawns() != 4) return false;
                return true;
            },
            600),
        "outage: three clients join");
    hub.addOutage(hub.nowUs(), 12000000);
    int failedAt = -1;
    for (int frame = 0; frame < 13 * 60; ++frame) {
        loop.frame();
        bool allFailed = true;
        for (auto& c : clients) allFailed = allFailed && c->net().state() == NetworkState::Failed;
        if (allFailed && failedAt < 0) failedAt = frame;
    }
    check(failedAt >= 0 && failedAt <= 12 * 60, "outage: every client gives up within the outage, not later");
    for (auto& c : clients)
        check(c->net().failure() == ReasonCode::Timeout, "outage: a client that hears nothing fails with Timeout");
    check(
        host.net().state() == NetworkState::Active && host.net().stats().admitted == 0 && host.pawns() == 1,
        "outage: the host lets every slot go, keeps its own player and keeps listening");
    // The clients' players stop Play; new ones join the same host.
    for (auto& c : clients) c->session->stop();
    loop.machines = {&host};
    std::vector<std::unique_ptr<Machine>> again;
    for (int i = 0; i < 3; ++i) {
        again.push_back(std::make_unique<Machine>(hub, 300 + uint64_t(i), jobs, scene, false));
        loop.machines.push_back(again.back().get());
        again.back()->go(NetworkRole::Client);
    }
    check(
        loop.until(
            [&] {
                for (auto& c : again)
                    if (c->net().state() != NetworkState::Active || c->pawns() != 4) return false;
                return true;
            },
            900),
        "outage: new players join the host afterwards");
    loop.run(120);
    for (auto& c : again) check(sameAsHost(host, *c, 0.05f), "outage: and show the host's state");
    for (Machine* m : loop.machines) m->session->stop();
}

// A client that stops sending: two ticks of its last input with fire off, then standing.
void missingInput(const World& scene) {
    net::LoopbackHub hub;
    JobSystem jobs(2);
    Machine host(hub, 100, jobs, scene, false), client(hub, 200, jobs, scene, true);
    Loop loop{hub, {&host, &client}};
    host.go(NetworkRole::Authority);
    client.go(NetworkRole::Client);
    check(
        loop.until([&] { return client.net().state() == NetworkState::Active && client.pawns() == 2; }, 300), "joined");
    net::ProfileValue yes;
    yes.fields[0].u = 1;
    check(host.net().submitCommand(kReadyToPlay, 0, yes).ok(), "host ready");
    check(client.net().submitCommand(kReadyToPlay, 0, yes).ok(), "client ready");
    loop.until([&] { return host.rules().phase == ArenaRules::Playing; }, 120);
    const Entity pawn = host.pawn(2);
    // The client's own inputs are replaced by "walk forward" for a second, then nothing.
    auto& transport = *client.cheat->transport;
    transport.filter = [](std::span<const uint8_t> bytes) {
        net::MessageHeader h;
        return !(net::decodeHeader(bytes, h) && h.kind == net::MessageKind::Inputs);
    };
    loop.run(70);   // past respawn protection and the start of the round
    for (int frame = 0; frame < 60; ++frame) {
        net::Inputs walk;
        walk.commands[0].targetTick = host.net().tick() + 3;
        walk.commands[0].incarnation = host.net().identity(pawn)->incarnation;
        walk.commands[0].moveZ = -127;
        walk.commands[0].heldBits = InputCommand::kHeldFire;
        transport.inject(walk);
        loop.frame();
    }
    const float walked = glm::length(host.world.get<CharacterController>(pawn)->desiredVelocity);
    check(walked > 1, "the host walks the pawn by its inputs");
    const uint64_t fallbacks = host.net().stats().inputFallbacks;
    loop.run(10);   // the last few sent are still on their way
    check(host.net().stats().inputFallbacks >= fallbacks + 4, "missing inputs fall back");
    check(
        glm::length(host.world.get<CharacterController>(pawn)->desiredVelocity) < 0.001f,
        "after two ticks without input the pawn stands still");
    check(
        !(host.world.get<ArenaFighter>(pawn)->input.heldBits & InputCommand::kHeldFire),
        "and fire is never held for it");
    host.session->stop();
    client.session->stop();
}

// ---- Animated bodies (AN6) -----------------------------------------------------------------

// One run: the client walks its pawn for a second, then stops. The pawns' prefab gives
// each an animated body (its "Body" part, Content/Animation/fighter.swanim on the CC0
// mannequin) whose graph Arena's presentation drives from what the host already has;
// without graphs, every Body's AnimationGraph is switched off. Returns the traffic.
struct BodyRun {
    int moveFrame = -1, idleFrame = -1;   // frames after walking started / stopped
    uint64_t hostMessages = 0, hostSnapshotBytes = 0, clientMessages = 0, clientBytes = 0, delivered = 0;
};

Entity bodyOf(World& world, Entity pawn) {
    Entity body;
    world.each<const Parent, const AnimationGraph>([&](Entity part, const Parent& p, const AnimationGraph&) {
        if (p.entity == pawn) body = part;
    });
    return body;
}

BodyRun animatedBodyRun(const World& scene, Assets& assets, bool graphs) {
    BodyRun result;
    net::LoopbackHub hub;
    JobSystem jobs(2);
    Machine host(hub, 100, jobs, scene, false), client(hub, 200, jobs, scene, true);
    host.session->setAssets(&assets);
    client.session->setAssets(&assets);
    Loop loop{hub, {&host, &client}};
    host.go(NetworkRole::Authority);
    client.go(NetworkRole::Client);
    check(
        loop.until([&] { return client.net().state() == NetworkState::Active && client.pawns() == 2; }, 300),
        "bodies: joined");
    net::ProfileValue yes;
    yes.fields[0].u = 1;
    check(host.net().submitCommand(kReadyToPlay, 0, yes).ok(), "bodies: host ready");
    check(client.net().submitCommand(kReadyToPlay, 0, yes).ok(), "bodies: client ready");
    loop.until([&] { return host.rules().phase == ArenaRules::Playing; }, 120);
    const Entity pawn = host.pawn(2);
    const Entity body = bodyOf(host.world, pawn);
    check(body.valid(), "bodies: the Net Player prefab has an animated Body");
    if (!graphs)
        for (Machine* m : {&host, &client})
            m->world.each<AnimationGraph>([](AnimationGraph& graph) { graph.enabled = false; });
    auto& transport = *client.cheat->transport;
    transport.filter = [](std::span<const uint8_t> bytes) {
        net::MessageHeader h;
        return !(net::decodeHeader(bytes, h) && h.kind == net::MessageKind::Inputs);
    };
    loop.run(70);   // past respawn protection
    auto state = [&] { return host.session->animation()->state(body); };
    if (graphs) check(state() == "Idle", "bodies: a standing fighter is Idle (" + state() + ")");
    if (graphs) {
        bool cubes = false;
        host.world.each<const Parent, const MeshRenderer>(
            [&](const Parent& p, const MeshRenderer& mesh) { cubes = cubes || (p.entity == pawn && mesh.visible); });
        check(!cubes, "bodies: the animated body replaces the cube parts");
    }
    for (int frame = 0; frame < 60; ++frame) {
        net::Inputs walk;
        walk.commands[0].targetTick = host.net().tick() + 3;
        walk.commands[0].incarnation = host.net().identity(pawn)->incarnation;
        walk.commands[0].moveZ = -127;
        transport.inject(walk);
        loop.frame();
        if (graphs && result.moveFrame < 0 && state() == "Move") result.moveFrame = frame;
    }
    for (int frame = 0; frame < 60; ++frame) {
        loop.frame();
        if (graphs && result.idleFrame < 0 && state() == "Idle") result.idleFrame = frame;
    }
    result.hostMessages = host.net().stats().messagesSent;
    result.hostSnapshotBytes = host.net().stats().snapshotBytesSent;
    result.clientMessages = client.net().stats().messagesSent;
    result.clientBytes = client.net().stats().bytesReceived;
    result.delivered = hub.stats().delivered;
    host.session->stop();
    client.session->stop();
    return result;
}

// driveCharacterGraph's conventions: velocity in the character's own space, pitch in degrees.
void characterParameters(const fs::path& game) {
    const fs::path content = fs::temp_directory_path() / "shockwave-arena-parameters";
    fs::create_directories(content);
    std::ofstream(content / "c.swanim") << "swanim 1\nparam speed float 0\nparam move_x float 0\nparam move_z float 0\n"
                                           "param aim_pitch float 0\nparam alive bool true\nparam fire trigger\n"
                                           "state Idle clip \"Survey\" loop\nstart Idle\n";
    Assets assets;
    assets.setContentRoot(content);
    auto fox = std::make_shared<ModelAsset>();
    std::string error;
    check(loadModel(game / "../Sample/Content/models/Fox.glb", fox->data, error), "Fox.glb loads: " + error);
    const ModelHandle model = assets.addModel("models/Fox.glb", fox);
    World world;
    JobSystem jobs(1);
    AnimationWorld animation(world, &assets, jobs);
    const Entity e = world.create();
    world.add<Transform>(e);
    world.add<ModelRenderer>(e, {model});
    world.add<AnimationGraph>(e, {"c.swanim", true});
    animation.update(0.0);
    CharacterAnimationInput in;
    in.yaw = glm::radians(90.0f);   // facing -X
    in.pitch = 0.5f;
    in.velocity = {-2.0f, 0.3f, 1.0f};   // 2 m/s forward, 1 m/s to the left (+Z is its left)
    in.alive = false;
    in.firing = true;
    driveCharacterGraph(animation, e, in);
    check(std::abs(animation.param(e, "move_z") - 2.0f) < 1e-4f, "move_z is forward speed");
    check(std::abs(animation.param(e, "move_x") + 1.0f) < 1e-4f, "move_x is rightward speed");
    check(std::abs(animation.param(e, "speed") - std::sqrt(5.0f)) < 1e-4f, "speed is horizontal");
    check(std::abs(animation.param(e, "aim_pitch") - glm::degrees(0.5f)) < 1e-3f, "aim_pitch is in degrees");
    check(animation.param(e, "alive") == 0 && animation.param(e, "fire") == 1, "bools and triggers");
    std::error_code ec;
    fs::remove_all(content, ec);
}

void animatedBodies(const World& scene, const fs::path& game, Assets& assets) {
    characterParameters(game);
    const BodyRun plain = animatedBodyRun(scene, assets, false);
    const BodyRun animated = animatedBodyRun(scene, assets, true);
    std::printf(
        "bodies: Move after %d frames, Idle %d frames after stopping; %llu packets either way\n", animated.moveFrame,
        animated.idleFrame, static_cast<unsigned long long>(animated.delivered));
    check(
        animated.moveFrame >= 0 && animated.moveFrame <= 30,
        "bodies: a walking fighter's graph is in Move within 0.5 s (frame " + std::to_string(animated.moveFrame) + ")");
    check(
        animated.idleFrame >= 0 && animated.idleFrame <= 30,
        "bodies: and back to Idle within 0.5 s of stopping (frame " + std::to_string(animated.idleFrame) + ")");
    check(
        animated.hostMessages == plain.hostMessages && animated.hostSnapshotBytes == plain.hostSnapshotBytes &&
            animated.clientMessages == plain.clientMessages && animated.clientBytes == plain.clientBytes &&
            animated.delivered == plain.delivered,
        "bodies: graphs send nothing new (host " + std::to_string(plain.hostMessages) + "/" +
            std::to_string(animated.hostMessages) + " messages, " + std::to_string(plain.hostSnapshotBytes) + "/" +
            std::to_string(animated.hostSnapshotBytes) + " snapshot bytes; " + std::to_string(plain.delivered) + "/" +
            std::to_string(animated.delivered) + " packets)");
}

// ---- Frame rate --------------------------------------------------------------------------------

// The offline rules with the local sampler, at one frame rate: fire held for five seconds,
// one reload press, and a jump press, on the same 360 ticks.
struct Result {
    int shots = 0, ammo = 0, reloads = 0, jumps = 0, commandsWithReload = 0;
};

Result playAt(double fps) {
    World world;
    const Entity rules = world.create();
    ArenaRules settings;
    world.add<ArenaRules>(rules, settings);
    const Entity floor = world.create();
    world.add<Transform>(floor, {{0, -.5f, 0}});
    Collider ground;
    ground.halfExtents = {20, .5f, 20};
    world.add<Collider>(floor, ground);
    const Entity player = world.create();
    world.add<Transform>(player, {{0, .05f, 0}});
    world.add<CharacterController>(player);
    ArenaFighter human;
    human.player = true;
    human.team = 0;
    world.add<ArenaFighter>(player, human);
    ArenaWeapon gun;
    gun.magazine = 6;
    world.add<ArenaWeapon>(player, gun);
    JobSystem jobs(1);
    PhysicsWorld physics(world, jobs, nullptr);
    ArenaSim sim{world, physics, rules, 60, nullptr, {}};
    sim.startRound();
    Result result;
    sim.hooks.reloaded = [&](Entity) { ++result.reloads; };
    InputSampler sampler;
    SimulationClock clock;
    const double tick = 1.0 / 60;
    int ticks = 0;
    double t = 0;
    bool pressedReload = false, pressedJump = false;
    while (ticks < 360) {
        const double frame = 1.0 / fps;
        t += frame;
        InputFrame raw;
        raw.fire = t < 5.0;
        raw.look = {3, 0};   // turning: aim changes every frame
        // One press of each, early, on whatever frame gets there first.
        if (!pressedJump && t >= 0.2) raw.jumpPressed = pressedJump = true;
        if (!pressedReload && t >= 0.5) raw.reloadPressed = pressedReload = true;
        sampler.collect(raw, 0.1f);
        const int run = clock.advance(frame, frame, tick).ticks;
        for (int i = 0; i < run && ticks < 360; ++i, ++ticks) {
            InputCommand c = sampler.next(0);
            result.commandsWithReload += (c.pressedBits & InputCommand::kPressedReload) != 0;
            result.jumps += (c.pressedBits & InputCommand::kPressedJump) != 0;
            world.get<ArenaFighter>(player)->input = c;
            sim.stepControls(float(tick));
            physics.step(tick);
            sim.stepCombat();
        }
    }
    result.shots = world.get<ArenaRules>(rules)->shots;
    result.ammo = world.get<ArenaWeapon>(player)->ammo;
    return result;
}

void frameRateIndependence() {
    const Result base = playAt(60);
    check(base.shots > 10 && base.reloads >= 2, "the reference run fires and reloads");
    check(base.commandsWithReload == 1 && base.jumps == 1, "each press reaches exactly one command");
    for (double fps : {24.0, 30.0, 144.0, 240.0, 1000.0}) {
        const Result r = playAt(fps);
        const std::string at = " at " + std::to_string(int(fps)) + " fps";
        check(r.commandsWithReload == 1 && r.jumps == 1, "one reload and one jump" + at);
        // Fire is held in whole frames, so its end may move by a frame at low rates.
        check(std::abs(r.shots - base.shots) <= 1, "the same shots" + at);
        check(r.reloads == base.reloads, "the same reloads" + at);
    }
    // Several ticks in one frame (catch-up) still give a press to only the first.
    InputSampler sampler;
    InputFrame raw;
    raw.reloadPressed = true;
    sampler.collect(raw, 0.1f);
    int presses = 0;
    for (int i = 0; i < 5; ++i) presses += (sampler.next(0).pressedBits & InputCommand::kPressedReload) != 0;
    check(presses == 1, "catch-up ticks don't replay a press");
    // A frame with no tick keeps the press for the next one.
    sampler.collect(InputFrame{.jumpPressed = true}, 0.1f);
    sampler.collect(InputFrame{}, 0.1f);
    check((sampler.next(0).pressedBits & InputCommand::kPressedJump) != 0, "a press survives a frame without ticks");
    // Menus: neutral, and presses are dropped.
    sampler.collect(InputFrame{.moveX = 1, .fire = true, .reloadPressed = true, .active = false}, 0.1f);
    const InputCommand menu = sampler.next(0);
    check(menu.moveX == 0 && menu.heldBits == 0 && menu.pressedBits == 0, "an inactive frame is neutral");
    // Diagonals are normalized onto the wire's circle.
    sampler.collect(InputFrame{.moveX = 1, .moveZ = 1}, 0.1f);
    check(!sampler.next(0).invalid(), "a diagonal stays within the wire's limit");
}

}   // namespace

// arena_network_test [Games/Arena] [--soak clean|cafe|poor|hostile|throttled|all [seconds]] [--seed n]
// Without --soak: the twelve-player, cheating, missing-input and frame-rate tests. With it:
// only the soaks, each preset for `seconds` (default 20) of play, and the 12 s outage.
// --seed changes the soaks' fault pattern (default 10); the nightly CI job passes its run
// number, and the seed is printed so a failure can be replayed.
// ---- Smart bots (AI5) ----------------------------------------------------------------------

// The host's own check of a client's command: the message decodes, field ranges and all,
// and the command keeps InputCommand's rules (NetworkInput.cpp rejects one that doesn't).
bool passesHostValidation(const InputCommand& c) {
    net::Inputs inputs;
    inputs.count = 1;
    inputs.commands[0] = c;
    std::array<uint8_t, 512> buffer{};
    uint32_t written = 0;
    if (!net::encodeMessage(net::MessageBody(inputs), net::Nonce{}, 1, buffer, written)) return false;
    net::DecodeOptions options;
    options.checkDelivery = false;
    net::DecodedMessage decoded;
    if (!net::decodeMessage(std::span<const uint8_t>(buffer.data(), written), options, decoded)) return false;
    const auto* back = std::get_if<net::Inputs>(&decoded.body);
    return back && back->count == 1 && back->commands[0] == c && !back->commands[0].invalid();
}

// A bot's intent as a command walks where the intent says, whatever way it faces.
void botCommands() {
    int bad = 0, off = 0;
    for (int i = 0; i < 72; ++i)
        for (int j = 0; j < 24; ++j) {
            AIBotIntent intent;
            const float a = glm::radians(float(i) * 5.0f + 0.3f);
            intent.move = glm::vec3(std::sin(a), 0, std::cos(a));
            intent.yaw = glm::radians(float(j) * 15.0f - 180.0f + 0.7f);
            intent.pitch = glm::radians(float(j) * 7.0f - 80.0f);
            intent.fire = j % 2 == 0;
            intent.sprint = j % 3 == 0;
            const InputCommand c = aiBotCommand(intent, 7, j % 5 == 0);
            if (!passesHostValidation(c)) ++bad;
            if (glm::length(commandMoveDirection(c) - intent.move) > 0.02f) ++off;
            if (std::abs(commandPitch(c) - std::clamp(intent.pitch, -1.5533f, 1.5533f)) > 1e-3f) ++off;
        }
    check(bad == 0, "every bot command passes the host's command validation (" + std::to_string(bad) + " didn't)");
    check(off == 0, "a bot command walks and looks where its intent says (" + std::to_string(off) + " off)");
    const InputCommand still = aiBotCommand(AIBotIntent{}, 3);
    check(still.moveX == 0 && still.moveZ == 0 && still.heldBits == 0, "standing still holds nothing");
}

struct BotRun {
    Entity bot;
    float startZ = 0, furthest = 0;
    double reachedAt = -1;
    int commands = 0, invalid = 0;
};

// One bot, the host's pawn unseen by it (no AIPerceivable): no human in its way. It must
// cross to the far side within 30 s of play, every command it sends passing the host's
// validation. With a client too, the client sees it walk as a replicated player.
void smartBots(const World& scene, const fs::path& game, Assets& assets) {
    botCommands();
    gameKeys() = {{"arena_smart_bots", "true"}};
    World oneBot(scene);
    oneBot.each<ArenaRules>([](ArenaRules& r) { r.matchBots = 1; });

    for (const bool withClient : {false, true}) {
        const std::string label = withClient ? "with a client: " : "host alone: ";
        net::LoopbackHub hub;
        JobSystem jobs(2);
        Machine host(hub, 100, jobs, oneBot, false), client(hub, 200, jobs, oneBot, false);
        host.session->setAssets(&assets);
        client.session->setAssets(&assets);
        Loop loop{hub, {&host}};
        if (withClient) loop.machines.push_back(&client);
        host.go(NetworkRole::Authority);
        if (withClient) client.go(NetworkRole::Client);
        BotRun run;
        host.world.each<const ArenaFighter>([&](Entity e, const ArenaFighter& f) {
            if (f.bot) run.bot = e;
        });
        check(host.world.alive(run.bot), label + "the host adds the match's one bot");
        if (!host.world.alive(run.bot)) continue;
        check(host.session->navigation()->navMesh() != nullptr, label + "the match scene has a navigation mesh");
        check(
            !host.world.has<ArenaFighter>(run.bot) || host.world.get<ArenaFighter>(run.bot)->slot == 0,
            label + "the bot takes no player slot of a person");
        const Entity human = host.pawn(1);
        if (host.world.alive(human)) host.world.remove<AIPerceivable>(human);
        if (withClient)
            check(
                loop.until([&] { return client.net().state() == NetworkState::Active && client.pawns() == 2; }, 300),
                label + "the client joins");
        net::ProfileValue yes;
        yes.fields[0].u = 1;
        check(host.net().submitCommand(kReadyToPlay, 0, yes).ok(), label + "host ready");
        if (withClient) check(client.net().submitCommand(kReadyToPlay, 0, yes).ok(), label + "client ready");
        loop.until([&] { return host.rules().phase == ArenaRules::Playing; }, 120);
        check(host.rules().phase == ArenaRules::Playing, label + "the round starts");
        const glm::vec3 start = host.world.get<Transform>(run.bot)->position;
        // The far side: the other team's spawn line, 22 m away across the cover.
        const float far = start.z < 0 ? 1.0f : -1.0f;
        run.startZ = start.z;
        Entity seen;   // the bot on the client
        float clientStart = 0, clientFurthest = 0;
        for (int tick = 0; tick < 30 * 60 && run.reachedAt < 0; ++tick) {
            loop.frame();
            const auto& f = *host.world.get<ArenaFighter>(run.bot);
            ++run.commands;
            if (!passesHostValidation(f.input)) ++run.invalid;
            const float z = host.world.get<Transform>(run.bot)->position.z;
            run.furthest = std::max(run.furthest, (z - run.startZ) * far);
            if (z * far > 8.0f) run.reachedAt = double(tick + 1) / 60.0;
            if (withClient) {
                if (!client.world.alive(seen))
                    client.world.each<const ArenaFighter>([&](Entity e, const ArenaFighter& cf) {
                        if (cf.bot) {
                            seen = e;
                            clientStart = client.world.get<Transform>(e)->position.z;
                        }
                    });
                if (client.world.alive(seen))
                    clientFurthest =
                        std::max(clientFurthest, (client.world.get<Transform>(seen)->position.z - clientStart) * far);
            }
        }
        std::printf(
            "smart bot (%s): crossed %.1f m, %s, %d commands\n", withClient ? "with a client" : "host alone",
            double(run.furthest),
            run.reachedAt >= 0 ? ("far side at " + std::to_string(run.reachedAt) + " s").c_str()
                               : "never reached the far side",
            run.commands);
        check(
            run.reachedAt >= 0 && run.reachedAt <= 30.0,
            label + "the bot reaches the far side within 30 s of play (got " + std::to_string(run.furthest) + " m)");
        check(
            run.invalid == 0, label + "every command the bot sent passes the host's validation (" +
                                  std::to_string(run.invalid) + " of " + std::to_string(run.commands) + " didn't)");
        if (withClient) {
            check(client.world.alive(seen), "the client has the bot, as a player pawn owned by nobody");
            check(
                clientFurthest > 10.0f,
                "the client sees the bot walk across (" + std::to_string(clientFurthest) + " m)");
            check(
                client.net().stats().rejected == 0 && host.net().stats().rejected == 0 &&
                    client.net().stats().malformed == 0 && host.net().stats().malformed == 0,
                "nothing was rejected or malformed either way");
        }
        host.session->stop();
        if (withClient) client.session->stop();
    }
    // No new network types: Arena's registry is what it was before bots (if you change
    // Arena's network types on purpose, update this digest).
    std::string digest;
    for (const uint8_t b : registry().schemaDigest()) {
        char hex[3];
        std::snprintf(hex, sizeof hex, "%02x", b);
        digest += hex;
    }
    check(
        // DS2 added engine.destructible.v1 and engine.destructible_broken to every registry.
        digest == "1d2fe09a48ab8cc0d265d5e1c6d3779db0a573344e590e5975f6412aa4f74bf2",
        "bots add no network types: Arena's registry digest is unchanged (" + digest + ")");
    gameKeys().clear();
    (void)game;
}

int main(int argc, char** argv) {
    const fs::path game = argc > 1 && argv[1][0] != '-' ? fs::path(argv[1]) : fs::path("Games/Arena");
    std::string soakName;
    int soakSeconds = 20;
    uint64_t soakSeed = SoakOptions{}.seed;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--soak" && i + 1 < argc) {
            soakName = argv[++i];
            if (i + 1 < argc && argv[i + 1][0] != '-') soakSeconds = std::max(1, std::atoi(argv[++i]));
        } else if (std::string(argv[i]) == "--seed" && i + 1 < argc) {
            soakSeed = std::strtoull(argv[++i], nullptr, 10);
        }
    }
    if (!soakName.empty()) std::printf("soaks with seed %llu\n", static_cast<unsigned long long>(soakSeed));
    registerTypes();
    net::registerNetworkComponents();
    registerAnimationComponents();   // the prefabs' Body parts
    registerNavigationComponents();   // the scenes' NavMeshSettings (AI5's bots walk the mesh)
    registerAIComponents();
    Assets assets;
    {
        // The fighters' bodies (Net Player's "Body"), for the animated-body runs.
        auto mannequin = std::make_shared<ModelAsset>();
        std::string error;
        check(
            loadModel(game / "Content/models/Mannequin.glb", mannequin->data, error), "Mannequin.glb loads: " + error);
        assets.addModel("models/Mannequin.glb", mannequin);
        assets.setContentRoot(game / "Content");
    }
    prefabs().setup(game / "Content", &assets);
    World scene;
    try {
        if (!loadArenaScene(game, "arena-mp.swscene", assets, scene)) {
            check(false, "the multiplayer scene loads");
        } else if (!soakName.empty()) {
            std::vector<SoakOptions> soaks;
            for (const net::FaultPreset& preset : net::faultPresets())
                if (soakName == "all" || soakName == preset.name)
                    soaks.push_back({preset.name, preset.profile, soakSeconds, soakSeed});
            if (soakName == "all" || soakName == "throttled") {
                // cafe, with each direction of each connection held to 64 KiB/s: the plan's
                // per-peer budget for twelve players.
                SoakOptions throttled{"throttled", net::findFaultPreset("cafe")->profile, soakSeconds, soakSeed};
                throttled.faults.bytesPerSecond = 64 * 1024;
                soaks.push_back(throttled);
            }
            check(!soaks.empty() || soakName == "outage", "--soak names a preset, throttled, outage or all");
            for (const SoakOptions& o : soaks) soak(scene, o);
            if (soakName == "all" || soakName == "outage") severeOutage(scene);
        } else {
            twelvePlayers(scene);
            missingInput(scene);
            smartBots(scene, game, assets);
            animatedBodies(scene, game, assets);
        }
        if (soakName.empty()) frameRateIndependence();
    } catch (const std::exception& e) {
        check(false, std::string("exception: ") + e.what());
    }
    if (failures) {
        std::fprintf(stderr, "network_arena: %d of %d check(s) failed\n", failures, checks);
        return 1;
    }
    std::printf("network_arena: %d checks passed\n", checks);
    return 0;
}
