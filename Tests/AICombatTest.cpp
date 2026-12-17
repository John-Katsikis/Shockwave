// AI4 without a GPU (docs/AI.md#combat): the aim model's hit fraction against the value its
// spread predicts, for easy, normal and hard; the reaction time before the first shot;
// attack tokens (never more agents firing at a target than tokens); squads (a member behind
// a wall suspects within a tick of another being alerted; roles, dealt again when a member
// dies); the Config/AI.swai parser; and the same numbers on two runs.
#include <AI/AICombat.h>
#include <AI/AIComponents.h>
#include <AI/AIWorld.h>
#include <AI/BehaviorTree.h>

#include <Engine/Components.h>

#include <glm/gtc/constants.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace shockwave;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

constexpr double kDt = 1.0 / 60.0;
constexpr int kDrawTicks = 15;   // 0.25 s

const char* kDifficulties = "swai 1\n"
                            "difficulty easy   reaction 0.7  spread 1.6 tokens 1 notice 1.4\n"
                            "difficulty normal reaction 0.35 spread 1.0 tokens 2 notice 1.0\n"
                            "difficulty hard   reaction 0.2  spread 0.7 tokens 3 notice 0.7\n";

AISettings settingsWith(const std::string& difficulty) {
    AISettings s;
    std::vector<Diagnostic> problems;
    check(parseAIDifficulties(kDifficulties, "AI.swai", s.difficulties, problems), "the difficulty file parses");
    s.difficulty = difficulty;
    return s;
}

Entity agentAt(World& w, const glm::vec3& at, int team = 1) {
    const Entity e = w.create();
    w.add<Transform>(e, {at});
    AISenses s;
    s.team = team;
    w.add<AISenses>(e, s);
    return e;
}

Entity targetAt(World& w, const glm::vec3& at) {
    const Entity e = w.create();
    w.add<Transform>(e, {at});
    AIPerceivable p;
    p.height = 1.6f / 0.75f;   // chest at the agent's eye height: level shots
    w.add<AIPerceivable>(e, p);
    return e;
}

// The chance a point drawn evenly from a disc of radius r lands within half-width a of its
// centre line.
double stripHit(double a, double r) {
    if (a >= r) return 1.0;
    const double x = a / r;
    return 2.0 / glm::pi<double>() * (std::asin(x) + x * std::sqrt(1.0 - x * x));
}

struct Accuracy {
    double hits = 0, expected = 0;
    std::vector<float> yaws;
};

// 2,000 shots at a still target 20 m away, one per error draw, after the aim has settled.
Accuracy accuracy(const std::string& difficulty) {
    World world;
    const Entity agent = agentAt(world, {0, 0, 0});
    world.add<AIAim>(agent, {});
    targetAt(world, {0, 0, -20});
    AIWorld ai(world, nullptr, settingsWith(difficulty));
    Accuracy out;
    const double halfWidth = std::atan(0.25 / 20.0);
    int shots = 0, hits = 0;
    for (int n = 0; shots < 2000; ++n) {
        ai.fixedTick(kDt, uint64_t(n));
        if (n < 180 || n % kDrawTicks != 0) continue;   // 3 s to turn and settle
        const AIAim& aim = *world.get<AIAim>(agent);
        out.yaws.push_back(aim.yaw);
        hits += std::abs(aim.yaw) <= halfWidth;
        ++shots;
        if (shots == 1) out.expected = stripHit(halfWidth, glm::radians(double(ai.aimSpread(agent))));
    }
    out.hits = double(hits) / double(shots);
    return out;
}

void aiming() {
    const Accuracy easy = accuracy("easy"), normal = accuracy("normal"), hard = accuracy("hard");
    for (const auto* a : {&easy, &normal, &hard})
        check(
            std::abs(a->hits - a->expected) <= 0.05,
            "hit fraction " + std::to_string(a->hits) + " is within 5 points of " + std::to_string(a->expected));
    check(easy.hits < normal.hits && normal.hits < hard.hits, "easy hits less than normal, normal less than hard");
    check(accuracy("normal").yaws == normal.yaws, "two runs aim the same");
    std::cout << "  aim: hits " << easy.hits << " / " << normal.hits << " / " << hard.hits << " (predicted "
              << easy.expected << " / " << normal.expected << " / " << hard.expected << ")\n";
}

AIBrain fireTree() {
    AIBrain b;
    b.tree = "AI/fire.swbt";
    return b;
}

void reaction() {
    World world;
    const Entity agent = agentAt(world, {0, 0, 0});
    world.add<AIAim>(agent, {});
    world.add<AIBrain>(agent, fireTree());
    targetAt(world, {0, 0, -10});
    AIWorld ai(world, nullptr, settingsWith("normal"));
    ai.addTreeSource("AI/fire.swbt", "swbt 1\nroot action fire burst 3\n");
    int firstSeen = -1, firstShot = -1;
    for (int n = 0; n < 120 && firstShot < 0; ++n) {
        ai.fixedTick(kDt, uint64_t(n));
        const AIMemory* m = world.get<AIMemory>(agent);
        if (firstSeen < 0 && m && m->visible) firstSeen = n;
        if (const AIFire* f = world.get<AIFire>(agent); f && f->wantsFire) firstShot = n;
    }
    check(firstSeen >= 0 && firstShot >= 0, "the agent sees and then fires");
    const double waited = double(firstShot - firstSeen + 1) * kDt;
    check(waited >= 0.35 - 1e-6, "no shot before the reaction time (" + std::to_string(waited) + " s)");
    check(waited < 0.35 + 2 * kDt, "and the first shot comes right after it");
    std::cout << "  reaction: first shot after " << waited << " s of sight\n";
}

void tokens() {
    World world;
    std::vector<Entity> agents;
    for (int i = 0; i < 5; ++i) {
        const Entity a = agentAt(world, {float(i) - 2.0f, 0, 0});
        world.add<AIAim>(a, {});
        world.add<AIBrain>(a, fireTree());
        agents.push_back(a);
    }
    const Entity target = targetAt(world, {0, 0, -12});
    AISettings settings;
    settings.attackTokens = 2;
    AIWorld ai(world, nullptr, settings);
    ai.addTreeSource("AI/fire.swbt", "swbt 1\nroot action fire burst 3\n");
    int most = 0;
    for (int n = 0; n < 900; ++n) {
        ai.fixedTick(kDt, uint64_t(n));
        int firing = 0;
        for (Entity a : agents)
            if (AIFire* f = world.get<AIFire>(a); f && f->wantsFire) {
                ++firing;
                --f->burstLeft;   // the game fires one shot a tick
            }
        most = std::max(most, firing);
        check(firing <= 2, "never more than two agents firing at once (" + std::to_string(firing) + ")");
        check(ai.attackTokensTaken(target) <= 2, "never more than two tokens taken");
    }
    check(most == 2, "two agents do fire together");
    std::cout << "  tokens: at most 2 of 5 agents firing on any tick\n";
}

void squads() {
    World world;
    const Entity a = agentAt(world, {0, 0, 0});
    const Entity b = agentAt(world, {6, 0, 0});
    const Entity c = agentAt(world, {12, 0, 0});
    for (Entity e : {a, b, c}) world.add<AISquad>(e, {"red"});
    targetAt(world, {0, 0, -2});   // inside a's near range: alerted at once
    AIWorld ai(world, nullptr, {});
    // A wall hides the target from everyone but a.
    ai.setRaycast(
        [&](const glm::vec3& origin, const glm::vec3&, float distance, Entity ignore) -> std::optional<AIRayHit> {
            (void)origin;
            if (ignore == a) return std::nullopt;
            return AIRayHit{kNullEntity, distance * 0.5f};
        });
    int alertedAt = -1, suspectedAt = -1;
    for (int n = 0; n < 30; ++n) {
        ai.fixedTick(kDt, uint64_t(n));
        if (alertedAt < 0 && world.get<AIMemory>(a)->state == AIAwareness::Alerted) alertedAt = n;
        if (suspectedAt < 0 && world.get<AIMemory>(b)->state != AIAwareness::Unaware) suspectedAt = n;
    }
    check(alertedAt >= 0, "the member that sees the target is alerted");
    check(suspectedAt >= 0 && suspectedAt - alertedAt <= 1, "the member behind the wall suspects within one tick");
    check(world.get<AIMemory>(b)->state == AIAwareness::Suspicious, "...and stays suspicious, not alerted");
    check(ai.role(a) == "assault" && ai.role(b) == "flank" && ai.role(c) == "cover", "roles by distance");
    world.destroy(b);
    ai.fixedTick(kDt, 30);
    check(ai.role(a) == "assault" && ai.role(c) == "flank", "roles are dealt again when a member dies");
    std::cout << "  squads: suspicion shared within a tick, roles assault / flank / cover\n";
}

void difficultyFile() {
    std::vector<AIDifficulty> out;
    std::vector<Diagnostic> problems;
    check(
        parseAIDifficulties(kDifficulties, "AI.swai", out, problems) && out.size() == 3 && out[2].tokens == 3,
        "the example parses");
    auto fails = [&](const char* text, const char* code) {
        problems.clear();
        return !parseAIDifficulties(text, "AI.swai", out, problems) && !problems.empty() && problems[0].code == code;
    };
    check(fails("swai 2\n", "AIDifficultyHeader"), "a wrong header");
    check(fails("swai 1\ndifficulty a reaction 1 spread 1 tokens 1\n", "AIDifficultySyntax"), "a missing key");
    check(
        fails("swai 1\ndifficulty a reaction 1 spread 0 tokens 1 notice 1\n", "AIDifficultyRange"),
        "a zero multiplier");
    check(
        fails(
            "swai 1\ndifficulty a reaction 1 spread 1 tokens 1 notice 1\ndifficulty a reaction 1 spread 1 tokens 1 "
            "notice 1\n",
            "AIDifficultyDuplicate"),
        "a name twice");
    check(problems[0].line == 3, "problems carry their line");
    const std::string schema = aiSchemaText();
    check(
        schema.find("`fire`") != std::string::npos && schema.find("AIDifficultyRange") != std::string::npos,
        "the schema lists the leaves and the codes");
    std::cout << "  Config/AI.swai: parses, and reports each kind of mistake with its line\n";
}

}   // namespace

int main() {
    try {
        registerAIComponents();
        std::cout << "ai_combat\n";
        difficultyFile();
        aiming();
        reaction();
        tokens();
        squads();
        std::cout << "ai_combat: all passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ai_combat FAILED: " << e.what() << "\n";
        return 1;
    }
}
