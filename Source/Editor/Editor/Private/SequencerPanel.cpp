// Sequences in the editor (docs/Sequences.md): the Inspector's notes and Play button under
// a SequencePlayer.
#include "Editor.h"

#include <Engine/Components.h>
#include <GameFramework/PlaySession.h>
#include <Sequencer/Sequence.h>
#include <Sequencer/SequenceWorld.h>
#include <UI/Gui.h>

#include <filesystem>

namespace editor {

namespace gui = shockwave::gui;
using shockwave::Entity;

void Editor::drawSequencePlayerNotes(Entity e) {
    const auto* player = m_world.get<shockwave::SequencePlayer>(e);
    if (!player) return;
    const auto& theme = gui::currentTheme();
    if (!player->sequence.empty()) {
        shockwave::SequenceData data;
        shockwave::Diagnostic error;
        if (!shockwave::readSequence(m_project.assetFolder / player->sequence, player->sequence, data, error)) {
            ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(theme.error));
            ImGui::TextWrapped("%s", error.text().c_str());
            ImGui::PopStyleColor();
        } else {
            std::vector<shockwave::Diagnostic> problems;
            shockwave::validateSequence(data, m_world, &engine().assets(), player->sequence, problems);
            for (const auto& p : problems) {
                ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(p.error() ? theme.error : theme.warning));
                ImGui::TextWrapped("%s", p.text().c_str());
                ImGui::PopStyleColor();
            }
            ImGui::TextDisabled(
                "%.2f s, %zu bindings, %zu tracks, %zu keys, %zu events", double(data.duration), data.bindings.size(),
                data.tracks.size(), data.keyCount(), data.events.size());
        }
    }
    shockwave::SequenceWorld* sequences = playing() && session() ? session()->sequences() : nullptr;
    if (!sequences) {
        ImGui::TextDisabled("Press Play, then Play sequence to watch it.");
        return;
    }
    if (ImGui::Button("Play sequence")) sequences->play(e);
    ImGui::SameLine();
    ImGui::BeginDisabled(!sequences->playing(e));
    if (ImGui::Button("Stop")) sequences->stop(e);
    ImGui::SameLine();
    if (ImGui::Button("Skip")) sequences->skip(e);
    ImGui::EndDisabled();
    ImGui::Text(
        "%.2f / %.2f s%s", double(sequences->time(e)), double(sequences->duration(e)),
        sequences->playing(e) ? "" : " (stopped)");
}

}   // namespace editor
