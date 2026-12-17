// AI2 without a GPU (docs/AI.md#behaviour-trees): .swbt parse errors with line numbers;
// truth tables for every composite and decorator, using actions that return a scripted
// list of statuses; the re-evaluation rule (one abort call for a cut-off Running action);
// cooldown, repeat and timeout counting fixed ticks; values, store, emit and saving;
// move_to across a baked navigation mesh in a PlaySession; determinism; reloading a tree;
// and a registered brain in place of the tree (docs/AI.md#plug-in-your-own-ai).
#include <AI/AIBrain.h>
#include <AI/AIComponents.h>
#include <AI/AIWorld.h>
#include <AI/BehaviorTree.h>

#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PlaySession.h>
#include <Navigation/NavComponents.h>
#include <Navigation/Navigation.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

constexpr double kDt = 1.0 / 60.0;

// ---- Scripted leaves --------------------------------------------------------------------------

std::map<std::string, std::vector<AIStatus>> g_script;   // what `scripted <name>` returns, call by call
std::map<std::string, int> g_calls, g_aborts;
std::map<std::string, bool> g_flags;   // what `flag <name>` says

void resetScripts() {
    g_script.clear();
    g_calls.clear();
    g_aborts.clear();
    g_flags.clear();
}

AIStatus scripted(AIActionCall& c) {
    const std::string name(c.text(0));
    if (c.aborting) {
        ++g_aborts[name];
        return AIStatus::Failure;
    }
    const int call = g_calls[name]++;
    const std::vector<AIStatus>& list = g_script[name];
    if (list.empty()) return AIStatus::Success;
    return list[std::min(size_t(call), list.size() - 1)];
}

bool flag(AIActionCall& c) { return g_flags[std::string(c.text(0))]; }

constexpr AIStatus S = AIStatus::Success, F = AIStatus::Failure, R = AIStatus::Running;

// ---- A world with one agent ---------------------------------------------------------------

struct Rig {
    World world;
    std::unique_ptr<AIWorld> ai = std::make_unique<AIWorld>(world);
    Entity agent;
    uint64_t tick = 0;
    explicit Rig(const std::string& tree) {
        agent = world.create();
        world.add<Transform>(agent, {});
        AIBrain brain;
        brain.tree = "AI/test.swbt";
        world.add<AIBrain>(agent, brain);
        ai->addTreeSource("AI/test.swbt", tree);
    }
    void step(int n = 1) {
        for (int i = 0; i < n; ++i) ai->fixedTick(kDt, tick++);
    }
    AIWorld::BrainView view() {
        AIWorld::BrainView v;
        check(ai->brainView(agent, v), "the agent has a brain");
        check(v.problem.empty(), "the tree runs: " + v.problem);
        return v;
    }
    // The root's status after the last tick.
    AIStatus root() { return AIStatus(view().status.at(0)); }
};

const char* name(AIStatus s) { return s == S ? "Success" : s == F ? "Failure" : "Running"; }

void expectRoot(Rig& r, AIStatus want, const std::string& what) {
    const AIStatus got = r.root();
    check(got == want, what + ": root is " + name(got) + ", expected " + name(want));
}

// ---- Parsing ----------------------------------------------------------------------------------

void expectProblem(const std::string& text, const std::string& code, int line, const std::string& what) {
    AITree tree;
    std::vector<Diagnostic> problems;
    if (parseAITree(text, "AI/t.swbt", tree, problems)) resolveAITree(tree, problems);
    for (const Diagnostic& d : problems)
        if (d.code == code && d.line == line) return;
    std::string got;
    for (const Diagnostic& d : problems)
        got += " [" + d.code + " line " + std::to_string(d.line) + ": " + d.message + "]";
    throw std::runtime_error(what + ": expected " + code + " on line " + std::to_string(line) + ", got" + got);
}

void parsing() {
    expectProblem("swbt 1\nroot selector\n   action stop\n", "AITreeIndent", 3, "three spaces");
    expectProblem("swbt 1\nroot selector\n  action stop\n      action stop\n", "AITreeIndent", 4, "two levels deeper");
    expectProblem("swbt 1\nroot selector\n  branch\n", "AITreeUnknownKind", 3, "unknown kind");
    expectProblem(
        "swbt 1\nroot invert\n  action stop\n  action stop\n", "AITreeChildren", 2, "decorator, two children");
    expectProblem("swbt 1\nroot sequence\n  action set ammo 3\n", "AITreeUnknownValue", 3, "set an undeclared value");
    expectProblem(
        "swbt 1\nroot sequence\n  action stop store spot\n", "AITreeUnknownValue", 3, "store an undeclared value");
    expectProblem("swbt 1\nroot sequence\n  action fly_away\n", "AITreeUnknownAction", 3, "unknown action");
    expectProblem(
        "swbt 1\nroot sequence\n  condition wait 3\n", "AITreeUnknownCondition", 3, "an action as a condition");
    expectProblem("swbt 1\nroot sequence\n  action wait\n", "AITreeArguments", 3, "too few arguments");
    expectProblem("swbt 1\nroot sequence\n  action move_to 3\n", "AITreeArguments", 3, "a number for a position");
    expectProblem("swbt 2\nroot sequence\n", "AITreeHeader", 1, "header");
    expectProblem("swbt 1\nroot sequence\n", "AITreeChildren", 2, "an empty sequence");
    // The plan's example parses once its AI3/AI4 actions are left out.
    const std::string example =
        "swbt 1\n\nvalue cover vec3            # per-agent variables\nvalue shots int 0\n\n"
        "root selector\n  sequence \"fight\"\n    condition alerted\n    selector\n"
        "      sequence \"shoot\"\n        condition target_visible\n        action face_target\n"
        "        cooldown 1.2\n          action wait 0.2\n  sequence \"search\"\n"
        "    condition suspicious\n    action move_to last_known\n    action look_around 3\n"
        "  action patrol\n";
    AITree tree;
    std::vector<Diagnostic> problems;
    check(
        parseAITree(example, "AI/example.swbt", tree, problems) && resolveAITree(tree, problems),
        "the example parses: " + (problems.empty() ? std::string() : problems[0].text()));
    check(tree.nodes.size() == 14 && tree.values.size() == 2, "14 nodes and 2 values");
    check(
        tree.nodes[1].label == "fight" && tree.nodes[1].next == 9 && tree.nodes[13].parent == 0,
        "siblings and parents are linked");
    check(aiTreeNeedsNavAgent(tree), "move_to and patrol need a NavAgent");
    const std::string described = describeAITree(tree);
    check(
        described.find("root selector") == 0 || described.find("\nroot selector") != std::string::npos,
        "describe prints the root");
    std::cout << "  parsing: errors carry codes and line numbers\n";
}

// ---- Truth tables -------------------------------------------------------------------------------

std::string twoLeaves(const char* kind) {
    return std::string("swbt 1\nroot ") + kind + "\n  action scripted a\n  action scripted b\n";
}

void composites() {
    struct Case {
        const char* kind;
        std::vector<AIStatus> a, b;
        AIStatus want;
        int bCalls;
    };
    const Case cases[] = {
        {"selector", {S}, {S}, S, 0}, {"selector", {F}, {S}, S, 1}, {"selector", {F}, {F}, F, 1},
        {"selector", {R}, {S}, R, 0}, {"selector", {F}, {R}, R, 1}, {"sequence", {S}, {S}, S, 1},
        {"sequence", {F}, {S}, F, 0}, {"sequence", {S}, {F}, F, 1}, {"sequence", {R}, {S}, R, 0},
        {"sequence", {S}, {R}, R, 1}, {"parallel", {S}, {S}, S, 1}, {"parallel", {S}, {R}, R, 1},
        {"parallel", {F}, {S}, F, 0}, {"parallel", {R}, {F}, F, 1}, {"parallel", {R}, {R}, R, 1},
    };
    for (const Case& c : cases) {
        resetScripts();
        g_script["a"] = c.a;
        g_script["b"] = c.b;
        Rig r(twoLeaves(c.kind));
        r.step();
        const std::string what = std::string(c.kind) + " " + name(c.a[0]) + "," + name(c.b[0]);
        expectRoot(r, c.want, what);
        check(g_calls["b"] == c.bCalls, what + ": the second child runs " + std::to_string(c.bCalls) + " times");
    }
    // A Running sequence resumes at its Running child; earlier children don't run again.
    resetScripts();
    g_script["a"] = {S};
    g_script["b"] = {R, R, S};
    {
        Rig r(twoLeaves("sequence"));
        r.step(3);
        expectRoot(r, S, "sequence resumes");
        check(g_calls["a"] == 1 && g_calls["b"] == 3, "the first child ran once, the second three times");
    }
    // A parallel succeeds once every child has; a child that succeeded isn't run again.
    resetScripts();
    g_script["a"] = {S};
    g_script["b"] = {R, R, S};
    {
        Rig r(twoLeaves("parallel"));
        r.step(2);
        expectRoot(r, R, "parallel waits for the slow child");
        r.step();
        expectRoot(r, S, "parallel succeeds when both have");
        check(g_calls["a"] == 1, "a child that succeeded isn't run again");
    }
    // A parallel that fails aborts its other Running child.
    resetScripts();
    g_script["a"] = {R};
    g_script["b"] = {R, F};
    {
        Rig r(twoLeaves("parallel"));
        r.step(2);
        expectRoot(r, F, "parallel fails with a child");
        check(g_aborts["a"] == 1 && g_aborts["b"] == 0, "the Running sibling is aborted once");
    }
    std::cout << "  selector, sequence and parallel: truth tables pass\n";
}

void decorators() {
    for (const auto& [in, out] : std::vector<std::pair<AIStatus, AIStatus>>{{S, F}, {F, S}, {R, R}}) {
        resetScripts();
        g_script["a"] = {in};
        Rig r("swbt 1\nroot invert\n  action scripted a\n");
        r.step();
        expectRoot(r, out, std::string("invert ") + name(in));
    }
    // cooldown 0.5: 30 fixed ticks at 60 a second, 15 at 30, whatever the wall clock does.
    for (const double dt : {1.0 / 60.0, 1.0 / 30.0}) {
        resetScripts();
        Rig r("swbt 1\nroot cooldown 0.5\n  action scripted a\n");
        const int ticks = int(std::lround(0.5 / dt));
        int ran = 0;
        for (int i = 0; i <= ticks; ++i) {
            r.ai->fixedTick(dt, r.tick++);
            if (i == 1) std::this_thread::sleep_for(std::chrono::milliseconds(20));   // wall time is ignored
            const bool called = g_calls["a"] > ran;
            ran = g_calls["a"];
            if (i == 0)
                check(called && r.root() == S, "cooldown runs its child the first time");
            else if (i < ticks)
                check(!called && r.root() == F, "cooldown fails without running the child");
            else
                check(called, "cooldown runs the child again after " + std::to_string(ticks) + " ticks");
        }
    }
    // repeat 3: Running until the child has succeeded three times.
    resetScripts();
    {
        Rig r("swbt 1\nroot repeat 3\n  action scripted a\n");
        r.step(2);
        expectRoot(r, R, "repeat after two");
        r.step();
        expectRoot(r, S, "repeat after three");
        check(g_calls["a"] == 3, "the child ran three times");
        g_script["a"] = {F};
        r.step();
        expectRoot(r, F, "repeat fails with its child");
    }
    // timeout 0.1: six ticks of a Running child, then Failure and one abort.
    resetScripts();
    g_script["a"] = {R};
    {
        Rig r("swbt 1\nroot timeout 0.1\n  action scripted a\n");
        r.step(6);
        expectRoot(r, R, "timeout before the time");
        check(g_calls["a"] == 6 && g_aborts["a"] == 0, "the child ran six ticks");
        r.step();
        expectRoot(r, F, "timeout after 0.1 s");
        check(g_calls["a"] == 6 && g_aborts["a"] == 1, "the child is aborted once, not run");
    }
    std::cout << "  invert, cooldown, repeat and timeout: truth tables pass, counting fixed ticks\n";
}

// ---- The re-evaluation rule ------------------------------------------------------------------

void reevaluation() {
    resetScripts();
    g_script["patrol"] = {R};
    g_script["shoot"] = {R};
    Rig r("swbt 1\nroot selector\n  sequence \"fight\"\n    condition flag alert\n    action scripted shoot\n"
          "  action scripted patrol\n");
    r.step(10);
    check(g_calls["patrol"] == 10 && g_aborts["patrol"] == 0, "patrol runs, never aborted");
    check(r.view().running == "root > scripted", "the Running path is root > scripted: " + r.view().running);
    g_flags["alert"] = true;
    r.step();
    check(g_aborts["patrol"] == 1, "a higher branch cuts patrol off with exactly one abort call");
    check(g_calls["shoot"] == 1 && r.view().running == "root > fight > scripted", "the fight branch runs");
    r.step(10);
    check(g_aborts["patrol"] == 1 && g_calls["patrol"] == 10, "no more calls or aborts for patrol");
    // A Running sequence resumes at its Running child without checking the condition
    // before it again; actions that finish by themselves get no abort.
    g_flags["alert"] = false;
    g_script["shoot"] = {S};
    g_script["patrol"] = {S};
    r.step();
    check(g_calls["shoot"] == 12 && g_calls["patrol"] == 10, "fight resumes at shoot, which finishes");
    r.step(5);
    check(g_calls["patrol"] == 15, "then patrol runs again");
    check(g_aborts["shoot"] == 0 && g_aborts["patrol"] == 1, "finishing with Success is never aborted");
    std::cout << "  re-evaluation: one abort for a cut-off Running action, none otherwise\n";
}

// ---- Values, emit, saving -------------------------------------------------------------------

void valuesAndEvents() {
    resetScripts();
    Rig r("swbt 1\nvalue spot vec3\nvalue shots int 2\nvalue armed bool\nroot sequence\n"
          "  action set shots 5\n  action set spot self\n  action set armed true\n  condition value_set spot\n"
          "  action emit \"ready\"\n  repeat\n    action wait 1\n");
    r.world.get<Transform>(r.agent)->position = {3, 0, 4};
    r.step();
    const AIWorld::BrainView v = r.view();
    check(v.values[0].set && v.values[0].vector == glm::vec3(3, 0, 4), "set spot self");
    check(v.values[1].number == 5 && v.values[2].number == 1, "set shots 5, armed true");
    bool emitted = false;
    for (const AIEvent& e : r.ai->events()) emitted |= e.kind == AIEventKind::Custom && e.name == "ready";
    check(emitted, "emit adds a Custom event");
    const std::string saved = r.world.get<AIBrain>(r.agent)->values;
    check(
        saved.find("shots=5") != std::string::npos && saved.find("spot=3 0 4") != std::string::npos,
        "values are kept in AIBrain.values: " + saved);
    // After a load the tree restarts from the root with its saved values.
    r.world.get<AIBrain>(r.agent)->values = "shots=9;spot=1 2 3";
    r.ai->afterLoad();
    r.ai->addTreeSource("AI/test.swbt", "swbt 1\nvalue spot vec3\nvalue shots int 2\nroot action wait 10\n");
    r.step();
    const AIWorld::BrainView loaded = r.view();
    check(
        loaded.values[1].number == 9 && loaded.values[0].vector == glm::vec3(1, 2, 3), "values come back from a save");
    std::cout << "  values: set, store, value_set, emit and saves work\n";
}

// ---- Reloading ----------------------------------------------------------------------------------

void reloading() {
    resetScripts();
    g_script["a"] = {R};
    Rig r("swbt 1\nroot action scripted a\n");
    r.step(3);
    r.ai->addTreeSource("AI/test.swbt", "swbt 1\nroot action scripted b\n");
    r.step();
    check(g_aborts["a"] == 1 && g_calls["b"] == 1, "a changed tree restarts from the root, aborting what ran");

    // From a file: changed on disk, picked up within half a second of play.
    const fs::path root = fs::temp_directory_path() / "shockwave_ai_behavior";
    fs::remove_all(root);
    fs::create_directories(root / "AI");
    auto write = [&](const char* text) { std::ofstream(root / "AI/guard.swbt") << text; };
    write("swbt 1\nroot action scripted c\n");
    World world;
    AIWorld ai(world);
    ai.setContentRoot(root);
    const Entity e = world.create();
    AIBrain brain;
    brain.tree = "AI/guard.swbt";
    world.add<AIBrain>(e, brain);
    uint64_t tick = 0;
    ai.fixedTick(kDt, tick++);
    check(g_calls["c"] == 1, "the tree is read from Content");
    write("swbt 1\nroot action scripted d\n");
    fs::last_write_time(root / "AI/guard.swbt", fs::last_write_time(root / "AI/guard.swbt") + std::chrono::seconds(2));
    for (int i = 0; i < 31; ++i) ai.fixedTick(kDt, tick++);
    check(g_calls["d"] >= 1, "the changed file is read again during play");
    ai.reloadTrees();
    fs::remove_all(root);
    // A missing file is reported and the agent does nothing.
    World other;
    AIWorld none(other);
    none.setContentRoot(fs::temp_directory_path());
    const Entity lost = other.create();
    AIBrain missing;
    missing.tree = "AI/not-there.swbt";
    other.add<AIBrain>(lost, missing);
    none.fixedTick(kDt, 0);
    AIWorld::BrainView v;
    check(none.brainView(lost, v) && !v.problem.empty() && !v.tree, "a missing tree is reported: " + v.problem);
    std::cout << "  reloading: trees restart when their text or file changes\n";
}

// ---- move_to on a navigation mesh -------------------------------------------------------------

struct NoGame final : GameMode {};
struct TestInstance final : GameInstance {
    std::unique_ptr<GameMode> createGameMode(const World&) override { return std::make_unique<NoGame>(); }
};

Entity box(World& w, const glm::vec3& position, const glm::vec3& size) {
    const Entity e = w.create();
    Transform t{position};
    t.scale = size;
    w.add<Transform>(e, t);
    w.add<Collider>(e, {});
    return e;
}

void moveTo(JobSystem& jobs) {
    for (const bool reachable : {true, false}) {
        World world;
        box(world, {0, -0.25f, 0}, {20, 0.5f, 20});
        box(world, {-2, 1, 0}, {16, 2, 0.5f});   // a wall with a gap at x > 6
        const Entity settings = world.create();
        NavMeshSettings s;
        s.tileSize = 32;
        world.add<NavMeshSettings>(settings, s);
        const Entity agent = world.create();
        world.add<Transform>(agent, {glm::vec3(-4, 0, -3)});
        world.add<NavAgent>(agent, {});
        AIBrain brain;
        brain.tree = "AI/walk.swbt";
        world.add<AIBrain>(agent, brain);
        TestInstance instance;
        PlaySession session(world, jobs, instance);
        session.start();
        session.ai()->addTreeSource(
            "AI/walk.swbt", std::string("swbt 1\nvalue goal vec3 ") + (reachable ? "-4 0 3" : "100 0 100") +
                                "\nroot sequence\n  action move_to goal\n  action emit \"there\"\n");
        bool there = false;
        int ticks = 0;
        AIWorld::BrainView v;
        for (; ticks < 60 * 20 && !there; ++ticks) {
            session.update(kDt);
            for (const AIEvent& e : session.ai()->events()) there |= e.kind == AIEventKind::Custom && e.name == "there";
            if (!reachable) break;
        }
        check(session.ai()->brainView(agent, v), "the walker has a brain");
        if (reachable) {
            check(there, "move_to reaches a point round the wall");
            check(glm::length(world.get<Transform>(agent)->position - glm::vec3(-4, 0, 3)) < 0.6f, "it ends there");
            std::cout << "  move_to: reached a point round the wall in " << ticks << " ticks\n";
        } else {
            check(v.status.at(0) == uint8_t(AIStatus::Failure), "an unreachable point fails within one tick");
            check(!world.get<NavAgent>(agent)->hasDestination, "and sets no goal");
        }
        session.stop();
    }
}

// ---- Determinism --------------------------------------------------------------------------------

std::vector<std::string> runPaths() {
    resetScripts();
    Rig r("swbt 1\nroot selector\n  sequence \"lucky\"\n    condition chance 0.3\n    action look_around 0.5\n"
          "  sequence \"idle\"\n    action wait 0.25\n    action face self\n");
    std::vector<std::string> paths;
    for (int i = 0; i < 600; ++i) {
        r.step();
        paths.push_back(r.view().running + "|" + std::to_string(r.world.get<Transform>(r.agent)->rotation.y));
    }
    return paths;
}

void determinism() {
    const auto a = runPaths(), b = runPaths();
    check(a == b, "two runs give the same Running path every tick");
    int lucky = 0;
    for (const std::string& p : a) lucky += p.find("lucky") != std::string::npos;
    check(lucky > 0 && lucky < 600, "chance picks both branches");
    std::cout << "  determinism: 600 ticks, identical paths\n";
}

// ---- A registered brain ---------------------------------------------------------------------

int g_brainTicks = 0, g_brainStops = 0;

class Counter final : public AICustomBrain {
public:
    void tick(AIBrainContext& c) override {
        ++g_brainTicks;
        c.world.get<Transform>(c.agent)->position.x += 1;
    }
    void stop(AIBrainContext&) override { ++g_brainStops; }
    std::string describe() const override { return "counting"; }
};

void customBrain() {
    const uint64_t token = registerAIBrain(
        "test_counter", [](World&, Entity) -> std::unique_ptr<AICustomBrain> { return std::make_unique<Counter>(); });
    check(token != 0 && aiBrainRegistered("test_counter"), "a brain registers");
    check(
        registerAIBrain("tree", [](World&, Entity) -> std::unique_ptr<AICustomBrain> { return nullptr; }) == 0,
        "'tree' is the behaviour tree's own name");
    Rig r("swbt 1\nroot action wait 100\n");
    r.world.get<AIBrain>(r.agent)->brain = "test_counter";
    r.step(5);
    check(g_brainTicks == 5 && r.world.get<Transform>(r.agent)->position.x == 5, "the brain drives the agent");
    AIWorld::BrainView v;
    check(r.ai->brainView(r.agent, v) && v.brain == "test_counter" && v.running == "counting", "the view names it");
    // Registering it again (a hot reload) replaces the instance; unregistering stops it.
    const uint64_t again = registerAIBrain(
        "test_counter", [](World&, Entity) -> std::unique_ptr<AICustomBrain> { return std::make_unique<Counter>(); });
    check(g_brainStops == 1, "re-registering stops the old instance at once");
    unregisterAIBrain("test_counter", token);
    check(aiBrainRegistered("test_counter"), "the old token doesn't remove the new registration");
    r.step();
    check(g_brainTicks == 6, "the new instance runs");
    unregisterAIBrain("test_counter", again);
    check(g_brainStops == 2 && !aiBrainRegistered("test_counter"), "unregistering stops it");
    r.step();
    check(
        r.ai->brainView(r.agent, v) && v.problem.find("no brain named") != std::string::npos,
        "an agent naming a missing brain says so");
    // Back to the tree.
    r.world.get<AIBrain>(r.agent)->brain.clear();
    r.step();
    check(r.view().running == "root", "the tree runs again: " + r.view().running);

    // Game actions come and go with their module.
    const uint64_t first = registerAIAction("test_game_action", {}, scripted);
    const uint64_t second = registerAIAction("test_game_action", {AIArgumentKind::Text}, scripted);
    unregisterAIAction("test_game_action", first);
    bool listed = false;
    for (const AILeafInfo& leaf : aiLeaves()) listed |= leaf.name == "test_game_action" && leaf.args.size() == 1;
    check(listed, "an old token doesn't remove a newer action");
    unregisterAIAction("test_game_action", second);
    for (const AILeafInfo& leaf : aiLeaves()) check(leaf.name != "test_game_action", "unregistered");
    std::cout << "  custom brain: drives the agent, swaps on reload, stops on unregister\n";
}

}   // namespace

int main() {
    try {
        registerAIComponents();
        registerAIAction("scripted", {AIArgumentKind::Text}, scripted);
        registerAICondition("flag", {AIArgumentKind::Text}, flag);
        JobSystem jobs(2);
        std::cout << "ai_behavior\n";
        parsing();
        composites();
        decorators();
        reevaluation();
        valuesAndEvents();
        reloading();
        moveTo(jobs);
        determinism();
        customBrain();
        std::cout << "ai_behavior: all passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ai_behavior FAILED: " << e.what() << "\n";
        return 1;
    }
}
