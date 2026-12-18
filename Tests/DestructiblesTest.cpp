// DS2 without a GPU (docs/Destruction.md): damage below health leaves a prop standing;
// reaching it breaks it (collider off, so a ray passes through; hidden; min(pieces,
// max_pieces) pieces that fall); cosmetic_bodies 0 still breaks it with no pieces; a save
// made after the break loads broken, with no pieces; --check's rules; and two peers over a
// LoopbackHub: the host's break shows on the client the tick the event arrives (a network
// prop and a decorative one), a client's damage does nothing, and a client that joins
// afterwards sees the prop gone.
#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Destructible.h>
#include <Engine/EntityRef.h>
#include <Engine/PhysicsComponents.h>
#include <GameFramework/Destructibles.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/NetworkPump.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/SaveGame.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replication.h>
#include <Navigation/NavComponents.h>
#include <Network/LoopbackServices.h>
#include <Physics/Physics.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;
using net::NetworkRole;
using net::NetworkState;

namespace {

int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

// A fractured crate: three boxes of different sizes, each its own mesh and node.
std::shared_ptr<ModelAsset> crateModel() {
    auto model = std::make_shared<ModelAsset>();
    const float sizes[3] = {0.4f, 0.25f, 0.1f};
    for (int i = 0; i < 3; ++i) {
        ModelMesh mesh;
        mesh.name = "piece" + std::to_string(i);
        for (int c = 0; c < 8; ++c) {
            Vertex v;
            v.position =
                glm::vec3(c & 1 ? sizes[i] : -sizes[i], c & 2 ? sizes[i] : -sizes[i], c & 4 ? sizes[i] : -sizes[i]);
            mesh.data.vertices.push_back(v);
        }
        mesh.data.indices = {0, 1, 2};
        model->data.meshes.push_back(mesh);
        ModelNode node;
        node.name = mesh.name;
        node.local = node.world = glm::translate(glm::mat4(1.0f), glm::vec3(float(i) * 0.3f - 0.3f, 0, 0));
        node.meshes = {uint32_t(i)};
        model->data.nodes.push_back(node);
        model->meshes.push_back(MeshHandle{});
    }
    return model;
}

struct Fixture {
    Assets assets;
    ModelHandle pieces, intact, cracked, dented;   // the last three: a barrel's stages (DS3)
    Fixture() {
        pieces = assets.addModel("crate-pieces.glb", crateModel());
        intact = assets.addModel("barrel.glb", crateModel());
        cracked = assets.addModel("barrel-cracked.glb", crateModel());
        dented = assets.addModel("barrel-dented.glb", crateModel());
    }
};

Entity addProp(World& world, const char* name, glm::vec3 at, ModelHandle pieces, const char* networkKey);

// A barrel with two damage stages (DS3), a network object, away from the test rays.
Entity addBarrel(World& world, const Fixture& f) {
    const Entity e = addProp(world, "Barrel", {-6, 1, 0}, f.pieces, "barrel");
    world.add<ModelRenderer>(e, {.model = f.intact});
    Destructible& d = *world.get<Destructible>(e);
    d.health = 50;
    d.stage1Below = 40;
    d.stage1Model = f.cracked;
    d.stage2Below = 20;
    d.stage2Model = f.dented;
    return e;
}

Entity addProp(World& world, const char* name, glm::vec3 at, ModelHandle pieces, const char* networkKey) {
    const Entity e = world.create();
    world.add<Name>(e, {name});
    world.add<Transform>(e, {at});
    world.add<Collider>(e, {.halfExtents = {0.5f, 0.5f, 0.5f}});
    world.add<MeshRenderer>(e);
    world.add<NavModifier>(e, {NavModifier::Mode::Ignore});
    Destructible d;
    d.pieces = pieces;
    d.maxPieces = 2;
    world.add<Destructible>(e, d);
    if (networkKey) {
        net::NetworkObject object;
        object.key = networkKey;
        object.profile = "engine.destructible.v1";
        object.mode = net::NetworkObject::Mode::Static;
        world.add<net::NetworkObject>(e, object);
    }
    return e;
}

void makeScene(World& world, ModelHandle pieces) {
    const Entity ground = world.create();
    world.add<Name>(ground, {"Ground"});
    world.add<Transform>(ground);
    world.add<Collider>(ground, {.halfExtents = {20, 0.5f, 20}});
    addProp(world, "Crate", {0, 1, 0}, pieces, "crate");
    addProp(world, "Glass", {4, 1, 0}, pieces, nullptr);   // decorative
}

// Runs whatever the test queued, inside the next fixed tick.
struct Mode final : GameMode {
    std::function<void(GameContext&)>* next;
    explicit Mode(std::function<void(GameContext&)>* n) : next(n) {}
    void fixedUpdate(GameContext& game, double) override {
        if (*next) {
            auto run = std::move(*next);
            *next = nullptr;
            run(game);
        }
    }
};
struct Instance final : GameInstance {
    std::function<void(GameContext&)> next;
    std::unique_ptr<GameMode> createGameMode(const World&) override { return std::make_unique<Mode>(&next); }
};

size_t pieceEntities(World& world) {
    size_t n = 0;
    world.each<const DestructiblePiece>([&](Entity, const DestructiblePiece&) { ++n; });
    return n;
}

bool rayHits(PlaySession& session, Entity e) {
    const auto hit = session.physics()->raycast({0, 1, -5}, {0, 0, 1}, 20, kNullEntity);
    return hit && hit->entity == e;
}

void offline(JobSystem& jobs) {
    Fixture f;
    World world;
    makeScene(world, f.pieces);
    const Entity crate = findEntity(world, "Crate").entity();
    Instance instance;
    PlaySession session(world, jobs, instance);
    session.setAssets(&f.assets);
    session.setAudioDevice(false);
    session.setCosmeticBodies(64);
    session.start();
    session.update(1.0 / 60);
    check(rayHits(session, crate), "a ray hits the standing crate");

    bool broke = true;
    instance.next = [&](GameContext& game) { broke = damageDestructible(game, crate, 20, {0, 1, -0.5f}, {0, 0, 1}); };
    session.update(1.0 / 60);
    check(
        !broke && !world.get<Destructible>(crate)->broken && world.get<Destructible>(crate)->health == 30,
        "damage below health leaves it standing");

    instance.next = [&](GameContext& game) { broke = damageDestructible(game, crate, 40, {0, 1, -0.5f}, {0, 0, 1}); };
    session.update(1.0 / 60);
    check(broke && world.get<Destructible>(crate)->broken, "reaching its health breaks it");
    check(!world.get<Collider>(crate)->enabled && !world.get<MeshRenderer>(crate)->visible, "collider off, hidden");
    check(!rayHits(session, crate), "a ray that hit it now passes through");
    check(pieceEntities(world) == 2 && session.destructibles()->pieces() == 2, "min(pieces, max_pieces) pieces");
    float startY = 0;
    world.each<const DestructiblePiece, const Transform>(
        [&](Entity, const DestructiblePiece&, const Transform& t) { startY = std::max(startY, t.position.y); });
    instance.next = [&](GameContext& game) { broke = damageDestructible(game, crate, 40, {0, 1, 0}, {0, 0, 1}); };
    for (int i = 0; i < 20; ++i) session.update(1.0 / 60);
    check(!broke, "a broken prop doesn't break again");
    float laterY = 0;
    world.each<const DestructiblePiece, const Transform>(
        [&](Entity, const DestructiblePiece&, const Transform& t) { laterY = std::max(laterY, t.position.y); });
    check(pieceEntities(world) == 2 && laterY != startY, "the pieces move with their bodies");

    // Save after the break; load: still broken, no pieces.
    const fs::path folder =
        fs::temp_directory_path() /
        ("shockwave-destructibles-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    session.setSaveFolder(folder, "Scenes/test.swscene");
    session.stop();
    session.start();
    session.update(1.0 / 60);
    check(!world.get<Destructible>(findEntity(world, "Crate").entity())->broken, "Stop restores the authored prop");
    instance.next = [&](GameContext& game) {
        damageDestructible(game, findEntity(game.world, "Crate").entity(), 100, {0, 1, 0}, {0, 0, 1});
    };
    session.update(1.0 / 60);
    check(pieceEntities(world) == 2, "broken again in a new session");
    SaveGames& saves = *session.saves();
    check(saves.save("slot", "after"), "saving starts");
    saves.wait();
    check(saves.lastError().empty(), "the save is written");
    check(saves.load("slot"), "loading starts");
    saves.wait();
    for (int i = 0; i < 3; ++i) session.update(1.0 / 60);
    const Entity loaded = findEntity(world, "Crate").entity();
    check(world.get<Destructible>(loaded)->broken, "the loaded crate is broken");
    check(
        !world.get<MeshRenderer>(loaded)->visible && !world.get<Collider>(loaded)->enabled, "and hidden, no collider");
    check(pieceEntities(world) == 0 && session.destructibles()->pieces() == 0, "a load shows no pieces");
    session.stop();
    fs::remove_all(folder);

    // cosmetic_bodies 0: still breaks for gameplay, no pieces.
    World off;
    makeScene(off, f.pieces);
    Instance offInstance;
    PlaySession noPieces(off, jobs, offInstance);
    noPieces.setAssets(&f.assets);
    noPieces.setAudioDevice(false);
    noPieces.setCosmeticBodies(0);
    noPieces.start();
    offInstance.next = [&](GameContext& game) {
        broke = damageDestructible(game, findEntity(game.world, "Crate").entity(), 100, {0, 1, 0}, {0, 0, 1});
    };
    noPieces.update(1.0 / 60);
    check(broke && off.get<Destructible>(findEntity(off, "Crate").entity())->broken, "cosmetic_bodies 0 still breaks");
    check(pieceEntities(off) == 0, "with no pieces");
    noPieces.stop();
}

void checks() {
    Fixture f;
    World world;
    const Entity good = addProp(world, "Good", {0, 0, 0}, f.pieces, nullptr);
    std::vector<Diagnostic> problems;
    checkDestructible(world, &f.assets, good, "s", "Good", problems);
    check(problems.empty(), "a complete prop has no problems");
    world.remove<NavModifier>(good);
    checkDestructible(world, &f.assets, good, "s", "Good", problems);
    check(
        problems.size() == 1 && problems[0].code == "DestructibleNavigation" && problems[0].error(),
        "a static one without NavModifier Ignore is an error");
    problems.clear();
    world.add<RigidBody>(good, {.motion = RigidBody::Motion::Dynamic});
    checkDestructible(world, &f.assets, good, "s", "Good", problems);
    check(problems.empty(), "a dynamic one needs no NavModifier");
    world.remove<Collider>(good);
    world.get<Destructible>(good)->maxPieces = 0;
    world.get<Destructible>(good)->pieces = {};
    problems.clear();
    checkDestructible(world, &f.assets, good, "s", "Good", problems);
    bool collider = false, max = false, empty = false;
    for (const auto& p : problems) {
        collider |= p.code == "DestructibleNoCollider";
        max |= p.code == "DestructibleMaxPieces";
        empty |= p.code == "DestructibleNoPieces" && !p.error();
    }
    check(collider && max && empty, "no collider, max_pieces 0 and no pieces are reported");
    Destructible d;
    d.pieces = f.pieces;
    d.maxPieces = 2;
    check(destructiblePieceCount(&f.assets, d) == 2, "piece count is capped by max_pieces");
    // DS3: a piece with an inside material is one node with two meshes (--fracture, Cell
    // Fracture): it counts once.
    auto twoPart = crateModel();
    twoPart->data.nodes[0].meshes = {0, 1};
    twoPart->data.nodes[1].meshes.clear();
    d.pieces = f.assets.addModel("two-part-pieces.glb", twoPart);
    d.maxPieces = 24;
    check(destructiblePieceCount(&f.assets, d) == 2, "a node's meshes are one piece");
}

// ---- Two peers ----------------------------------------------------------------------------

const net::ReplicationRegistry& registry() {
    static const net::ReplicationRegistry frozen = [] {
        net::ReplicationRegistry r;
        net::registerEngineReplication(r);
        std::vector<std::string> problems;
        r.freeze(problems);
        return r;
    }();
    return frozen;
}

net::NetworkStart startFor(NetworkRole role) {
    net::NetworkStart start;
    start.role = role;
    start.settings.tickRate = 60;
    start.settings.maxPlayers = 4;
    start.compatibility.gameProtocol = "destructibles-test";
    start.compatibility.schemaDigest = registry().schemaDigest();
    start.registry = &registry();
    start.address = {net::TransportAddress::Loopback, 9, 0};
    return start;
}

struct Machine {
    Fixture fixture;
    World world;
    Instance instance;
    std::unique_ptr<net::LoopbackOnlineServices> services;
    std::unique_ptr<PlaySession> session;
    Machine(net::LoopbackHub& hub, uint64_t identity, JobSystem& jobs) {
        makeScene(world, fixture.pieces);
        addBarrel(world, fixture);
        services = std::make_unique<net::LoopbackOnlineServices>(hub, net::PeerId{identity});
        session = std::make_unique<PlaySession>(world, jobs, instance);
        session->setAssets(&fixture.assets);
        session->setAudioDevice(false);
        session->setCosmeticBodies(64);
    }
    void go(NetworkRole role) {
        session->setNetworkStart(startFor(role), services.get());
        session->start();
    }
    net::NetworkWorld& network() { return *session->network(); }
    Destructible& prop(const char* name) { return *world.get<Destructible>(findEntity(world, name).entity()); }
};

struct Loop {
    net::LoopbackHub& hub;
    std::vector<Machine*> machines;
    void frame() {
        const double now = double(hub.nowUs()) / 1e6;
        for (Machine* m : machines) {
            pumpNetworkFrame(m->services.get(), m->session.get(), {now, 1.0 / 60, false});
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
};

void twoPeers(JobSystem& jobs) {
    net::LoopbackHub hub;
    Machine host(hub, 100, jobs), client(hub, 200, jobs);
    Loop loop{hub, {&host, &client}};
    host.go(NetworkRole::Authority);
    client.go(NetworkRole::Client);
    check(loop.until([&] { return client.network().state() == NetworkState::Active; }, 120), "the client joins");

    bool broke = true;
    client.instance.next = [&](GameContext& game) {
        broke = damageDestructible(game, findEntity(game.world, "Crate").entity(), 100, {0, 1, 0}, {0, 0, 1});
    };
    loop.frame();
    check(!broke && !client.prop("Crate").broken, "a client's damage does nothing");

    host.instance.next = [&](GameContext& game) {
        damageDestructible(game, findEntity(game.world, "Crate").entity(), 100, {0, 1, -0.5f}, {0, 0, 1});
        damageDestructible(game, findEntity(game.world, "Glass").entity(), 100, {4, 1, -0.5f}, {0, 0, 1});
    };
    loop.frame();
    check(host.prop("Crate").broken && host.prop("Glass").broken, "the host broke both");
    check(pieceEntities(host.world) == 4, "the host shows both breaks");
    // The tick the event arrives, the client shows it: hidden, no collider, pieces.
    check(
        loop.until([&] { return client.session->destructibles()->breaksShown() == 2; }, 60),
        "the client shows both breaks from the events");
    check(client.prop("Crate").broken && client.prop("Glass").broken, "and both are broken there");
    const Entity clientGlass = findEntity(client.world, "Glass").entity();
    check(
        !client.world.get<Collider>(clientGlass)->enabled && !client.world.get<MeshRenderer>(clientGlass)->visible,
        "the decorative one too, found by where it stood");
    check(pieceEntities(client.world) == 4, "with its pieces");

    // A client that joins afterwards: the network prop is gone, with no pieces; the
    // decorative one wasn't seen, so it still stands there (the documented v1 trade).
    Machine late(hub, 300, jobs);
    loop.machines.push_back(&late);
    late.go(NetworkRole::Client);
    check(loop.until([&] { return late.network().state() == NetworkState::Active; }, 120), "a late client joins");
    check(loop.until([&] { return late.prop("Crate").broken; }, 60), "it learns the crate is broken from snapshots");
    loop.frame();
    const Entity lateCrate = findEntity(late.world, "Crate").entity();
    check(
        !late.world.get<MeshRenderer>(lateCrate)->visible && !late.world.get<Collider>(lateCrate)->enabled,
        "and doesn't show it");
    check(pieceEntities(late.world) == 0, "with no pieces for a break it didn't see");
    check(!late.prop("Glass").broken, "a decorative prop breaks only where it was seen");

    host.session->stop();
    client.session->stop();
    late.session->stop();
}

// Damage stages (DS3): the host's damage moves the barrel through its stages, each machine
// shows the stage's model, and a stage never goes back.
void stages(JobSystem& jobs) {
    {
        Destructible d;
        Fixture f;
        d.health = 30;
        d.stage1Below = 40;
        d.stage1Model = f.cracked;
        d.stage2Below = 20;
        d.stage2Model = f.dented;
        check(destructibleStage(d) == 1, "health 30 is stage 1");
        d.health = 10;
        check(destructibleStage(d) == 2, "health 10 is stage 2");
        d.stage2Model = {};
        check(destructibleStage(d) == 1, "a stage with no model is unused");
    }
    net::LoopbackHub hub;
    Machine host(hub, 100, jobs), client(hub, 200, jobs);
    Loop loop{hub, {&host, &client}};
    host.go(NetworkRole::Authority);
    client.go(NetworkRole::Client);
    check(loop.until([&] { return client.network().state() == NetworkState::Active; }, 120), "the client joins");
    auto shown = [](Machine& m) {
        return m.world.get<ModelRenderer>(findEntity(m.world, "Barrel").entity())->model.id;
    };
    check(shown(host) == host.fixture.intact.id && shown(client) == client.fixture.intact.id, "intact at first");
    auto hit = [&](float amount) {
        host.instance.next = [&, amount](GameContext& game) {
            damageDestructible(game, findEntity(game.world, "Barrel").entity(), amount, {-6, 1, -0.5f}, {0, 0, 1});
        };
        loop.frame();
    };
    hit(15);   // 35: stage 1
    check(host.prop("Barrel").stage == 1 && !host.prop("Barrel").broken, "below 40 is stage 1, not broken");
    loop.frame();
    check(shown(host) == host.fixture.cracked.id, "the host shows the cracked model");
    check(loop.until([&] { return shown(client) == client.fixture.cracked.id; }, 60), "and the client does too");
    hit(20);   // 15: stage 2
    check(host.prop("Barrel").stage == 2, "below 20 is stage 2");
    check(loop.until([&] { return shown(client) == client.fixture.dented.id; }, 60), "the client shows stage 2");
    hit(20);   // broken
    check(host.prop("Barrel").broken, "and at 0 it breaks");
    check(loop.until([&] { return client.prop("Barrel").broken; }, 60), "everywhere");
    host.session->stop();
    client.session->stop();

    // --check: stage thresholds go down, each with a model, on a ModelRenderer.
    World world;
    Fixture f;
    const Entity e = addBarrel(world, f);
    std::vector<Diagnostic> problems;
    checkDestructible(world, &f.assets, e, "s", "Barrel", problems);
    check(problems.empty(), "a staged barrel has no problems");
    world.get<Destructible>(e)->stage2Below = 45;
    world.get<Destructible>(e)->stage3Below = 5;
    problems.clear();
    checkDestructible(world, &f.assets, e, "s", "Barrel", problems);
    bool order = false, model = false;
    for (const auto& p : problems) {
        order = order || p.code == "DestructibleStageOrder";
        model = model || p.code == "DestructibleStageModel";
    }
    check(order && model, "out-of-order thresholds and a stage without a model are reported");
}

}   // namespace

int main() {
    try {
        registerNavigationComponents();
        JobSystem jobs(2);
        offline(jobs);
        checks();
        twoPeers(jobs);
        stages(jobs);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
    if (failures) return 1;
    std::printf("destructibles: all checks passed\n");
    return 0;
}
