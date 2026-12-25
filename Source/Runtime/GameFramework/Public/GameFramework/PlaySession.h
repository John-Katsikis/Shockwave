#pragma once

// PlaySession: one Play of a World, the engine side of Unreal's Play In Editor. start()
// snapshots the authored scene, creates the session's subsystems (physics) and the
// GameMode; update() runs a fixed tick; stop() ends play and restores the snapshot
// exactly, so nothing done while playing sticks. The player uses the same class.
//
// Policies (S03, docs/LevelLifetime.md), set before start(): with OwnedRuntimeWorld the
// world is the runtime's and is neither copied nor restored, which is how LevelHost runs
// each level; PreserveUserSettings keeps graphics changes made during Play.
//
// Network play (docs/Networking.md, "Session integration"): setNetworkStart() before
// start() makes the session a host or a client. Its NetworkWorld (game.network()) starts
// before GameMode::beginPlay, and Stop closes it first. While online the session never
// pauses (pause() refuses: the host doesn't stop for one player), circuit breakpoints are
// off, and saving and loading fail with UnavailableDuringNetworkPlay. Hot reload of game
// code and content waits for Stop: callers check online().

#include <Engine/Camera.h>
#include <Engine/GraphicsSettings.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PcgBake.h>
#include <GameFramework/SaveGame.h>
#include <Multiplayer/NetworkWorld.h>
#include <Physics/Physics.h>
#include <Animation/Ragdoll.h>

#include <filesystem>
#include <memory>
#include <optional>

namespace shockwave {

class CircuitWorld;
class DestructibleWorld;
class CircuitGameplay;
class CircuitTravel;

class PlaySession {
public:
    enum class State { Editing, Playing, Paused };

    PlaySession(World& world, JobSystem& jobs, GameInstance& instance, Engine* engine = nullptr);
    ~PlaySession();
    PlaySession(const PlaySession&) = delete;
    PlaySession& operator=(const PlaySession&) = delete;

    // editing -> playing; paused -> playing; playing: nothing. Throws when something can't
    // start, network play included; the authored world is then restored.
    void start();
    // playing -> paused. False (and nothing changes) during network play.
    bool pause();
    void stop();   // end play, release the session's subsystems, restore the authored world
    void update(double dt);   // one fixed tick
    void frame(double dt);   // once per rendered frame

    // ---- Network play ----
    // Before start(): play online as `start.role`. services is the application's, not the
    // session's, and must outlive it. An Offline role (the default) plays offline.
    void setNetworkStart(net::NetworkStart start, net::IOnlineServices* services) {
        m_networkStart = std::move(start);
        m_services = services;
    }
    const net::NetworkStart& networkStart() const { return m_networkStart; }
    net::IOnlineServices* networkServices() const { return m_services; }
    // The application's match control, which game code sees as game.onlineMatch. Must
    // outlive the session.
    void setOnlineMatch(net::OnlineMatch* match) { m_context.onlineMatch = match; }
    void setReplays(ReplayLibrary* replays) { m_context.replays = replays; }   // RP2
    // Null while editing; offline Play has one too, with role Offline.
    net::NetworkWorld* network() const;
    // Playing (or paused) as a host or client. Stays true after a network failure until
    // Stop, since the game's state is still a network game's.
    bool online() const;
    // The application calls these once per frame, in this order, every frame (menus and
    // editing included; they do nothing then): see GameFramework/NetworkPump.h.
    void pumpNetwork(double nowSeconds);
    bool handleOnlineEvent(const net::OnlineEvent& event);
    void collectInput(double frameDt);

    // ---- Lifetime (before start) ----
    void setWorldPolicy(SessionWorldPolicy policy) { m_worldPolicy = policy; }
    void setSettingsPolicy(SessionSettingsPolicy policy) { m_settingsPolicy = policy; }
    SessionWorldPolicy worldPolicy() const { return m_worldPolicy; }
    SessionSettingsPolicy settingsPolicy() const { return m_settingsPolicy; }
    // What game.startReason, game.levelEpoch and game.requestLevel say (LevelHost sets them).
    void setStartReason(StartReason reason) { m_context.startReason = reason; }
    void setLevelEpoch(uint64_t epoch) { m_context.levelEpoch = epoch; }
    // The flow game.flow() reaches, and where the level was entered (game.arrival).
    void setFlow(GameFlow* flow) { m_context.flowHost = flow; }
    void setArrival(LevelArrival arrival) { m_context.arrival = std::move(arrival); }
    // The campaign game.campaign() reaches (LevelHost's, so it survives travel). Unset,
    // the session has its own. Before start(); it must outlive the session.
    void setCampaign(CampaignState* campaign) { m_context.campaignState = campaign ? campaign : &m_ownCampaign; }
    CampaignState& campaign() const { return *m_context.campaignState; }
    // The game and profile its saves belong to (docs/SaveGames.md#compatibility).
    void setSaveIdentity(SaveIdentity identity) { m_saveIdentity = std::move(identity); }
    // Puts a save in now, between ticks (LevelHost, arriving with a LoadSave travel): the
    // world, values and campaign, then physics, GameMode::afterLoad and the circuits.
    void restore(SaveRestore restore);
    const GameContext& context() const { return m_context; }
    GameContext& context() { return m_context; }   // tools acting as the game (the editor's Break preview)
    World& world() const { return m_context.world; }

    State state() const { return m_state; }
    bool active() const { return m_state != State::Editing; }
    uint64_t ticks() const { return m_ticks; }
    const Schedule& schedule() const { return m_schedule; }
    GameMode* gameMode() const { return m_mode.get(); }
    SubsystemCollection& subsystems() { return m_subsystems; }
    AudioWorld* audio() const;   // null while editing
    EffectsWorld* effects() const;   // null while editing
    AnimationWorld* animation() const;   // null while editing
    SequenceWorld* sequences() const;   // null while editing
    DestructibleWorld* destructibles() const;   // null while editing (DS2)
    PhysicsWorld* physics() const;   // null while editing
    SaveGames* saves() const;   // null while editing
    // Where game.saves() keeps its slots (usually <project>/Saved/SaveGames), and the
    // scene's project-relative name to note in them. Set before start(); without it
    // saving is off.
    void setSaveFolder(std::filesystem::path folder, std::string scene = {}) {
        m_saveFolder = std::move(folder);
        m_saveScene = std::move(scene);
    }
    UIWorld* ui() const;   // null while editing
    // Circuits (docs/Circuits.md): entity circuits and the game circuit. Null while editing.
    CircuitWorld* circuits() const;
    // The project's game circuit, inside Content ("Circuits/Game.swcircuit"), or empty for
    // none. Set before start().
    void setGameCircuit(std::string path) { m_gameCircuit = std::move(path); }
    NavigationWorld* navigation() const;   // null while editing
    AIWorld* ai() const;   // null while editing
    // Before start: false mixes into AudioWorld::mixer().render() instead of a device,
    // for offline tools such as player --audio-mix.
    void setAudioDevice(bool open) { m_audioDevice = open; }
    // Assets for a session without an Engine (tools and tests), so models animate and
    // collide. Set before start(); ignored when there is an Engine.
    void setAssets(const Assets* assets) { m_assets = assets; }
    // The cosmetic body budget for a session without an Engine (PX1; 0 turns cosmetic
    // physics off). Set before start(); with an Engine, Engine::cosmeticBodies() is used.
    void setCosmeticBodies(uint32_t budget) { m_cosmeticBodies = budget; }
    // What at_play procedural volumes are made from (the level's `seed` in the catalog);
    // unset, their own seeds. Set before start().
    void setLevelSeed(std::optional<uint32_t> seed) { m_levelSeed = seed; }
    // How that went, at the start or the last save loaded (docs/Procedural.md, "At play").
    const PcgPlayReport& procedural() const { return m_procedural; }

private:
    void generateProcedural();   // at_play volumes; before anything looks at the world
    void applyVolumes();   // the engine's master and category volumes to the mixer
    void dispatchAnimationEvents();   // Animation.OnEvent after the frame's animation update
    void dispatchSequenceEvents();   // Sequence.OnEvent after the sequences' fixed tick
    void showLetterbox();   // a sequence's letterbox bars, after the frame's game code
    void publishSequenceText();   // sequence_subtitle and sequence_skip for the HUD
    void updateReplayCamera(double dt);   // RP2: free or following, after the game's frame
    void updateKillCamCamera();   // RP3: follows the killer while a kill cam plays
    void followView(uint64_t networkId, Transform& shown, float& fov);
    void lockInputForSequences();   // the Menu input layer while a lock_input sequence plays
    void tearDown();
    void applyLoadedSave();
    void applySave(SaveRestore restore);

    GameInstance& m_instance;
    // Ragdolls on the cosmetic physics (AN5); declared before the subsystems so it outlives
    // the AnimationWorld that points at it.
    std::unique_ptr<RagdollPhysics> m_ragdollPhysics;
    SubsystemCollection m_subsystems;
    GameContext m_context;
    std::unique_ptr<GameMode> m_mode;
    std::unique_ptr<CircuitTravel> m_circuitTravel;   // the circuits' view of game.flow()
    std::unique_ptr<CircuitGameplay> m_circuitGameplay;   // ...and of the framework's gameplay calls
    std::optional<World> m_snapshot;
    std::optional<GraphicsSettings> m_graphicsSnapshot;
    std::filesystem::path m_saveFolder;   // setSaveFolder
    std::string m_saveScene;
    SaveIdentity m_saveIdentity;
    CampaignState m_ownCampaign;
    std::string m_gameCircuit;   // setGameCircuit
    Schedule m_schedule;
    State m_state = State::Editing;
    uint64_t m_ticks = 0;
    // Sequences (docs/Sequences.md): events already sent to circuits this tick, the input
    // lock, and the HUD values last set.
    size_t m_sequenceEventsSent = 0;
    bool m_sequenceInputLocked = false;
    std::string m_sequenceSubtitle;
    float m_sequenceSkip = 0;
    bool m_sequenceTextSet = false;
    bool m_audioDevice = true;
    const Assets* m_assets = nullptr;
    uint32_t m_cosmeticBodies = 256;
    std::optional<uint32_t> m_levelSeed;
    PcgPlayReport m_procedural;
    PhysicsConfig physicsConfig() const;
    net::NetworkStart m_networkStart;
    net::IOnlineServices* m_services = nullptr;
    // Replay playback (RP2, ReplayCamera.cpp): the camera it looks through.
    Entity m_replayCamera = kNullEntity;
    FlyCamera m_replayFly;
    bool m_replayFlyPlaced = false;
    uint32_t m_replayCuts = 0;
    Entity m_killCamCamera = kNullEntity;
    std::vector<Entity> m_killCamPrimaries;   // the game's cameras the kill cam put aside
    SessionWorldPolicy m_worldPolicy = SessionWorldPolicy::RestoreAuthoredSnapshot;
    SessionSettingsPolicy m_settingsPolicy = SessionSettingsPolicy::RestoreOnStop;
};

}   // namespace shockwave
