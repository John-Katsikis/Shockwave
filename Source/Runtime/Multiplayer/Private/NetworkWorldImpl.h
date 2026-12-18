#pragma once

// NetworkWorld's private state, shared by NetworkWorld.cpp (roles, the handshake,
// shutdown), NetworkReplication.cpp (baseline, lifecycle, snapshots, budgets),
// NetworkInput.cpp (inputs, commands, the clock) and NetworkPrediction.cpp (prediction,
// reconciliation, presentation).

#include <Multiplayer/Interpolation.h>
#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>
#include <Multiplayer/Replication.h>
#include <Multiplayer/RewindHistory.h>
#include <Physics/Physics.h>

#include <Network/Sha256.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace shockwave::net {

// One remote machine: on the host, each connection; on a client, the host.
struct Peer {
    enum class Phase : uint8_t { Free, AwaitingHello, Authenticating, Synchronizing, Active };
    Phase phase = Phase::Free;
    ConnectionId connection;
    PeerId peer;
    bool connected = false;   // the transport said Connected (a client's view of the host)
    double since = -1;   // when the phase began; -1 until the first pump gives a time
    double heard = -1;   // when its last message arrived (the idle timeout counts from here)
    uint16_t slot = 0;
    uint16_t reservedSlot = 0;   // host: a rejoining player's slot from the last map
    RequestId ticketRequest;   // our ticket for this peer
    bool ticketSent = false;
    bool authBegun = false;   // we're validating its ticket
    bool validated = false;   // and it was good
    double tokens = NetworkWorld::kPreAuthBurstBytes;   // pre-auth receive budget
    double tokensAt = -1;

    // Host replication, once welcomed. Reliable messages wait in `queue` (each a u32
    // length, then the encoded message) and go out in order within the peer's budget.
    std::vector<uint8_t> queue;
    size_t queueRead = 0;
    size_t queueCap = 0;
    uint32_t baselineId = 0;
    Digest baselineDigest{};
    double outTokens = NetworkWorld::kOutboundBurstBytes;
    double outTokensAt = -1;
    uint32_t sentSerial = 0;   // the newest control serial handed to the transport
    uint32_t propCursor = 0;   // round-robin position among non-player objects
    uint32_t playerCursor = 0;   // the same among players, so none is always left out
    // Update degradation (degrade_updates): 0 everything every snapshot, 1 other objects
    // every second snapshot, 2 players every second and other objects every fourth.
    uint8_t updateLevel = 0;
    uint8_t pressured = 0;   // snapshots in a row that couldn't send everything due
    double calmSince = -1;   // since when nothing was held back, with room to spare
    double levelChangedAt = -1e9;
    uint32_t snapshotTurn = 0;   // snapshot ticks while Active, for the level's spacing
    bool fullRefresh = false;   // the next snapshot carries every object
    std::array<double, NetworkWorld::kMaxResyncsPerMinute> resyncs{-1e9, -1e9, -1e9};

    // Host input, once Active: a ring of commands by target tick, the last one used (for
    // the fallback), and how often it sent inputs too far ahead.
    std::array<InputCommand, NetworkWorld::kInputHistory> inputs{};
    std::array<bool, NetworkWorld::kInputHistory> haveInput{};
    std::array<uint32_t, NetworkWorld::kInputHistory> inputArrival{};   // the host tick each arrived at
    uint32_t firstInputTick = 0;
    uint32_t lastTaken = 0;   // the newest tick takeInput() used, real or fallback
    bool tookAny = false;
    InputCommand lastInput{};
    bool haveLastInput = false;
    double lastInputAt = -1;   // when the newest input arrived (for the Network window)
    uint32_t missing = 0;
    uint32_t aheadViolations = 0;
    double aheadWindow = -1;
    // Host commands: the last command_seq, and a token bucket per registered command.
    uint32_t commandSeq = 0;
    bool haveCommandSeq = false;
    std::vector<double> commandTokens, commandTokensAt;
    // Pings answered this second.
    uint32_t pings = 0;
    double pingWindow = -1;
    // Host pings to this client (once Active), and the round trips they measured.
    uint32_t hostPingId = 0, hostPings = 0;
    double nextHostPing = 0;
    std::array<double, 8> rtts{};
    uint32_t rttCount = 0;

    bool admitted() const { return phase == Phase::Synchronizing || phase == Phase::Active; }
    size_t queued() const { return queue.size() - queueRead; }
};

// A network object: on the host, one it replicates; on a client, one the host told it
// about (staged until the baseline is committed, then bound to an entity).
struct NetObject {
    uint64_t id = 0;
    uint32_t incarnation = 0;
    uint16_t owner = 0;
    uint16_t prefabId = 0;   // 0: authored, bound by key
    std::string key;
    const ReplicationProfile* profile = nullptr;
    Entity entity = kNullEntity;
    bool isStatic = false;
    bool changed = false;   // host: markChanged()
    uint32_t serial = 0;   // the control serial of its last lifecycle change
    uint32_t lastTick = 0;   // client: newest snapshot tick applied
    bool haveTick = false;
    uint16_t slot = kNoSlot;   // client: its interpolation slot
    static constexpr uint16_t kNoSlot = 0xFFFF;
    // The last valid encoded state: the host's newest capture, or what a client was sent.
    uint16_t stateBytes = 0;
    std::array<uint8_t, kMaxStateBytes> state{};
};

// A client's snapshot that arrived before the lifecycle change it needs.
struct HeldSnapshot {
    bool used = false;
    double at = 0;
    uint32_t requiredSerial = 0;
    uint32_t bytes = 0;
    std::array<uint8_t, kMaxUnreliableMessageBytes> data{};
};

// u32 serial and tick order that survives wraparound.
inline bool newer(uint32_t a, uint32_t b) { return a != b && uint32_t(a - b) < 0x80000000u; }

// Adds the time until it goes out of scope to a nanosecond counter (NetworkWorldStats).
struct WorkTimer {
    explicit WorkTimer(uint64_t& total) : total(total), start(std::chrono::steady_clock::now()) {}
    ~WorkTimer() {
        total += uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
    }
    WorkTimer(const WorkTimer&) = delete;
    WorkTimer& operator=(const WorkTimer&) = delete;
    uint64_t& total;
    std::chrono::steady_clock::time_point start;
};

struct NetworkWorld::Impl final : TransportSink {
    explicit Impl(NetworkWorld& world);

    NetworkWorld& w;
    std::array<Peer, kMaxTransportConnections> peers{};   // host: one per connection; client: [0] is the host
    std::array<uint8_t, kMaxReliableMessageBytes> out{};
    Nonce session{};   // host: made at begin(); client: learned from Challenge
    Nonce clientNonce{};
    bool challenged = false, welcomed = false;   // client
    double now = 0;
    bool haveClock = false;
    uint32_t tick = 0;
    uint32_t endpointGeneration = 0;
    bool discarding = false;   // close(): drain and drop
    bool released = false;
    // A failure found inside poll() waits for it to return: the transport can't be
    // destroyed from its own callback.
    bool polling = false, failPending = false;
    NetworkWorldStats stats;

    // ---- Map rotation (NetworkRotation.cpp) ----
    MapRotation rotation;
    uint32_t rosterRevision = 0;   // host: bumped on every join and leave
    double reservationUntil = -1;   // host: reserved slots expire then (set on the first pump)
    std::vector<std::pair<PeerId, uint16_t>> reservations;   // host: not yet reclaimed
    std::vector<PeerId> kicked;   // host: refused for the rest of the match
    double rejoinUntil = -1, retryAt = -1;   // client: the rejoin window and the next attempt
    bool handedOver = false;   // client: the host ended this session for the next map
    double committedAt = -1;   // host: when the commit went out
    // Host: what a message from p means for the rotation; false when it isn't one.
    bool hostRotationMessage(Peer& p, const DecodedMessage& decoded);
    bool clientRotationMessage(const DecodedMessage& decoded);
    void checkRotation();   // host, every pump: commit or abort at the deadline
    void commitRotation();
    void finishRotation(RotationPhase phase, NetworkEventKind kind, ReasonCode reason);
    void rotationPlayerLeft(uint16_t slot);
    uint16_t reservedFor(PeerId peer) const;
    bool slotReserved(uint16_t slot) const;
    void retryRejoin();   // client: connect again while the rejoin window lasts

    // ---- Replication state ----
    std::vector<NetObject> objects;   // by ascending network ID
    // Match recording (RP1, host only): null unless startRecording opened one.
    std::unique_ptr<ReplayWriter> replay;
    std::vector<ReplayObject> replayObjects;   // reused each tick
    ReplayObject replayObject(const NetObject& o) const;
    void recordTick();
    // Replay playback (RP2, NetworkReplay.cpp): the reader and where playback is.
    struct Playback {
        ReplayReader reader;
        std::vector<ReplayMarker> markers;
        ReplayRecord pending;   // read but not yet due
        bool havePending = false;
        bool started = false;   // the first keyframe is in (on the first tick, after beginPlay)
        bool ended = false;   // no records left
        uint32_t appliedTick = 0;   // newest tick applied
        double clock = 0;   // seconds from the first tick
        double lastWall = -1;
        float speed = 1;
        bool paused = false;
        uint64_t follow = 0;
        uint32_t cuts = 0;
        uint64_t badRecords = 0;
    };
    std::unique_ptr<Playback> playback;
    // Kill cam (RP3, NetworkKillCam.cpp): a ring of what this machine showed, frame by
    // frame (at most one a tick), allocated once at begin().
    struct KillCamPose {
        uint64_t id = 0;
        Transform shown;
        uint32_t stateAt = 0;   // into the frame's states
        uint16_t stateBytes = 0;
    };
    struct KillCamFrame {
        double at = -1;   // this machine's clock (pump) when it was shown
        std::vector<KillCamPose> poses;   // by network ID
        std::vector<uint8_t> states;
    };
    struct KillCam {
        float seconds = 0;
        std::vector<KillCamFrame> frames;
        uint32_t next = 0, count = 0;
        std::array<double, NetworkWorld::kGameEventHistory> eventAt{};
        // Playing.
        bool active = false;
        uint64_t target = 0;
        double from = 0, until = 0, began = 0, shownAt = 0;
        uint64_t eventCursor = 0;
        struct Hidden {
            Entity entity;
            bool mesh = false, model = false;   // which were visible
        };
        std::vector<Hidden> hidden;
        std::vector<Entity> hiddenRoots;   // objects hidden with their subtrees
        std::vector<Entity> presented;   // host: PresentationTransforms to take off
        const KillCamFrame* frame(double at) const;   // newest frame at or before at
        const KillCamFrame* after(const KillCamFrame* f) const;
    };
    std::unique_ptr<KillCam> killCam;
    void allocateKillCam();
    void recordKillCam();   // each present(), live
    void showKillCam();   // each present() while playing
    void endKillCam();
    std::unique_ptr<ReplayControl> replayControl;
    std::string replayError;
    NetResult<void> beginReplay();
    void advanceReplay();   // each fixed tick: the records due by the clock
    void seekReplay(double seconds);
    bool applyReplayRecord(const ReplayRecord& r, bool suppressEvents, bool interpolate);
    void replayKeyframe(std::span<const uint8_t> body, bool interpolate, uint32_t tick);
    void replayObjectState(const ReplayObject& r, bool interpolate, uint32_t tick);
    void replayRemove(uint64_t id);
    std::unordered_map<uint64_t, uint32_t> byId;   // network ID -> index into objects
    uint64_t nextId = 1;   // host
    uint64_t highestId = 0;   // client: IDs up to this one were spawned at some point
    uint32_t serial = 0;   // the newest control serial sent (host) or applied (client)
    uint32_t snapshotId = 0;   // host
    std::unordered_map<std::string, Entity> localKeys;   // client: authored roots by key
    // Client baseline: begun with BaselineBegin, ended (digest checked) by BaselineEnd,
    // committed into the world once the host is also validated.
    uint32_t baselineId = 0;
    uint16_t baselineCount = 0, maxEntities = kMaxNetworkObjects;
    bool baselineBegun = false, baselineEnded = false, committed = false, activated = false;
    Digest baselineDigest{};
    uint64_t controlled = 0;   // client: Active's controlled_entity
    std::array<HeldSnapshot, kMaxHeldSnapshots> held{};
    uint32_t lastAppliedTick = 0;   // client: newest snapshot tick applied to anything
    bool haveApplied = false;
    double lastSnapshotAt = -1;   // client: when a snapshot record was last applied
    double lastResync = -1e9;
    std::array<double, kMaxResyncsPerMinute> resyncTimes{-1e9, -1e9, -1e9};
    // Host scratch, sized once: records picked for a peer, part boundaries, a part.
    std::vector<uint32_t> pick, partEnds;
    std::array<uint8_t, kMaxUnreliableMessageBytes> part{};
    std::array<uint8_t, kMaxReliableMessageBytes> controlOut{};   // lifecycle messages being queued
    bool captureWarned = false;

    // ---- Input and commands (NetworkInput.cpp) ----
    // Client clock: Pong samples (the host tick when it arrived, the round trip), the best
    // of the last eight used. Inputs: the last target tick sent and the last four sent.
    struct ClockSample {
        double hostTick = 0;   // estimated host tick at `at`
        double at = 0;
        double rtt = 0;
    };
    std::array<ClockSample, 8> clock{};
    uint32_t clockSamples = 0, clockNext = 0;
    uint32_t pingId = 0, pingsSent = 0;
    double nextPing = 0;
    uint32_t firstInputTick = 0;   // client: Active's first_input_tick
    uint32_t lastInputTick = 0;
    bool sentInput = false;
    bool inputClocked = false;   // the last target tick came from the measured clock
    std::array<InputCommand, kMaxInputsPerMessage> recentInputs{};
    uint32_t recentCount = 0;
    uint32_t clientCommandSeq = 0;
    std::vector<double> clientTokens, clientTokensAt;   // client: the same rate limits
    // Accepted commands waiting for pollCommand.
    std::array<ReceivedCommand, NetworkWorld::kMaxQueuedCommands> commands{};
    uint32_t commandHead = 0, commandCount = 0;
    std::string beginError;   // what a NetError from beginReplication() points at
    // The smoothed host clock: host tick = clockOffset + now * tick_rate.
    double clockOffset = 0;
    bool haveClockOffset = false;

    // ---- Prediction and presentation (NetworkPrediction.cpp) ----
    struct Predicted {
        uint32_t tick = 0;
        uint32_t incarnation = 0;
        PredictedMove move;
        CharacterMotionState state;   // after the command
        bool used = false;
    };
    std::array<Predicted, NetworkWorld::kPredictionHistory> history{};
    uint32_t newestPredicted = 0, oldestPredicted = 0;
    bool havePredicted = false;
    uint32_t predictedIncarnation = 0;
    glm::vec3 offset{0.0f};   // visual offset when the last correction happened
    double offsetAt = -1e9;
    std::string warning;
    double warningAt = -1e9;
    std::unique_ptr<InterpolationEngine> interpolation;   // client, once Active
    std::vector<uint16_t> freeSlots;
    std::vector<Entity> predictedScratch;

    // ---- Combat history and game events (NetworkCombat.cpp) ----
    std::unique_ptr<RewindHistoryBuffer> rewind;   // host, made at the first recorded tick
    std::vector<RewindPlayerState> rewindStates;   // per slot, this tick
    std::vector<Entity> rewindEntities;   // per slot: the character recorded this tick
    std::vector<Entity> shotIgnore;   // scratch: the live characters a shot's world ray skips
    // Every game event made (host, offline) or received (client) this session, the newest
    // kGameEventHistory kept: event n (counting from 0) is at n % kGameEventHistory.
    std::array<ReceivedGameEvent, NetworkWorld::kGameEventHistory> gameEvents{};
    uint64_t gameEventCount = 0;
    uint32_t gameEventSeq = 0;   // host: the last event_seq sent; client: the last received
    bool haveGameEventSeq = false;
    std::array<uint8_t, kMaxEventPayloadBytes> eventBytes{};
    void recordCombat();
    ReceivedGameEvent& storeGameEvent();
    void gameEventMessage(const GameEvent& event);
    void sendHostPings();
    void hostPong(Peer& p, const Pong& pong);
    void clientPing(Peer& h, const Ping& ping);
    double peerRoundTrip(const Peer& p) const;   // the worst recent sample, 0 until measured
    void clearCombat();

    PhysicsWorld* physics() const { return w.m_physics; }
    Entity controlledEntityNow() const;
    bool predictsControlled() const;   // prediction is on for the controlled object
    void clearPrediction();
    void resetPrediction(const char* why);
    // Client: one command predicted (its move from the game, its step from physics).
    void predict(const InputCommand& command, Entity entity);
    // Client: the host's state for the controlled object at tick, replacing what
    // applyState did to its motion.
    void reconcile(NetObject& o, uint32_t tick, const CharacterMotionState& host);
    // A snapshot record for the controlled character: everything applies except its
    // motion, which goes to reconcile().
    void applyPredicted(NetObject& o, uint32_t tick);
    // A materialized object or a new incarnation: no blending or prediction from before.
    void newLife(NetObject& o);
    glm::vec3 visualOffset(double time) const;
    // Interpolation: a slot for an object shown behind the host's clock.
    void startInterpolation();
    void releaseSlot(NetObject& o);
    void pushInterpolation(NetObject& o, uint32_t tick);

    const NetworkSettings& settings() const { return w.m_start.settings; }
    bool host() const { return w.m_role == NetworkRole::Authority; }
    uint32_t maxClients() const;
    Peer* find(ConnectionId connection);
    uint32_t count(Peer::Phase phase) const;
    uint32_t admittedCount() const;
    uint32_t used() const;
    void enter(Peer& p, Peer::Phase phase);
    bool send(ConnectionId connection, const MessageBody& body);
    void drop(Peer& p, ReasonCode reason);
    void reject(Peer& p, ReasonCode reason, std::string_view diagnostic);
    void failClient(ReasonCode reason, const char* why) { w.fail(reason, why); }
    void admit(Peer& p);
    void maybeAdmit(Peer& p);
    void maybeSynchronized();

    // Transport (NetworkWorld.cpp).
    void poll();
    void finishFail();
    void onEvent(const TransportEvent& event) override;
    void hostEvent(const TransportEvent& event);
    void clientEvent(const TransportEvent& event);
    void onMessage(const ReceivedMessage& message) override;
    void hostMessage(Peer& p, const ReceivedMessage& message);
    void hello(Peer& p, const MessageHeader& header, const Hello& hello);
    void clientMessage(Peer& h, const ReceivedMessage& message);
    void challenge(Peer& h, const MessageHeader& header, const Challenge& c);
    void checkTimeouts();

    // ---- Replication (NetworkReplication.cpp) ----
    NetObject* object(uint64_t id);
    NetObject* objectOf(Entity entity);
    void insert(NetObject object);
    void erase(uint64_t id);
    void writeIdentity(const NetObject& o);   // the entity's NetworkIdentity
    // begin(): the host numbers the scene's network objects, a client indexes them by key.
    NetResult<void> beginReplication();
    void clearReplication();
    // Host.
    bool captureState(NetObject& o);
    void encodeSpawn(const NetObject& o, Spawn& spawn) const;
    bool append(Peer& p, std::span<const uint8_t> bytes, uint32_t controlSerial);
    bool enqueue(Peer& p, const MessageBody& body);
    void broadcast(const MessageBody& body);
    void startBaseline(Peer& p);
    void ready(Peer& p, const Ready& ready);
    void resyncRequest(Peer& p);
    void changeOwner(NetObject& o, uint16_t slot);
    void ownerLeft(uint16_t slot);
    void despawnObject(uint64_t id);
    void flushControl(Peer& p);
    void flushAll();
    void sweepDestroyed();
    void sendSnapshots();
    void sendSnapshot(Peer& p);
    // After a snapshot tick: raises or lowers the peer's update level (degrade_updates).
    // roomy: the snapshot used at most one undegraded snapshot's budget, so the level
    // below would fit too.
    void adjustUpdateLevel(Peer& p, bool pressured, bool roomy);
    // Client. replicationMessage is false for a message that isn't replication's.
    bool replicationMessage(const DecodedMessage& decoded);
    bool spawnMessage(const Spawn& spawn);
    bool checkSerial(uint32_t controlSerial);
    bool validState(const ReplicationProfile& profile, std::span<const uint8_t> bytes);
    void tryCommit();
    bool commitBaseline();
    bool materialize(NetObject& o);
    void applyState(NetObject& o);
    bool applySnapshot(const Snapshot& snapshot);
    void holdSnapshot(std::span<const uint8_t> bytes, uint32_t requiredSerial);
    void releaseHeld();
    void expireHeld();
    void requestResync(uint8_t reason);
    Digest catalogDigest() const;

    // ---- Input and commands (NetworkInput.cpp) ----
    Peer* peerForSlot(uint16_t slot);
    void inputsMessage(Peer& p, const Inputs& inputs);
    void commandMessage(Peer& p, const Command& command);
    void pingMessage(Peer& p, const Ping& ping);
    void pongMessage(const Pong& pong);
    void sendPings();
    // Whether the command may be taken from this sender: permission, target, rate. why
    // says why not.
    bool commandAllowed(
        const CommandDesc& desc, uint16_t sender, uint64_t target, Entity& targetEntity, std::vector<double>& tokens,
        std::vector<double>& tokensAt, const char*& why);
    bool queueCommand(
        const CommandDesc& desc, uint16_t sender, uint64_t target, Entity targetEntity, const ProfileValue& payload);
    bool estimatedHostTick(double& out) const;
    double bestRtt() const;
    void clearInput();
};

}   // namespace shockwave::net
