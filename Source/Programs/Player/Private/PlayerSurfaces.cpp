// Surfaces (DS1, docs/Surfaces.md): --surfaces, --surface-schema and what --check says
// about Config/Surfaces.swsurfaces.

#include "Player.h"

#include <Assets/Material.h>
#include <GameFramework/Surfaces.h>

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

namespace player {

namespace {

// Every .swmaterial in Content, by asset name, with the surface it resolves to: its own,
// else its nearest .swmaterial parent's; empty means none named (so "default").
std::map<std::string, std::string> materialSurfaces(const fs::path& content) {
    std::map<std::string, std::string> out;
    std::error_code ec;
    if (!fs::is_directory(content, ec)) return out;
    for (auto it = fs::recursive_directory_iterator(content, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec) || !shockwave::isMaterialFile(it->path())) continue;
        const std::string name = fs::relative(it->path(), content, ec).generic_string();
        std::string surface, next = name, error;
        for (int depth = 0; depth < 16 && !next.empty() && surface.empty(); ++depth) {
            shockwave::MaterialFile file;
            if (!shockwave::isMaterialFile(next) || !shockwave::loadMaterialFile(content / next, file, error)) break;
            surface = file.surface;
            next = file.parent;
        }
        out[name] = surface;
    }
    return out;
}

}   // namespace

int Player::listSurfaces() {
    const fs::path content = m_project.assetFolder;
    const fs::path tablePath = shockwave::surfaceTablePath(m_project.root);
    const std::string shown = m_project.relative(tablePath);
    shockwave::SurfaceTable table;
    std::vector<shockwave::Diagnostic> problems;
    shockwave::loadSurfaces(m_project.root, table, problems);
    if (table.loaded) shockwave::checkSurfaceFiles(table, content, shown, problems);
    const auto materials = materialSurfaces(content);
    // Which materials use each surface; a material naming none counts as default.
    std::map<std::string, std::vector<std::string>> users;
    for (const auto& [material, surface] : materials) users[surface.empty() ? "default" : surface].push_back(material);

    if (!table.loaded && problems.empty())
        std::printf("%s: none (impacts are off)\n", shown.c_str());
    else
        std::printf("%s: %zu surface%s\n", shown.c_str(), table.surfaces.size(), table.surfaces.size() == 1 ? "" : "s");
    for (const shockwave::SurfaceResponse& r : table.surfaces) {
        std::printf("  %s", r.name.c_str());
        if (!r.decal.empty())
            std::printf(" decal %s size %.3g life %.3g", r.decal.c_str(), double(r.size), double(r.life));
        if (!r.effect.empty()) std::printf(" effect %s", r.effect.c_str());
        if (!r.sound.empty()) std::printf(" sound %s", r.sound.c_str());
        if (!r.bundle.empty()) std::printf(" bundle %s", r.bundle.c_str());
        const auto used = users.find(r.name);
        std::printf(
            ", %zu material%s\n", used == users.end() ? size_t(0) : used->second.size(),
            used != users.end() && used->second.size() == 1 ? "" : "s");
    }
    for (const auto& [surface, list] : users)
        if (!table.exact(surface) && surface != "default")
            for (const std::string& material : list) {
                shockwave::Diagnostic d;
                d.code = "SurfacesUnknown";
                d.severity = shockwave::DiagnosticSeverity::Warning;
                d.file = m_project.relative(content / material);
                d.object = surface;
                d.message = "surface " + surface + " isn't in " + shown + "; hits use default";
                problems.push_back(std::move(d));
            }
    for (const auto& p : problems)
        std::printf("%s %s\n", shockwave::diagnosticSeverityName(p.severity), p.text().c_str());

    if (!m_tool.benchmarkJson.empty()) {
        std::ostringstream json;
        json << "{\n  \"file\": " << shockwave::diagnosticJsonString(shown)
             << ",\n  \"loaded\": " << (table.loaded ? "true" : "false") << ",\n  \"surfaces\": [";
        for (size_t i = 0; i < table.surfaces.size(); ++i) {
            const shockwave::SurfaceResponse& r = table.surfaces[i];
            json << (i ? "," : "") << "\n    {\"name\": " << shockwave::diagnosticJsonString(r.name)
                 << ", \"decal\": " << shockwave::diagnosticJsonString(r.decal) << ", \"size\": " << r.size
                 << ", \"life\": " << r.life << ", \"effect\": " << shockwave::diagnosticJsonString(r.effect)
                 << ", \"sound\": " << shockwave::diagnosticJsonString(r.sound)
                 << ", \"bundle\": " << shockwave::diagnosticJsonString(r.bundle) << ", \"materials\": [";
            const auto used = users.find(r.name);
            if (used != users.end())
                for (size_t m = 0; m < used->second.size(); ++m)
                    json << (m ? ", " : "") << shockwave::diagnosticJsonString(used->second[m]);
            json << "]}";
        }
        json << (table.surfaces.empty() ? "]" : "\n  ]") << ",\n  \"problems\": [";
        for (size_t i = 0; i < problems.size(); ++i) json << (i ? ", " : "") << shockwave::diagnosticJson(problems[i]);
        json << "]\n}\n";
        if (m_tool.benchmarkJson == "-")
            std::fputs(json.str().c_str(), stdout);
        else
            std::ofstream(m_tool.benchmarkJson) << json.str();
    }
    return shockwave::hasErrors(problems) ? 1 : 0;
}

int Player::surfaceSchema() {
    const std::string text = shockwave::surfaceSchemaText();
    if (m_tool.schemaOut == "-") {
        std::fputs(text.c_str(), stdout);
        return 0;
    }
    std::ofstream file(m_tool.schemaOut, std::ios::binary | std::ios::trunc);
    if (!file || !(file << text)) {
        std::fprintf(stderr, "Player: can't write %s\n", m_tool.schemaOut.string().c_str());
        return 1;
    }
    std::printf("Wrote %s\n", m_tool.schemaOut.string().c_str());
    return 0;
}

// --check: the table parses, every file it names is in Content, and every surface a
// material names is in it (a warning: such hits use default).
void Player::checkSurfaceTable(std::vector<std::string>& problems) {
    const fs::path tablePath = shockwave::surfaceTablePath(m_project.root);
    const std::string shown = m_project.relative(tablePath);
    shockwave::SurfaceTable table;
    std::vector<shockwave::Diagnostic> found;
    if (!shockwave::loadSurfaces(m_project.root, table, found)) {
        for (const auto& d : found) problems.push_back(d.text());
        return;
    }
    if (!table.loaded) return;   // no file: impacts are off, nothing to check
    shockwave::checkSurfaceFiles(table, m_project.assetFolder, shown, found);
    for (const auto& d : found) problems.push_back(d.text());
    if (found.empty()) std::printf("ok %s (%zu surfaces)\n", shown.c_str(), table.surfaces.size());
    for (const auto& [material, surface] : materialSurfaces(m_project.assetFolder))
        if (!surface.empty() && !table.exact(surface))
            std::printf(
                "warning %s: surface %s isn't in %s; hits use default\n",
                m_project.relative(m_project.assetFolder / material).c_str(), surface.c_str(), shown.c_str());
}

}   // namespace player
