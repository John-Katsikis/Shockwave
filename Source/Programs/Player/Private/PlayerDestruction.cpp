// Destructible props (DS2, docs/Destruction.md): --destructibles.

#include "Player.h"

#include <Engine/Components.h>
#include <Engine/Destructible.h>
#include <Engine/Engine.h>
#include <Engine/SceneFile.h>
#include <GameFramework/Destructibles.h>
#include <Multiplayer/NetworkComponents.h>
#include <Projects/Diagnostic.h>

#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

int Player::listDestructibles() {
    const std::vector<fs::path> scenes = m_tool.scene.empty() ? projectScenes() : std::vector<fs::path>{m_tool.scene};
    const shockwave::Assets& assets = engine().assets();
    std::ostringstream json;
    json << "{\n  \"destructibles\": [";
    size_t written = 0, total = 0;
    int failures = 0;
    std::vector<shockwave::Diagnostic> problems;
    for (const fs::path& scene : scenes) {
        const std::string shown = m_project.relative(scene);
        shockwave::World world;
        std::string error;
        shockwave::SceneFileHooks hooks;
        hooks.readHeader = [](const std::string&, std::istream&) {};
        if (!shockwave::loadScene(world, assets, scene.string(), error, hooks)) {
            std::printf("%s: %s\n", shown.c_str(), error.c_str());
            ++failures;
            continue;
        }
        world.each<const shockwave::Destructible>([&](shockwave::Entity e, const shockwave::Destructible& d) {
            const shockwave::Name* name = world.get<shockwave::Name>(e);
            const std::string entity = name ? name->value : "?";
            const auto* object = world.get<shockwave::net::NetworkObject>(e);
            const bool replicates = object && object->profile == "engine.destructible.v1";
            const uint32_t pieces = shockwave::destructiblePieceCount(&assets, d);
            const std::string model = d.pieces.valid() ? assets.modelName(d.pieces) : "";
            int stages = 0;
            for (const float below : {d.stage1Below, d.stage2Below, d.stage3Below}) stages += below > 0 ? 1 : 0;
            std::printf(
                "%s: %s: health %g, %d damage stage%s, %u piece%s%s%s, %s%s\n", shown.c_str(), entity.c_str(),
                double(d.health), stages, stages == 1 ? "" : "s", pieces, pieces == 1 ? "" : "s",
                model.empty() ? "" : " from ", model.c_str(),
                replicates ? "replicates (engine.destructible.v1)" : "decorative (breaks only where seen)",
                d.enabled ? "" : ", off");
            shockwave::checkDestructible(world, &assets, e, shown, entity, problems);
            json << (written++ ? "," : "") << "\n    {\"scene\": " << shockwave::diagnosticJsonString(shown)
                 << ", \"entity\": " << shockwave::diagnosticJsonString(entity) << ", \"health\": " << d.health
                 << ", \"stages\": " << stages << ", \"pieces\": " << pieces
                 << ", \"model\": " << shockwave::diagnosticJsonString(model) << ", \"max_pieces\": " << d.maxPieces
                 << ", \"replicates\": " << (replicates ? "true" : "false")
                 << ", \"enabled\": " << (d.enabled ? "true" : "false") << "}";
            ++total;
        });
    }
    for (const auto& p : problems)
        std::printf("%s %s\n", shockwave::diagnosticSeverityName(p.severity), p.text().c_str());
    std::printf(
        "%zu destructible%s in %zu scene%s\n", total, total == 1 ? "" : "s", scenes.size(),
        scenes.size() == 1 ? "" : "s");
    json << (written ? "\n  ]" : "]") << ",\n  \"problems\": [";
    for (size_t i = 0; i < problems.size(); ++i) json << (i ? ", " : "") << shockwave::diagnosticJson(problems[i]);
    json << "]\n}\n";
    if (m_tool.benchmarkJson == "-")
        std::fputs(json.str().c_str(), stdout);
    else if (!m_tool.benchmarkJson.empty())
        std::ofstream(m_tool.benchmarkJson) << json.str();
    return failures || shockwave::hasErrors(problems) ? 1 : 0;
}

}   // namespace player
