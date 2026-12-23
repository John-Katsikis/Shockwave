// Procedural volumes in the editor (docs/Procedural.md): what the Inspector shows for one,
// its box in the viewport, and generating and clearing what it makes.
#include "Editor.h"

#include <Assets/FoliageData.h>
#include <Assets/TerrainData.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Terrain.h>
#include <GameFramework/PcgBake.h>
#include <Procedural/PcgComponents.h>
#include <Procedural/PcgProgram.h>

#include <UI/Gui.h>

#include <algorithm>
#include <chrono>
#include <format>

namespace editor {

using shockwave::Entity;
namespace gui = shockwave::gui;
using shockwave::PcgType;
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
    const auto graphs = proceduralGraphs();
    return createProceduralVolume(graphs.empty() ? std::string() : graphs.front(), placementPoint());
}

Entity Editor::createProceduralVolume(const std::string& graph, const glm::vec3& at) {
    pushUndo(m_world);
    const Entity e = m_world.create();
    m_world.add<shockwave::Name>(e, {uniqueName("Procedural volume")});
    m_world.add<shockwave::Transform>(e, {at});
    m_world.add<shockwave::PersistentIdentity>(e, {shockwave::newPersistentId()});
    PcgVolume volume;
    volume.graph = graph;
    m_world.add<PcgVolume>(e, volume);
    select(e);
    log("Created " + displayName(e) +
        (volume.graph.empty() ? std::string(". Pick a .swpcg graph in the Inspector (docs/Procedural.md)")
                              : " using " + volume.graph + ". Press Generate in the Inspector to fill it"));
    return e;
}

void Editor::generateProcedural(Entity e) { generateProcedural(std::vector<Entity>{e}); }

void Editor::generateProcedural(const std::vector<Entity>& volumes) {
    if (playing()) {
        warn("Stop playing before generating: the scene is mid-simulation");
        return;
    }
    const shockwave::World before = m_world;
    const shockwave::PcgSource source(m_world, engine().assets(), engine().jobs());
    m_pcgStatus = {};
    m_pcgStaleNext = 0.0;
    bool pushed = false;
    // What large volumes' cells made last time, so only those that changed run.
    const std::filesystem::path cells =
        m_scenePath.empty() ? std::filesystem::path() : shockwave::PcgCellCache::fileFor(m_scenePath);
    shockwave::PcgCellCache cache;
    if (!cells.empty()) cache.load(cells);
    for (const Entity e : volumes) {
        const auto result = shockwave::generatePcgVolume(m_world, engine().assets(), source, e, false, &cache);
        for (const std::string& problem : result.problems) {
            if (problem.find(": warning: ") != std::string::npos)
                warn(problem);
            else
                error(problem);
        }
        if (result.skipped && m_world.get<PcgVolume>(e)->mode == PcgVolume::Mode::AtPlay) {
            log(displayName(e) + " is made when the level starts; nothing to generate here");
            continue;
        }
        if (result.skipped) {
            warn(displayName(e) + " is off: turn on enabled to generate it");
            continue;
        }
        if (!result.run.ok) {
            error(displayName(e) + ": nothing was changed");
            continue;
        }
        if (!pushed) pushUndo(before);   // all of it is one step
        pushed = true;
        commitProceduralFoliage(result.bake.foliage);
        log(std::format(
            "{}: made {} entities{} in {:.1f} ms (at most {} points at once{})", displayName(e), result.bake.made,
            result.bake.instances ? std::format(" and {} foliage instances", result.bake.instances) : "", result.run.ms,
            result.run.peakPoints,
            result.run.cells > 1 ? std::format("; ran {} of {} cells", result.run.cellsRun, result.run.cells) : ""));
    }
    if (cells.empty() || cache.size() == 0) return;
    std::string problem;
    cache.prune(m_world);
    if (!cache.save(cells, problem)) warn(problem);   // only slower next time
}

void Editor::commitProceduralFoliage(const std::vector<shockwave::PcgFoliageChange>& changes) {
    for (const auto& [asset, data] : changes) {
        const auto before = engine().assets().foliage(asset);
        if (!before) continue;
        m_foliageUndo.push_back(shockwave::makeFoliageEdit(asset, *before, *data));
        m_undoOrder.push_back(UndoKind::FoliageWithScene);
        publishFoliage(asset, data);
        if (std::ranges::find(m_foliage.unsaved, asset) == m_foliage.unsaved.end()) m_foliage.unsaved.push_back(asset);
    }
}

void Editor::applyProceduralTerrain(Entity e) {
    const auto* volume = m_world.get<PcgVolume>(e);
    const auto program = volume && !playing() ? shockwave::pcgLibrary().load(volume->graph) : nullptr;
    if (!program) return;
    const shockwave::PcgSource source(m_world, engine().assets(), engine().jobs());
    const auto run = shockwave::executePcg(*program, source.context(e), shockwave::parsePcgParams(volume->params));
    for (const auto& problem : run.problems)
        error(std::format("{}:{}: {}", volume->graph, problem.line, problem.message));
    if (!run.ok) return;
    std::vector<std::string> done;
    m_world.forEachEntity([&](Entity ground) {
        const auto* terrain = m_world.get<shockwave::Terrain>(ground);
        const auto asset = terrain ? engine().assets().terrain(terrain->asset) : nullptr;
        if (!asset || !asset->data || std::ranges::find(done, terrain->asset) != done.end()) return;
        const auto before = asset->data;
        auto after = std::make_shared<shockwave::TerrainData>(*before);
        glm::ivec4 rect{1, 1, 0, 0};
        for (const auto& flatten : run.flatten) {
            glm::ivec4 touched;
            if (shockwave::applyPcgFlatten(
                    *after, glm::vec3(shockwave::worldMatrix(m_world, ground)[3]), flatten, touched))
                rect = shockwave::unionRect(rect, touched);
        }
        if (rect.x > rect.z) return;
        done.push_back(terrain->asset);
        commitTerrainChange(terrain->asset, *before, std::move(after), rect, shockwave::kTerrainHeightsChanged);
        log(displayName(e) + ": levelled " + terrain->asset);
    });
    if (done.empty()) log(displayName(e) + ": the terrain is level there already");
    m_pcgStatus = {};
}

std::vector<Entity> Editor::staleProceduralVolumes() {
    std::vector<Entity> stale;
    m_world.each<const PcgVolume>([&](Entity e, const PcgVolume& volume) {
        if (!volume.enabled || volume.mode == PcgVolume::Mode::AtPlay || volume.bakedHash.empty() ||
            !shockwave::pcgOverTerrain(m_world, engine().assets(), e))
            return;
        std::string why;
        const std::string hash = shockwave::pcgVolumeHash(m_world, engine().assets(), e, why);
        if (why.empty() && hash != volume.bakedHash) stale.push_back(e);
    });
    return stale;
}

void Editor::updateProceduralTerrain() {
    if (!m_terrainEdited || m_terrain.stroking || playing()) return;
    m_terrainEdited = false;
    m_pcgStaleNext = 0.0;
    if (!m_prefs.pcgRegenerateAfterSculpt) return;
    if (const std::vector<Entity> stale = staleProceduralVolumes(); !stale.empty()) generateProcedural(stale);
}

void Editor::drawProceduralTerrain() {
    // Reads graphs and heights, so now and then, and less often in a scene where it's slow.
    if (const double now = ImGui::GetTime(); now >= m_pcgStaleNext && !m_terrain.stroking) {
        const auto start = std::chrono::steady_clock::now();
        m_pcgStale = staleProceduralVolumes();
        const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        m_pcgStaleNext = now + std::max(0.5, took * 50.0);
    }
    if (m_pcgStale.empty()) return;
    ImGui::SeparatorText("Procedural volumes");
    ImGui::BeginDisabled(playing() || m_terrain.stroking);
    if (gui::button(
            std::format("Regenerate ({} volume{})###regenerate", m_pcgStale.size(), m_pcgStale.size() == 1 ? "" : "s")
                .c_str()))
        generateProcedural(staleProceduralVolumes());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("The ground changed under them. File > Preferences can do this after every stroke");
}

void Editor::drawProceduralFoliage(const std::string& asset, const shockwave::FoliageData& data) {
    ImGui::SeparatorText("Generated");
    std::string remove;
    for (const std::string& file : data.generated) {
        const std::string id = shockwave::generatedFoliageVolume(file);
        Entity volume;
        m_world.each<const PcgVolume, const shockwave::PersistentIdentity>(
            [&](Entity e, const PcgVolume&, const shockwave::PersistentIdentity& own) {
                if (own.id == id) volume = e;
            });
        ImGui::PushID(file.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::Text(
            "%s: %zu", volume.valid() ? displayName(volume).c_str() : "Not in this scene",
            shockwave::generatedFoliageCount(data, id));
        ImGui::SetItemTooltip("%s\nPaint and Erase leave these alone", file.c_str());
        ImGui::SameLine();
        if (volume.valid()) {
            if (gui::button("Select")) select(volume);
        } else {
            ImGui::BeginDisabled(playing());
            if (gui::button("Remove")) remove = id;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("The volume that made these is gone, or in another scene that shows this foliage");
        }
        ImGui::PopID();
    }
    if (remove.empty()) return;
    shockwave::FoliageData after = data;
    shockwave::setGeneratedFoliage(after, remove, {});
    commitFoliageChange(asset, data, std::move(after));
}

void Editor::clearProcedural(Entity e) {
    if (playing()) {
        warn("Stop playing before clearing: the scene is mid-simulation");
        return;
    }
    pushUndo(m_world);
    size_t instances = 0;
    if (const auto* id = m_world.get<shockwave::PersistentIdentity>(e)) {
        instances = shockwave::pcgFoliageCount(engine().assets(), id->id);
        commitProceduralFoliage(shockwave::clearPcgFoliage(engine().assets(), id->id));
    }
    const size_t removed = shockwave::clearPcgVolume(m_world, e);
    m_pcgStatus = {};
    log(std::format(
        "{}: removed {} generated entities{}", displayName(e), removed,
        instances ? std::format(" and {} foliage instances", instances) : ""));
}

// The graph's params, each with the graph's own value until this volume has another
// (PcgVolume::params).
void Editor::drawProceduralParams(Entity e) {
    const auto program = shockwave::pcgLibrary().load(m_world.get<PcgVolume>(e)->graph);
    if (!program || program->params.empty()) return;   // the status below says what's wrong
    const auto overrides = shockwave::parsePcgParams(m_world.get<PcgVolume>(e)->params);
    const auto set = [&](const std::string& name, const std::string& text) {   // "" goes back to the graph's
        auto changed = overrides;
        const auto it = std::ranges::find_if(changed, [&](const auto& each) { return each.first == name; });
        if (it == changed.end())
            changed.emplace_back(name, text);
        else if (text.empty())
            changed.erase(it);
        else
            it->second = text;
        m_world.get<PcgVolume>(e)->params = shockwave::formatPcgParams(changed);
        m_pcgStatus = {};
    };
    ImGui::SeparatorText("Graph params");
    for (const auto& param : program->params) {
        ImGui::PushID(param.name.c_str());
        const auto given = std::ranges::find_if(overrides, [&](const auto& each) { return each.first == param.name; });
        const bool own = given != overrides.end();
        const std::string graphs = shockwave::formatPcgValue(param.value, false);
        ImGui::AlignTextToFramePadding();
        if (own)
            ImGui::TextUnformatted(param.name.c_str());
        else
            ImGui::TextDisabled("%s", param.name.c_str());
        ImGui::SetItemTooltip(
            "%s%sThe graph's own value: %s", param.comment.c_str(), param.comment.empty() ? "" : "\n", graphs.c_str());
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.4f);
        const float reset = own ? gui::buttonWidth("Reset") + ImGui::GetStyle().ItemSpacing.x : 0.0f;
        const float width = ImGui::GetContentRegionAvail().x - reset;
        std::string text = own ? given->second : graphs;
        shockwave::PcgValue value;
        std::string why;
        const PcgType type = param.value.type;
        const bool slider = param.hasRange && shockwave::parsePcgValue(text, type, false, value, why);
        // One undo step from grabbing it to letting go; what's picked from a list is one at once.
        const bool atOnce = type == PcgType::Bool || type == PcgType::Asset;
        const auto apply = [&](bool changed) {
            if (atOnce) {
                if (changed) pushUndo(m_world);
            } else {
                trackEdit();
            }
            if (changed) set(param.name, text);
        };
        if (slider) {
            ImGui::SetNextItemWidth(width);
            const bool changed = type == PcgType::Int
                                     ? ImGui::SliderInt("##v", &value.i, int(param.range.x), int(param.range.y))
                                     : ImGui::SliderFloat("##v", &value.low.x, param.range.x, param.range.y, "%.4g");
            value.high = value.low;
            if (changed) text = shockwave::formatPcgValue(value, false);
            apply(changed);
        } else {
            shockwave::PcgPinDesc pin;
            pin.type = type;
            pin.asset = param.asset;
            pin.required = true;   // there's no "none" to pick
            apply(pcgValueField(pin, text, false, width));
        }
        if (own) {
            ImGui::SameLine();
            if (gui::button("Reset")) {
                pushUndo(m_world);
                set(param.name, {});
            }
            ImGui::SetItemTooltip("Back to the graph's own value, %s", graphs.c_str());
        }
        ImGui::PopID();
    }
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

    if (!volume->graph.empty()) drawProceduralParams(e);

    // Reads the graph's files, so not every frame.
    const double now = ImGui::GetTime();
    if (!(m_pcgStatus.volume == e) || now >= m_pcgStatus.next) {
        m_pcgStatus = {e, now + 0.5, {}, {}, 0, false, shockwave::pcgAtPlayProblems(m_world, e)};
        if (!volume->graph.empty()) {
            m_pcgStatus.hash = shockwave::pcgVolumeHash(m_world, engine().assets(), e, m_pcgStatus.error);
            const auto program = shockwave::pcgLibrary().load(volume->graph);
            m_pcgStatus.flattens = program && shockwave::pcgFlattens(*program);
        }
        const auto* id = m_world.get<shockwave::PersistentIdentity>(e);
        m_world.each<const shockwave::PcgGenerated>([&](Entity, const shockwave::PcgGenerated& generated) {
            if (id && !id->id.empty() && generated.volume == id->id) ++m_pcgStatus.generated;
        });
        if (id) m_pcgStatus.generated += shockwave::pcgFoliageCount(engine().assets(), id->id);
    }
    const auto& theme = gui::currentTheme();
    const bool atPlay = volume->mode == PcgVolume::Mode::AtPlay;
    ImGui::PushTextWrapPos(0.0f);
    for (const std::string& problem : m_pcgStatus.atPlay)
        ImGui::TextColored(gui::semanticColor(theme.error), "%s", problem.c_str());
    if (atPlay && !playing() && m_pcgStatus.generated > 0)
        ImGui::TextColored(
            gui::semanticColor(theme.warning), "%zu generated before are still in the scene: Clear removes them",
            m_pcgStatus.generated);
    if (!m_pcgStatus.error.empty())
        ImGui::TextColored(gui::semanticColor(theme.error), "%s", m_pcgStatus.error.c_str());
    else if (atPlay)
        ImGui::TextDisabled("Made when the level starts, and not saved. The level's seed is in Project > Levels");
    else if (volume->bakedHash.empty())
        ImGui::TextDisabled("Nothing generated yet");
    else if (volume->bakedHash != m_pcgStatus.hash)
        ImGui::TextColored(
            gui::semanticColor(theme.warning), "%zu generated, out of date: generate again", m_pcgStatus.generated);
    else
        ImGui::TextDisabled("%zu generated, up to date", m_pcgStatus.generated);
    ImGui::PopTextWrapPos();

    ImGui::BeginDisabled(
        playing() || volume->graph.empty() || !volume->enabled || atPlay || !m_pcgStatus.error.empty());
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
    if (gui::button("Open graph")) openPcgGraph(volume->graph);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Edit it in Window > Procedural graphs, with a preview");
    bool level = false;
    if (m_pcgStatus.flattens) {
        ImGui::BeginDisabled(playing() || !m_pcgStatus.error.empty());
        level = gui::button("Apply to terrain");
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Level the terrain where the graph's Terrain.FlattenAlong nodes say to. One undo step; "
                              "Generate never does this");
    }
    // Last: they can remake the component this has been reading.
    if (generate) generateProcedural(e);
    if (clear) clearProcedural(e);
    if (level) applyProceduralTerrain(e);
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
