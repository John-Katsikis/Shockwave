// The gameplay systems from circuits (docs/Circuits.md), each node run by a circuit in a real
// Play session, without a GPU: animation graph parameters, damaging and breaking a
// destructible, impacts and surfaces, a ray's normal, the AI's events in the agent's own
// circuit and in the game's, brain values (a tree's and a registered brain's, before the first
// tick, while off, wrong types), effect bundles, effects and replay markers. Then what may run
// where, that every node is harmless without a session, and that the asset graph follows the
// effects a circuit names.
#include <AI/AIBrain.h>
#include <AI/AIComponents.h>
#include <AI/AIWorld.h>
#include <Animation/Animation.h>
#include <Animation/AnimationGraph.h>
#include <Assets/AssetGraph.h>
#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Circuits/CircuitNodes.h>
#include <Circuits/CircuitProgram.h>
#include <Circuits/CircuitWorld.h>
#include <Core/Jobs.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Components.h>
#include <Engine/Destructible.h>
#include <Engine/EntityRef.h>
#include <Engine/LightFlash.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Prefab.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/NetworkPump.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/Surfaces.h>
#include <Multiplayer/NetworkComponents.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>
#include <Multiplayer/Replication.h>
#include <Network/LoopbackServices.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}
bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }
constexpr double kDt = 1.0 / 60;

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

struct TestMode final : GameMode {};
struct TestInstance final : GameInstance {
    std::unique_ptr<GameMode> createGameMode(const World&) override { return std::make_unique<TestMode>(); }
};

struct Session {
    TestInstance instance;
    PlaySession play;
    Session(World& world, JobSystem& jobs, const Assets& assets, const std::string& gameCircuit = {})
        : play(world, jobs, instance) {
        play.setAssets(&assets);
        play.setAudioDevice(false);
        play.setGameCircuit(gameCircuit);
    }
    void ticks(int n) {
        for (int i = 0; i < n; ++i) {
            play.update(kDt);
            play.frame(kDt);
        }
    }
    // A message to an entity's circuit, handled on the next tick.
    void send(Entity e, const char* message) {
        check(play.circuits()->send(e, message), std::string(message) + " has a handler");
        ticks(1);
    }
    const Value& var(Entity e, const char* name) {
        static const Value none;
        const Value* v = play.circuits()->variable(e, name);
        check(v != nullptr, std::string("the circuit has a variable ") + name);
        return v ? *v : none;
    }
    void clean(const char* where) {
        for (const std::string& problem : play.circuits()->diagnostics()) check(false, where + (": " + problem));
    }
};

Entity add(World& world, const char* name, const glm::vec3& at, const char* circuit = nullptr) {
    const Entity e = world.create();
    world.add<Name>(e, {name});
    world.add<Transform>(e, {at});
    if (circuit) world.add<Circuit>(e, {circuit});
    return e;
}

Destructible propOf(float health) {
    Destructible d;
    d.health = health;
    return d;
}
AIBrain treeBrain(const char* tree) {
    AIBrain b;
    b.tree = tree;
    return b;
}

void animation(JobSystem& jobs, Assets& assets, const fs::path& source, const fs::path& content) {
    auto model = std::make_shared<ModelAsset>();
    std::string error;
    check(loadModel(source / "Games/Sample/Content/models/Fox.glb", model->data, error), "Fox.glb: " + error);
    const ModelHandle fox = assets.addModel("models/Fox.glb", model);
    write(content / "Animation/fox.swanim", R"(swanim 1
model models/Fox.glb
param speed float 0
param grounded bool true
param jump trigger
state Idle clip "Survey" loop
state Run clip "Run" loop
state Jump clip "Walk" loop
state Fall clip "Walk" loop
start Idle
transition Idle Run when speed > 1 blend 0
transition Run Jump when jump blend 0
transition Jump Fall when not grounded blend 0
)");
    write(content / "Circuits/fox.swcircuit", R"(shockwave_circuit 1
var ok Bool false
var missing Bool true
var state String ""
var seconds Float 0
var speed Float 0
var found Bool false
var absent Bool true
node start Event.BeginPlay
node run Animation.SetFloat
  exec start.then
  in param = "speed"
  in value = 3
node keepOk Set.ok
  exec run.then
  in value = run.success
node wrong Animation.SetFloat
  exec keepOk.then
  in param = "sped"
node keepMissing Set.missing
  exec wrong.then
  in value = wrong.success
node onJump Event.Message
  in message = "jump"
node jump Animation.Trigger
  exec onJump.then
  in param = "jump"
node onFall Event.Message
  in message = "fall"
node fall Animation.SetBool
  exec onFall.then
  in param = "grounded"
  in value = false
node each Event.Frame
node now Animation.State
node speedNow Animation.GetParam
  in param = "speed"
node nothing Animation.GetParam
  in param = "sped"
node a Set.state
  exec each.then
  in value = now.state
node b Set.seconds
  exec a.then
  in value = now.seconds
node c Set.speed
  exec b.then
  in value = speedNow.value
node d Set.found
  exec c.then
  in value = speedNow.found
node e Set.absent
  exec d.then
  in value = nothing.found
)");
    World world;
    const Entity e = add(world, "Fox", {}, "Circuits/fox.swcircuit");
    world.add<ModelRenderer>(e, {fox});
    world.add<Animator>(e, {.clip = "Survey"});
    world.add<AnimationGraph>(e, {"Animation/fox.swanim", true});
    Session s(world, jobs, assets);
    s.play.start();
    s.ticks(3);
    check(s.var(e, "ok").asBool() && !s.var(e, "missing").asBool(), "SetFloat succeeds only for a real parameter");
    check(s.var(e, "state").text == "Run", "speed set in BeginPlay starts the run, not " + s.var(e, "state").text);
    check(near(s.var(e, "speed").v.x, 3) && s.var(e, "found").asBool(), "GetParam reads it back");
    check(!s.var(e, "absent").asBool(), "GetParam says when there's none");
    s.ticks(10);
    check(s.var(e, "seconds").v.x > 0.1f, "State counts its seconds");
    s.send(e, "jump");
    s.ticks(2);
    check(s.var(e, "state").text == "Jump", "Trigger fires its transition");
    s.send(e, "fall");
    s.ticks(2);
    check(s.var(e, "state").text == "Fall", "SetBool false fires another");
    s.clean("animation");
    s.play.stop();
}

// Materials: a MeshRenderer's material by its reflected Set and Get nodes, a model part's by
// Material.SetPart / GetPart, and Material.Name; an unknown path is no material.
void materials(JobSystem& jobs, Assets& assets, const fs::path& content) {
    const MaterialHandle stone = assets.addMaterial("materials/stone.swmaterial", std::make_shared<MaterialAsset>());
    const MaterialHandle gold = assets.addMaterial("materials/gold.swmaterial", std::make_shared<MaterialAsset>());
    write(content / "Circuits/paint.swcircuit", R"(shockwave_circuit 1
var meshName String ""
var partName String ""
var partFound Bool false
var setOk Bool false
var otherOk Bool true
var cleared Bool true
node start Event.BeginPlay
node paint Component.MeshRenderer.Set.material
  exec start.then
  in material = "materials/stone.swmaterial"
node part Material.SetPart
  exec paint.then
  in target = "Statue"
  in part = "body"
  in material = "materials/gold.swmaterial"
node keepOk Set.setOk
  exec part.then
  in value = part.success
node nope Material.SetPart
  exec keepOk.then
  in target = "Nobody"
  in part = "body"
  in material = "materials/gold.swmaterial"
node keepNope Set.otherOk
  exec nope.then
  in value = nope.success
node each Event.Frame
node mine Component.MeshRenderer.Get.material
node mineName Material.Name
  in material = mine.material
node theirs Material.GetPart
  in entity = "Statue"
  in part = "body"
node theirsName Material.Name
  in material = theirs.material
node a Set.meshName
  exec each.then
  in value = mineName.name
node b Set.partName
  exec a.then
  in value = theirsName.name
node c Set.partFound
  exec b.then
  in value = theirs.found
node onClear Event.Message
  in message = "clear"
node clear Material.SetPart
  exec onClear.then
  in target = "Statue"
  in part = "body"
node d Set.cleared
  exec clear.then
  in value = clear.success
)");
    World world;
    const Entity e = add(world, "Painter", {}, "Circuits/paint.swcircuit");
    world.add<MeshRenderer>(e, {});
    const Entity statue = add(world, "Statue", {1, 0, 0});
    world.add<ModelRenderer>(statue, {});
    Session s(world, jobs, assets);
    s.play.start();
    s.ticks(2);
    const auto* mesh = world.get<MeshRenderer>(e);
    check(mesh && mesh->material == stone, "Component.MeshRenderer.Set.material sets the material by its path");
    const auto* model = world.get<ModelRenderer>(statue);
    const MaterialOverride* o = model ? findMaterialOverride(model->materials, "body") : nullptr;
    check(o && o->material == gold, "Material.SetPart puts gold on the statue's body");
    check(s.var(e, "setOk").asBool() && !s.var(e, "otherOk").asBool(), "SetPart succeeds only with a ModelRenderer");
    check(s.var(e, "meshName").text == "materials/stone.swmaterial", "Get.material and Material.Name read it back, not " +
                                                                        s.var(e, "meshName").text);
    check(s.var(e, "partName").text == "materials/gold.swmaterial" && s.var(e, "partFound").asBool(),
          "Material.GetPart reads the part's material");
    s.send(e, "clear");
    s.ticks(1);
    check(model && model->materials.empty(), "SetPart with no material puts the model's own back");
    check(!s.var(e, "partFound").asBool() && s.var(e, "partName").text.empty(), "GetPart says when there's none");
    s.clean("materials");
    s.play.stop();
}

void damage(JobSystem& jobs, Assets& assets, const fs::path& content) {
    write(content / "Circuits/crate.swcircuit", R"(shockwave_circuit 1
var broke Bool false
var surface String ""
var normal Vec3 0 0 0
node onHit Event.Message
  in message = "hit"
node hit Destructible.Damage
  exec onHit.then
  in amount = onHit.amount
node keep Set.broke
  exec hit.then
  in value = hit.broke
node onBreak Event.Message
  in message = "break"
node smash Destructible.Break
  exec onBreak.then
node keepSmash Set.broke
  exec smash.then
  in value = smash.broke
node onLook Event.Message
  in message = "look"
node ray Physics.Raycast
  in origin = 0 5 0
  in direction = 0 -1 0
  in ignore = none
node made Surface.Of
node keepNormal Set.normal
  exec onLook.then
  in value = ray.normal
node keepSurface Set.surface
  exec keepNormal.then
  in value = made.surface
node mark Surface.Impact
  exec keepSurface.then
  in point = ray.point
  in normal = ray.normal
  in receiver = self
  in scale = 2
)");
    World world;
    const Entity crate = add(world, "Crate", {0, 1, 0}, "Circuits/crate.swcircuit");
    world.add<Collider>(crate, {.halfExtents = {0.5f, 0.5f, 0.5f}});
    world.add<MeshRenderer>(crate);
    world.add<PhysicsSurface>(crate, {"wood"});
    world.add<Destructible>(crate, propOf(50));
    const Entity other = add(world, "Other", {5, 1, 0}, "Circuits/crate.swcircuit");
    world.add<Collider>(other);
    world.add<Destructible>(other, propOf(50));

    SurfaceTable table;
    std::vector<Diagnostic> problems;
    check(
        parseSurfaces(
            "swsurfaces 1\nsurface default decal Decals/dust.swmaterial size 0.1 life 5\n"
            "surface wood decal Decals/wood.swmaterial size 0.2 life 5\n",
            "Config/Surfaces.swsurfaces", table, problems),
        "the surface table reads");
    projectSurfaces() = table;
    auto decals = [&] {
        std::vector<glm::vec3> sizes;
        world.each<const Decal, const Transform>(
            [&](Entity, const Decal& d, const Transform&) { sizes.push_back(d.size); });
        return sizes;
    };

    Session s(world, jobs, assets);
    s.play.start();
    s.ticks(1);
    s.send(crate, "look");
    check(near(s.var(crate, "normal").asVec3().y, 1), "Raycast gives the surface's normal");
    check(s.var(crate, "surface").text == "wood", "Surface.Of reads PhysicsSurface");
    const auto marks = decals();
    check(marks.size() == 1, "Surface.Impact leaves one mark");
    // wood's 0.2 m at scale 2: not default's 0.1 m.
    if (marks.size() == 1) check(near(marks[0].x, 0.4f), "of the receiver's surface, scaled");

    auto hit = [&](float amount) {
        check(s.play.circuits()->send(crate, "hit", kNullEntity, amount), "hit is sent");
        s.ticks(1);
    };
    hit(20);
    check(!s.var(crate, "broke").asBool() && near(world.get<Destructible>(crate)->health, 30), "damage lowers health");
    hit(40);
    check(s.var(crate, "broke").asBool() && world.get<Destructible>(crate)->broken, "and breaks it at 0");
    s.ticks(1);
    check(!world.get<Collider>(crate)->enabled, "the break shows");
    hit(40);
    check(!s.var(crate, "broke").asBool(), "a broken prop doesn't break again");
    s.send(other, "break");
    check(s.var(other, "broke").asBool() && world.get<Destructible>(other)->broken, "Break needs no damage");
    s.clean("damage");
    s.play.stop();
    projectSurfaces() = {};
}

const char* const kListen = R"(
var noticed Int 0
var alerted Int 0
var lost Int 0
var forgot Int 0
var noises Int 0
var who Entity none
var target Entity none
var at Vec3 0 0 0
var said String ""
node onNoticed AI.OnNoticed
node n1 Math.AddInt
  in a = noticed
  in b = 1
node s1 Set.noticed
  exec onNoticed.then
  in value = n1.result
node onAlerted AI.OnAlerted
node n2 Math.AddInt
  in a = alerted
  in b = 1
node s2 Set.alerted
  exec onAlerted.then
  in value = n2.result
node s3 Set.who
  exec s2.then
  in value = onAlerted.agent
node s4 Set.target
  exec s3.then
  in value = onAlerted.subject
node onLost AI.OnLostSight
node n3 Math.AddInt
  in a = lost
  in b = 1
node s5 Set.lost
  exec onLost.then
  in value = n3.result
node onForgot AI.OnForgot
node n4 Math.AddInt
  in a = forgot
  in b = 1
node s6 Set.forgot
  exec onForgot.then
  in value = n4.result
node onNoise AI.OnHeardNoise
node n5 Math.AddInt
  in a = noises
  in b = 1
node s7 Set.noises
  exec onNoise.then
  in value = n5.result
node s8 Set.at
  exec s7.then
  in value = onNoise.position
node onSaid AI.OnEvent
node s9 Set.said
  exec onSaid.then
  in value = onSaid.name
)";

void aiEvents(JobSystem& jobs, Assets& assets, const fs::path& content) {
    write(content / "Circuits/listen.swcircuit", std::string("shockwave_circuit 1") + kListen);
    write(content / "AI/bark.swbt", "swbt 1\nroot sequence\n  condition alerted\n  action emit \"bark\"\n");
    World world;
    const Entity guard = add(world, "Guard", {0, 0, 0}, "Circuits/listen.swcircuit");
    world.add<AISenses>(guard, {.forgetTime = 0.5f});
    world.add<AIBrain>(guard, treeBrain("AI/bark.swbt"));
    // Too far off to see anything, with the same circuit: it must stay silent.
    const Entity far = add(world, "Far guard", {500, 0, 0}, "Circuits/listen.swcircuit");
    world.add<AISenses>(far);
    const Entity player = add(world, "Player", {0, 0, -5});
    world.add<AIPerceivable>(player);

    Session s(world, jobs, assets, "Circuits/listen.swcircuit");
    s.play.start();
    s.ticks(120);
    for (const Entity where : {guard, kNullEntity}) {   // the agent's own circuit, then the game's
        const std::string name = where.valid() ? "the guard's circuit" : "the game circuit";
        check(s.var(where, "noticed").i == 1 && s.var(where, "alerted").i == 1, name + " hears each once");
        check(s.var(where, "who").entity == guard && s.var(where, "target").entity == player, name + " knows who");
        check(s.var(where, "said").text == "bark", name + " hears the tree's emit");
        check(s.var(where, "lost").i == 0, name + ": still in sight");
    }
    world.get<Transform>(player)->position = {0, 0, -300};
    s.ticks(90);
    check(s.var(guard, "lost").i == 1 && s.var(guard, "forgot").i == 1, "lost, then forgotten");
    s.play.ai()->reportNoise({3, 0, 4}, 20, kNullEntity, 0);
    s.ticks(2);
    check(s.var(guard, "noises").i == 1 && near(s.var(guard, "at").asVec3().x, 3), "a noise, and where");
    check(s.var(far, "noticed").i == 0 && s.var(far, "noises").i == 0, "another agent's circuit hears none of it");
    s.clean("AI events");
    s.play.stop();
}

struct TestBrain final : AICustomBrain {
    double mood = 1;
    void tick(AIBrainContext&) override {}
    bool value(std::string_view name, AIValue& out) const override {
        if (name != "mood") return false;
        out = AIValue{};
        out.number = mood;
        out.set = true;
        return true;
    }
    bool setValue(std::string_view name, const AIValue& value) override {
        if (name != "mood" || value.type != AIValueType::Float) return false;
        mood = value.number;
        return true;
    }
};

void aiValues(JobSystem& jobs, Assets& assets, const fs::path& content) {
    write(content / "AI/values.swbt", R"(swbt 1
value ammo int 5
value nerve float 0.5
value ready bool false
value post vec3
value friend entity
root sequence
  condition alerted
)");
    write(content / "Circuits/values.swcircuit", R"(shockwave_circuit 1
var done Bool false
var wrong Bool true
var none Bool true
var ammo Float 0
var nerve Float 0
var ready Bool false
var post Vec3 0 0 0
var friend Entity none
var unset Bool true
node start Event.BeginPlay
node early AI.GetPosition
  in name = "post"
node k0 Set.unset
  exec start.then
  in value = early.found
node a AI.SetNumber
  exec k0.then
  in name = "ammo"
  in value = 7.6
node b AI.SetNumber
  exec a.then
  in name = "nerve"
  in value = 0.25
node c AI.SetBool
  exec b.then
  in name = "ready"
node d AI.SetPosition
  exec c.then
  in name = "post"
  in value = 1 2 3
node e AI.SetEntity
  exec d.then
  in name = "friend"
  in value = self
node k1 Set.done
  exec e.then
  in value = e.success
node f AI.SetBool
  exec k1.then
  in name = "ammo"
node k2 Set.wrong
  exec f.then
  in value = f.success
node g AI.SetNumber
  exec k2.then
  in name = "nothing"
node k3 Set.none
  exec g.then
  in value = g.success
node each Event.FixedTick
node ga AI.GetNumber
  in name = "ammo"
node gb AI.GetNumber
  in name = "nerve"
node gc AI.GetBool
  in name = "ready"
node gd AI.GetPosition
  in name = "post"
node ge AI.GetEntity
  in name = "friend"
node ha Set.ammo
  exec each.then
  in value = ga.value
node hb Set.nerve
  exec ha.then
  in value = gb.value
node hc Set.ready
  exec hb.then
  in value = gc.value
node hd Set.post
  exec hc.then
  in value = gd.value
node he Set.friend
  exec hd.then
  in value = ge.value
)");
    write(content / "Circuits/mood.swcircuit", R"(shockwave_circuit 1
var mood Float 0
node start Event.BeginPlay
node a AI.SetNumber
  exec start.then
  in name = "mood"
  in value = 4
node each Event.FixedTick
node g AI.GetNumber
  in name = "mood"
node h Set.mood
  exec each.then
  in value = g.value
)");
    const uint64_t token = registerAIBrain(
        "test_mood", [](World&, Entity) -> std::unique_ptr<AICustomBrain> { return std::make_unique<TestBrain>(); });
    World world;
    const Entity guard = add(world, "Guard", {}, "Circuits/values.swcircuit");
    world.add<AIBrain>(guard, treeBrain("AI/values.swbt"));
    const Entity learned = add(world, "Learned", {9, 0, 0}, "Circuits/mood.swcircuit");
    world.add<AIBrain>(learned);
    world.get<AIBrain>(learned)->brain = "test_mood";
    Session s(world, jobs, assets);
    s.play.start();
    check(s.var(guard, "done").asBool(), "values set in BeginPlay, before the brain's first tick");
    check(!s.var(guard, "unset").asBool(), "a value never given isn't found");
    check(!s.var(guard, "wrong").asBool() && !s.var(guard, "none").asBool(), "a wrong type or name fails");
    s.ticks(2);
    check(near(s.var(guard, "ammo").v.x, 8), "an int takes a number, rounded");
    check(near(s.var(guard, "nerve").v.x, 0.25f) && s.var(guard, "ready").asBool(), "number and bool");
    check(near(s.var(guard, "post").asVec3().z, 3) && s.var(guard, "friend").entity == guard, "position and entity");
    check(
        world.get<AIBrain>(guard)->values == "ammo=8;nerve=0.25;ready=1;post=1 2 3",
        "saves keep them: " + world.get<AIBrain>(guard)->values);
    check(near(s.var(learned, "mood").v.x, 4), "a registered brain answers the same nodes");

    // Off, the values wait in AIBrain.values, and the brain carries on from them.
    AIWorld& ai = *s.play.ai();
    AIValue v;
    v.set = true;
    v.number = 2;
    world.get<AIBrain>(guard)->enabled = false;
    check(ai.setBrainValue(guard, "ammo", v), "a brain that is off takes a value");
    s.ticks(2);
    check(near(s.var(guard, "ammo").v.x, 2) && near(s.var(guard, "nerve").v.x, 0.25f), "and still reads them all");
    v.type = AIValueType::Entity;
    check(!ai.setBrainValue(guard, "friend", v), "but can't keep an entity");
    world.get<AIBrain>(guard)->enabled = true;
    s.ticks(2);
    AIWorld::BrainView view;
    check(
        ai.brainView(guard, view) && view.values.size() == 5 && view.values[0].number == 2 &&
            view.values[1].number == 0.25,
        "back on, its tree has them");
    v.type = AIValueType::Float;
    v.number = std::nan("");
    check(!ai.setBrainValue(guard, "nerve", v), "not a number is refused");
    check(!ai.brainValue(s.play.active() ? Entity{} : guard, "nerve", v), "no agent, no value");
    s.clean("AI values");
    s.play.stop();
    unregisterAIBrain("test_mood", token);
}

void effects(JobSystem& jobs, Assets& assets, const fs::path& source, const fs::path& content) {
    // A bundle through the session.
    write(
        content / "Effects/pop.swfx", "swfx 1\nlight color 1 1 1 intensity 5 range 4 time 1 fade 0\nnoise radius 30\n");
    write(content / "Circuits/pop.swcircuit", R"(shockwave_circuit 1
var played Bool false
var missing Bool true
var noises Int 0
node on Event.Message
  in message = "pop"
node pop Effect.PlayBundle
  exec on.then
  in bundle = "Effects/pop.swfx"
  in position = 0 1 0
  in source = self
node a Set.played
  exec pop.then
  in value = pop.played
node none Effect.PlayBundle
  exec a.then
  in bundle = "Effects/none.swfx"
node b Set.missing
  exec none.then
  in value = none.played
)");
    effectBundleSettings().contentRoot = content;
    {
        World world;
        const Entity shooter = add(world, "Shooter", {}, "Circuits/pop.swcircuit");
        world.add<AIPerceivable>(shooter, {.team = 1});
        const Entity friendly = add(world, "Friendly", {40, 0, 4}, "Circuits/listen.swcircuit");
        world.add<AISenses>(friendly, {.team = 1, .hearingRange = 60});
        const Entity enemy = add(world, "Enemy", {-40, 0, 4}, "Circuits/listen.swcircuit");
        world.add<AISenses>(enemy, {.team = 2, .hearingRange = 60});
        Session s(world, jobs, assets);
        s.play.start();
        s.ticks(1);
        s.send(shooter, "pop");
        check(s.var(shooter, "played").asBool() && lightFlashCount(world) == 1, "PlayBundle flashes its light");
        check(!s.var(shooter, "missing").asBool(), "and says when there's no such bundle");
        s.ticks(2);
        check(
            s.var(enemy, "noises").i == 1 && s.var(friendly, "noises").i == 0,
            "its noise is the source's team's: enemies hear it");
        s.clean("bundles");
        s.play.stop();
    }
    effectBundleSettings().contentRoot.clear();
    clearEffectBundles();

    // Effects need Effekseer, which a session without an engine doesn't have: the same
    // circuit host with one.
    write(content / "Circuits/effect.swcircuit", R"(shockwave_circuit 1
var handle Int -1
var none Int 0
var stopped Bool false
var on Bool false
var off Bool false
node start Event.BeginPlay
node play Effect.Play
  exec start.then
  in effect = "Effects/laser.efkefc"
  in position = 1 2 3
  in scale = 2
node a Set.handle
  exec play.then
  in value = play.handle
node miss Effect.Play
  exec a.then
  in effect = "Effects/none.efkefc"
node b Set.none
  exec miss.then
  in value = miss.handle
node own Effect.PlayOn
  exec b.then
node c Set.on
  exec own.then
  in value = own.success
node message Event.Message
  in message = "stop"
node stop Effect.Stop
  exec message.then
  in handle = handle
  in immediately = true
node d Set.stopped
  exec stop.then
  in value = stop.stopped
node ownStop Effect.StopOn
  exec d.then
node e Set.off
  exec ownStop.then
  in value = ownStop.success
)");
    Effects library(nullptr);
    library.setContentFolder(source / "Games/Sample/Content");
    World world;
    const Entity e = add(world, "Emitter", {}, "Circuits/effect.swcircuit");
    ParticleEffect own;
    own.effect = "Effects/laser.efkefc";
    own.playing = false;
    world.add<ParticleEffect>(e, own);
    EffectsWorld effects(world, &library);
    CircuitWorld circuits(world, {.effects = &effects});
    circuits.beginPlay();
    const int handle = circuits.variable(e, "handle")->i;
    check(handle >= 0 && effects.playing(handle), "Effect.Play starts it");
    check(circuits.variable(e, "none")->i == -1, "a missing effect gives -1");
    check(circuits.variable(e, "on")->asBool() && world.get<ParticleEffect>(e)->playing, "PlayOn turns it on");
    circuits.send(e, "stop");
    circuits.fixedTick(kDt);
    library.update(world, kDt);
    check(circuits.variable(e, "stopped")->asBool() && !effects.playing(handle), "Effect.Stop ends it");
    check(circuits.variable(e, "off")->asBool() && !world.get<ParticleEffect>(e)->playing, "StopOn turns it off");
    circuits.endPlay();
}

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

void replays(JobSystem& jobs, Assets& assets, const fs::path& content) {
    write(content / "Circuits/marker.swcircuit", R"(shockwave_circuit 1
var recorded Bool false
node on Event.Message
  in message = "died"
node mark Replay.AddMarker
  exec on.then
  in type = 0
  in subject = self
node a Set.recorded
  exec mark.then
  in value = mark.recorded
node over Event.Message
  in message = "over"
node end Replay.AddMarker
  exec over.then
  in type = 2
)");
    World world;
    const Entity e = add(world, "Prop", {}, "Circuits/marker.swcircuit");
    world.add<Collider>(e);
    world.add<Destructible>(e);
    net::NetworkObject object;
    object.key = "prop";
    object.profile = "engine.destructible.v1";
    object.mode = net::NetworkObject::Mode::Static;
    world.add<net::NetworkObject>(e, object);

    net::LoopbackHub hub;
    net::LoopbackOnlineServices services(hub, net::PeerId{100});
    net::NetworkStart start;
    start.role = net::NetworkRole::Authority;
    start.settings.tickRate = 60;
    start.compatibility.gameProtocol = "circuit-gameplay-test";
    start.compatibility.schemaDigest = registry().schemaDigest();
    start.registry = &registry();
    start.address = {net::TransportAddress::Loopback, 9, 0};
    Session s(world, jobs, assets);
    s.play.setNetworkStart(start, &services);
    s.play.start();
    auto ticks = [&](int n) {
        for (int i = 0; i < n; ++i) {
            pumpNetworkFrame(&services, &s.play, {double(hub.nowUs()) / 1e6, kDt, false});
            s.ticks(1);
            hub.advance(16667);
        }
    };
    ticks(2);
    s.send(e, "died");
    check(!s.var(e, "recorded").asBool(), "no recording, no marker");
    const fs::path file = content.parent_path() / "match.swreplay";
    check(bool(s.play.network()->startRecording(file)), "recording starts");
    ticks(2);
    s.send(e, "died");
    check(s.var(e, "recorded").asBool(), "AddMarker says it was recorded");
    ticks(2);
    s.send(e, "over");
    ticks(2);
    const uint64_t id = s.play.network()->networkId(e);
    s.play.network()->stopRecording();
    s.clean("replays");
    s.play.stop();

    net::ReplayReader reader;
    std::string error;
    check(reader.open(file, error) == net::ReplayError::None, "the replay opens: " + error);
    net::ReplayState state;
    net::ReplayRecord record;
    while (reader.next(record)) state.apply(record);
    check(state.markers.size() == 2, "it has both markers, not " + std::to_string(state.markers.size()));
    if (state.markers.size() == 2) {
        check(
            state.markers[0].type == net::ReplayMarkerType::Kill && id != 0 && state.markers[0].subject == id &&
                state.markers[0].other == 0,
            "the kill names its subject");
        check(state.markers[1].type == net::ReplayMarkerType::RoundEnd, "then the round's end");
    }
}

// Where each may run, and that a tool without a session (player --run-circuit) is safe.
void rules() {
    int nodes = 0;
    World world;
    const Entity self = world.create();
    const CircuitHost host;
    for (const auto& node : allNodes()) {
        const std::string& id = node->id;
        const std::string category = node->category;
        const bool ours = category == "Animation" || category == "Destructible" || category == "Surface" ||
                          category == "AI" || category == "Effect" || category == "Replay";
        if (!ours) continue;
        ++nodes;
        const bool changesGameplay = category == "Destructible" || id.rfind("AI.Set", 0) == 0;
        check(
            node->capability == (changesGameplay ? NodeCapability::Authority : NodeCapability::Presentation),
            id + " runs on " + nodeCapabilityName(node->capability));
        check(!node->description.empty(), id + " has a description");
        if (node->event != CircuitEvent::None) {
            check(
                eventAllowed(node->event, CircuitKind::Entity) && eventAllowed(node->event, CircuitKind::Game),
                id + " is for both kinds of circuit");
            continue;
        }
        std::vector<Value> regs;
        std::vector<uint32_t> in, out;
        for (const PinDesc& p : node->inputs) {
            in.push_back(uint32_t(regs.size()));
            Value value = defaultValue(p.type);
            std::string why;
            if (!p.defaultValue.empty()) parseValue(p.defaultValue, p.type, value, why);
            regs.push_back(value);
        }
        for (const PinDesc& p : node->outputs) {
            out.push_back(uint32_t(regs.size()));
            regs.push_back(defaultValue(p.type));
        }
        CircuitCall call{world, self, host, *node, "rules", 0, false, false, regs, in.data(), out.data()};
        node->run(call);
        for (size_t i = 0; i < node->outputs.size(); ++i)
            if (node->outputs[i].type == PinType::Bool)
                check(!regs[out[i]].asBool(), id + " reports nothing done without a session");
    }
    check(nodes == 30, "every one of these nodes was looked at, not " + std::to_string(nodes));
}

// Cooks, --check and moves follow the files a circuit's literals name.
void assetGraph(const fs::path& root) {
    write(root / "Content/Circuits/names.swcircuit", R"(shockwave_circuit 1
node start Event.BeginPlay
node a Effect.PlayBundle
  exec start.then
  in bundle = "Effects/pop.swfx"
node b Effect.Play
  exec a.then
  in effect = "Effects/gone.efkefc"
)");
    registerCircuitComponents();   // and what reads a .swcircuit
    registerEffectBundleAssets();
    AssetGraph graph(root, root / "Content");
    graph.add("Content/Circuits/names.swcircuit");
    check(graph.find("Content/Effects/pop.swfx") != nullptr, "the bundle goes with the circuit");
    bool missing = false;
    for (const Diagnostic& d : graph.diagnostics())
        missing |= d.error() && d.text().find("Effects/gone.efkefc") != std::string::npos;
    check(missing, "a missing effect is an error");
}

}   // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fputs("usage: circuit_gameplay_test <source folder>\n", stderr);
        return 2;
    }
    const fs::path source = argv[1];
    const fs::path root =
        fs::temp_directory_path() /
        ("shockwave-circuit-gameplay-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path content = root / "Content";
    fs::create_directories(content);
    JobSystem jobs{2};
    Assets assets;
    assets.setContentRoot(content);
    prefabs().setup(content, &assets);
    animation(jobs, assets, source, content);
    materials(jobs, assets, content);
    damage(jobs, assets, content);
    aiEvents(jobs, assets, content);
    aiValues(jobs, assets, content);
    effects(jobs, assets, source, content);
    replays(jobs, assets, content);
    rules();
    assetGraph(root);
    std::error_code ec;
    fs::remove_all(root, ec);
    if (failures == 0) std::puts("Circuits: animation, materials, damage, surfaces, AI, effects and replay nodes passed");
    return failures == 0 ? 0 : 1;
}
