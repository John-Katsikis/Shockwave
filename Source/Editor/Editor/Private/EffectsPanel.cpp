// Particle effects in the editor: ParticleEffects play live in the viewport while editing
// (so tuning one shows straight away), restart when Play starts and stops, and freeze
// while paused. The Inspector picks the effect file and shows its problems and particle
// count, the Stats window what effects cost. See docs/Effects.md.
#include "Editor.h"

#include <Effects/Effects.h>
#include <Engine/Hierarchy.h>
#include <GameFramework/EffectBundle.h>
#include <GameFramework/PlaySession.h>
#include <UI/Gui.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>

namespace editor {

namespace fs = std::filesystem;
namespace gui = shockwave::gui;
using shockwave::Entity;

void Editor::updateEffects(double dt) {
    if (!m_effects || !m_hasProject) return;
    m_effects->setEnabled(m_showEffects);
    m_effects->update(m_world, playState() == PlayState::Paused ? 0.0 : dt);
}

void Editor::restartEffects() {
    if (m_effects) m_effects->restart();
}

Entity Editor::createParticleEffect(const std::string& effect) {
    pushUndo(m_world);
    const Entity e = m_world.create();
    std::string name = effect.empty() ? std::string("Particle effect") : fs::path(effect).stem().string();
    if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    m_world.add<shockwave::Name>(e, {uniqueName(name)});
    m_world.add<shockwave::Transform>(e, {placementPoint() + glm::vec3(0.0f, 1.0f, 0.0f)});
    shockwave::ParticleEffect component;
    component.effect = effect;
    m_world.add<shockwave::ParticleEffect>(e, component);
    select(e);
    if (effect.empty())
        log("Created " + displayName(e) +
            ". Pick its effect in the Inspector; make effects with the free Effekseer editor (effekseer.github.io)");
    else
        log("Created " + displayName(e) + " playing " + effect);
    return e;
}

void Editor::drawParticleEffectNotes(Entity e) {
    auto* component = m_world.get<shockwave::ParticleEffect>(e);
    if (!component || !m_effects) return;

    // The effect file: any .efkefc in Content.
    const std::vector<std::string> files = m_effects->effectFiles();
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo(
            "##effect", component->effect.empty() ? "Pick an effect..." : component->effect.c_str(),
            ImGuiComboFlags_HeightLarge)) {
        if (files.empty()) ImGui::TextDisabled("No .efkefc files in Content yet");
        for (const std::string& file : files) {
            if (ImGui::Selectable(file.c_str(), file == component->effect) && file != component->effect) {
                pushUndo(m_world);
                component->effect = file;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("An .efkefc file in Content, saved by the Effekseer editor");

    if (!component->effect.empty()) {
        for (const auto& problem : m_effects->validate(component->effect)) {
            const ImVec4 color = problem.warning ? gui::currentTheme().warning : gui::currentTheme().error;
            ImGui::PushStyleColor(ImGuiCol_Text, gui::semanticColor(color));
            ImGui::TextWrapped("%s", problem.message.c_str());
            ImGui::PopStyleColor();
        }
    }

    if (gui::button("Restart")) m_effects->restart(e);
    ImGui::SetItemTooltip("Play it again from its first frame");
    gui::toolbarNext(gui::buttonWidth("Reload"));
    if (gui::button("Reload")) {
        m_effects->reloadAll();
        log("Reloaded every particle effect");
    }
    ImGui::SetItemTooltip("Effects reload by themselves when their files or textures change");
    const fs::path file = m_project.assetFolder / component->effect;
    std::error_code ec;
    const bool exists = !component->effect.empty() && fs::is_regular_file(file, ec);
    gui::toolbarNext(gui::buttonWidth("Show file"));
    ImGui::BeginDisabled(!exists);
    if (gui::button("Show file")) SDL_OpenURL(("file://" + fs::absolute(file.parent_path()).generic_string()).c_str());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Open its folder, to edit it in Effekseer");

    if (!m_showEffects) {
        ImGui::TextDisabled("Particle effects are hidden (viewport View menu)");
    } else if (exists) {
        const float duration = m_effects->duration(component->effect);
        const uint32_t particles = m_effects->particleCount(e);
        if (duration < 0.0f)
            ImGui::TextDisabled("%u particles live; runs until stopped", particles);
        else
            ImGui::TextDisabled("%u particles live; one run lasts %.1f s", particles, static_cast<double>(duration));
    }
}

// Window > Effect bundles (PT4): every .swfx in Content with its problems, and Play, which
// plays it during Play in front of the camera. Files are listed again every two seconds,
// so a bundle saved from a text editor shows its new problems by itself.
void Editor::drawEffectBundlesWindow() {
    ImGui::SetNextWindowSize(ImVec2(460, 360), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Effect bundles", &m_showEffectBundles)) {
        ImGui::End();
        return;
    }
    struct Row {
        std::string name;
        std::vector<shockwave::Diagnostic> problems;
    };
    static std::vector<Row> rows;
    static double listedAt = -100.0;
    const double now = ImGui::GetTime();
    if (now - listedAt > 2.0) {
        listedAt = now;
        rows.clear();
        std::error_code ec;
        const fs::path content = m_project.assetFolder;
        if (m_hasProject && fs::is_directory(content, ec))
            for (auto it = fs::recursive_directory_iterator(content, ec);
                 !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec) || it->path().extension() != ".swfx") continue;
                Row row;
                row.name = fs::relative(it->path(), content, ec).generic_string();
                shockwave::EffectBundle bundle;
                if (shockwave::readEffectBundle(it->path(), row.name, bundle, row.problems))
                    shockwave::checkEffectBundleFiles(bundle, content, row.name, row.problems);
                rows.push_back(std::move(row));
            }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.name < b.name; });
    }
    shockwave::PlaySession* play = playing() ? session() : nullptr;
    if (!play) ImGui::TextDisabled("Press Play to try a bundle: flashes and shakes need the game running.");
    if (rows.empty()) ImGui::TextDisabled("No .swfx files in Content yet (docs/EffectBundles.md).");
    for (const Row& row : rows) {
        ImGui::PushID(row.name.c_str());
        ImGui::BeginDisabled(!play || !row.problems.empty());
        if (gui::button("Play") && play) {
            // In front of the camera, as placementPoint puts new things.
            shockwave::BundlePlay at;
            at.position = placementPoint();
            if (!shockwave::playBundle(play->context(), row.name, at)) error("Couldn't play " + row.name);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(row.name.c_str());
        for (const shockwave::Diagnostic& p : row.problems)
            ImGui::TextColored(
                gui::semanticColor(p.error() ? gui::currentTheme().error : gui::currentTheme().warning), "%s",
                p.text().c_str());
        ImGui::PopID();
    }
    ImGui::End();
}

void Editor::drawEffectsStats() {
    if (!m_effects) return;
    const shockwave::EffectsStats s = m_effects->stats();
    ImGui::SeparatorText("Particle effects");
    if (s.playing == 0) {
        ImGui::TextDisabled("None playing. Create > Particle effect adds one.");
        return;
    }
    if (gui::beginPropertyGrid("effects")) {
        gui::propertyLabel("Playing");
        ImGui::Text("%u effects, %u particles", s.playing, s.particles);
        // PT6: the pool, and what the budget and culling skipped.
        gui::propertyLabel("Pool");
        ImGui::Text(
            "%u of %u particles (%.0f%%; max_particles)", s.particles, s.maxParticles,
            s.maxParticles ? 100.0 * s.particles / s.maxParticles : 0.0);
        gui::propertyLabel("Budget");
        ImGui::Text(
            "%llu plays refused, %llu effects stopped for room", static_cast<unsigned long long>(s.refused),
            static_cast<unsigned long long>(s.stoppedForBudget));
        gui::propertyLabel("Culled");
        ImGui::Text("%u off screen, %u beyond max distance", s.culled, s.culledFar);
        gui::propertyLabel("Draw list");
        ImGui::Text("%u draws, %u vertices", s.batches, s.vertices);
        if (s.skippedBatches) {
            gui::propertyLabel("Skipped");
            ImGui::Text("%u draws (distortion, custom materials)", s.skippedBatches);
        }
        gui::propertyLabel("CPU");
        ImGui::Text(
            "%.3f ms simulation (worker), %.3f ms build", static_cast<double>(s.updateMs),
            static_cast<double>(s.buildMs));
        if (s.sortedParticles) {
            gui::propertyLabel("Sorted");
            ImGui::Text(
                "%u particles back to front, %.3f ms (in the build)", s.sortedParticles, static_cast<double>(s.sortMs));
        }
        gui::propertyLabel("Waited");
        ImGui::Text("%.3f ms for the simulation, on the main thread", static_cast<double>(s.waitMs));
        const shockwave::ParticleStats upload = engine().renderer().particleStats();
        gui::propertyLabel("Upload");
        ImGui::Text(
            "%.3f ms, %.2f MB to the GPU", static_cast<double>(upload.uploadMs),
            static_cast<double>(upload.uploadBytes) / 1e6);
        ImGui::EndTable();
    }
    ImGui::TextDisabled("GPU: the \"particles\" pass under GPU time per pass");
}

void Editor::drawEffectBounds(const ImVec2& pos, const ImVec2& size) {
    const Entity e = selected();
    glm::vec4 sphere;
    if (!m_effects || !e.valid() || !m_world.has<shockwave::ParticleEffect>(e) || !m_effects->bounds(e, sphere)) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec4 c = gui::currentTheme().accent;
    c.w *= 0.6f;
    const ImU32 color = gui::semanticColorU32(c);
    const glm::vec3 centre(sphere);
    const glm::vec3 axes[3][2] = {{{1, 0, 0}, {0, 1, 0}}, {{1, 0, 0}, {0, 0, 1}}, {{0, 1, 0}, {0, 0, 1}}};
    for (const auto& axis : axes) {
        ImVec2 previous;
        bool previousOk = false;
        for (int i = 0; i <= 48; ++i) {
            const float a = glm::two_pi<float>() * static_cast<float>(i) / 48.0f;
            ImVec2 next;
            const bool ok =
                worldToScreen(centre + (axis[0] * std::cos(a) + axis[1] * std::sin(a)) * sphere.w, pos, size, next);
            if (ok && previousOk) draw->AddLine(previous, next, color, 1.0f);
            previous = next;
            previousOk = ok;
        }
    }
}

}   // namespace editor
