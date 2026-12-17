#pragma once

// The AI debug view (AI6): each agent's senses and what it knows, drawn into the scene
// through the Renderer like the navigation overlay, so it shows in player screenshots
// (player --view ai) and the headless renderer skips it for free. The editor draws the
// same picture with ImGui, plus each agent's Running path as text (docs/AI.md).
//
// Per agent with AISenses: the sight cone (two edges and an arc at sight range, through
// the eyes) coloured by awareness (grey unaware, yellow suspicious, red alerted), a line
// from the eyes to the target while it is in sight, and a post at the last known position
// while it isn't. Main thread, from Application::onRender after setCamera.

#include <glm/glm.hpp>

namespace shockwave {

class Assets;
class Renderer;
class World;

struct AIOverlayStyle {
    glm::vec4 unaware{0.6f, 0.6f, 0.6f, 1.0f};
    glm::vec4 suspicious{1.0f, 0.8f, 0.1f, 1.0f};
    glm::vec4 alerted{1.0f, 0.15f, 0.1f, 1.0f};
};

void drawAIOverlay(Renderer& renderer, const Assets& assets, const World& world, const AIOverlayStyle& style = {});

}   // namespace shockwave
