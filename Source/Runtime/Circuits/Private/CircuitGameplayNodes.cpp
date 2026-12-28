// Built-in nodes for the gameplay systems: animation graph parameters, destructible props,
// impacts by surface, the AI's events and brain values, effects and replay markers.
#include "NodeBuilders.h"

#include <AI/AIWorld.h>
#include <Animation/AnimationGraph.h>
#include <Animation/AnimationWorld.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Surfaces.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>

namespace shockwave::nodes {

namespace {

constexpr PinType F = PinType::Float, I = PinType::Int, B = PinType::Bool, V = PinType::Vec3, S = PinType::String,
                  E = PinType::Entity, R = PinType::Rotation;

glm::vec3 placeOf(const World& world, Entity e) {
    return world.alive(e) && world.has<Transform>(e) ? glm::vec3(worldMatrix(world, e)[3]) : glm::vec3(0.0f);
}

AIValue given(AIValueType type) {
    AIValue v;
    v.type = type;
    v.set = true;
    return v;
}

// ---- Animation graphs (docs/Animation.md): each machine poses its own copy
void addAnimation(std::vector<NodeDesc>& list) {
    const size_t first = list.size();
    list.push_back(action(
        "Animation.SetFloat",
        "Sets a float parameter of the target's animation graph. success: it has a graph with that parameter.",
        {self(), required("param", S), pin("value", F)}, {pin("success", B)}, [](CircuitCall& c) {
            c.out(0) =
                Value::boolean(c.host.animation && c.host.animation->setFloat(c.entity(0), c.text(1), c.number(2)));
            return 0;
        }));
    list.push_back(action(
        "Animation.SetBool", "Sets a bool parameter of the target's animation graph.",
        {self(), required("param", S), pin("value", B, "true")}, {pin("success", B)}, [](CircuitCall& c) {
            c.out(0) =
                Value::boolean(c.host.animation && c.host.animation->setBool(c.entity(0), c.text(1), c.boolean(2)));
            return 0;
        }));
    list.push_back(action(
        "Animation.Trigger",
        "Fires a trigger parameter of the target's animation graph: true for its next evaluation only.",
        {self(), required("param", S)}, {pin("success", B)}, [](CircuitCall& c) {
            c.out(0) = Value::boolean(c.host.animation && c.host.animation->trigger(c.entity(0), c.text(1)));
            return 0;
        }));
    list.push_back(pure(
        "Animation.GetParam", "A parameter of the entity's animation graph; bools and triggers are 0 or 1.",
        {self("entity"), required("param", S)}, {pin("value", F), pin("found", B)}, [](CircuitCall& c) {
            const Entity e = c.entity(0);
            const auto graph = c.host.animation ? c.host.animation->graph(e) : nullptr;
            const bool found = graph && graph->param(c.text(1)) >= 0;
            c.out(0) = Value::number(found ? c.host.animation->param(e, c.text(1)) : 0.0f);
            c.out(1) = Value::boolean(found);
            return 0;
        }));
    list.push_back(pure(
        "Animation.State", "The state the entity's animation graph is in (empty without a graph), and for how long.",
        {self("entity")}, {pin("state", S), pin("seconds", F)}, [](CircuitCall& c) {
            const AnimationWorld* animation = c.host.animation;
            c.out(0) = Value::string(animation ? animation->state(c.entity(0)) : std::string());
            c.out(1) = Value::number(animation ? animation->stateTime(c.entity(0)) : 0.0f);
            return 0;
        }));
    for (size_t i = first; i < list.size(); ++i) list[i].capability = NodeCapability::Presentation;
}

// ---- Destructible props (docs/Destruction.md) and impacts (docs/Surfaces.md)
void addDamage(std::vector<NodeDesc>& list) {
    // Where a hit landed when the circuit doesn't say: the prop's own place.
    auto pointOr = [](CircuitCall& c, size_t pin, Entity prop) {
        const glm::vec3 point = c.vec3(pin);
        return point == glm::vec3(0.0f) ? placeOf(c.world, prop) : point;
    };
    list.push_back(action(
        "Destructible.Damage",
        "Lowers a Destructible's health; at 0 it breaks, on every machine. broke: this call broke it. point 0 0 0 "
        "is the prop's own place.",
        {self(), pin("amount", F, "25"), pin("point", V), pin("direction", V)}, {pin("broke", B)},
        [pointOr](CircuitCall& c) {
            const Entity prop = c.entity(0);
            c.out(0) = Value::boolean(
                c.host.gameplay &&
                c.host.gameplay->damageDestructible(prop, c.number(1), pointOr(c, 2, prop), c.vec3(3)));
            return 0;
        }));
    list.push_back(action(
        "Destructible.Break", "Breaks a Destructible now, whatever its health. point 0 0 0 is the prop's own place.",
        {self(), pin("point", V), pin("direction", V)}, {pin("broke", B)}, [pointOr](CircuitCall& c) {
            const Entity prop = c.entity(0);
            c.out(0) = Value::boolean(
                c.host.gameplay && c.host.gameplay->breakDestructible(prop, pointOr(c, 1, prop), c.vec3(2)));
            return 0;
        }));

    list.push_back(detail::presentationNode(action(
        "Surface.Impact",
        "The mark, effect and sound of a hit, from the project's surface table (Config/Surfaces.swsurfaces). An "
        "empty surface is the receiver's own; the mark sticks to the receiver.",
        {pin("point", V), pin("normal", V, "0 1 0"), pin("receiver", E), pin("surface", S), pin("scale", F, "1")},
        {pin("decal", E)}, [](CircuitCall& c) {
            Entity decal = kNullEntity;
            if (c.host.gameplay) {
                const Entity receiver = c.entity(2);
                const std::string surface = c.text(3).empty() ? surfaceAt(c.world, c.host.assets, receiver) : c.text(3);
                decal = c.host.gameplay->spawnImpact(c.vec3(0), c.vec3(1), surface, receiver, c.number(4));
            }
            c.out(0) = Value::entityValue(decal);
            return 0;
        })));
    list.push_back(detail::presentationNode(pure(
        "Surface.Of", "What an entity is made of: its PhysicsSurface, else its material's surface, else \"default\".",
        {self("entity")}, {pin("surface", S)}, [](CircuitCall& c) {
            c.out(0) = Value::string(surfaceAt(c.world, c.host.assets, c.entity(0)));
            return 0;
        })));
}

// ---- AI (docs/AI.md)
void addAI(std::vector<NodeDesc>& list) {
    auto heard = [&](const char* id, AIEventKind kind, std::string description, PinDesc second) {
        NodeDesc node = event(
            id, CircuitEvent::AIEvent,
            std::move(description) + " Entity circuits hear their own agent's; the game circuit hears every agent's. "
                                     "Runs where the AI does: the host, or offline.",
            {pin("agent", E), std::move(second), pin("position", V)});
        node.eventParam = aiEventKindName(kind);
        list.push_back(detail::presentationNode(std::move(node)));
    };
    heard("AI.OnNoticed", AIEventKind::Noticed, "An unaware agent noticed something (subject).", pin("subject", E));
    heard("AI.OnAlerted", AIEventKind::Alerted, "An agent is sure of its target (subject).", pin("subject", E));
    heard("AI.OnLostSight", AIEventKind::LostSight, "An agent can't see its target any more.", pin("subject", E));
    heard("AI.OnForgot", AIEventKind::Forgot, "An agent forgot about something.", pin("subject", E));
    heard(
        "AI.OnHeardNoise", AIEventKind::HeardNoise,
        "A noise reached an agent; subject made it (none when unknown), position is where.", pin("subject", E));
    heard("AI.OnEvent", AIEventKind::Custom, "A behaviour tree's emit action ran; name says which.", pin("name", S));

    // Brain values: a behaviour tree's `value` lines, or whatever a registered brain answers to.
    const char* setHelp = " in an agent's brain (a `value` of its behaviour tree). success: it has one of that type.";
    auto set = [&](const char* id, const char* what, PinDesc value, AIValue (*make)(CircuitCall&)) {
        list.push_back(action(
            id, std::string("Sets ") + what + setHelp, {self("agent"), required("name", S), std::move(value)},
            {pin("success", B)}, [make](CircuitCall& c) {
                c.out(0) = Value::boolean(c.host.ai && c.host.ai->setBrainValue(c.entity(0), c.text(1), make(c)));
                return 0;
            }));
    };
    set("AI.SetNumber", "a number (int or float)", pin("value", F), [](CircuitCall& c) {
        AIValue v = given(AIValueType::Float);
        v.number = c.number(2);
        return v;
    });
    set("AI.SetBool", "a bool", pin("value", B, "true"), [](CircuitCall& c) {
        AIValue v = given(AIValueType::Bool);
        v.number = c.boolean(2) ? 1 : 0;
        return v;
    });
    set("AI.SetPosition", "a position (vec3)", pin("value", V), [](CircuitCall& c) {
        AIValue v = given(AIValueType::Vec3);
        v.vector = c.vec3(2);
        return v;
    });
    set("AI.SetEntity", "an entity", pin("value", E), [](CircuitCall& c) {
        AIValue v = given(AIValueType::Entity);
        v.entity = c.entity(2);
        v.set = v.entity.valid();   // none clears it
        return v;
    });

    const char* getHelp = " from an agent's brain. found: it has one of that type, and it has been given a value.";
    auto get = [&](const char* id, const char* what, PinDesc value, bool (*fits)(AIValueType),
                   Value (*read)(const AIValue&)) {
        list.push_back(detail::presentationNode(pure(
            id, std::string("Reads ") + what + getHelp, {self("agent"), required("name", S)},
            {std::move(value), pin("found", B)}, [fits, read](CircuitCall& c) {
                AIValue value;
                const bool found =
                    c.host.ai && c.host.ai->brainValue(c.entity(0), c.text(1), value) && fits(value.type) && value.set;
                c.out(0) = read(found ? value : AIValue{});
                c.out(1) = Value::boolean(found);
                return 0;
            })));
    };
    get(
        "AI.GetNumber", "a number (int or float)", pin("value", F),
        [](AIValueType t) { return t == AIValueType::Int || t == AIValueType::Float; },
        [](const AIValue& v) { return Value::number(float(v.number)); });
    get(
        "AI.GetBool", "a bool", pin("value", B), [](AIValueType t) { return t == AIValueType::Bool; },
        [](const AIValue& v) { return Value::boolean(v.number != 0); });
    get(
        "AI.GetPosition", "a position (vec3)", pin("value", V), [](AIValueType t) { return t == AIValueType::Vec3; },
        [](const AIValue& v) { return Value::vec3(v.vector); });
    get(
        "AI.GetEntity", "an entity", pin("value", E), [](AIValueType t) { return t == AIValueType::Entity; },
        [](const AIValue& v) { return Value::entityValue(v.entity); });
}

// ---- Effects (docs/Effects.md) and effect bundles (docs/EffectBundles.md)
void addEffects(std::vector<NodeDesc>& list) {
    list.push_back(detail::presentationNode(action(
        "Effect.Play",
        "Plays a particle effect (\"Effects/laser.efkefc\") once at a place. handle is for Effect.Stop; -1 when it "
        "didn't start.",
        {required("effect", S), pin("position", V), pin("rotation", R), pin("scale", F, "1")}, {pin("handle", I)},
        [](CircuitCall& c) {
            c.out(0) = Value::integer(
                c.host.effects ? c.host.effects->play(c.text(0), c.vec3(1), c.in(2).asRotation(), c.number(3)) : -1);
            return 0;
        })));
    list.push_back(detail::presentationNode(action(
        "Effect.Stop", "Stops an effect Effect.Play started. Its live particles finish unless immediately.",
        {required("handle", I), pin("immediately", B, "false")}, {pin("stopped", B)}, [](CircuitCall& c) {
            c.out(0) =
                Value::boolean(c.host.effects && c.integer(0) >= 0 && c.host.effects->stop(c.integer(0), c.boolean(1)));
            return 0;
        })));
    list.push_back(detail::presentationNode(action(
        "Effect.PlayOn", "Starts an entity's ParticleEffect from its first frame.", {self()}, {pin("success", B)},
        [](CircuitCall& c) {
            c.out(0) = Value::boolean(c.host.effects && c.host.effects->play(c.entity(0)));
            return 0;
        })));
    list.push_back(detail::presentationNode(action(
        "Effect.StopOn", "Stops an entity's ParticleEffect. Its live particles finish unless immediately.",
        {self(), pin("immediately", B, "false")}, {pin("success", B)}, [](CircuitCall& c) {
            c.out(0) = Value::boolean(c.host.effects && c.host.effects->stop(c.entity(0), c.boolean(1)));
            return 0;
        })));
    list.push_back(detail::presentationNode(action(
        "Effect.PlayBundle",
        "Plays an effect bundle (\"Effects/Library/x.swfx\"): particles, light, sound, decal, camera shake and AI "
        "noise. source is who caused it, for the noise; the decal sticks to receiver.",
        {required("bundle", S), pin("position", V), pin("normal", V, "0 1 0"), pin("scale", F, "1"), pin("source", E),
         pin("receiver", E)},
        {pin("played", B)}, [](CircuitCall& c) {
            c.out(0) = Value::boolean(
                c.host.gameplay &&
                c.host.gameplay->playBundle(c.text(0), c.vec3(1), c.vec3(2), c.number(3), c.entity(4), c.entity(5)));
            return 0;
        })));
}

// ---- Replays (docs/Replays.md)
void addReplays(std::vector<NodeDesc>& list) {
    NodeDesc marker = detail::presentationNode(action(
        "Replay.AddMarker",
        "Marks this moment in the replay being recorded, for the replay bar. A kill's subject is who died and other "
        "is who did it. recorded: a replay is being recorded here.",
        {pin("type", I, "0"), pin("subject", E), pin("other", E)}, {pin("recorded", B)}, [](CircuitCall& c) {
            net::NetworkWorld* network = c.host.network;
            const bool recorded = network && network->recording() && c.integer(0) >= 0 && c.integer(0) < 3;
            if (recorded)
                network->addReplayMarker(
                    net::ReplayMarkerType(c.integer(0) + 1), network->networkId(c.entity(1)),
                    network->networkId(c.entity(2)));
            c.out(0) = Value::boolean(recorded);
            return 0;
        }));
    marker.inputs[0].options = {"kill", "round_start", "round_end"};
    list.push_back(std::move(marker));
}

}   // namespace

// ---- Materials (A02, docs/MaterialSchema.md): which .swmaterial a model's part draws with.
// A MeshRenderer's own material is its Component.MeshRenderer.Set.material node.
static void addMaterials(std::vector<NodeDesc>& list) {
    const size_t first = list.size();
    const PinType M = PinType::Material;
    list.push_back(action(
        "Material.SetPart",
        "Draws one part of the target's model (its source material's name, as the model file has it) with a "
        "material asset; no material puts the model's own back. success: it has a ModelRenderer.",
        {self(), required("part", S), pin("material", M)}, {pin("success", B)}, [](CircuitCall& c) {
            auto* model = c.world.get<ModelRenderer>(c.entity(0));
            if (!model) {
                c.out(0) = Value::boolean(false);
                return 0;
            }
            const std::string& part = c.text(1);
            const MaterialHandle material = materialOf(c.host, c.in(2));
            std::erase_if(model->materials, [&](const MaterialOverride& o) { return o.part == part; });
            if (material.valid()) model->materials.push_back({part, material});
            c.out(0) = Value::boolean(true);
            return 0;
        }));
    list.push_back(pure(
        "Material.GetPart",
        "The material asset one part of the entity's model draws with; found is false when the part uses the "
        "model's own.",
        {self("entity"), required("part", S)}, {pin("material", M), pin("found", B)}, [](CircuitCall& c) {
            const auto* model = c.world.get<ModelRenderer>(c.entity(0));
            const MaterialOverride* o = model ? findMaterialOverride(model->materials, c.text(1)) : nullptr;
            c.out(0) = materialValue(o ? o->material : MaterialHandle{});
            c.out(1) = Value::boolean(o != nullptr);
            return 0;
        }));
    list.push_back(pure(
        "Material.Name", "A material's path inside Content; empty for none.", {pin("material", M)},
        {pin("name", S), pin("valid", B)}, [](CircuitCall& c) {
            const MaterialHandle material = materialOf(c.host, c.in(0));
            const bool valid = material.valid() && c.host.assets && c.host.assets->material(material);
            c.out(0) = Value::string(valid ? c.host.assets->materialName(material) : std::string());
            c.out(1) = Value::boolean(valid);
            return 0;
        }));
    for (size_t i = first; i < list.size(); ++i) list[i].capability = NodeCapability::Presentation;
}

void addGameplayNodes(std::vector<NodeDesc>& list) {
    addMaterials(list);
    addAnimation(list);
    addDamage(list);
    addAI(list);
    addEffects(list);
    addReplays(list);
}

}   // namespace shockwave::nodes
