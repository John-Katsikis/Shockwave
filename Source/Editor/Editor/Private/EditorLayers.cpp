// Scene layers in the editor (TW2, docs/TeamWorkflow.md#scene-layers): the Hierarchy groups
// entities by the file they are saved in, with an eye (hidden in the editor only) and a lock
// (can't be selected or edited) per layer; new entities go to the active layer; Move to
// layer, File > New layer and Remove layer. SceneFile.h does the loading and saving.
#include "Editor.h"

#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <UI/Gui.h>

#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::Entity;

namespace {
constexpr const char* kNewLayerModal = "New layer";
constexpr const char* kRemoveLayerModal = "Remove layer";
}   // namespace

int Editor::layerOf(Entity e) const {
    const auto* layer = m_world.get<shockwave::SceneLayer>(e);
    const int count = int(m_world.sceneLayers().size());
    return layer && layer->index > 0 && layer->index <= count ? layer->index : 0;
}

std::string Editor::layerName(int layer) const {
    if (layer <= 0 || layer > int(m_world.sceneLayers().size()))
        return m_scenePath.empty() ? std::string("Scene") : m_scenePath.filename().string();
    return m_world.sceneLayers()[size_t(layer - 1)].name;
}

bool Editor::layerBlocksSelection(Entity e) const {
    if (m_world.sceneLayers().empty() || playing()) return false;
    const int layer = layerOf(e);
    return m_lockedLayers.count(layer) || m_hiddenLayers.count(layer);
}

void Editor::resetLayerState() {
    m_activeLayer = 0;
    m_hiddenLayers.clear();
    m_lockedLayers.clear();
    markLayersSaved();
}

// What each file would hold now, to mark the layers with unsaved changes.
std::vector<std::string> Editor::layerTexts() {
    std::vector<std::string> out;
    if (m_world.sceneLayers().empty()) return out;
    for (int layer = 0; layer <= int(m_world.sceneLayers().size()); ++layer) {
        shockwave::World only = m_world;
        std::vector<Entity> other;
        only.forEachEntity([&](Entity e) {
            const auto* l = only.get<shockwave::SceneLayer>(e);
            const int index = l && l->index > 0 && l->index <= int(only.sceneLayers().size()) ? l->index : 0;
            if (index != layer) other.push_back(e);
        });
        // Their text as one file: enough to tell whether this layer's entities changed.
        for (Entity e : other) only.destroy(e);
        only.sceneLayers().clear();
        std::ostringstream text;
        shockwave::writeScene(text, only, engine().assets());
        out.push_back(text.str());
    }
    return out;
}

void Editor::markLayersSaved() {
    m_savedLayerTexts = layerTexts();
    m_layerDirty.assign(m_savedLayerTexts.size(), false);
    m_layerDirtyTimer = 0.0;
}

void Editor::updateLayerDirty(double frameDt) {
    if (m_world.sceneLayers().empty() || playing()) return;
    if (!m_dirty) {
        std::fill(m_layerDirty.begin(), m_layerDirty.end(), false);
        return;
    }
    m_layerDirtyTimer -= frameDt;
    if (m_layerDirtyTimer > 0.0) return;
    m_layerDirtyTimer = 1.0;   // writing every layer's text: at most once a second
    const std::vector<std::string> now = layerTexts();
    m_layerDirty.assign(now.size(), true);
    for (size_t i = 0; i < now.size() && i < m_savedLayerTexts.size(); ++i)
        m_layerDirty[i] = now[i] != m_savedLayerTexts[i];
}

// New entities (since the last undo snapshot) go to the active layer.
void Editor::putNewEntitiesInLayer(const std::vector<Entity>& added) {
    if (m_world.sceneLayers().empty()) return;
    for (Entity e : added)
        if (!m_world.has<shockwave::SceneLayer>(e)) m_world.add<shockwave::SceneLayer>(e, {m_activeLayer});
}

void Editor::moveSelectionToLayer(int layer) {
    const std::vector<Entity> roots = selectionRoots();
    if (roots.empty() || refusePrefabParts("move to another layer")) return;
    pushUndo(m_world);
    m_identityCheckDue = false;
    size_t moved = 0;
    for (Entity root : roots)
        for (Entity e : shockwave::subtree(m_world, root)) {
            m_world.add<shockwave::SceneLayer>(e, {layer});
            // Links across layers go by identity: one for each moved entity that has none.
            if (!m_world.has<shockwave::PrefabPart>(e) && !m_world.has<shockwave::PersistentIdentity>(e))
                m_world.add<shockwave::PersistentIdentity>(e, {shockwave::newPersistentId()});
            ++moved;
        }
    // And for what other layers link to in them, and what they link to.
    giveLinkedEntitiesIdentities();
    log("Moved " + std::to_string(moved) + " entit" + (moved == 1 ? "y" : "ies") + " to layer " + layerName(layer));
}

// Every entity that is linked to from another layer gets an identity, so the link is saved
// as @id (by name or block position it wouldn't load across files).
void Editor::giveLinkedEntitiesIdentities() {
    const std::vector<shockwave::ComponentInfo>& components = shockwave::registeredComponents();
    m_world.forEachEntity([&](Entity e) {
        for (const shockwave::ComponentInfo& info : components) {
            const void* data = info.getConst(m_world, e);
            if (!data) continue;
            for (const shockwave::Field& f : info.fields) {
                if (f.type != shockwave::FieldType::Entity) continue;
                const Entity target = *reinterpret_cast<const Entity*>(static_cast<const char*>(data) + f.offset);
                if (!m_world.alive(target) || layerOf(target) == layerOf(e)) continue;
                if (!m_world.has<shockwave::PrefabPart>(target) && !m_world.has<shockwave::PersistentIdentity>(target))
                    m_world.add<shockwave::PersistentIdentity>(target, {shockwave::newPersistentId()});
            }
        }
    });
}

void Editor::beginNewLayer() {
    if (m_scenePath.empty()) {
        warn("Save the scene first: a layer is a file next to it");
        return;
    }
    if (m_scenePath.extension() != ".swscene") {
        warn("Prefabs don't have layers");
        return;
    }
    m_newLayerName = "Lighting";
    m_openNewLayerModal = true;
}

void Editor::addLayer(const std::string& name) {
    std::string slug;
    for (const char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)))
            slug += char(std::tolower(static_cast<unsigned char>(c)));
        else if (!slug.empty() && slug.back() != '-')
            slug += '-';
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    if (slug.empty()) slug = "layer";
    const std::string stem = m_scenePath.stem().string();
    std::string file = stem + "." + slug + ".swscene";
    std::error_code ec;
    for (int n = 2; fs::exists(m_scenePath.parent_path() / file, ec) ||
                    std::any_of(
                        m_world.sceneLayers().begin(), m_world.sceneLayers().end(),
                        [&](const shockwave::SceneLayerFile& l) { return l.path == file; });
         ++n)
        file = stem + "." + slug + "-" + std::to_string(n) + ".swscene";
    pushUndo(m_world);
    m_identityCheckDue = false;
    const bool first = m_world.sceneLayers().empty();
    m_world.sceneLayers().push_back({name, file});
    if (first) {   // the scene's own entities are layer 0 now
        m_world.forEachEntity([&](Entity e) {
            if (!m_world.has<shockwave::SceneLayer>(e)) m_world.add<shockwave::SceneLayer>(e, {0});
        });
        m_savedLayerTexts.resize(1);
    }
    m_activeLayer = int(m_world.sceneLayers().size());
    m_savedLayerTexts.resize(m_world.sceneLayers().size() + 1);
    m_layerDirty.assign(m_savedLayerTexts.size(), true);
    log("Added layer " + name + " (" + m_project.relative(m_scenePath.parent_path() / file) +
        "); new entities go there. Save to write it.");
}

void Editor::removeLayer(int layer) {
    if (layer <= 0 || layer > int(m_world.sceneLayers().size())) return;
    pushUndo(m_world);
    m_identityCheckDue = false;
    const std::string name = layerName(layer);
    const std::string file = m_world.sceneLayers()[size_t(layer - 1)].path;
    size_t moved = 0;
    m_world.forEachEntity([&](Entity e) {
        auto* l = m_world.get<shockwave::SceneLayer>(e);
        if (!l) return;
        if (l->index == layer) {
            l->index = 0;
            ++moved;
        } else if (l->index > layer) {
            --l->index;
        }
    });
    m_world.sceneLayers().erase(m_world.sceneLayers().begin() + (layer - 1));
    if (m_world.sceneLayers().empty())
        m_world.forEachEntity([&](Entity e) { m_world.remove<shockwave::SceneLayer>(e); });
    m_activeLayer = 0;
    m_hiddenLayers.clear();
    m_lockedLayers.clear();
    log("Removed layer " + name + ": its " + std::to_string(moved) + " entities are in " + layerName(0) +
        " now. Its file " + file + " is no longer used; delete it when you commit.");
}

void Editor::drawLayerModals() {
    if (m_openNewLayerModal) {
        ImGui::OpenPopup(kNewLayerModal);
        m_openNewLayerModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(kNewLayerModal, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("A layer is another file of this scene, so different people can each save their own.");
        ImGui::SetNextItemWidth(260.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("Name", &m_newLayerName, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool valid = !m_newLayerName.empty() && m_newLayerName.find('"') == std::string::npos;
        ImGui::BeginDisabled(!valid);
        if (gui::button("Add", ImVec2(130, 0)) || (enter && valid)) {
            addLayer(m_newLayerName);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (gui::button("Cancel", ImVec2(130, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (m_openRemoveLayerModal) {
        ImGui::OpenPopup(kRemoveLayerModal);
        m_openRemoveLayerModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(kRemoveLayerModal, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text(
            "Remove layer %s? Its entities move into %s.", layerName(m_removeLayer).c_str(), layerName(0).c_str());
        if (gui::button("Remove", ImVec2(130, 0))) {
            removeLayer(m_removeLayer);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (gui::button("Cancel", ImVec2(130, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// The Hierarchy's layer headers: eye, lock, the name (bold when active, * when unsaved).
void Editor::drawLayeredHierarchy(const std::vector<Entity>& roots, const ChildMap& children) {
    const int count = int(m_world.sceneLayers().size());
    for (int layer = 0; layer <= count; ++layer) {
        ImGui::PushID(layer + 1000000);
        bool shown = !m_hiddenLayers.count(layer), locked = m_lockedLayers.count(layer) != 0;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2.0f, 2.0f));
        if (ImGui::Checkbox("##shown", &shown)) {
            if (shown)
                m_hiddenLayers.erase(layer);
            else
                m_hiddenLayers.insert(layer);
            std::erase_if(m_selection, [&](Entity e) { return layerBlocksSelection(e); });
        }
        ImGui::SetItemTooltip("Shown in the editor (the game shows every layer)");
        ImGui::SameLine(0.0f, 4.0f);
        if (ImGui::Checkbox("##locked", &locked)) {
            if (locked)
                m_lockedLayers.insert(layer);
            else
                m_lockedLayers.erase(layer);
            std::erase_if(m_selection, [&](Entity e) { return layerBlocksSelection(e); });
        }
        ImGui::SetItemTooltip("Locked: its entities can't be selected or edited");
        ImGui::PopStyleVar();
        ImGui::SameLine(0.0f, 6.0f);
        const bool dirty = size_t(layer) < m_layerDirty.size() && m_layerDirty[size_t(layer)];
        const std::string label = layerName(layer) + (dirty ? " *" : "") + (locked ? "  (locked)" : "");
        const bool active = layer == m_activeLayer;
        if (active) ImGui::PushStyleColor(ImGuiCol_Text, gui::accent());   // the active layer stands out
        ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        const bool open = ImGui::CollapsingHeader(
            (active ? "> " + label + "##layer" : label + "##layer").c_str(), ImGuiTreeNodeFlags_AllowOverlap);
        if (active) ImGui::PopStyleColor();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) m_activeLayer = layer;
        ImGui::SetItemTooltip(
            "%s%s. Click to make it the active layer: new entities go there.",
            layer == 0 ? "The scene file: " : "Layer file: ",
            layer == 0 ? m_project.relative(m_scenePath).c_str()
                       : m_project.relative(m_scenePath.parent_path() / m_world.sceneLayers()[size_t(layer - 1)].path)
                             .c_str());
        if (ImGui::BeginPopupContextItem("layer")) {
            if (ImGui::MenuItem("Make active")) m_activeLayer = layer;
            if (ImGui::MenuItem("Remove layer...", nullptr, false, layer > 0)) {
                m_removeLayer = layer;
                m_openRemoveLayerModal = true;
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginDragDropTarget()) {   // drop an entity on a layer to move it there
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kEntityPayload)) {
                const Entity dropped = *static_cast<const Entity*>(payload->Data);
                if (!isSelected(dropped)) select(dropped);
                moveSelectionToLayer(layer);
            }
            ImGui::EndDragDropTarget();
        }
        if (open) {
            ImGui::BeginDisabled(locked || !shown);
            for (const Entity e : roots)
                if (m_world.alive(e) && layerOf(e) == layer) drawHierarchyNode(e, children, 0);
            ImGui::EndDisabled();
        }
        ImGui::PopID();
    }
}

void Editor::drawMoveToLayerMenu() {
    if (m_world.sceneLayers().empty()) return;
    if (ImGui::BeginMenu("Move to layer")) {
        for (int layer = 0; layer <= int(m_world.sceneLayers().size()); ++layer)
            if (ImGui::MenuItem(layerName(layer).c_str(), nullptr, layerOf(selected()) == layer))
                moveSelectionToLayer(layer);
        ImGui::EndMenu();
    }
}

// Hidden layers: drawn as if their meshes, models and lights were off, for this frame only.
std::vector<std::pair<Entity, int>> Editor::hideLayersForDrawing() {
    std::vector<std::pair<Entity, int>> changed;
    if (m_hiddenLayers.empty() || m_world.sceneLayers().empty() || playing()) return changed;
    m_world.forEachEntity([&](Entity e) {
        if (!m_hiddenLayers.count(layerOf(e))) return;
        if (auto* m = m_world.get<shockwave::MeshRenderer>(e); m && m->visible) {
            m->visible = false;
            changed.push_back({e, 0});
        }
        if (auto* m = m_world.get<shockwave::ModelRenderer>(e); m && m->visible) {
            m->visible = false;
            changed.push_back({e, 1});
        }
        if (auto* l = m_world.get<shockwave::Light>(e); l && l->enabled) {
            l->enabled = false;
            changed.push_back({e, 2});
        }
    });
    return changed;
}

void Editor::restoreHiddenLayers(const std::vector<std::pair<Entity, int>>& changed) {
    for (const auto& [e, what] : changed) {
        if (what == 0) m_world.get<shockwave::MeshRenderer>(e)->visible = true;
        if (what == 1) m_world.get<shockwave::ModelRenderer>(e)->visible = true;
        if (what == 2) m_world.get<shockwave::Light>(e)->enabled = true;
    }
}

}   // namespace editor
