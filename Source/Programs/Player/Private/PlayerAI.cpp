// The player's AI tools (docs/AI.md): --ai-report runs a scene's AI for N fixed ticks
// without a window and prints what each agent knows; --check's AI rules for a scene.
#include "Player.h"

#include <AI/AICheck.h>
#include <AI/AIWorld.h>
#include <Engine/Components.h>
#include <Engine/SceneFile.h>
#include <GameFramework/PlaySession.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

void Player::checkAI(shockwave::World& world, const std::string& scene, std::vector<std::string>& problems) {
    std::vector<shockwave::Diagnostic> found;
    shockwave::validateAI(world, scene, found);
    for (const auto& d : found) {
        const std::string text = (d.object.empty() ? "" : "entity '" + d.object + "': ") + d.message;
        if (d.error())
            problems.push_back(scene + ": " + text);
        else
            std::printf("warning %s: %s\n", scene.c_str(), text.c_str());
    }
}

int Player::aiReport() {
    const fs::path scenePath = m_tool.scene.empty() ? m_project.startupScene : m_tool.scene;
    std::string error;
    std::vector<std::string> warnings;
    shockwave::SceneFileHooks hooks;
    hooks.readHeader = [](const std::string&, std::istream&) {};
    if (!shockwave::loadScene(m_world, engine().assets(), scenePath.string(), error, hooks, &warnings)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return 1;
    }
    for (const auto& warning : warnings) std::printf("warning: %s\n", warning.c_str());
    const std::string shown = m_project.relative(scenePath);
    std::vector<std::string> problems;
    checkAI(m_world, shown, problems);
    for (const auto& p : problems) std::printf("problem: %s\n", p.c_str());

    shockwave::PlaySession session(m_world, engine().jobs(), *m_instance, &engine());
    session.setAudioDevice(false);
    session.start();
    shockwave::AIWorld& ai = *session.ai();
    const double tick = 1.0 / engine().tickRate();
    int peakRays = 0;
    double peakMs = 0;
    std::vector<std::pair<std::string, int>> eventCounts;
    for (int i = 0; i < m_tool.aiFrames; ++i) {
        session.update(tick);
        peakRays = std::max(peakRays, ai.stats().rays);
        peakMs = std::max(peakMs, ai.stats().lastTickMs);
        for (const auto& e : ai.events()) {
            const std::string kind = shockwave::aiEventKindName(e.kind);
            auto it =
                std::find_if(eventCounts.begin(), eventCounts.end(), [&](const auto& c) { return c.first == kind; });
            if (it == eventCounts.end())
                eventCounts.push_back({kind, 1});
            else
                ++it->second;
        }
    }
    auto name = [&](shockwave::Entity e) -> std::string {
        if (!e.valid()) return "none";
        const auto* n = m_world.get<shockwave::Name>(e);
        return n ? n->value : "#" + std::to_string(e.index);
    };
    std::vector<shockwave::Entity> agents;
    m_world.each<const shockwave::AISenses>(
        [&](shockwave::Entity e, const shockwave::AISenses&) { agents.push_back(e); });
    std::sort(agents.begin(), agents.end(), [](auto a, auto b) { return a.index < b.index; });
    const auto& stats = ai.stats();
    // Times vary from run to run, so they're only in the JSON; the text stays comparable.
    std::printf(
        "ai report: %s, %d ticks, AI %s, %zu agent%s, rays %d/%d last tick (peak %d), %llu in all\n", shown.c_str(),
        m_tool.aiFrames, ai.settings().enabled ? "on" : "off", agents.size(), agents.size() == 1 ? "" : "s", stats.rays,
        stats.raysBudget, peakRays, static_cast<unsigned long long>(stats.raysTotal));
    std::ostringstream json;
    json << "{\n  \"scene\": " << shockwave::diagnosticJsonString(shown) << ",\n  \"ticks\": " << m_tool.aiFrames
         << ",\n  \"enabled\": " << (ai.settings().enabled ? "true" : "false") << ",\n  \"agents\": [";
    for (size_t i = 0; i < agents.size(); ++i) {
        const shockwave::Entity e = agents[i];
        const auto* m = m_world.get<shockwave::AIMemory>(e);
        const char* state = m ? shockwave::aiAwarenessName(m->state) : "unaware";
        const std::string target = m ? name(m->target) : "none";
        const float awareness = m ? m->awareness : 0.0f;
        std::printf(
            "agent '%s': %s, target %s, awareness %.2f%s, rays %d last tick\n", name(e).c_str(), state, target.c_str(),
            double(awareness), m && m->visible ? ", in sight" : "", ai.raysUsed(e));
        json << (i ? ",\n    " : "\n    ") << "{\"name\": " << shockwave::diagnosticJsonString(name(e))
             << ", \"state\": \"" << state << "\", \"target\": " << shockwave::diagnosticJsonString(target)
             << ", \"awareness\": " << awareness << ", \"visible\": " << (m && m->visible ? "true" : "false")
             << ", \"rays\": " << ai.raysUsed(e) << "}";
    }
    json << (agents.empty() ? "]" : "\n  ]") << ",\n  \"rays_last_tick\": " << stats.rays
         << ",\n  \"rays_budget\": " << stats.raysBudget << ",\n  \"rays_peak\": " << peakRays
         << ",\n  \"rays_total\": " << stats.raysTotal << ",\n  \"ai_ms_average\": " << stats.averageTickMs
         << ",\n  \"ai_ms_peak\": " << peakMs << ",\n  \"events\": {";
    for (size_t i = 0; i < eventCounts.size(); ++i)
        json << (i ? ", " : "") << "\"" << eventCounts[i].first << "\": " << eventCounts[i].second;
    json << "},\n  \"problems\": " << problems.size() << "\n}\n";
    for (const auto& [kind, count] : eventCounts) std::printf("events %s: %d\n", kind.c_str(), count);
    session.stop();
    if (!m_tool.benchmarkJson.empty()) {
        if (m_tool.benchmarkJson == "-")
            std::fputs(json.str().c_str(), stdout);
        else
            std::ofstream(m_tool.benchmarkJson) << json.str();
    }
    return problems.empty() ? 0 : 1;
}

}   // namespace player
