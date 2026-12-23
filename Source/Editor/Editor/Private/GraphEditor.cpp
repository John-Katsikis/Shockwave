#include "GraphEditor.h"

#include <UI/Gui.h>

#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>

namespace ed = ax::NodeEditor;

namespace editor {

namespace gui = shockwave::gui;

uint64_t graphPinId(uint32_t node, bool output, bool exec, uint32_t index) {
    return (uint64_t(node) << 16) | (output ? 0x8000u : 0u) | (exec ? 0x4000u : 0u) | (index & 0x3fffu);
}

GraphPinRef decodeGraphPin(uint64_t id) {
    return {uint32_t(id >> 16), (id & 0x8000u) != 0, (id & 0x4000u) != 0, uint32_t(id & 0x3fffu)};
}

void drawGraphPin(const GraphPinStyle& style, bool connected) {
    const float size = ImGui::GetTextLineHeight();
    ImGui::Dummy(ImVec2(size, size));
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const ImU32 color = ImGui::GetColorU32(style.color);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float r = size * 0.28f;
    if (style.exec) {
        const ImVec2 points[3] = {{c.x - r, c.y - r * 1.2f}, {c.x + r * 1.1f, c.y}, {c.x - r, c.y + r * 1.2f}};
        if (connected)
            draw->AddConvexPolyFilled(points, 3, color);
        else
            draw->AddPolyline(points, 3, color, ImDrawFlags_Closed, 1.5f);
        return;
    }
    if (connected)
        draw->AddCircleFilled(c, r, color);
    else
        draw->AddCircle(c, r, color, 0, 1.5f);
}

void applyGraphStyle(float dpi) {
    const gui::Theme& theme = gui::currentTheme();
    ed::Style& style = ed::GetStyle();
    style.NodeRounding = 0.0f;
    style.NodeBorderWidth = 1.0f;
    style.HoveredNodeBorderWidth = 1.0f;
    style.SelectedNodeBorderWidth = 2.0f;
    style.PinRounding = 0.0f;
    style.LinkStrength = 80.0f;
    style.NodePadding = ImVec4(8.0f * dpi, 6.0f * dpi, 8.0f * dpi, 6.0f * dpi);
    style.Colors[ed::StyleColor_Bg] = gui::semanticColor(theme.background);
    style.Colors[ed::StyleColor_Grid] =
        gui::semanticColor(ImVec4(theme.border.x, theme.border.y, theme.border.z, 0.35f));
    style.Colors[ed::StyleColor_NodeBg] = gui::semanticColor(theme.panel);
    style.Colors[ed::StyleColor_NodeBorder] = gui::semanticColor(theme.border);
    style.Colors[ed::StyleColor_HovNodeBorder] = gui::semanticColor(theme.accentHover);
    style.Colors[ed::StyleColor_SelNodeBorder] = gui::semanticColor(theme.accent);
    style.Colors[ed::StyleColor_HovLinkBorder] = gui::semanticColor(theme.accentHover);
    style.Colors[ed::StyleColor_SelLinkBorder] = gui::semanticColor(theme.accent);
    style.Colors[ed::StyleColor_NodeSelRect] = gui::semanticColor(theme.selection);
    style.Colors[ed::StyleColor_NodeSelRectBorder] = gui::semanticColor(theme.accent);
    style.Colors[ed::StyleColor_LinkSelRect] = gui::semanticColor(theme.selection);
    style.Colors[ed::StyleColor_LinkSelRectBorder] = gui::semanticColor(theme.accent);
    style.Colors[ed::StyleColor_PinRect] = gui::semanticColor(theme.selection);
    style.Colors[ed::StyleColor_PinRectBorder] = gui::semanticColor(theme.accent);
}

void GraphAddMenu::open(ed::PinId wire, ImVec2 where) {
    from = wire;
    at = where;
    search.clear();
    focusSearch = true;
    ImGui::OpenPopup("Add node");
}

void GraphAddMenu::acceptDroppedWire() {
    ed::PinId pin = 0;
    if (!ed::QueryNewNode(&pin) || !pin || !ed::AcceptNewItem()) return;
    const ImVec2 where = ed::ScreenToCanvas(ImGui::GetMousePos());
    ed::Suspend();
    open(pin, where);
    ed::Resume();
}

bool GraphAddMenu::draw(const GraphEditorHost& host, float dpi, std::string& chosen) {
    if (!ImGui::BeginPopup("Add node")) return false;
    bool picked = false;
    if (focusSearch) {
        ImGui::SetKeyboardFocusHere();
        focusSearch = false;
    }
    ImGui::SetNextItemWidth(280.0f * dpi);
    ImGui::InputTextWithHint("##search", "search nodes", &search);
    const std::string filter = lowerCase(search);
    ImGui::BeginChild("nodes", ImVec2(280.0f * dpi, 320.0f * dpi));
    const std::vector<GraphNodeCatalogEntry> choices = host.catalog();
    for (const GraphNodeCategory& category : host.categories()) {
        const bool expanded =
            !filter.empty() ||
            ImGui::CollapsingHeader(category.name.c_str(), category.open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        if (!expanded) continue;
        if (!filter.empty()) ImGui::SeparatorText(category.name.c_str());
        for (const GraphNodeCatalogEntry& entry : choices) {
            if (entry.category != category.name) continue;
            if (!filter.empty() && lowerCase(entry.id + " " + entry.description).find(filter) == std::string::npos)
                continue;
            if (ImGui::Selectable(entry.id.c_str())) {
                chosen = entry.id;
                picked = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SetItemTooltip("%s", entry.description.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::EndPopup();
    return picked;
}

std::string lowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return std::tolower(ch); });
    return text;
}

bool graphIdentifier(const std::string& s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(
        s.begin(), s.end(), [](char ch) { return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_'; });
}

}   // namespace editor
