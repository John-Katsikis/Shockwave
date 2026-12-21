// Source control in the Content panel (TW4, docs/TeamWorkflow.md#large-files-and-locking):
// with the editor preference source_control git, tiles show modified, new and locked files,
// the tile menu offers Git LFS Lock and Unlock, and saving a file someone else has locked
// asks first. SourceControl.h runs git off the main thread; this is the editor's side.
#include "Editor.h"

#include <UI/Gui.h>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;

namespace {
constexpr const char* kLockedModal = "Locked by someone else";
}

void Editor::restartSourceControl() {
    m_sourceControl.reset();   // joins its thread
    m_sourceStatus = {};
    if (m_hasProject && m_prefs.sourceControl == "git")
        m_sourceControl = std::make_unique<SourceControl>(m_project.root);
}

void Editor::updateSourceControl() {
    if (!m_sourceControl) return;
    for (const std::string& message : m_sourceControl->takeMessages()) log(message);
    m_sourceStatus = m_sourceControl->snapshot();
}

const FileStatus* Editor::sourceStatus(const fs::path& file) const {
    if (!m_sourceControl || !m_sourceStatus.available || file.empty()) return nullptr;
    const auto it = m_sourceStatus.files.find(m_project.relative(file));
    return it == m_sourceStatus.files.end() ? nullptr : &it->second;
}

bool Editor::lockedSaveStops(const fs::path& path) {
    if (std::exchange(m_saveLockedAnyway, false)) return false;
    const FileStatus* status = sourceStatus(path);
    if (!status || status->lockedBy.empty()) return false;
    m_lockedSavePath = path;
    m_lockedSaveOwner = status->lockedBy;
    m_openLockedSaveModal = true;
    return true;
}

void Editor::drawLockedSaveModal() {
    if (m_openLockedSaveModal) {
        ImGui::OpenPopup(kLockedModal);
        m_openLockedSaveModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kLockedModal, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text(
        "%s is locked by %s (Git LFS).", m_project.relative(m_lockedSavePath).c_str(), m_lockedSaveOwner.c_str());
    ImGui::Text("Saving it now will clash with their work when you both push.");
    ImGui::Spacing();
    if (gui::button("Save anyway", ImVec2(130, 0))) {
        ImGui::CloseCurrentPopup();
        m_saveLockedAnyway = true;
        saveSceneAs(m_lockedSavePath);
    }
    ImGui::SameLine();
    if (gui::button("Cancel", ImVec2(130, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Small badges in the tile's top-right corner: M modified, + new, L a
// lock (L: accent when mine, the error color when someone else's, named in the tooltip).
// Colors come from the theme.
void Editor::drawSourceControlMark(const FileStatus& status, ImVec2 tileMin, ImVec2 tileMax) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const float pad = 5.0f * dpi;
    ImVec2 at(tileMax.x - pad, tileMin.y + pad);
    const gui::Theme& theme = gui::currentTheme();
    const ImU32 text = gui::semanticColorU32(theme.background);
    auto badge = [&](const char* label, ImU32 color) {
        const ImVec2 size = ImGui::CalcTextSize(label);
        const ImVec2 lo(at.x - size.x - 4.0f * dpi, at.y), hi(at.x, at.y + size.y + 2.0f * dpi);
        draw->AddRectFilled(lo, hi, color, 3.0f * dpi);
        draw->AddText(ImVec2(lo.x + 2.0f * dpi, lo.y + 1.0f * dpi), text, label);
        at.x = lo.x - 3.0f * dpi;
    };
    if (status.lockedByMe) badge("L", gui::semanticColorU32(theme.accent));
    if (!status.lockedBy.empty()) badge("L", gui::semanticColorU32(theme.error));
    if (status.modified) badge("M", gui::semanticColorU32(theme.warning));
    if (status.added || status.untracked) badge("+", gui::semanticColorU32(theme.secondary));
    if (ImGui::IsMouseHoveringRect(tileMin, tileMax)) {
        std::string tip;
        if (status.modified) tip += "Modified since the last commit\n";
        if (status.added) tip += "New, added to git\n";
        if (status.untracked) tip += "New, not in git yet\n";
        if (status.lockedByMe) tip += "Locked by you\n";
        if (!status.lockedBy.empty()) tip += "Locked by " + status.lockedBy + "\n";
        if (!tip.empty()) {
            tip.pop_back();
            ImGui::SetItemTooltip("%s", tip.c_str());
        }
    }
}

void Editor::sourceControlMenu(const fs::path& file) {
    if (!m_sourceControl || !m_sourceStatus.available || file.empty() || fs::is_directory(file)) return;
    const FileStatus* status = sourceStatus(file);
    const std::string rel = m_project.relative(file);
    const bool mine = status && status->lockedByMe;
    const bool theirs = status && !status->lockedBy.empty();
    if (ImGui::MenuItem("Lock (Git LFS)", nullptr, false, !mine && !theirs)) m_sourceControl->lock(rel, false);
    if (ImGui::MenuItem("Unlock", nullptr, false, mine)) m_sourceControl->lock(rel, true);
    if (theirs) ImGui::SetItemTooltip("Locked by %s", status->lockedBy.c_str());
}

}   // namespace editor
