// Rename and move assets from the Content panel (TW3, docs/TeamWorkflow.md#moving-assets):
// the plan first ("12 references in 4 files will be updated"), then all or nothing.
#include "Editor.h"

#include <UI/Gui.h>

#include <imgui_stdlib.h>

#include <algorithm>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;

void Editor::beginAssetMove(const std::string& from, const std::string& to) {
    m_assetMoveFrom = from;
    m_assetMoveTo = to;
    m_assetMovePlan.reset();
    m_assetMovePlanned.clear();
    m_openAssetMoveModal = true;
    if (from != to) {   // dropped on a folder: plan straight away
        m_assetMovePlan = shockwave::planAssetMove(m_project, from, to, m_assetFolder.get());
        m_assetMovePlanned = to;
    }
}

void Editor::drawAssetMoveModal() {
    if (m_openAssetMoveModal) {
        ImGui::OpenPopup("Rename or move");
        m_openAssetMoveModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Rename or move", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("Move %s to", m_assetMoveFrom.c_str());
    ImGui::SetNextItemWidth(420.0f);
    const bool enter = ImGui::InputText("##assetMoveTo", &m_assetMoveTo, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SetItemTooltip("A path inside Content, with forward slashes. A folder moves with everything in it.");
    if (m_assetMovePlanned != m_assetMoveTo) m_assetMovePlan.reset();
    ImGui::SameLine();
    if (gui::button("Check") || enter) {
        m_assetMovePlan = shockwave::planAssetMove(m_project, m_assetMoveFrom, m_assetMoveTo, m_assetFolder.get());
        m_assetMovePlanned = m_assetMoveTo;
    }

    // What the editor itself holds: an open scene with unsaved edits can't be rewritten under it.
    std::vector<std::string> editorProblems;
    if (m_assetMovePlan && m_dirty && !m_scenePath.empty()) {
        const bool touched =
            std::any_of(m_assetMovePlan->edits.begin(), m_assetMovePlan->edits.end(), [&](const auto& e) {
                return fs::absolute(e.file).lexically_normal() == m_scenePath;
            });
        if (touched) editorProblems.push_back(sceneDisplayName() + " has unsaved changes and refers to it: save first");
    }
    if (playing()) editorProblems.push_back("Stop playing first");

    bool canMove = false;
    if (m_assetMovePlan) {
        const auto& plan = *m_assetMovePlan;
        ImGui::Spacing();
        ImGui::Text(
            "%zu reference%s in %zu file%s will be updated; %zu file%s move%s.", plan.edits.size(),
            plan.edits.size() == 1 ? "" : "s", plan.files(), plan.files() == 1 ? "" : "s", plan.moves.size(),
            plan.moves.size() == 1 ? "" : "s", plan.moves.size() == 1 ? "s" : "");
        if (ImGui::BeginChild("plan", ImVec2(620.0f, 220.0f), ImGuiChildFlags_Borders)) {
            for (const auto& d : plan.problems)
                ImGui::TextColored(gui::semanticColor(gui::currentTheme().error), "%s", d.text().c_str());
            for (const std::string& p : editorProblems)
                ImGui::TextColored(gui::semanticColor(gui::currentTheme().error), "%s", p.c_str());
            for (const auto& e : plan.edits) {
                ImGui::TextUnformatted((m_project.relative(e.file) + ":" + std::to_string(e.line)).c_str());
                ImGui::TextDisabled("  %s", e.after.c_str());
            }
            for (const auto& [a, b] : plan.moves) ImGui::TextDisabled("move %s -> %s", a.c_str(), b.c_str());
        }
        ImGui::EndChild();
        canMove = !shockwave::hasErrors(plan.problems) && editorProblems.empty();
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!canMove);
    if (gui::button("Move", ImVec2(110, 0))) {
        shockwave::Diagnostic failure;
        const auto plan = *m_assetMovePlan;
        if (shockwave::applyAssetMove(m_project, plan, failure)) {
            log("Moved " + m_assetMoveFrom + " to " + m_assetMoveTo + ": " + std::to_string(plan.edits.size()) +
                " references in " + std::to_string(plan.files()) + " files updated");
            // The open scene or prefab follows: moved, or rewritten on disk.
            bool reload = false;
            for (const auto& [a, b] : plan.moves)
                if (fs::absolute(m_project.assetFolder / a).lexically_normal() == m_scenePath) {
                    m_scenePath = fs::absolute(m_project.assetFolder / b).lexically_normal();
                    reload = true;
                }
            for (const auto& e : plan.edits) reload |= fs::absolute(e.file).lexically_normal() == m_scenePath;
            logAssetChanges(m_assetFolder->refresh());
            scanScenes();
            if (reload && !m_scenePath.empty()) reloadFromDisk(false);
        } else {
            error("Couldn't move " + m_assetMoveFrom + ": " + failure.message);
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (gui::button("Cancel", ImVec2(110, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

}   // namespace editor
