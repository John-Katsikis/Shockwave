// Splines in the viewport (PG3, docs/Procedural.md#splines): their curves, and the Points
// tool that shapes the selected one.
#include "Editor.h"

#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/SplineMath.h>

#include <UI/Gui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace editor {

using shockwave::Entity;
namespace gui = shockwave::gui;
using shockwave::kNullEntity;
using shockwave::Spline;
using shockwave::SplineCurve;

namespace {

constexpr int kDrawSteps = 16;   // lines a span
constexpr float kReach = 2000.0f;   // a point can't be dragged off to the horizon

ImU32 accentU32(float alpha = 1.0f) {
    ImVec4 color = gui::currentTheme().accent;
    color.w *= alpha;
    return gui::semanticColorU32(color);
}

float distanceToSegment(const ImVec2& p, const ImVec2& a, const ImVec2& b, float& along) {
    const glm::vec2 ab(b.x - a.x, b.y - a.y), ap(p.x - a.x, p.y - a.y);
    const float length2 = glm::dot(ab, ab);
    along = length2 > 0.0f ? std::clamp(glm::dot(ap, ab) / length2, 0.0f, 1.0f) : 0.0f;
    return glm::length(ap - ab * along);
}

}   // namespace

Entity Editor::createSpline() {
    pushUndo(m_world);
    const Entity e = m_world.create();
    m_world.add<shockwave::Name>(e, {uniqueName("Spline")});
    m_world.add<shockwave::Transform>(e, {placementPoint()});
    m_world.add<shockwave::PersistentIdentity>(e, {shockwave::newPersistentId()});
    m_world.add<Spline>(e);
    select(e);
    m_splineTool = {};
    m_splineTool.on = true;
    log("Created " + displayName(e) + ". Drag its points; Ctrl+click the ground to add more (docs/Procedural.md)");
    return e;
}

// The one the Points tool works on: the selected entity's, while the tool is on.
Entity Editor::splineBeingShaped() const {
    const Entity e = selected();
    if (!m_splineTool.on || playing() || !e.valid() || !m_world.has<Spline>(e) || isPrefabPart(e)) return kNullEntity;
    return e;
}

void Editor::setSplinePoints(Entity e, std::vector<glm::vec3> worldPoints) {
    const glm::mat4 toLocal = glm::inverse(shockwave::worldMatrix(m_world, e));
    for (glm::vec3& p : worldPoints) {
        p = glm::vec3(toLocal * glm::vec4(p, 1.0f));
        p = glm::round(p * 1000.0f) / 1000.0f;   // millimetres: a scene file people can read
    }
    m_world.get<Spline>(e)->points = shockwave::formatSplinePoints(worldPoints);
}

bool Editor::insertSplinePoint(Entity e, size_t before, const glm::vec3& at) {
    const auto curve = shockwave::splineCurve(m_world, e);
    if (!curve || before > curve->points().size()) return false;
    std::vector<glm::vec3> points = curve->points();
    if (points.size() >= shockwave::kMaxSplinePoints) {
        warn(displayName(e) + " has " + std::to_string(points.size()) + " points, the most a spline can have");
        return false;
    }
    points.insert(points.begin() + std::ptrdiff_t(before), at);
    setSplinePoints(e, std::move(points));
    m_splineTool.point = static_cast<int>(before);
    return true;
}

// Delete, with the tool on and a point picked: that point, and never the entity.
bool Editor::deleteSplinePoint() {
    const Entity e = splineBeingShaped();
    if (!e.valid() || m_splineTool.point < 0 || m_splineTool.dragging) return m_splineTool.dragging;
    const auto curve = shockwave::splineCurve(m_world, e);
    if (!curve || size_t(m_splineTool.point) >= curve->points().size()) return false;
    std::vector<glm::vec3> points = curve->points();
    const size_t fewest = curve->closed() ? 3 : 2;
    if (points.size() <= fewest) {
        warn(
            std::string(curve->closed() ? "A closed spline" : "A spline") + " needs " + std::to_string(fewest) +
            " points or more");
        return true;
    }
    pushUndo(m_world);
    points.erase(points.begin() + m_splineTool.point);
    setSplinePoints(e, std::move(points));
    m_splineTool.point = -1;
    return true;
}

void Editor::toggleSplineClosed(Entity e) {
    Spline* spline = m_world.get<Spline>(e);
    const auto curve = shockwave::splineCurve(m_world, e);
    if (!spline || !curve) return;
    if (!spline->closed && curve->points().size() < 3) {
        warn("A closed spline needs 3 points or more: Ctrl+click the ground to add one");
        return;
    }
    pushUndo(m_world);
    m_world.get<Spline>(e)->closed = !curve->closed();
}

void Editor::drawSplineToolButtons() {
    const Entity e = selected();
    if (!e.valid() || !m_world.has<Spline>(e)) return;
    ImGui::BeginDisabled(playing() || isPrefabPart(e));
    gui::toolbarNext(gui::buttonWidth("Points"));
    if (gui::toolButton(
            "Points", splineBeingShaped().valid(),
            "Shape the spline: drag a point (Shift: up and down, Ctrl: onto the ground).\n"
            "Click the curve to add one there, Ctrl+click the ground to add one at the end,\n"
            "Delete removes the picked one")) {
        m_splineTool.on = !m_splineTool.on;
        m_splineTool.point = -1;
    }
    if (splineBeingShaped().valid()) {
        gui::toolbarNext(gui::buttonWidth("Closed"));
        if (gui::toolButton("Closed", m_world.get<Spline>(e)->closed, "Join the last point to the first"))
            toggleSplineClosed(e);
    }
    ImGui::EndDisabled();
}

void Editor::drawSpline(Entity e, const ImVec2& pos, const ImVec2& size, ImU32 color, float thickness, bool edges) {
    const auto curve = shockwave::splineCurve(m_world, e);
    if (!curve) return;   // the Inspector says why
    const float half = edges ? m_world.get<Spline>(e)->width * 0.5f : 0.0f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 faint = (color & ~IM_COL32_A_MASK) | (((color >> IM_COL32_A_SHIFT) / 2) << IM_COL32_A_SHIFT);
    ImVec2 last[3];
    bool lastSeen[3] = {};
    const int steps = static_cast<int>(curve->spans()) * kDrawSteps;
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / kDrawSteps;
        const glm::vec3 at = curve->evaluate(t);
        glm::vec3 side = glm::cross(curve->tangent(t), glm::vec3(0, 1, 0));
        const float length = glm::length(side);
        side = length > 1e-4f ? side * (half / length) : glm::vec3(0.0f);
        for (int line = 0; line < (half > 0.0f ? 3 : 1); ++line) {
            ImVec2 screen;
            const bool seen = worldToScreen(at + side * float(line == 0 ? 0 : line * 2 - 3), pos, size, screen);
            if (i > 0 && seen && lastSeen[line])
                draw->AddLine(last[line], screen, line == 0 ? color : faint, line == 0 ? thickness : 1.0f);
            last[line] = screen;
            lastSeen[line] = seen;
        }
    }
}

void Editor::drawSplines(const ImVec2& pos, const ImVec2& size) {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    m_world.each<const Spline>([&](Entity e, const Spline&) {
        if (isSelected(e))
            drawSpline(e, pos, size, e == selected() ? accentU32() : accentU32(0.55f), 2.0f * dpi, true);
        else if (m_prefs.showCameraIcons)
            drawSpline(e, pos, size, accentU32(0.35f), 1.0f * dpi, false);
    });
}

// The place on a curve under the mouse, as its t; less than 0 for none.
float Editor::splineUnderMouse(
    const SplineCurve& curve, const ImVec2& mouse, const ImVec2& pos, const ImVec2& size, float within) const {
    float best = within * ImGui::GetStyle().FontScaleDpi, found = -1.0f;
    ImVec2 last;
    bool lastSeen = false;
    for (int i = 0; i <= static_cast<int>(curve.spans()) * kDrawSteps; ++i) {
        ImVec2 screen;
        const bool seen = worldToScreen(curve.evaluate(static_cast<float>(i) / kDrawSteps), pos, size, screen);
        float along = 0.0f;
        if (seen && lastSeen) {
            if (const float d = distanceToSegment(mouse, last, screen, along); d < best) {
                best = d;
                found = (static_cast<float>(i - 1) + along) / kDrawSteps;
            }
        }
        last = screen;
        lastSeen = seen;
    }
    return found;
}

Entity Editor::splineAt(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size) {
    Entity found = kNullEntity;
    m_world.each<const Spline>([&](Entity e, const Spline&) {
        const auto curve = found.valid() ? std::nullopt : shockwave::splineCurve(m_world, e);
        if (curve && splineUnderMouse(*curve, mouse, pos, size, 5.0f) >= 0.0f) found = e;
    });
    return found;
}

// Where the mouse takes a point: across at its own height, up and down (Shift), or onto
// what's under the mouse (Ctrl). The other two keep the place it was grabbed by.
bool Editor::dragSplinePoint(const ImVec2& mouse, const ImVec2& pos, const ImVec2& size, glm::vec3& at) {
    SplineTool& tool = m_splineTool;
    const ImGuiIO& io = ImGui::GetIO();
    const int how = io.KeyCtrl ? 2 : io.KeyShift ? 1 : 0;
    glm::vec3 origin, dir;
    mouseRay(mouse, pos, size, origin, dir);
    if (how == 2) {
        tool.how = how;
        glm::vec3 hit;
        if (!pick(mouse, pos, size, nullptr, &hit).valid()) return false;
        at = hit;
        return true;
    }
    if (how != tool.how) tool.from = at;   // carries on from where the last way left it
    glm::vec3 reached;
    if (how == 0) {
        if (std::abs(dir.y) < 1e-4f) return false;
        const float t = (tool.from.y - origin.y) / dir.y;
        if (t <= 0.0f || t > kReach) return false;
        reached = origin + dir * t;
    } else {
        // Where the ray crosses the upright plane through the point that faces the camera.
        const glm::vec3 facing(origin.x - tool.from.x, 0.0f, origin.z - tool.from.z);
        const float towards = glm::dot(dir, facing);
        if (std::abs(towards) < 1e-4f) return false;
        const float t = glm::dot(tool.from - origin, facing) / towards;
        if (t <= 0.0f || t > kReach) return false;
        reached = origin + dir * t;
    }
    if (how != tool.how) {
        tool.how = how;
        tool.grab = reached - tool.from;
        return false;
    }
    const glm::vec3 to = reached - tool.grab;
    at = how == 0 ? glm::vec3(to.x, tool.from.y, to.z) : glm::vec3(tool.from.x, to.y, tool.from.z);
    return true;
}

bool Editor::updateSplineTool(const ImVec2& pos, const ImVec2& size, bool hovered) {
    SplineTool& tool = m_splineTool;
    const Entity e = splineBeingShaped();
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (tool.dragging && (!down || !(e == tool.entity))) {   // done: one undo step
        tool.dragging = false;
        if (tool.changed) pushUndo(m_editStart);
        return true;
    }
    if (!(e == tool.entity)) tool.point = -1;
    tool.entity = e;
    if (!e.valid()) return false;
    const auto curve = shockwave::splineCurve(m_world, e);
    if (!curve) return false;
    std::vector<glm::vec3> points = curve->points();
    if (tool.point >= static_cast<int>(points.size())) tool.point = -1;   // an undo took it

    const ImGuiIO& io = ImGui::GetIO();
    if (tool.dragging && tool.point >= 0) {
        glm::vec3& point = points[size_t(tool.point)];
        const glm::vec3 before = point;
        if (dragSplinePoint(io.MousePos, pos, size, point) && point != before) {
            setSplinePoints(e, points);
            tool.changed = true;
            pcgSceneEdited(false);
        }
    }

    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const float radius = 5.0f * dpi;
    const bool aiming = hovered && !m_looking && !tool.dragging && !ImGuizmo::IsViewManipulateHovered();
    int over = -1;
    float best = radius * 2.0f;
    std::vector<ImVec2> screen(points.size());
    std::vector<char> seen(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        seen[i] = worldToScreen(points[i], pos, size, screen[i]);
        const float d = seen[i] ? std::hypot(screen[i].x - io.MousePos.x, screen[i].y - io.MousePos.y) : best;
        if (aiming && d < best) {
            best = d;
            over = static_cast<int>(i);
        }
    }
    const float onCurve =
        aiming && over < 0 && !io.KeyCtrl ? splineUnderMouse(*curve, io.MousePos, pos, size, 6.0f) : -1.0f;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 dark = gui::semanticColorU32(gui::currentTheme().background);
    for (size_t i = 0; i < points.size(); ++i) {
        if (!seen[i]) continue;
        const bool picked = static_cast<int>(i) == tool.point, lit = static_cast<int>(i) == over;
        draw->AddCircleFilled(screen[i], radius + (picked || lit ? 2.0f * dpi : 0.0f), accentU32());
        if (!picked) draw->AddCircleFilled(screen[i], radius - 2.0f * dpi, dark);
    }
    if (onCurve >= 0.0f) {
        ImVec2 at;
        if (worldToScreen(curve->evaluate(onCurve), pos, size, at))
            draw->AddCircle(at, radius, accentU32(), 0, 2.0f * dpi);
    }

    if (!aiming || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsAnyItemHovered()) return tool.dragging;
    const auto grab = [&] {
        tool.dragging = true;
        tool.how = -1;   // the first move sets where it's held
    };
    if (over >= 0) {
        tool.point = over;
        tool.changed = false;
        m_editStart = m_world;
        grab();
        return true;
    }
    if (io.KeyCtrl) {
        glm::vec3 hit;
        if (!pick(io.MousePos, pos, size, nullptr, &hit).valid()) {   // nothing there: level with the last one
            glm::vec3 origin, dir;
            mouseRay(io.MousePos, pos, size, origin, dir);
            const float t = std::abs(dir.y) < 1e-4f ? -1.0f : (points.back().y - origin.y) / dir.y;
            if (t <= 0.0f || t > kReach) return true;   // the sky; nor does it toggle the selection
            hit = origin + dir * t;
        }
        shockwave::World before = m_world;
        if (insertSplinePoint(e, points.size(), hit)) pushUndo(std::move(before));
        return true;
    }
    if (onCurve >= 0.0f) {
        shockwave::World before = m_world;
        if (insertSplinePoint(e, static_cast<size_t>(onCurve) + 1, curve->evaluate(onCurve))) {
            m_editStart = std::move(before);
            tool.changed = true;
            grab();
        }
        return true;
    }
    tool.point = -1;
    return false;   // elsewhere: selects what's there, as ever
}

void Editor::drawSplineNotes(Entity e) {
    std::string error;
    const auto curve = shockwave::splineCurve(m_world, e, &error);
    if (!curve) {
        ImGui::TextColored(gui::semanticColor(gui::currentTheme().error), "%s", error.c_str());
        return;
    }
    char text[96];
    std::snprintf(text, sizeof(text), "%zu points, %.1f m long", curve->points().size(), double(curve->length()));
    ImGui::TextDisabled("%s", text);
}

}   // namespace editor
