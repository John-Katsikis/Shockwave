#include <AI/AICheck.h>

#include <AI/AIComponents.h>

#include <Engine/Components.h>

#include <algorithm>
#include <set>

namespace shockwave {

void validateAI(const World& world, const std::string& file, std::vector<Diagnostic>& problems) {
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
