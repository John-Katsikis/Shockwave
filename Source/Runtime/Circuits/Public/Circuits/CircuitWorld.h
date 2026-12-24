#pragma once

// CircuitWorld: runs circuits during Play. One per Play session, a subsystem PlaySession
// adds after the GameMode's beginPlay. Every event runs on the main thread, after the
// matching GameMode hook: the game circuit first, then entity circuits in entity order.
//
//   BeginPlay    Play starts (or the entity appears, for one spawned later)
//   EndPlay      Play stops
//   FixedTick    every simulation tick, after GameMode::fixedUpdate (outputs dt)
//   Frame        every rendered frame, after GameMode::frame (outputs dt)
//   ActionPressed / ActionReleased   an input action, checked once a frame
//   TriggerEnter / TriggerExit       entity circuits: a sensor collider touched (outputs other)
//   BeforeSave / AfterLoad           the game circuit: around save games
//   UICommand    the game circuit: a UI element's onclick="command" (outputs value, element, document)
//   AI.On*       an agent noticed, lost or heard something, just before the fixed tick
//   Network.*    session events and the host's game events, at the start of a fixed tick
//
// In network play each entity circuit runs only where its Circuit component's execution
// says (Authority: the host; LocalOwner: the owner's machine; Presentation: everywhere),
// and the game circuit only on the host. A circuit that uses nodes its execution doesn't
// allow isn't run at all, and says why (circuitScopeProblems).
//
// Entity circuits keep their variables in the entity's CircuitVars, so they show in the
// Inspector and go into save games. The game circuit's go into the save game's values as
// "circuit.<name>", written in beforeSave and read back in afterLoad.
//
// Saving a .swcircuit while playing compiles it again; running circuits move to the new
// version and keep variables whose name and type are unchanged.

#include <Circuits/CircuitProgram.h>
#include <Engine/Subsystem.h>
#include <Engine/World.h>

#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace shockwave {

struct AIEvent;

class CircuitWorld final : public Subsystem {
public:
    // gameCircuit: inside Content, or empty for none.
    CircuitWorld(World& world, CircuitHost host, std::string gameCircuit = {});
    ~CircuitWorld() override;
    CircuitWorld(const CircuitWorld&) = delete;
    CircuitWorld& operator=(const CircuitWorld&) = delete;

    // Main thread, from PlaySession.
    // Main-thread gameplay commands. Accepted messages are delivered FIFO on the next
    // frame/tick boundary, never recursively inside a node. Null target means game circuit.
    // Returns false when stopped, full, invalid, or the target has no matching handler.
    bool
    send(Entity target, std::string message, Entity sender = kNullEntity, float amount = 0.0f, std::string value = {});
    void beginPlay();
    void endPlay();
    void fixedTick(double dt);   // runs trigger events from the physics step too
    // Level.OnTravelFinished, in every circuit (S05). The host calls it after the change.
    void travelFinished(
        int32_t ticket, bool succeeded, const std::string& level, const std::string& from, const std::string& code,
        const std::string& message);
    void frame(double dt);   // input actions, then Frame; picks up edited circuits
    // Animation.OnEvent: in e's own circuit and the game circuit. The host calls it after
    // the frame's animation update, once per event.
    void animationEvent(Entity e, const std::string& name);
    // Sequence.OnEvent: in the player entity's own circuit and the game circuit. The host
    // calls it after the sequences' fixed tick, once per event, in time order.
    void sequenceEvent(Entity player, const std::string& name);
    // AI.On*: in the agent's own circuit and the game circuit. The host calls it before the
    // fixed tick, once per event of this tick, where the AI runs (the host, or offline).
    void aiEvent(const AIEvent& event);
    // Game circuit values for save games: BeforeSave runs, then they're written with set.
    void beforeSave(const std::function<void(const std::string& key, const std::string& value)>& set);
    // After a save game replaced the world: variables come back from the entities'
    // CircuitVars and, for the game circuit, from get (nullopt-like: return false when
    // the save doesn't have the key). Then AfterLoad runs.
    void afterLoad(const std::function<bool(const std::string& key, std::string& value)>& get);
    // Loading a save rebuilds the physics world; circuits follow it to the new one.
    void setPhysics(PhysicsWorld* physics) { m_host.physics = physics; }

    // Problems loading or running circuits this session, "file:line: message", once each.
    const std::vector<std::string>& diagnostics() const { return m_diagnostics; }
    size_t instanceCount() const { return m_instances.size() + (m_game.program ? 1 : 0); }
    // A variable's value now: of the entity's circuit, or with kNullEntity, the game
    // circuit's. Null if there's no such circuit or variable. For tools and tests.
    const Value* variable(Entity entity, std::string_view name) const;
    // How many instructions one event may run before it's stopped (an endless loop).
    static constexpr uint64_t kInstructionBudget = 1'000'000;

    struct DebugEntry {
        Entity entity;
        std::string circuit, node;
        int line = 0;
        std::vector<std::pair<std::string, std::string>> inputs, outputs;
    };
    // Optional bounded node history. No pin formatting when tracing is disabled.
    void setTracing(bool enabled) { m_tracing = enabled; }
    bool tracing() const { return m_tracing; }
    const std::deque<DebugEntry>& trace() const { return m_trace; }
    void clearTrace() { m_trace.clear(); }
    // Breakpoints are session-local, by circuit path and node name.
    void setBreakpoint(std::string circuit, std::string node, bool enabled);
    bool hasBreakpoint(std::string_view circuit, std::string_view node) const;
    bool debugPaused() const { return m_debugPaused; }
    // Network play turns breakpoints and single steps off: a host can't stop the match
    // for everyone, and a client can't stop its own clock. Off also resumes a pause.
    void setBreakpointsAllowed(bool allowed);
    bool breakpointsAllowed() const { return m_breakpointsAllowed; }
    const DebugEntry& debugLocation() const { return m_location; }
    void debugContinue(bool singleStep = false);

private:
    // An event about an entity: in e's own circuit and the game circuit. values go to the
    // event node's outputs, in order.
    void entityEvent(CircuitEvent event, std::string_view param, Entity e, std::span<const Value> values);
    struct Instance {
        std::shared_ptr<const CircuitProgram> program;
        std::string path;
        std::vector<Value> regs;
        uint64_t generation = 0;
        bool begun = false, dirty = false;
        int64_t pc = -1;
        std::vector<uint32_t> resumeStack;
        bool resumed = false, suspended = false;
        uint64_t budget = kInstructionBudget;
        CircuitExecution execution = CircuitExecution::Authority;
    };
    static uint64_t key(Entity e) { return (uint64_t(e.generation) << 32) | e.index; }

    // Starts, moves and drops instances to match the world's Circuit components and the
    // circuits' latest versions; then runs BeginPlay for new ones once Play has begun.
    void refresh();
    void beginNew();
    Instance* instanceOf(Entity e);
    std::string entityName(Entity e) const;
    void storeAll();
    void start(Instance& instance, std::shared_ptr<const CircuitProgram> program);
    void migrate(Instance& instance, std::shared_ptr<const CircuitProgram> program);
    void applyVars(Instance& instance, Entity entity);
    void storeVars(Instance& instance, Entity entity);
    // Runs every entry for this event in one instance; data goes into the event node's
    // outputs first (dt, other, value...).
    void dispatch(
        Instance& instance, Entity self, CircuitEvent event, std::string_view param = {},
        const std::function<void(const CircuitProgram::CallSite&, std::vector<Value>&)>& data = {});
    void dispatchAll(
        CircuitEvent event, std::string_view param = {},
        const std::function<void(const CircuitProgram::CallSite&, std::vector<Value>&)>& data = {});
    void run(Instance& instance, Entity self, uint32_t pc);
    // Whether the instance runs on this machine now, by its execution and the session's role.
    bool runsHere(const Instance& instance, Entity self) const;
    // A program checked against the execution it would run with; false (reported) if it can't.
    bool allowed(const CircuitProgram& program, CircuitExecution execution, Entity entity);
    // Session and game events since the last tick, to the Network.* event nodes.
    void dispatchNetwork();
    uint64_t m_eventCursor = 0, m_gameEventCursor = 0;
    void report(const std::string& problem);
    void drainMessages();
    struct Message {
        Entity target, sender;
        std::string name, value;
        float amount;
    };
    std::deque<Message> m_messages;
    static constexpr size_t kMessageBudget = 1024;

    World& m_world;
    CircuitHost m_host;
    std::string m_gamePath;
    Instance m_game;
    std::unordered_map<uint64_t, Instance> m_instances;
    std::vector<Entity> m_order;   // entities with an instance, in entity order
    std::vector<std::string> m_diagnostics;
    std::set<std::string> m_reported;
    std::set<std::string> m_uiCommands;   // with a UIWorld handler already
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);   // UI handlers check it
    bool m_playing = false;
    bool m_tracing = false, m_debugPaused = false, m_skipBreakpoint = false, m_singleStep = false;
    bool m_breakpointsAllowed = true;
    DebugEntry m_location;
    std::set<std::pair<std::string, std::string>> m_breakpoints;
    std::deque<DebugEntry> m_trace;
};

}   // namespace shockwave
