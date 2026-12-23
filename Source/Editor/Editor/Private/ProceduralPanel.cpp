// Procedural volumes in the editor (docs/Procedural.md): what the Inspector shows for one,
// its box in the viewport, and generating and clearing what it makes.
#include "Editor.h"

#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <GameFramework/PcgBake.h>
#include <Procedural/PcgComponents.h>

#include <UI/Gui.h>

#include <SDL3/SDL_misc.h>

#include <algorithm>
#include <format>

namespace editor {

namespace fs = std::filesystem;
using shockwave::Entity;
namespace gui = shockwave::gui;
using shockwave::PcgVolume;

std::vector<std::string> Editor::proceduralGraphs() const {
    std::vector<std::string> graphs;
    if (!m_assetFolder) return graphs;
    for (const auto& file : m_assetFolder->files())
        if (file.path.extension() == ".swpcg") graphs.push_back(file.name);
    std::sort(graphs.begin(), graphs.end());
    return graphs;
}

Entity Editor::createProceduralVolume() {
    pushUndo(m_world);
    const Entity e = m_world.create();
    m_world.add<shockwave::Name>(e, {uniqueName("Procedural volume")});
    m_world.add<shockwave::Transform>(e, {placementPoint()});
    m_world.add<shockwave::PersistentIdentity>(e, {shockwave::newPersistentId()});
    PcgVolume volume;
    if (const auto graphs = proceduralGraphs(); !graphs.empty()) volume.graph = graphs.front();
    m_world.add<PcgVolume>(e, volume);
    select(e);
    log("Created " + displayName(e) +
        (volume.graph.empty() ? std::string(". Pick a .swpcg graph in the Inspector (docs/Procedural.md)")
                              : " using " + volume.graph + ". Press Generate in the Inspector to fill it"));
    return e;
}

void Editor::generateProcedural(Entity e) {
    if (playing()) {
        warn("Stop playing before generating: the scene is mid-simulation");
        return;
    }
    const shockwave::World before = m_world;
    const shockwave::PcgSource source(m_world, engine().assets(), engine().jobs());
    const auto result = shockwave::generatePcgVolume(m_world, engine().assets(), source, e);
    for (const std::string& problem : result.problems) {
        if (problem.find(": warning: ") != std::string::npos)
            warn(problem);
        else
            error(problem);
    }
    m_pcgStatus = {};
    if (result.skipped) {
        warn(displayName(e) + " is off: turn on enabled to generate it");
        return;
    }
    if (!result.run.ok) {
        error(displayName(e) + ": nothing was changed");
        return;
    }
    pushUndo(before);   // the whole bake is one step
    log(std::format(
        "{}: made {} in {:.1f} ms (at most {} points at once)", displayName(e), result.bake.made, result.run.ms,
        result.run.peakPoints));
}

void Editor::clearProcedural(Entity e) {
    if (playing()) {
        warn("Stop playing before clearing: the scene is mid-simulation");
        return;
    }
    pushUndo(m_world);
    const size_t removed = shockwave::clearPcgVolume(m_world, e);
    m_pcgStatus = {};
    log(std::format("{}: removed {} generated entities", displayName(e), removed));
}

void Editor::openProceduralGraph(const std::string& path) {
    const std::string url = "file://" + fs::absolute(m_project.assetFolder / path).generic_string();
    if (!SDL_OpenURL(url.c_str())) warn("Can't open " + path + ": " + SDL_GetError());
}

void Editor::drawProceduralVolumeNotes(Entity e) {
    auto* volume = m_world.get<PcgVolume>(e);
    if (!volume) return;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo(
            "##graph", volume->graph.empty() ? "Pick a graph..." : volume->graph.c_str(),
            ImGuiComboFlags_HeightLarge)) {
        const std::vector<std::string> graphs = proceduralGraphs();
        if (graphs.empty()) ImGui::TextDisabled("No .swpcg files in Content yet");
        for (const std::string& graph : graphs) {
            if (!ImGui::Selectable(graph.c_str(), graph == volume->graph) || graph == volume->graph) continue;
            pushUndo(m_world);
            volume->graph = graph;
        }
        ImGui::EndCombo();
    }

    // Reads the graph's files, so not every frame.
    const double now = ImGui::GetTime();
    if (!(m_pcgStatus.volume == e) || now >= m_pcgStatus.next) {
        m_pcgStatus = {e, now + 0.5, {}, {}, 0};
        if (!volume->graph.empty()) m_pcgStatus.hash = shockwave::pcgVolumeHash(m_world, e, m_pcgStatus.error);
        const auto* id = m_world.get<shockwave::PersistentIdentity>(e);
        m_world.each<const shockwave::PcgGenerated>([&](Entity, const shockwave::PcgGenerated& generated) {
            if (id && !id->id.empty() && generated.volume == id->id) ++m_pcgStatus.generated;
        });
    }
    const auto& theme = gui::currentTheme();
    ImGui::PushTextWrapPos(0.0f);
    if (!m_pcgStatus.error.empty())
        ImGui::TextColored(gui::semanticColor(theme.error), "%s", m_pcgStatus.error.c_str());
    else if (volume->bakedHash.empty())
        ImGui::TextDisabled("Nothing generated yet");
    else if (volume->bakedHash != m_pcgStatus.hash)
        ImGui::TextColored(
            gui::semanticColor(theme.warning), "%zu generated, out of date: generate again", m_pcgStatus.generated);
    else
        ImGui::TextDisabled("%zu generated, up to date", m_pcgStatus.generated);
    ImGui::PopTextWrapPos();

    ImGui::BeginDisabled(playing() || volume->graph.empty() || !volume->enabled || !m_pcgStatus.error.empty());
    const bool generate = gui::button("Generate");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Run the graph and replace what it made here before. Nothing you placed by hand is touched");
    gui::toolbarNext(gui::buttonWidth("Clear"));
    ImGui::BeginDisabled(playing() || m_pcgStatus.generated == 0);
    const bool clear = gui::button("Clear");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Remove what this volume generated");
    gui::toolbarNext(gui::buttonWidth("Open graph"));
    ImGui::BeginDisabled(volume->graph.empty());
    if (gui::button("Open graph")) openProceduralGraph(volume->graph);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Open the .swpcg in your text editor; saving it is picked up here");
    // Last: both can remake the component this has been reading.
    if (generate) generateProcedural(e);
    if (clear) clearProcedural(e);
}

// The selected volume's box.
void Editor::drawProceduralVolume(Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color) {
    const auto* volume = m_world.get<PcgVolume>(e);
    if (!volume || !m_world.has<shockwave::Transform>(e)) return;
    const glm::mat4 model = shockwave::worldMatrix(m_world, e);
    ImVec2 screen[8];
    bool visible[8];
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 corner = volume->halfExtents * glm::vec3((i & 1) ? 1 : -1, (i & 2) ? 1 : -1, (i & 4) ? 1 : -1);
        visible[i] = worldToScreen(glm::vec3(model * glm::vec4(corner, 1.0f)), pos, size, screen[i]);
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < 8; ++i)
        for (const int bit : {1, 2, 4})
            if (const int j = i | bit; j != i && visible[i] && visible[j])
                draw->AddLine(screen[i], screen[j], color, 1.5f);
}

}   // namespace editor
