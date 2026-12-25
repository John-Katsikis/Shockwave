#include <GameFramework/CosmeticRagdollPhysics.h>
#include <GameFramework/Destructibles.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/PlaySession.h>
#include <GameFramework/Surfaces.h>

#include <AI/AIWorld.h>
#include <Assets/Assets.h>
#include <Animation/AnimationGraph.h>
#include <Animation/AnimationWorld.h>
#include <Audio/Audio.h>
#include <Circuits/CircuitWorld.h>
#include <Core/Log.h>
#include <Effects/EffectsWorld.h>
#include <Engine/Engine.h>
#include <Engine/Hierarchy.h>
#include <Engine/PhysicsComponents.h>
#include <Engine/Systems.h>
#include <GameFramework/SaveGame.h>
#include <GameUI/GameUI.h>
#include <GameUI/UIWorld.h>
#include <Navigation/Navigation.h>
#include <Physics/Physics.h>
#include <Sequencer/SequenceWorld.h>

#include <Engine/Localization.h>
#include <Engine/Preferences.h>

#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <set>
#include <stdexcept>

namespace shockwave {

Graphics& GameContext::graphics() const { return engine ? engine->graphics() : subsystems.get<Graphics>(); }
void GameContext::cutCamera() const {
    if (engine) engine->renderer().cutCamera();
}

AudioWorld& GameContext::audio() const { return subsystems.get<AudioWorld>(); }
AudioWorld* PlaySession::audio() const { return m_subsystems.find<AudioWorld>(); }
EffectsWorld& GameContext::effects() const { return subsystems.get<EffectsWorld>(); }
EffectsWorld* PlaySession::effects() const { return m_subsystems.find<EffectsWorld>(); }
AnimationWorld& GameContext::animation() const { return subsystems.get<AnimationWorld>(); }
AnimationWorld* PlaySession::animation() const { return m_subsystems.find<AnimationWorld>(); }
SequenceWorld& GameContext::sequences() const { return subsystems.get<SequenceWorld>(); }
SequenceWorld* PlaySession::sequences() const { return m_subsystems.find<SequenceWorld>(); }
DestructibleWorld* PlaySession::destructibles() const { return m_subsystems.find<DestructibleWorld>(); }

PhysicsWorld& GameContext::physics() const { return subsystems.get<PhysicsWorld>(); }
UIWorld& GameContext::ui() const { return subsystems.get<UIWorld>(); }
UIWorld* PlaySession::ui() const { return m_subsystems.find<UIWorld>(); }
NavigationWorld& GameContext::navigation() const { return subsystems.get<NavigationWorld>(); }
NavigationWorld* PlaySession::navigation() const { return m_subsystems.find<NavigationWorld>(); }
AIWorld& GameContext::ai() const { return subsystems.get<AIWorld>(); }
AIWorld* PlaySession::ai() const { return m_subsystems.find<AIWorld>(); }
CircuitWorld* PlaySession::circuits() const { return m_subsystems.find<CircuitWorld>(); }
net::NetworkWorld& GameContext::network() const { return subsystems.get<net::NetworkWorld>(); }
net::NetworkWorld* PlaySession::network() const { return m_subsystems.find<net::NetworkWorld>(); }
bool PlaySession::online() const {
    const net::NetworkWorld* network = this->network();
    return network && network->online();
}

std::vector<std::pair<std::string, std::string>>& gameKeys() {
    static std::vector<std::pair<std::string, std::string>> keys;
    return keys;
}

std::string GameContext::gameKey(std::string_view name, std::string_view fallback) const {
    for (const auto& [key, value] : gameKeys())
        if (key == name) return value;
    return std::string(fallback);
}

bool GameContext::gameFlag(std::string_view name, bool fallback) const {
    const std::string value = gameKey(name);
    if (value.empty()) return fallback;
    if (value == "true") return true;
    if (value == "false") return false;
    static std::set<std::string, std::less<>> warned;
    if (warned.insert(std::string(name)).second)
        SW_LOG(LogGame, Warning, "{} must be true or false, not '{}'; using {}", name, value, fallback);
    return fallback;
}

const PlayerPreferences& GameContext::preferences() const {
    if (engine) return engine->preferences().current();
    static const PlayerPreferences defaults;
    return defaults;
}

const Localization& GameContext::localization() const {
    if (engine) return engine->localization();
    static const Localization none;
    return none;
}

std::string GameContext::text(std::string_view key) const { return localization().text(key); }

std::string
GameContext::format(std::string_view key, const std::vector<std::pair<std::string, std::string>>& values) const {
    return localization().format(key, values);
}

Input& GameContext::input() const {
    if (engine) return engine->input();
    static Input none;   // never polled, so nothing is ever pressed
    return none;
}

PlaySession::PlaySession(World& world, JobSystem& jobs, GameInstance& instance, Engine* engine)
    : m_instance(instance),
      m_context{world, jobs, engine, m_subsystems, nullptr, StartReason::Fresh, 0, nullptr, {}, &m_ownCampaign} {}

PlaySession::~PlaySession() {
    try {
        stop();
    } catch (const std::exception& e) {
        SW_LOG(LogGame, Error, "Play cleanup: {}", e.what());
    } catch (...) {
        SW_LOG(LogGame, Error, "Play cleanup failed");
    }
}

PhysicsWorld* PlaySession::physics() const { return m_subsystems.find<PhysicsWorld>(); }
PhysicsConfig PlaySession::physicsConfig() const {
    PhysicsConfig config;
    config.cosmeticBodies = m_context.engine ? m_context.engine->cosmeticBodies() : m_cosmeticBodies;
    return config;
}

namespace {
// Root motion (docs/Animation.md): each AnimationGraph with apply_root_motion hands the
// root's movement since the last tick to its CharacterController as the desired velocity
// (horizontal part), or else moves its Transform. Once per fixed tick, before navigation
// and physics. Animation accumulates per rendered frame; consuming per tick keeps the two
// consistent. A tick with no frame since the last keeps the previous velocity.
void applyRootMotion(World& world, AnimationWorld& animation, double dt) {
    std::vector<Entity> movers;
    world.each<const AnimationGraph>([&](Entity e, const AnimationGraph& graph) {
        if (graph.enabled && graph.applyRootMotion) movers.push_back(e);
    });
    for (const Entity e : movers) {
        glm::vec3 translation;
        float yaw = 0;
        if (!animation.consumeRootMotion(e, translation, yaw)) continue;
        Transform* transform = world.get<Transform>(e);
        if (transform && yaw != 0.0f)
            transform->rotation = glm::normalize(glm::angleAxis(yaw, glm::vec3(0, 1, 0)) * transform->rotation);
        if (CharacterController* controller = world.get<CharacterController>(e)) {
            controller->desiredVelocity = glm::vec3(translation.x, 0.0f, translation.z) / float(dt);
        } else if (transform) {
            if (const Parent* parent = world.get<Parent>(e); parent && world.alive(parent->entity))
                translation = glm::mat3(glm::inverse(worldMatrix(world, parent->entity))) * translation;
            transform->position += translation;
        }
    }
}

// Circuits ask through the session's game.flow(), so their requests carry its epoch.
class SessionTravel final : public CircuitTravel {
public:
    explicit SessionTravel(const GameContext& game) : m_game(game) {}
    Ticket request(const std::string& level, const std::string& spawn) override {
        return ticket(m_game.flow().request(level, spawn));
    }
    Ticket restartLevel() override { return ticket(m_game.flow().restartLevel()); }
    Ticket returnToMenu() override { return ticket(m_game.flow().returnToMenu()); }
    Ticket useExit(Entity exit) override { return ticket(m_game.flow().useExit(exit)); }
    Result reachCheckpoint(const std::string& id) override { return result(m_game.saves().checkpoint(id)); }
    Result restartCheckpoint() override { return result(m_game.saves().restartCheckpoint()); }
    Ticket finishLevel(const std::string& level, const std::string& spawn) override {
        return ticket(m_game.finishLevel(level, spawn));
    }
    bool completeOnce(const std::string& id) override { return m_game.campaign().complete(id); }
    bool campaignHas(const std::string& key) const override { return m_game.campaign().has(key); }
    std::string campaignGet(const std::string& key) const override { return m_game.campaign().get(key); }
    void campaignSet(const std::string& key, const std::string& value) override {
        m_game.campaign().set(key, std::string_view(value));
    }
    Status status(int32_t id) const override {
        Status s;
        if (id <= 0) return s;
        const auto progress = m_game.flow().status(uint64_t(id));
        if (!progress) return s;
        s.known = true;
        s.phase = travelPhaseName(progress->phase);
        s.progress = progress->progress;
        s.code = travelErrorName(progress->code);
        s.message = progress->message;
        s.cancellable = progress->cancellable;
        return s;
    }

private:
    Result result(bool ok) const { return {ok, ok ? "None" : saveErrorName(saveErrorOf(m_game.saves().lastError()))}; }
    static Ticket ticket(const TravelTicket& t) {
        return {t.id <= uint64_t(INT32_MAX) ? int32_t(t.id) : 0, travelErrorName(t.error), t.message};
    }
    const GameContext& m_game;
};

// The game framework's gameplay calls, for the Destructible, Surface and Effect.PlayBundle nodes.
class SessionGameplay final : public CircuitGameplay {
public:
    explicit SessionGameplay(GameContext& game) : m_game(game) {}
    bool damageDestructible(Entity prop, float amount, const glm::vec3& point, const glm::vec3& direction) override {
        return shockwave::damageDestructible(m_game, prop, amount, point, direction);
    }
    bool breakDestructible(Entity prop, const glm::vec3& point, const glm::vec3& direction) override {
        return shockwave::breakDestructible(m_game, prop, point, direction);
    }
    Entity spawnImpact(
        const glm::vec3& point, const glm::vec3& normal, const std::string& surface, Entity receiver,
        float scale) override {
        return shockwave::spawnImpact(
            m_game, point, normal, surface, ImpactOptions{.scale = scale, .receiver = receiver});
    }
    bool playBundle(
        const std::string& bundle, const glm::vec3& position, const glm::vec3& normal, float scale, Entity source,
        Entity receiver) override {
        BundlePlay play{.position = position, .normal = normal, .scale = scale, .source = source, .receiver = receiver};
        if (m_game.world.alive(source)) {
            if (const auto* seen = m_game.world.get<AIPerceivable>(source))
                play.team = seen->team;
            else if (const auto* senses = m_game.world.get<AISenses>(source))
                play.team = senses->team;
        }
        play.seed = m_plays++;   // another of its sounds each time
        return shockwave::playBundle(m_game, bundle, play);
    }

private:
    GameContext& m_game;
    uint32_t m_plays = 0;
};
}   // namespace

void PlaySession::start() {
    if (m_state == State::Playing) return;
    if (m_state == State::Paused) {
        audio()->mixer().pause(false);
        m_state = State::Playing;
        return;
    }
    World& world = m_context.world;
    if (m_worldPolicy == SessionWorldPolicy::RestoreAuthoredSnapshot) m_snapshot.emplace(world);
    m_ticks = 0;
    try {
        if (!m_context.engine)
            m_subsystems.add<Graphics>();
        else if (m_context.engine->guiEnabled() && m_settingsPolicy == SessionSettingsPolicy::RestoreOnStop)
            m_graphicsSnapshot = m_context.graphics().requested();
        generateProcedural();
        m_subsystems.add<PhysicsWorld>(
            world, m_context.jobs, m_context.engine ? &m_context.engine->assets() : m_assets, physicsConfig());
        m_subsystems.add<AudioWorld>(world, m_context.engine ? &m_context.engine->assets() : m_assets, m_audioDevice);
        // Occlusion rays hit the physics world's colliders. Looked up per ray: loading a save
        // replaces the physics world.
        audio()->setRaycast(
            [this](glm::vec3 origin, glm::vec3 direction, float distance, Entity ignore) -> std::optional<AudioRayHit> {
                if (const auto hit = physics()->raycast(origin, direction, distance, ignore))
                    return AudioRayHit{hit->entity, hit->distance};
                return std::nullopt;
            });
        if (m_context.engine) applyVolumes();
        // Finds or bakes the navigation mesh, when the scene has NavAgents or NavMeshSettings.
        m_subsystems.add<NavigationWorld>(
            world, m_context.jobs, m_context.engine ? &m_context.engine->assets() : m_assets);
        // AI (docs/AI.md): sight rays hit the physics world's colliders, looked up per ray
        // as audio's are. With no AISenses in the scene it does nothing.
        m_subsystems.add<AIWorld>(world, navigation());
        ai()->setRaycast(
            [this](const glm::vec3& origin, const glm::vec3& direction, float distance, Entity ignore)
                -> std::optional<AIRayHit> {
                if (const auto hit = physics()->raycast(origin, direction, distance, ignore))
                    return AIRayHit{hit->entity, hit->distance};
                return std::nullopt;
            });
        // Behaviour trees (AIBrain.tree) are read from Content.
        if (const Assets* assets = m_context.engine ? &m_context.engine->assets() : m_assets)
            ai()->setContentRoot(assets->contentRoot());
        audio()->synchronize();
        m_subsystems.add<EffectsWorld>(world, Effects::forEngine(m_context.engine));
        m_subsystems.add<UIWorld>(world, GameUI::forEngine(m_context.engine));
        m_subsystems.add<AnimationWorld>(
            world, m_context.engine ? &m_context.engine->assets() : m_assets, m_context.jobs);
        // FootIK's ground rays, the same way. Physics queries may run on workers between
        // steps, which is when animation updates.
        animation()->setRaycast([this](
                                    const glm::vec3& origin, const glm::vec3& direction, float distance, Entity ignore,
                                    glm::vec3& point, glm::vec3& normal) {
            const auto hit = physics()->raycast(origin, direction, distance, ignore);
            if (!hit) return false;
            point = hit->point;
            normal = hit->normal;
            return true;
        });
        // Ragdolls on the cosmetic physics, looked up per call for the same reason.
        if (!m_ragdollPhysics)
            m_ragdollPhysics = std::make_unique<CosmeticRagdollPhysics>([this]() -> CosmeticPhysics* {
                PhysicsWorld* world = physics();
                return world ? world->cosmetic() : nullptr;
            });
        animation()->setRagdollPhysics(m_ragdollPhysics.get());
        // Cinematic sequences (docs/Sequences.md): with no SequencePlayer it does nothing.
        m_subsystems.add<SequenceWorld>(world, m_context.engine ? &m_context.engine->assets() : m_assets);
        SequenceWorld::Presentation present;
        present.cutCamera = [this] { m_context.cutCamera(); };
        present.playSound = [this](const SequenceAudio& line, Entity on) -> uint64_t {
            const AudioCategory category = line.category == "music"   ? AudioCategory::Music
                                           : line.category == "voice" ? AudioCategory::Voice
                                           : line.category == "ui"    ? AudioCategory::UI
                                                                      : AudioCategory::Effects;
            AudioWorld* sound = audio();
            if (!sound) return 0;
            if (on.valid() && m_context.world.alive(on) && m_context.world.has<Transform>(on)) {
                AudioSource settings;
                settings.volume = line.volume;
                settings.category = category;
                return sound->playOn(line.clip, on, settings);
            }
            AudioPlayback playback;
            playback.volume = line.volume;
            playback.category = category;
            return sound->playClip(line.clip, playback);
        };
        present.stopSound = [this](uint64_t voice) {
            if (AudioWorld* sound = audio()) sound->stopVoice(voice);
        };
        present.text = [this](std::string_view key) { return m_context.text(key); };
        present.subtitles = [this] { return m_context.preferences().subtitles; };
        sequences()->setPresentation(std::move(present));
        // Hold to skip (docs/Sequences.md#skipping), unless the project binds it itself.
        if (m_context.engine && !m_context.engine->input().actions().count(kSequenceSkipAction)) {
            Input& input = m_context.engine->input();
            input.bindAction(kSequenceSkipAction, Key::Space);
            input.bindAction(kSequenceSkipAction, Key::Enter);
            input.bindAction(kSequenceSkipAction, GamepadButton::East);
        }
        SaveGames& saves = m_subsystems.add<SaveGames>(
            world, m_context.jobs, m_context.engine ? &m_context.engine->assets() : m_assets, m_saveFolder,
            m_saveScene);
        saves.setIdentity(m_saveIdentity);
        saves.setCampaign(m_context.campaignState);
        if (m_context.flowHost)
            saves.setLevel(m_context.flowHost->currentLevel().level, m_context.flowHost->currentLevel().spawn);
        // After physics, so it is destroyed before physics; before the GameMode, so
        // beginPlay sees its role. A host listens and a client connects here.
        // Offline it only spawns manifest prefabs as plain copies.
        auto& network = m_subsystems.add<net::NetworkWorld>(m_networkStart, m_services, &world);
        network.setPhysics(physics());   // its network mode follows the role
        if (network.online()) {
            if (auto begun = network.begin(); !begun)
                throw std::runtime_error(std::string("network play didn't start: ") + begun.error().message);
            saves.setNetworkPlay(true);
        }
        saves.beforeSave = [this] {
            if (m_mode) m_mode->beforeSave(m_context);
            // The game circuit's variables go into the save's values, after the GameMode's.
            if (CircuitWorld* circuits = this->circuits())
                circuits->beforeSave([this](const std::string& key, const std::string& value) {
                    this->saves()->set(key, std::string_view(value));
                });
        };
        // Destructible props (DS2): reads the break events from here on, hides broken ones.
        m_subsystems.add<DestructibleWorld>(m_context.engine ? &m_context.engine->assets() : m_assets).begin(m_context);
        m_mode = m_instance.createGameMode(world);
        if (!m_mode) throw std::runtime_error("the GameInstance made no GameMode");
        m_schedule = Schedule{};
        addBuiltinSystems(m_schedule);
        m_mode->configureSystems(m_context, m_schedule);
        m_mode->beginPlay(m_context);
        // Circuits run after the C++ GameMode's hooks, from here on.
        CircuitHost host;
        host.input = &m_context.input();
        host.audio = audio();
        host.ui = ui();
        host.physics = physics();
        host.assets = m_context.engine ? &m_context.engine->assets() : m_assets;
        host.network = &network;
        host.animation = animation();
        host.ai = ai();
        host.effects = effects();
        m_circuitGameplay = std::make_unique<SessionGameplay>(m_context);
        host.gameplay = m_circuitGameplay.get();
        if (m_context.flowHost) {
            m_circuitTravel = std::make_unique<SessionTravel>(m_context);
            host.travel = m_circuitTravel.get();
        }
        CircuitWorld& circuits = m_subsystems.add<CircuitWorld>(world, host, m_gameCircuit);
        circuits.setBreakpointsAllowed(!online());
        circuits.beginPlay();
        physics()->synchronize();
        navigation()->synchronize();
        audio()->synchronize();
        storePreviousTransforms(world, m_context.jobs);
        m_state = State::Playing;
    } catch (...) {
        const auto failure = std::current_exception();
        if (m_mode) {
            try {
                m_mode->endPlay(m_context);
            } catch (...) {}
        }
        tearDown();
        std::rethrow_exception(failure);
    }
}

bool PlaySession::pause() {
    if (m_state != State::Playing) return m_state == State::Paused;
    if (online()) {
        SW_LOG(LogGame, Warning, "Pause is off during network play: the session keeps running");
        return false;
    }
    audio()->mixer().pause(true);
    m_state = State::Paused;
    return true;
}

void PlaySession::stop() {
    if (!active()) return;
    std::exception_ptr failure;
    try {
        // The network goes first: peers are told, and nothing arrives during endPlay.
        if (net::NetworkWorld* network = this->network()) network->close();
        m_mode->endPlay(m_context);
        if (CircuitWorld* circuits = this->circuits()) circuits->endPlay();
    } catch (...) {
        failure = std::current_exception();
    }
    tearDown();
    if (failure) std::rethrow_exception(failure);
}

void PlaySession::tearDown() {
    if (m_sequenceInputLocked && m_context.engine) m_context.engine->input().lowerLayer(&m_sequenceInputLocked);
    m_sequenceInputLocked = false;
    m_sequenceEventsSent = 0;
    m_sequenceTextSet = false;
    if (m_graphicsSnapshot) {
        std::string error;
        m_context.graphics().apply(*m_graphicsSnapshot, error);
        m_graphicsSnapshot.reset();
    }
    m_mode.reset();
    m_subsystems.clear();
    m_circuitTravel.reset();
    m_circuitGameplay.reset();
    if (m_snapshot) m_context.world = std::move(*m_snapshot);   // OwnedRuntimeWorld keeps what Play left
    m_snapshot.reset();
    m_schedule = Schedule{};
    m_state = State::Editing;
}

void PlaySession::update(double dt) {
    if (m_state != State::Playing || (circuits() && circuits()->debugPaused())) return;
    if (!std::isfinite(dt) || dt <= 0) throw std::invalid_argument("simulation dt must be positive and finite");
    network()->drain(uint32_t(m_ticks));   // what arrived since the last pump or tick
    applyLoadedSave();
    storePreviousTransforms(m_context.world, m_context.jobs);
    // After the previous values are stored, so rendering blends to what a sequence writes;
    // before game code, so it sees this tick's values and events.
    dispatchSequenceEvents();   // what play or skip fired since the last tick
    sequences()->fixedTick(dt);
    m_sequenceEventsSent = 0;
    if (m_context.engine) sequences()->holdSkip(m_context.engine->input().isActionDown(kSequenceSkipAction), dt);
    dispatchSequenceEvents();
    lockInputForSequences();
    m_schedule.run(m_context.world, m_context.jobs, dt);
    if (animation()) applyRootMotion(m_context.world, *animation(), dt);
    // AI decides where agents go before navigation steers them, where the game has
    // authority: a network client's AI does nothing (docs/AI.md).
    const bool thinks = network()->authority();
    if (thinks) ai()->fixedTick(dt, m_ticks);
    navigation()->step(dt);   // agents steer first, so physics moves their characters
    network()->prepareStep();   // which characters move as clients predict them
    physics()->step(dt);
    m_mode->fixedUpdate(m_context, dt);
    if (thinks && !ai()->events().empty()) {
        // A copy: a circuit may change what the AI is doing.
        const std::vector<AIEvent> events(ai()->events().begin(), ai()->events().end());
        for (const AIEvent& event : events) circuits()->aiEvent(event);
    }
    circuits()->fixedTick(dt);
    destructibles()->fixedTick(m_context);   // breaks the game made or was told about; pieces
    audio()->update(dt);
    audio()->synchronize();
    saves()->addPlayTime(dt);
    network()->endTick(uint32_t(m_ticks));   // the host sends this tick's state
    ++m_ticks;
}

void PlaySession::frame(double dt) {
    if (circuits() && circuits()->debugPaused()) return;
    if (active()) applyLoadedSave();   // a load from a pause menu goes in while paused
    if (m_state == State::Playing && !(circuits() && circuits()->debugPaused())) {
        // A client's predicted and interpolated poses, before game code places a camera.
        network()->present(m_context.engine ? float(m_context.engine->interpolationAlpha()) : 1.0f);
        m_mode->frame(m_context, dt);
        if (network()->replay())
            updateReplayCamera(dt);
        else
            updateKillCamCamera();
        circuits()->frame(dt);
        animation()->update(dt);   // after game code, so a clip it picks shows this frame
        dispatchAnimationEvents();
        showLetterbox();
        publishSequenceText();
        audio()->synchronize();
    }
    if (active() && m_context.engine) applyVolumes();
}

// Animation.OnEvent for the events the update just crossed. Only graphs have events.
void PlaySession::dispatchAnimationEvents() {
    CircuitWorld* circuits = this->circuits();
    AnimationWorld* animation = this->animation();
    if (!circuits || !animation) return;
    std::vector<std::pair<Entity, std::string>> crossed;
    m_context.world.each<const AnimationGraph>([&](Entity e, const AnimationGraph&) {
        for (const AnimationEvent& event : animation->events(e)) crossed.emplace_back(e, event.name);
    });
    for (const auto& [e, name] : crossed) circuits->animationEvent(e, name);
}

namespace {
constexpr const char* kLetterboxName = "(sequence letterbox)";
constexpr const char* kLetterboxDocument = "sequence/letterbox";
}   // namespace

// A sequence's letterbox (docs/Sequences.md#letterbox): two black bars that make the
// picture 2.39:1, as a built-in UI document on an entity that exists only while they show.
void PlaySession::showLetterbox() {
    static const bool registered = [] {
        addBuiltinDocument(
            kLetterboxDocument, "<rml><head><title>Letterbox</title><style>"
                                "body { width: 100%; height: 100%; }"
                                "div { position: absolute; left: 0; width: 100%; height: 0; background-color: #000; }"
                                "#top { top: 0; } #bottom { bottom: 0; }"
                                "</style></head><body><div id=\"top\"></div><div id=\"bottom\"></div></body></rml>");
        return true;
    }();
    (void)registered;
    World& world = m_context.world;
    Entity bars = kNullEntity;
    world.each<const Name>([&](Entity e, const Name& n) {
        if (n.value == kLetterboxName && world.has<UIDocument>(e)) bars = e;
    });
    const float level = sequences() ? sequences()->letterbox() : 0.0f;
    if (level <= 0) {
        if (bars.valid()) world.destroy(bars);
        return;
    }
    if (!bars.valid()) {
        bars = world.create();
        world.add<Name>(bars, {kLetterboxName});
        UIDocument document;
        document.document = std::string(kBuiltinDocumentPrefix) + kLetterboxDocument;
        document.order = 1000;   // over the HUD
        world.add<UIDocument>(bars, document);
    }
    const float aspect = m_context.engine ? m_context.engine->renderer().aspectRatio() : 16.0f / 9.0f;
    const float each = std::max(0.0f, (1.0f - aspect / 2.39f) * 0.5f) * std::min(level, 1.0f);
    char height[32];
    std::snprintf(height, sizeof height, "%.3f%%", double(each) * 100.0);
    ui()->setProperty(kLetterboxName, "top", "height", height);
    ui()->setProperty(kLetterboxName, "bottom", "height", height);
}

// The HUD's view of sequences, in the level's data model: {{sequence_subtitle}} and
// {{sequence_skip}} (0..1, for a hold ring). Set only when they change.
void PlaySession::publishSequenceText() {
    SequenceWorld* sequences = this->sequences();
    UIWorld* ui = this->ui();
    if (!sequences || !ui) return;
    const std::string subtitle = sequences->subtitle();
    const float skip = sequences->skipProgress();
    if (subtitle != m_sequenceSubtitle || !m_sequenceTextSet) ui->set("sequence_subtitle", subtitle);
    if (skip != m_sequenceSkip || !m_sequenceTextSet) ui->set("sequence_skip", skip);
    m_sequenceSubtitle = subtitle;
    m_sequenceSkip = skip;
    m_sequenceTextSet = true;
}

// Sequence.OnEvent for the events this tick's sequences fired.
void PlaySession::dispatchSequenceEvents() {
    CircuitWorld* circuits = this->circuits();
    SequenceWorld* sequences = this->sequences();
    if (!circuits || !sequences || sequences->events().size() <= m_sequenceEventsSent) return;
    const std::vector<SequenceWorld::Fired> fired(
        sequences->events().begin() + std::ptrdiff_t(m_sequenceEventsSent), sequences->events().end());
    m_sequenceEventsSent = sequences->events().size();
    for (const SequenceWorld::Fired& f : fired) circuits->sequenceEvent(f.player, f.name);
}

// While a sequence with lock_input plays, gameplay input stops: the Menu layer is up, so
// gameplayFocused() is false (docs/Input.md).
void PlaySession::lockInputForSequences() {
    const bool lock = sequences() && sequences()->inputLocked();
    if (lock == m_sequenceInputLocked || !m_context.engine) return;
    m_sequenceInputLocked = lock;
    if (lock)
        m_context.engine->input().raiseLayer(&m_sequenceInputLocked, InputLayer::Menu);
    else
        m_context.engine->input().lowerLayer(&m_sequenceInputLocked);
}

// The player's volumes (docs/Preferences.md): master, then each category on top.
void PlaySession::applyVolumes() {
    auto& mixer = audio()->mixer();
    mixer.setMasterVolume(m_context.engine->masterVolume());
    for (int c = 0; c < kAudioCategories; ++c)
        mixer.setCategoryVolume(AudioCategory(c), m_context.engine->categoryVolume(c));
}

void PlaySession::pumpNetwork(double nowSeconds) {
    if (net::NetworkWorld* network = this->network()) network->pump(nowSeconds);
}

bool PlaySession::handleOnlineEvent(const net::OnlineEvent& event) {
    net::NetworkWorld* network = this->network();
    return network && network->handleOnlineEvent(event);
}

void PlaySession::collectInput(double frameDt) {
    if (m_state == State::Playing && m_mode) m_mode->collectInput(m_context, frameDt);
}

SaveGames& GameContext::saves() const { return subsystems.get<SaveGames>(); }

TravelTicket GameContext::finishLevel(std::string next, std::string spawn) const {
    TravelTicket ticket = flow().request(next, spawn);
    // Accepted: the campaign as it is now, and where it goes, in one autosave. A crash
    // before the next level starts resumes there, the completion kept and given once.
    if (ticket) {
        SaveGames* saves = subsystems.find<SaveGames>();
        if (saves && !saves->networkPlay() && !saves->folder().empty())
            saves->saveTransition(kAutosaveSlot, std::move(next), std::move(spawn));
    }
    return ticket;
}
SaveGames* PlaySession::saves() const { return m_subsystems.find<SaveGames>(); }

// A finished load replaces the world between ticks. A save from another level travels
// there first (LevelHost brings it back through restore()); one from this level, or from
// before saves knew their level, goes in here.
void PlaySession::applyLoadedSave() {
    SaveGames* saves = this->saves();
    if (!saves) return;
    std::optional<SaveRestore> loaded = saves->takeLoaded();
    if (!loaded) return;
    const std::string& level = loaded->info.level;
    // A fresh save (between levels) starts its level as authored, so it always travels.
    const bool fresh = loaded->info.fresh;
    if (!level.empty() && m_context.flowHost && (fresh || level != m_context.flowHost->currentLevel().level)) {
        TravelRequest request;
        request.level = level;
        request.spawn = loaded->info.spawn;
        request.reason = loaded->info.checkpoint.empty() ? TravelReason::LoadSave : TravelReason::Checkpoint;
        request.fromEpoch = m_context.levelEpoch;
        request.restore = std::make_shared<SaveRestore>(std::move(*loaded));
        const TravelTicket ticket = m_context.flowHost->request(std::move(request));
        if (!ticket)
            saves->fail(
                "the save is from level \"" + level + "\", and going there was refused: " +
                std::string(travelErrorName(ticket.error)) + ": " + ticket.message);
        return;
    }
    applySave(std::move(*loaded));
}

void PlaySession::restore(SaveRestore restore) {
    if (!active() || !saves()) throw std::logic_error("PlaySession::restore needs a started session");
    applySave(std::move(restore));
}

// Physics bodies belong to the old entities, so physics starts over from the loaded
// components; audio and UI keep going and catch up on their next synchronize.
void PlaySession::generateProcedural() {
    m_procedural = {};
    const Assets* assets = m_context.engine ? &m_context.engine->assets() : m_assets;
    if (!assets) return;
    m_procedural = generatePcgAtPlay(m_context.world, *assets, m_context.jobs, m_levelSeed);
    for (const std::string& problem : m_procedural.problems) SW_LOG(LogGame, Error, "{}", problem);
    if (m_procedural.volumes > 0)
        SW_LOG(
            LogGame, Info, "Procedural: {} volume(s) made {} entities in {:.1f} ms", m_procedural.volumes,
            m_procedural.made, m_procedural.ms);
}

void PlaySession::applySave(SaveRestore restore) {
    SaveGames* saves = this->saves();
    saves->apply(std::move(restore));
    World& world = m_context.world;
    generateProcedural();   // saves leave them out
    m_subsystems.replace<PhysicsWorld>(
        world, m_context.jobs, m_context.engine ? &m_context.engine->assets() : m_assets, physicsConfig());
    if (AnimationWorld* animation = this->animation()) animation->forgetRagdolls();   // their bodies went with it
    physics()->synchronize();
    circuits()->setPhysics(physics());
    audio()->synchronize();
    sequences()->afterLoad();   // picks each player up from its saved tick
    ai()->afterLoad();   // each agent picks up from its AIMemory
    destructibles()->afterLoad(m_context);   // broken props stay hidden; no pieces
    storePreviousTransforms(world, m_context.jobs);
    m_mode->afterLoad(m_context);
    circuits()->afterLoad([saves](const std::string& key, std::string& value) {
        if (!saves->has(key)) return false;
        value = saves->get(key);
        return true;
    });
}

}   // namespace shockwave
