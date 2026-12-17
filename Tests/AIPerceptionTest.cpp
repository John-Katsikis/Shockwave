// AI1 without a GPU (docs/AI.md): sight in the open, behind a wall, behind the agent and
// close by; losing sight and forgetting; hearing a noise; the per-tick ray budget with 100
// agents and 100 targets; determinism; and ai_enabled false. Walls are static box
// colliders in a real PhysicsWorld, as Play uses.
#include <AI/AICheck.h>
#include <AI/AIWorld.h>

#include <Engine/Components.h>
#include <Engine/PhysicsComponents.h>
#include <Core/Jobs.h>
#include <Physics/Physics.h>

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

constexpr double kDt = 1.0 / 60.0;

Entity wall(World& world, glm::vec3 centre, glm::vec3 half) {
    const Entity e = world.create();
    world.add<Transform>(e, {centre});
    Collider c;
    c.halfExtents = half;
    world.add<Collider>(e, c);
    RigidBody body;
    body.motion = RigidBody::Motion::Static;
    world.add<RigidBody>(e, body);
    return e;
}

// An agent at `at` looking along -Z, unless turned.
Entity agent(World& world, glm::vec3 at, float yawDegrees = 0, int team = 1) {
    const Entity e = world.create();
    Transform t;
    t.position = at;
    t.rotation = glm::angleAxis(glm::radians(yawDegrees), glm::vec3(0, 1, 0));
    world.add<Transform>(e, t);
    AISenses s;
    s.team = team;
    world.add<AISenses>(e, s);
    return e;
}

Entity target(World& world, glm::vec3 at, int team = 0) {
    const Entity e = world.create();
    world.add<Transform>(e, {at});
    AIPerceivable p;
    p.team = team;
    world.add<AIPerceivable>(e, p);
    return e;
}

struct Rig {
    World world;
    std::unique_ptr<JobSystem> jobs = std::make_unique<JobSystem>(2);
    std::unique_ptr<PhysicsWorld> physics;
    std::unique_ptr<AIWorld> ai;
    uint64_t tick = 0;
    void start(AISettings settings = {}) {
        physics = std::make_unique<PhysicsWorld>(world, *jobs);
        physics->synchronize();
        ai = std::make_unique<AIWorld>(world, nullptr, settings);
        ai->setRaycast(
            [this](const glm::vec3& o, const glm::vec3& d, float distance, Entity ignore) -> std::optional<AIRayHit> {
                if (const auto hit = physics->raycast(o, d, distance, ignore))
                    return AIRayHit{hit->entity, hit->distance};
                return std::nullopt;
            });
    }
    void step(int n = 1) {
        for (int i = 0; i < n; ++i) ai->fixedTick(kDt, tick++);
    }
    const AIMemory& memory(Entity e) {
        const AIMemory* m = world.get<AIMemory>(e);
        check(m != nullptr, "the agent has an AIMemory");
        return *m;
    }
};

void openGround() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    const Entity t = target(r.world, {0, 0, -15});   // half of sight_range 30
    r.start();
    int alertedAt = -1;
    for (int i = 1; i <= 60 && alertedAt < 0; ++i) {
        r.step();
        if (r.memory(a).state == AIAwareness::Alerted) alertedAt = i;
    }
    // notice_time 0.6 s is 36 ticks; within one tick of it.
    check(
        alertedAt >= 35 && alertedAt <= 37,
        "alerted at half range after notice_time: tick " + std::to_string(alertedAt));
    check(r.memory(a).target == t && r.memory(a).visible, "the target is in sight");
    std::cout << "  open ground: alerted at tick " << alertedAt << "\n";
}

void behindWall() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    wall(r.world, {0, 1.5f, -5}, {3, 1.5f, 0.25f});
    target(r.world, {0, 0, -15});
    r.start();
    r.step(600);
    check(
        r.memory(a).state == AIAwareness::Unaware && !r.memory(a).target.valid(), "behind the wall: unaware for 10 s");
    std::cout << "  behind a wall: unaware\n";
}

void behindAgent() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    target(r.world, {0, 0, 10});   // behind: the agent looks along -Z
    r.start();
    r.step(120);
    check(r.memory(a).state == AIAwareness::Unaware, "behind the agent at 10 m: unaware");
    Rig close;
    const Entity b = agent(close.world, {0, 0, 0});
    target(close.world, {0, 0, 2});
    close.start();
    close.step();
    check(close.memory(b).state == AIAwareness::Alerted, "behind the agent at 2 m: alerted at once");
    std::cout << "  behind the agent: unaware at 10 m, alerted at 2 m\n";
}

void losingSight() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    wall(r.world, {4, 1.5f, -10}, {2, 1.5f, 0.5f});   // x 2..6, between the agent and x>3 at z -15
    const Entity t = target(r.world, {-4, 0, -15});
    r.start();
    r.step(120);
    check(r.memory(a).state == AIAwareness::Alerted && r.memory(a).visible, "seen first");
    // Walk right, behind the wall, 2 m/s.
    glm::vec3 lastSeen = r.world.get<Transform>(t)->position;
    int lostAt = -1;
    for (int i = 0; i < 300; ++i) {
        r.world.get<Transform>(t)->position.x += float(2.0 * kDt);
        r.step();
        if (r.memory(a).visible)
            lastSeen = r.world.get<Transform>(t)->position;
        else if (lostAt < 0)
            lostAt = i;
    }
    check(lostAt > 0, "sight is lost behind the wall");
    check(!r.memory(a).visible, "not visible");
    check(glm::length(r.memory(a).lastKnown - lastSeen) <= 0.5f, "last_known is where it was last seen");
    check(r.memory(a).state != AIAwareness::Unaware, "still remembered for a while");
    bool forgot = false;
    int ticks = 0;
    for (; ticks < 60 * 14 && !forgot; ++ticks) {
        r.step();
        for (const AIEvent& e : r.ai->events()) forgot |= e.kind == AIEventKind::Forgot && e.subject == t;
    }
    const double since = (300 - lostAt + ticks) * kDt;
    check(forgot && !r.memory(a).target.valid(), "forgotten");
    check(since >= 11.9 && since <= 12.1, "forgotten after forget_time: " + std::to_string(since) + " s unseen");
    std::cout << "  lost sight, forgotten after " << since << " s\n";
}

void hearing() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    wall(r.world, {0, 1.5f, -5}, {5, 1.5f, 0.25f});
    const Entity shooter = target(r.world, {0, 0, -30});
    r.start();
    r.step(10);
    check(r.memory(a).state == AIAwareness::Unaware, "unaware before the shot");
    r.ai->reportNoise({0, 1, -30}, 40, shooter, 0);
    r.step();
    check(r.memory(a).state == AIAwareness::Suspicious, "a 40 m noise at 30 m: suspicious");
    check(glm::length(r.memory(a).lastKnown - glm::vec3(0, 1, -30)) < 1e-3f, "last_known at the noise");
    bool heard = false;
    for (const AIEvent& e : r.ai->events()) heard |= e.kind == AIEventKind::HeardNoise && e.agent == a;
    check(heard, "a HeardNoise event");
    // A noise of its own team isn't heard.
    Rig quiet;
    const Entity b = agent(quiet.world, {0, 0, 0});
    quiet.start();
    quiet.ai->reportNoise({0, 1, -10}, 40, kNullEntity, 1);
    quiet.step();
    check(quiet.memory(b).state == AIAwareness::Unaware, "its own team's noise: unaware");
    std::cout << "  hearing: suspicious, last_known at the noise\n";
}

void budget() {
    Rig r;
    std::vector<Entity> agents, targets;
    for (int i = 0; i < 100; ++i) agents.push_back(agent(r.world, {float(i), 0, 0}));
    for (int i = 0; i < 100; ++i) targets.push_back(target(r.world, {float(i), 0, -10}));
    AISettings settings;
    settings.raysPerTick = 64;
    r.start(settings);
    int peak = 0;
    for (int i = 0; i < 180; ++i) {
        r.step();
        peak = std::max(peak, r.ai->stats().rays);
    }
    check(peak <= 64, "never more than 64 rays in a tick: " + std::to_string(peak));
    // Every pair well inside the cone (55 degrees each side, at 10 m) and range is seen.
    size_t pairs = 0;
    for (int i = 0; i < 100; ++i)
        for (int j = 0; j < 100; ++j) {
            if (std::abs(i - j) > 12) continue;
            ++pairs;
            check(
                r.ai->sees(agents[size_t(i)], targets[size_t(j)]),
                "agent " + std::to_string(i) + " sees target " + std::to_string(j) + " within 3 s");
        }
    std::cout << "  budget: " << pairs << " pairs seen in 3 s, at most " << peak << " rays a tick\n";
}

std::string memoryText(World& world, const std::vector<Entity>& agents) {
    std::ostringstream out;
    for (const Entity e : agents) {
        const AIMemory* m = world.get<AIMemory>(e);
        out << m->target.index << " " << m->lastKnown.x << " " << m->lastKnown.z << " " << m->awareness << " "
            << int(m->state) << " " << m->visible << " " << m->secondsSinceSeen << ";";
    }
    return out.str();
}

std::vector<std::string> run() {
    Rig r;
    std::vector<Entity> agents;
    for (int i = 0; i < 6; ++i) agents.push_back(agent(r.world, {float(i) * 3, 0, 0}, float(i * 40)));
    std::vector<Entity> targets;
    for (int i = 0; i < 4; ++i) targets.push_back(target(r.world, {float(i) * 5 - 5, 0, -12}));
    wall(r.world, {4, 1.5f, -6}, {1.5f, 1.5f, 0.25f});
    AISettings settings;
    settings.raysPerTick = 5;
    r.start(settings);
    std::vector<std::string> ticks;
    for (int i = 0; i < 400; ++i) {
        for (size_t t = 0; t < targets.size(); ++t)
            r.world.get<Transform>(targets[t])->position.x += float(std::sin(i * 0.05 + double(t)) * 0.05);
        if (i == 100) r.ai->reportNoise({0, 0, -20}, 30, targets[0], 0);
        r.step();
        ticks.push_back(memoryText(r.world, agents));
    }
    return ticks;
}

void determinism() {
    check(run() == run(), "two runs give identical AIMemory on every agent at every tick");
    std::cout << "  determinism: identical\n";
}

void offSwitch() {
    Rig r;
    const Entity a = agent(r.world, {0, 0, 0});
    target(r.world, {0, 0, -2});
    AISettings settings;
    settings.enabled = false;
    r.start(settings);
    r.ai->reportNoise({0, 0, -1}, 40, kNullEntity, 0);
    r.step(120);
    check(!r.world.has<AIMemory>(a), "ai_enabled false: AIMemory is never written");
    check(r.ai->stats().raysTotal == 0, "and no rays are cast");
    std::cout << "  off: nothing written, no rays\n";
}

void checks() {
    World world;
    const Entity a = world.create();
    AISenses bad;
    bad.sightAngle = 400;
    bad.sightRange = 0;
    world.add<AISenses>(a, bad);
    std::vector<Diagnostic> problems;
    validateAI(world, "test.swscene", problems);
    auto has = [&](const char* code) {
        for (const auto& p : problems)
            if (p.code == code) return true;
        return false;
    };
    check(has("AISensesNoTransform") && has("AISightAngle") && has("AISenseRange"), "check codes");
    check(has("AINothingToNotice"), "nothing to notice: warning");
    std::cout << "  check: codes reported\n";
}

}   // namespace

int main() {
    try {
        registerAIComponents();
        openGround();
        behindWall();
        behindAgent();
        losingSight();
        hearing();
        budget();
        determinism();
        offSwitch();
        checks();
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
    std::cout << "ai_perception: all passed\n";
    return 0;
}
