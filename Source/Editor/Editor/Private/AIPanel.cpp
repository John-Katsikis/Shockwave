// AI in the editor (docs/AI.md): Window > AI, and a selected agent's senses drawn in the
// viewport.
//
// Window > AI shows the selected agent's brain: its behaviour tree as an indented list, each
// node coloured by its status last tick during Play (Running, Success, Failure, not
// reached), with the tree's values, what the agent knows (AIMemory) and the AI's cost.
// Outside Play it shows the tree as written, with its problems. Trees are edited in their
// .swbt text file; Play picks changes up as they're saved.
//
// The viewport: a selected agent's sight range is a solid ring, the near range (noticed at
// once, whatever the angle) a brighter one, the hearing range a faint one (where a noise of
// 20 m loudness reaches), and the sight cone two lines from the eyes with an arc. Drawn with
// the camera and light icons.
#include "Editor.h"

#include <AI/AIBrain.h>
#include <AI/AIComponents.h>
#include <AI/AITactics.h>
#include <AI/AIWorld.h>
#include <Navigation/NavMesh.h>
#include <AI/BehaviorTree.h>
#include <Engine/Components.h>
#include <Engine/Hierarchy.h>
#include <GameFramework/PlaySession.h>
#include <UI/Gui.h>

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace editor {

namespace gui = shockwave::gui;
using shockwave::Entity;
using shockwave::Transform;

namespace {
ImU32 aiColor(float alpha = 1.0f) {
    ImVec4 c = gui::currentTheme().accent;
    c.w *= alpha;
    return gui::semanticColorU32(c);
}
}   // namespace

void Editor::drawAISenses(const ImVec2& pos, const ImVec2& size) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // A polyline in the ground plane through the eyes, from angle `from` to `to` (radians,
    // measured from +X towards +Z), drawn only where both ends are in front of the camera.
    auto arc = [&](const glm::vec3& center, float radius, float from, float to, ImU32 color, float width) {
        if (!(radius > 0)) return;
        const int steps = std::max(4, static_cast<int>(48.0f * (to - from) / glm::two_pi<float>()));
        ImVec2 previous;
        bool previousOk = false;
        for (int i = 0; i <= steps; ++i) {
            const float a = from + (to - from) * static_cast<float>(i) / static_cast<float>(steps);
            ImVec2 next;
            const bool ok = worldToScreen(center + glm::vec3(std::cos(a), 0, std::sin(a)) * radius, pos, size, next);
            if (ok && previousOk) draw->AddLine(previous, next, color, width);
            previous = next;
            previousOk = ok;
        }
    };
    auto line = [&](const glm::vec3& a, const glm::vec3& b, ImU32 color) {
        ImVec2 sa, sb;
        if (worldToScreen(a, pos, size, sa) && worldToScreen(b, pos, size, sb)) draw->AddLine(sa, sb, color, 1.5f);
    };
    // The AI view (View > AI): every agent, coloured by what it knows during Play (grey
    // unaware, yellow suspicious, red alerted), with a line to a target in sight, a post at
    // the last known position, and the brain's Running path over its head. Without it, only
    // the selected agents' senses, in the theme's colour.
    shockwave::AIWorld* ai = session() ? session()->ai() : nullptr;
    shockwave::AIWorld::BrainView brain;
    if (m_showAIView) {
        // Cover (AI3): a short tick out of each point the way it faces, taller for standing
        // cover. During Play, the session's points; while editing, the baked file's for the
        // mesh on show and the CoverPoint entities.
        std::vector<shockwave::AICover> cover;
        if (ai) {
            cover = ai->coverPoints();
        } else {
            if (m_navMesh)
                if (const auto baked = shockwave::aicover::find(m_navMesh->inputHash())) cover = *baked;
            m_world.each<const shockwave::CoverPoint, const Transform>(
                [&](Entity e, const shockwave::CoverPoint& p, const Transform&) {
                    if (!p.enabled) return;
                    const glm::mat4 m = shockwave::worldMatrix(m_world, e);
                    cover.push_back({glm::vec3(m[3]), glm::vec3(m * glm::vec4(p.normal, 0.0f)), p.height});
                });
        }
        for (const shockwave::AICover& c : cover) {
            const glm::vec3 base = c.position + glm::vec3(0, 0.05f, 0);
            line(base, base + glm::vec3(0, c.height >= 1.8f ? 0.6f : 0.3f, 0), aiColor(0.8f));
            line(base, base + c.normal * 0.4f, aiColor(0.8f));
        }
    }
    m_world.each<const shockwave::AISenses, const Transform>([&](Entity e, const shockwave::AISenses& senses,
                                                                 const Transform&) {
        const bool everyone = m_showAIView;
        if (!everyone && !isSelected(e)) return;
        const glm::mat4 world = shockwave::worldMatrix(m_world, e);
        const glm::vec3 eyes = glm::vec3(world[3]) + glm::vec3(0, senses.eyeHeight, 0);
        const float alpha = senses.enabled ? 1.0f : 0.4f;
        const shockwave::AIMemory* memory = m_world.get<shockwave::AIMemory>(e);
        auto stateColor = [&](float a) {
            if (!everyone) return aiColor(a);
            const shockwave::AIAwareness state = memory ? memory->state : shockwave::AIAwareness::Unaware;
            const ImVec4 c = state == shockwave::AIAwareness::Alerted      ? ImVec4(1.0f, 0.25f, 0.2f, a)
                             : state == shockwave::AIAwareness::Suspicious ? ImVec4(1.0f, 0.8f, 0.15f, a)
                                                                           : ImVec4(0.7f, 0.7f, 0.7f, a);
            return ImGui::GetColorU32(c);
        };
        if (everyone && memory && memory->target.valid()) {
            if (memory->visible && m_world.has<Transform>(memory->target))
                line(
                    eyes, glm::vec3(shockwave::worldMatrix(m_world, memory->target)[3]) + glm::vec3(0, 1.0f, 0),
                    stateColor(alpha));
            else
                line(memory->lastKnown, memory->lastKnown + glm::vec3(0, 0.8f, 0), stateColor(alpha));
        }
        if (everyone && ai && ai->brainView(e, brain)) {
            const std::string& text = brain.problem.empty() ? brain.running : brain.problem;
            ImVec2 at;
            if (!text.empty() && worldToScreen(eyes + glm::vec3(0, 0.5f, 0), pos, size, at)) {
                const ImVec2 extent = ImGui::CalcTextSize(text.c_str());
                draw->AddText(ImVec2(at.x - extent.x * 0.5f, at.y - extent.y), stateColor(1.0f), text.c_str());
            }
        }
        if (everyone && !isSelected(e)) {
            // Others: just the cone, so a crowd stays readable.
            glm::vec3 ahead = -glm::vec3(world[2]);
            ahead.y = 0;
            if (glm::dot(ahead, ahead) < 1e-8f) ahead = glm::vec3(0, 0, -1);
            ahead = glm::normalize(ahead);
            const float facing = std::atan2(ahead.z, ahead.x);
            const float half = glm::radians(std::clamp(senses.sightAngle, 0.0f, 360.0f)) * 0.5f;
            arc(eyes, senses.sightRange, facing - half, facing + half, stateColor(0.7f * alpha), 1.5f);
            if (half < glm::pi<float>() - 1e-4f)
                for (float side : {-half, half})
                    line(
                        eyes, eyes + glm::vec3(std::cos(facing + side), 0, std::sin(facing + side)) * senses.sightRange,
                        stateColor(0.7f * alpha));
            return;
        }
        arc(eyes, senses.hearingRange, 0, glm::two_pi<float>(), aiColor(0.25f * alpha), 1.0f);
        arc(eyes, senses.nearRange, 0, glm::two_pi<float>(), aiColor(alpha), 1.5f);
        // The cone: forward is -Z flattened onto the ground plane.
        glm::vec3 ahead = -glm::vec3(world[2]);
        ahead.y = 0;
        if (glm::dot(ahead, ahead) < 1e-8f) ahead = glm::vec3(0, 0, -1);
        ahead = glm::normalize(ahead);
        const float facing = std::atan2(ahead.z, ahead.x);
        const float half = glm::radians(std::clamp(senses.sightAngle, 0.0f, 360.0f)) * 0.5f;
        if (half >= glm::pi<float>() - 1e-4f) {
            arc(eyes, senses.sightRange, 0, glm::two_pi<float>(), stateColor(0.7f * alpha), 1.5f);
            return;
        }
        arc(eyes, senses.sightRange, facing - half, facing + half, stateColor(0.7f * alpha), 1.5f);
        for (float side : {-half, half}) {
            const glm::vec3 edge(std::cos(facing + side), 0, std::sin(facing + side));
            line(eyes, eyes + edge * senses.sightRange, stateColor(0.7f * alpha));
        }
    });
}

void Editor::drawAIWindow() {
    ImGui::SetNextWindowSize(ImVec2(420, 520), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("AI", &m_showAI)) {
        ImGui::End();
        return;
    }
    shockwave::AIWorld* ai = session() ? session()->ai() : nullptr;
    if (ai) {
        const shockwave::AIWorld::Stats& stats = ai->stats();
        ImGui::TextDisabled(
            "%d agent%s, %d/%d sight rays last tick, %.3f ms a tick", stats.agents, stats.agents == 1 ? "" : "s",
            stats.rays, stats.raysBudget, stats.averageTickMs);
        ImGui::SameLine();
        if (ImGui::SmallButton("Reload trees")) ai->reloadTrees();
        ImGui::SetItemTooltip("Read every behaviour tree again; agents restart from the root");
        // Difficulty (AI4): the project's Config/AI.swai levels, from the next tick.
        if (!ai->settings().difficulties.empty()) {
            const std::string current = ai->difficulty();
            ImGui::SetNextItemWidth(160.0f * ImGui::GetStyle().FontScaleDpi);
            if (ImGui::BeginCombo("Difficulty", current.empty() ? "(none)" : current.c_str())) {
                if (ImGui::Selectable("(none)", current.empty())) ai->setDifficulty("");
                for (const shockwave::AIDifficulty& d : ai->settings().difficulties)
                    if (ImGui::Selectable(d.name.c_str(), d.name == current)) ai->setDifficulty(d.name);
                ImGui::EndCombo();
            }
            ImGui::SetItemTooltip(
                "Config/AI.swai: multiplies reaction, spread and notice times, and sets attack tokens");
        }
    } else {
        ImGui::TextDisabled("Not playing: trees are shown as written");
    }
    ImGui::Separator();

    const Entity e = selected();
    const shockwave::AIBrain* brain = e.valid() ? m_world.get<shockwave::AIBrain>(e) : nullptr;
    if (!brain) {
        ImGui::TextDisabled("Select an entity with an AIBrain to see its behaviour tree");
        const std::vector<std::string> brains = shockwave::aiBrainNames();
        if (!brains.empty()) {
            std::string names;
            for (const std::string& n : brains) names += (names.empty() ? "" : ", ") + n;
            ImGui::TextDisabled("Registered brains: %s", names.c_str());
        }
        ImGui::End();
        return;
    }

    // What the agent knows.
    if (const auto* memory = m_world.get<shockwave::AIMemory>(e)) {
        const shockwave::Name* target = memory->target.valid() && m_world.alive(memory->target)
                                            ? m_world.get<shockwave::Name>(memory->target)
                                            : nullptr;
        ImGui::Text(
            "%s, awareness %.2f%s", shockwave::aiAwarenessName(memory->state), double(memory->awareness),
            memory->visible ? ", target in sight" : "");
        ImGui::TextDisabled(
            "Target: %s", target                   ? target->value.c_str()
                          : memory->target.valid() ? "(unnamed)"
                                                   : "none");
    }

    const ImVec4 colors[4] = {
        ImGui::GetStyleColorVec4(ImGuiCol_Text),   // Success
        gui::semanticColor(gui::currentTheme().error),   // Failure
        gui::semanticColor(gui::currentTheme().accent),   // Running
        ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),   // not reached
    };
    shockwave::AIWorld::BrainView view;
    const bool live = ai && ai->brainView(e, view);
    if (live && view.brain != "tree") {
        ImGui::Text("Brain: %s", view.brain.c_str());
        ImGui::TextWrapped(
            "%s", view.running.empty() ? "(it says nothing about what it's doing)" : view.running.c_str());
        if (!view.problem.empty()) ImGui::TextColored(colors[1], "%s", view.problem.c_str());
        ImGui::End();
        return;
    }
    if (!brain->brain.empty() && brain->brain != "tree") {
        ImGui::Text(
            "Brain: %s%s", brain->brain.c_str(), shockwave::aiBrainRegistered(brain->brain) ? "" : " (not registered)");
        ImGui::End();
        return;
    }

    // The tree: during Play the one running; otherwise read from Content.
    std::shared_ptr<const shockwave::AITree> tree = live ? view.tree : nullptr;
    std::vector<shockwave::Diagnostic> problems;
    if (!tree && !brain->tree.empty()) {
        auto parsed = std::make_shared<shockwave::AITree>();
        shockwave::loadAITree(m_project.assetFolder / brain->tree, brain->tree, *parsed, problems);
        tree = parsed;
    }
    ImGui::Text("Tree: %s", brain->tree.empty() ? "(none)" : brain->tree.c_str());
    if (live && !view.problem.empty()) ImGui::TextColored(colors[1], "%s", view.problem.c_str());
    for (const shockwave::Diagnostic& d : problems) ImGui::TextColored(colors[1], "%s", d.text().c_str());
    if (live && !view.running.empty()) ImGui::TextDisabled("Running: %s", view.running.c_str());
    if (!tree || tree->nodes.empty()) {
        ImGui::End();
        return;
    }
    if (live) {
        ImGui::TextColored(colors[2], "Running");
        ImGui::SameLine();
        ImGui::TextColored(colors[0], "Success");
        ImGui::SameLine();
        ImGui::TextColored(colors[1], "Failure");
        ImGui::SameLine();
        ImGui::TextColored(colors[3], "not reached");
    }
    if (ImGui::BeginChild("tree", ImVec2(0, ImGui::GetContentRegionAvail().y * 0.65f), ImGuiChildFlags_Borders)) {
        for (size_t i = 0; i < tree->nodes.size(); ++i) {
            const shockwave::AINode& n = tree->nodes[i];
            const uint8_t status = live && i < view.status.size() ? view.status[i] : 3;
            ImGui::TextColored(
                live ? colors[std::min<uint8_t>(status, 3)] : colors[0], "%*s%s%s", n.depth * 2, "",
                i == 0 ? "root " : "", shockwave::describeAINode(*tree, n).c_str());
            ImGui::SetItemTooltip("%s line %d", tree->path.c_str(), n.line);
        }
    }
    ImGui::EndChild();
    if (!tree->values.empty() && gui::beginPropertyGrid("values")) {
        for (size_t i = 0; i < tree->values.size(); ++i) {
            const shockwave::AIValue& v = live && i < view.values.size() ? view.values[i] : tree->values[i].initial;
            gui::propertyLabel(tree->values[i].name.c_str());
            if (!v.set) {
                ImGui::TextDisabled("unset (%s)", shockwave::aiValueTypeName(v.type));
            } else if (v.type == shockwave::AIValueType::Vec3) {
                ImGui::Text("%.2f %.2f %.2f", double(v.vector.x), double(v.vector.y), double(v.vector.z));
            } else if (v.type == shockwave::AIValueType::Entity) {
                const shockwave::Name* name =
                    m_world.alive(v.entity) ? m_world.get<shockwave::Name>(v.entity) : nullptr;
                ImGui::Text("%s", name ? name->value.c_str() : "(entity)");
            } else if (v.type == shockwave::AIValueType::Bool) {
                ImGui::Text("%s", v.number != 0 ? "true" : "false");
            } else {
                ImGui::Text("%g", v.number);
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

}   // namespace editor
