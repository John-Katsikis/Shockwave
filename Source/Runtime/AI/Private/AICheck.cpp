#include <AI/AICheck.h>

#include <AI/AIBrain.h>
#include <AI/AIComponents.h>
#include <AI/BehaviorTree.h>

#include <Core/SafePath.h>
#include <Engine/Components.h>
#include <Navigation/NavComponents.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>

namespace shockwave {

std::vector<std::string> aiTreeFiles(const std::filesystem::path& contentRoot) {
    std::vector<std::string> out;
    std::error_code ec;
    if (contentRoot.empty() || !std::filesystem::is_directory(contentRoot, ec)) return out;
    for (std::filesystem::recursive_directory_iterator it(contentRoot, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec) && it->path().extension() == ".swbt")
            out.push_back(it->path().lexically_relative(contentRoot).generic_string());
    std::sort(out.begin(), out.end());
    return out;
}

void validateAI(
    const World& world, const std::string& file, std::vector<Diagnostic>& problems,
    const std::filesystem::path& contentRoot) {
    auto problem = [&](Entity e, std::string code, std::string message, bool error = true) {
        Diagnostic d;
        d.code = std::move(code);
        d.severity = error ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning;
        d.file = file;
        if (const Name* n = world.get<Name>(e)) d.object = n->value;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    std::vector<std::pair<Entity, int>> agents;
    world.forEachEntity([&](Entity e) {
        const AISenses* found = world.get<AISenses>(e);
        if (!found) return;
        const AISenses& s = *found;
        agents.push_back({e, s.team});
        if (!world.has<Transform>(e)) problem(e, "AISensesNoTransform", "AISenses needs a Transform to see from");
        if (!(s.sightAngle >= 1.0f && s.sightAngle <= 360.0f))
            problem(e, "AISightAngle", "AISenses sight_angle must be 1 to 360 degrees");
        if (!(s.sightRange > 0.0f)) problem(e, "AISenseRange", "AISenses sight_range must be positive");
        if (!(s.forgetTime > 0.0f)) problem(e, "AISenseRange", "AISenses forget_time must be positive");
    });
    // Brains.
    std::map<std::string, std::shared_ptr<AITree>> trees;
    world.forEachEntity([&](Entity e) {
        const AIBrain* brain = world.get<AIBrain>(e);
        if (!brain || contentRoot.empty()) return;
        if (!brain->brain.empty() && brain->brain != "tree") {
            if (!aiBrainRegistered(brain->brain))
                problem(
                    e, "AIBrainUnknown",
                    "AIBrain names the brain '" + brain->brain + "', which nothing has registered (yet)", false);
            return;
        }
        if (brain->tree.empty()) {
            problem(
                e, "AIBrainNoTree",
                "AIBrain names no tree: set tree to a .swbt in Content, or brain to a registered brain");
            return;
        }
        auto& tree = trees[brain->tree];
        if (!tree) {
            tree = std::make_shared<AITree>();
            std::vector<Diagnostic> found;
            std::string why;
            if (!checkRelativePath(brain->tree, why)) {
                problem(e, "AITreeMissing", "AIBrain tree '" + brain->tree + "': " + why);
                tree->nodes.clear();
                return;
            }
            if (!loadAITree(contentRoot / brain->tree, brain->tree, *tree, found)) {
                for (Diagnostic& d : found) {
                    if (const Name* n = world.get<Name>(e)) d.object = n->value;
                    problems.push_back(d);
                }
                tree->nodes.clear();
                return;
            }
        }
        if (aiTreeNeedsNavAgent(*tree) && !world.has<NavAgent>(e))
            problem(
                e, "AIBrainNeedsNavAgent",
                "its tree " + brain->tree + " walks (move_to, patrol or stop), so it needs a NavAgent");
    });
    world.forEachEntity([&](Entity e) {
        const AIPatrol* patrol = world.get<AIPatrol>(e);
        if (!patrol) return;
        std::string rest = patrol->points;
        bool any = false;
        size_t start = 0;
        while (start <= rest.size()) {
            size_t end = rest.find(',', start);
            if (end == std::string::npos) end = rest.size();
            std::string name = rest.substr(start, end - start);
            start = end + 1;
            const size_t a = name.find_first_not_of(" \t"), b = name.find_last_not_of(" \t");
            if (a == std::string::npos) continue;
            name = name.substr(a, b - a + 1);
            any = true;
            bool found = false;
            world.forEachEntity([&](Entity other) {
                if (const Name* n = world.get<Name>(other); n && n->value == name) found = true;
            });
            if (!found) problem(e, "AIPatrolPoint", "AIPatrol point '" + name + "' is no entity's name");
        }
        if (!any) problem(e, "AIPatrolPoint", "AIPatrol has no points: names separated by commas");
    });

    if (agents.empty()) return;
    std::set<int> teams;
    world.forEachEntity([&](Entity e) {
        if (const AIPerceivable* p = world.get<AIPerceivable>(e); p && p->enabled) teams.insert(p->team);
    });
    std::sort(agents.begin(), agents.end(), [](const auto& a, const auto& b) { return a.first.index < b.first.index; });
    for (const auto& [e, team] : agents) {
        const bool other = std::any_of(teams.begin(), teams.end(), [&](int t) { return t != team; });
        if (!other) {
            problem(
                e, "AINothingToNotice",
                "an agent of team " + std::to_string(team) +
                    " has no AIPerceivable on another team in the scene to notice (game code may add one)",
                false);
            break;   // once per scene
        }
    }
}

}   // namespace shockwave
