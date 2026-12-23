// What the node graph windows share (Circuits, Procedural graphs), on top of
// imgui-node-editor: how pins are numbered and drawn, the colours of the canvas, and the
// menu that adds a node. What a graph means stays with its own window, which tells this
// code what it needs to know through GraphEditorHost.
#pragma once

#include <imgui.h>
#include <imgui_node_editor.h>

#include <cstdint>
#include <string>
#include <vector>

namespace editor {

// ---- Pins --------------------------------------------------------------------------------
// A pin's id: its node's id, then whether it's an output, whether it's exec, and its index.
struct GraphPinRef {
    uint32_t node = 0;
    bool output = false, exec = false;
    uint32_t index = 0;
};
uint64_t graphPinId(uint32_t node, bool output, bool exec, uint32_t index);
GraphPinRef decodeGraphPin(uint64_t id);

struct GraphPinStyle {
    ImVec4 color;
    bool exec = false;
};
// An exec pin is a small arrow; a data pin a circle, filled when something's connected.
void drawGraphPin(const GraphPinStyle& style, bool connected);

// ---- The canvas --------------------------------------------------------------------------
// The current node editor's colours and spacing, from the theme.
void applyGraphStyle(float dpi);

// ---- Adding nodes ------------------------------------------------------------------------
struct GraphNodeCatalogEntry {
    std::string id, category, description;
};
struct GraphNodeCategory {
    std::string name;
    bool open = false;   // starts unfolded
};

// What a kind of graph tells the shared code.
class GraphEditorHost {
public:
    virtual ~GraphEditorHost() = default;
    // The headings of the add-node menu, in order, and the nodes under them.
    virtual std::vector<GraphNodeCategory> categories() const = 0;
    virtual std::vector<GraphNodeCatalogEntry> catalog() const = 0;
};

// The add-node menu: a search box over the catalog. It opens on a right click, or where a
// wire is dropped on empty space, and then remembers which pin the wire came from.
struct GraphAddMenu {
    std::string search;
    ImVec2 at{0, 0};   // on the canvas: where the new node goes
    ax::NodeEditor::PinId from = 0;
    bool focusSearch = false;

    // Opens it for a node at this place on the canvas. Call with the node editor suspended.
    void open(ax::NodeEditor::PinId wire, ImVec2 where);
    // Inside BeginCreate: opens it when a wire is dropped on empty space.
    void acceptDroppedWire();
    // Draws it, with the node editor suspended. True when a node was chosen.
    bool draw(const GraphEditorHost& host, float dpi, std::string& chosen);
};

// ---- Names -------------------------------------------------------------------------------
std::string lowerCase(std::string text);
bool graphIdentifier(const std::string& text);   // letters, digits and _, not starting with a digit

}   // namespace editor
