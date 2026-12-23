// Editing a procedural graph, without any interface: what the Procedural graphs window
// (PcgEditorPanel.cpp) does to a .swpcg, and when it runs one for its preview. Tested by
// Tests/PcgEditTest.cpp.
#pragma once

#include <Procedural/PcgProgram.h>

#include <glm/glm.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace editor {

// An open graph and its history. Every change compiles it again.
class PcgEdit {
public:
    struct Pin {
        std::string node, pin;
        bool output = false;
    };
    struct Link {
        Pin from, to;
        shockwave::PcgType type = shockwave::PcgType::Points;
    };
    struct Problem {
        std::string node;   // the node it's about; empty: none, or a param
        std::string message;
        bool warning = false;
    };

    // content is where the assets a graph names must exist (compilePcg).
    bool open(std::string path, const std::string& text, std::filesystem::path content, std::string& error);
    void close() { *this = {}; }
    std::string text() const;   // the file as it would be saved
    void saved() { m_dirty = false; }

    const std::string& path() const { return m_path; }   // inside Content; empty: nothing open
    const shockwave::PcgDocument& document() const { return m_document; }
    bool dirty() const { return m_dirty; }
    uint64_t revision() const { return m_revision; }   // grows with everything that can change a run

    const std::vector<Problem>& problems() const { return m_problems; }
    // The graph as it is now, or null while it has errors.
    const std::shared_ptr<const shockwave::PcgProgram>& program() const { return m_program; }

    int find(std::string_view node) const;   // its place in document().nodes, or -1
    const std::string* input(std::string_view node, std::string_view pin) const;   // null: not given
    std::vector<Link> links() const;
    const shockwave::PcgDocument::Param* param(std::string_view name) const;

    // Why these two can't be connected, or "" when they can. Either may be the output.
    std::string connectable(Pin a, Pin b) const;
    std::string connect(const Pin& a, const Pin& b);   // the same, and does it
    // Adds a node after the others, connected to this pin if one of its own fits. Its name.
    std::string addNode(const std::string& type, glm::vec2 position, const Pin* wire = nullptr);
    void removeNodes(const std::set<std::string>& names);
    bool renameNode(const std::string& from, const std::string& to);
    void move(const std::string& node, glm::vec2 position);   // not a step in the history
    // What a pin is given: a literal, a param's name or node.pin; "" takes it away. Changes
    // to one pin in a row (a drag, typing) are one step until endStep.
    void setInput(const std::string& node, const std::string& pin, const std::string& value);
    void setNote(const std::string& node, const std::string& note);
    void endStep() { m_joining.clear(); }

    bool addParam(const std::string& name, shockwave::PcgType type);
    void removeParam(const std::string& name);   // pins that used it get its value
    bool renameParam(const std::string& from, const std::string& to);
    void setParam(const std::string& name, const std::string& value, const std::string& comment);
    void setParamType(const std::string& name, shockwave::PcgType type);

    // Nodes as text, for the clipboard, and back: with new names where they're taken, and
    // without the wires that led to nodes left behind. The names of what was added.
    std::string copy(const std::set<std::string>& names) const;
    std::vector<std::string> paste(const std::string& text, glm::vec2 offset);

    bool canUndo() const { return !m_undo.empty(); }
    bool canRedo() const { return !m_redo.empty(); }
    void undo();
    void redo();

private:
    void step(const std::string& joining = {});   // before a change: keeps what was there
    void changed();
    std::string unusedName(const std::string& base) const;
    shockwave::PcgDocument::Node* node(std::string_view name);

    std::string m_path;
    std::filesystem::path m_content;
    shockwave::PcgDocument m_document;
    std::vector<shockwave::PcgDocument> m_undo, m_redo;
    std::string m_joining;   // what the last step changed, while more of the same joins it
    std::vector<Problem> m_problems;
    std::shared_ptr<const shockwave::PcgProgram> m_program;
    uint64_t m_revision = 0;
    bool m_dirty = false;
};

// When the preview runs: soon after a change, at most every interval, and a run that a
// later change made out of date is stopped once it has had that long. So a quick graph
// keeps up while a value is dragged, and a slow one runs when it stops.
class PcgPreviewClock {
public:
    static constexpr double kInterval = 0.3;   // seconds

    void change() { m_wanted = true; }
    // True when a run should start now, which counts as started.
    bool start(double now, bool running);
    bool cancel(double now, bool running) const { return running && m_wanted && now - m_started >= kInterval; }
    bool wanted() const { return m_wanted; }

private:
    bool m_wanted = false;
    double m_started = -1.0e9;
};

struct PcgAttributeStats {
    std::string name;
    float min = 0.0f, max = 0.0f, mean = 0.0f;
};
// "density", then each attribute. Empty for an empty set.
std::vector<PcgAttributeStats> pcgAttributeStats(const shockwave::PcgPointSet& points);

}   // namespace editor
