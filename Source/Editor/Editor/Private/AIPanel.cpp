// AI in the editor (docs/AI.md): a selected agent's senses drawn in the viewport. The sight
// range is a solid ring, the near range (noticed at once, whatever the angle) a brighter one,
// the hearing range a faint one (where a noise of 20 m loudness reaches), and the sight cone
// two lines from the eyes with an arc. Drawn with the camera and light icons.
#include "Editor.h"

#include <AI/AIComponents.h>
#include <Engine/Hierarchy.h>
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
    m_world.each<const shockwave::AISenses, const Transform>(
        [&](Entity e, const shockwave::AISenses& senses, const Transform&) {
            if (!isSelected(e)) return;
            const glm::mat4 world = shockwave::worldMatrix(m_world, e);
            const glm::vec3 eyes = glm::vec3(world[3]) + glm::vec3(0, senses.eyeHeight, 0);
            const float alpha = senses.enabled ? 1.0f : 0.4f;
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
                arc(eyes, senses.sightRange, 0, glm::two_pi<float>(), aiColor(0.7f * alpha), 1.5f);
                return;
            }
            arc(eyes, senses.sightRange, facing - half, facing + half, aiColor(0.7f * alpha), 1.5f);
            for (float side : {-half, half}) {
                const glm::vec3 edge(std::cos(facing + side), 0, std::sin(facing + side));
                line(eyes, eyes + edge * senses.sightRange, aiColor(0.7f * alpha));
            }
        });
}

}   // namespace editor
