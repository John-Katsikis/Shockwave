// AI3 without a GPU (docs/AI.md#cover-and-positions): cover generation in a room with a
// low wall and a high wall (crouch points along one, standing along the other, none in the
// open, none closer than 1 m, the same file twice); findCover (the far side of a wall from
// the threat, two agents never share a point, a point on the wrong side once the threat
// moves); the ai_queries_per_tick budget; find_position; and find_cover / in_cover in a tree.
#include <AI/AIComponents.h>
#include <AI/AITactics.h>
#include <AI/AIWorld.h>
#include <AI/BehaviorTree.h>

#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <GameFramework/CoverBake.h>
#include <GameFramework/GameInstance.h>
#include <GameFramework/PlaySession.h>
#include <Navigation/NavComponents.h>
#include <Navigation/Navigation.h>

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

// A 30 m floor, a low wall (1 m) from x -7 to -1 and a high wall (2 m) from x 3 to 9, both
// along z = 0.
void room(World& world) {
    box(world, {0, -0.25f, 0}, {30, 0.5f, 30});
    box(world, {-4, 0.5f, 0}, {6, 1.0f, 0.5f});
    box(world, {6, 1.0f, 0}, {6, 2.0f, 0.5f});
    NavMeshSettings s;
    s.tileSize = 32;
    world.add<NavMeshSettings>(world.create(), s);
}

std::vector<AICover> generation(JobSystem& jobs) {
    std::string texts[2];
    std::vector<AICover> points;
    for (int run = 0; run < 2; ++run) {
        navcache::clear();
        World world;
        room(world);
        CoverBakeResult result;
        std::string error;
        check(bakeCover(world, jobs, nullptr, result, error), "bake: " + error);
        texts[run] = coverText(result.points, result.navMeshHash);
        points = result.points;
    }
    check(texts[0] == texts[1], "two bakes write the same file");
    int crouch = 0, standing = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        const AICover& c = points[i];
        const bool low = c.position.x > -7.6f && c.position.x < -0.4f;
        const bool high = c.position.x > 2.4f && c.position.x < 9.6f;
        check(
            (low || high) && std::abs(c.position.z) < 1.6f,
            "a point in the open at " + std::to_string(c.position.x) + ", " + std::to_string(c.position.z));
        if (low) {
            check(c.height == 1.0f, "points along the low wall are crouch cover");
            ++crouch;
        } else {
            check(c.height == 1.8f, "points along the high wall are standing cover");
            ++standing;
        }
        // The normal faces away from the wall.
        check(
            glm::dot(c.normal, glm::vec3(0, 0, c.position.z > 0 ? 1.0f : -1.0f)) > 0.7f ||
                std::abs(c.position.z) < 0.5f,
            "a point faces away from its wall");
        for (size_t j = 0; j < i; ++j)
            check(glm::length(points[j].position - c.position) >= 1.0f, "two points closer than 1 m");
    }
    check(
        crouch >= 4 && standing >= 4, "crouch and standing points on both walls (" + std::to_string(crouch) +
                                          " crouch, " + std::to_string(standing) + " standing)");
    // The file reads back.
    std::vector<AICover> read;
    uint64_t hash = 0;
    std::string error;
    check(parseCover(texts[0], read, hash, error) && read.size() == points.size(), "the file reads back: " + error);
    check(
        !parseCover("swcover 1\npoint 1 2\n", read, hash, error) && error.find("line 2") == 0,
        "a bad line is reported with its number");
    std::cout << "  generation: " << crouch << " crouch and " << standing << " standing points, the same file twice\n";
    return points;
}

void findingCover(JobSystem& jobs, const std::vector<AICover>& points) {
    World world;
    room(world);
    auto agent = [&](const glm::vec3& at) {
        const Entity e = world.create();
        world.add<Transform>(e, {at});
        return e;
    };
    const Entity a = agent({-4, 0, 4}), b = agent({-3, 0, 4});
    TestInstance instance;
    PlaySession session(world, jobs, instance);
    session.start();
    AIWorld& ai = *session.ai();
    ai.setCover(points);
    session.update(kDt);

    const glm::vec3 threat(-4, 0, -9);
    const auto pa = ai.findCover(a, threat);
    const auto pb = ai.findCover(b, threat);
    check(pa && pb, "both agents find cover");
    check(pa->z > 0 && pb->z > 0, "cover is on the agents' side, the wall between them and the threat");
    check(glm::length(*pa - *pb) > 0.5f, "two agents never get the same point");
    check(ai.claimedCover(a) && glm::length(*ai.claimedCover(a) - *pa) < 1e-4f, "the point is claimed");

    session.update(kDt);
    const auto moved = ai.findCover(a, glm::vec3(-4, 0, 9));   // the threat walks round
    check(
        !moved || glm::length(*moved - *pa) > 0.5f, "with the threat on the other side the earlier point is rejected");
    check(!moved || moved->z < 0, "...and any new cover is on the far side again");

    // The budget: two searches a tick.
    AISettings settings = ai.settings();
    settings.queriesPerTick = 2;
    ai.setSettings(settings);
    session.update(kDt);
    (void)ai.findCover(b, threat);
    (void)ai.findCover(b, threat);
    check(!ai.queryBudgetLeft() && !ai.findCover(b, threat), "a third search in one tick waits");
    check(ai.stats().queries == 2, "the counter stops at ai_queries_per_tick");
    session.update(kDt);
    check(ai.queryBudgetLeft(), "the next tick has its budget again");

    // A position hidden from the threat.
    AIPositionQuery q;
    q.agent = a;
    q.centre = glm::vec3(-4, 0, 3);
    q.radius = 2.5f;
    q.scorers = {
        {AIPositionScorer::Kind::HiddenFrom, threat, 0.0f, 1.0f}, {AIPositionScorer::Kind::PathLength, {}, 0.0f, 0.2f}};
    const auto hidden = ai.findPosition(q);
    check(hidden && hidden->z > 0.5f, "findPosition picks a point behind the low wall");
    session.stop();
    std::cout << "  findCover: the far side, never shared, rejected once the threat moves, 2 searches a tick\n";
}

void inATree(JobSystem& jobs, const std::vector<AICover>& points) {
    World world;
    room(world);
    const Entity threat = world.create();
    world.add<Transform>(threat, {glm::vec3(-4, 0, -9)});
    const Entity agent = world.create();
    world.add<Transform>(agent, {glm::vec3(-2, 0, 6)});
    world.add<NavAgent>(agent, {});
    AIMemory memory;
    memory.target = threat;
    memory.lastKnown = glm::vec3(-4, 0, -9);
    memory.state = AIAwareness::Alerted;
    world.add<AIMemory>(agent, memory);
    AIBrain brain;
    brain.tree = "AI/cover.swbt";
    world.add<AIBrain>(agent, brain);
    TestInstance instance;
    PlaySession session(world, jobs, instance);
    session.start();
    AIWorld& ai = *session.ai();
    ai.setCover(points);
    ai.addTreeSource(
        "AI/cover.swbt", "swbt 1\nvalue spot vec3\nroot selector\n  sequence \"hold\"\n    condition in_cover\n"
                         "    action emit \"covered\"\n  sequence \"take\"\n    action find_cover 15 store spot\n"
                         "    action move_to spot\n");
    bool covered = false;
    for (int i = 0; i < 60 * 15 && !covered; ++i) {
        session.update(kDt);
        for (const AIEvent& e : ai.events()) covered |= e.kind == AIEventKind::Custom && e.name == "covered";
    }
    check(covered, "find_cover then move_to puts the agent in cover");
    check(world.get<Transform>(agent)->position.z > 0, "on the near side of the wall");
    session.stop();

    AITree tree;
    std::vector<Diagnostic> problems;
    check(
        !parseAITree("swbt 1\nvalue p vec3\nroot action find_position sideways store p\n", "t.swbt", tree, problems) ||
            !resolveAITree(tree, problems),
        "an unknown find_position preset is a problem");
    check(!problems.empty() && problems.back().code == "AITreeArguments", "...reported as AITreeArguments");
    std::cout << "  trees: find_cover, move_to and in_cover; find_position checks its preset\n";
}

}   // namespace

int main() {
    try {
        registerAIComponents();
        registerNavigationComponents();
        JobSystem jobs(2);
        std::cout << "ai_tactics\n";
        const std::vector<AICover> points = generation(jobs);
        findingCover(jobs, points);
        inATree(jobs, points);
        std::cout << "ai_tactics: all passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "ai_tactics FAILED: " << e.what() << "\n";
        return 1;
    }
}
