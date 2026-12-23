// The Procedural graphs window without its interface (PG2, docs/Procedural.md): connecting,
// adding, removing and renaming, one undo step per thing done, when the preview runs, and
// the Sample's rock graph built again from an empty file with nothing but these.
//   pcg_edit_test <Games/Sample/Content>
#include "PcgEdit.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace editor;
using shockwave::PcgDocument;
using shockwave::PcgType;
namespace fs = std::filesystem;

namespace {

void check(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
template <class A, class B>
void same(const A& got, const B& expected, const std::string& what) {
    if (got == expected) return;
    std::ostringstream out;
    out << what << ": expected " << expected << ", got " << got;
    throw std::runtime_error(out.str());
}

PcgEdit::Pin out(const std::string& node, const std::string& pin = "points") { return {node, pin, true}; }
PcgEdit::Pin in(const std::string& node, const std::string& pin = "points") { return {node, pin, false}; }

PcgEdit opened(const std::string& text) {
    PcgEdit edit;
    std::string error;
    check(edit.open("Test.swpcg", text, {}, error), error);
    return edit;
}

std::string given(const PcgEdit& edit, const std::string& node, const std::string& pin) {
    const std::string* text = edit.input(node, pin);
    return text ? *text : "(nothing)";
}

const char* kGraph = R"(shockwave_pcg 1

param gap Float 2   # between points

node area Source.Volume

node scatter Sample.Poisson
  in points = area.points
  in spacing = gap

node look Output.Debug
  in points = scatter.points
)";

void testWires() {
    PcgEdit edit = opened(kGraph);
    check(edit.program() && edit.problems().empty() && !edit.dirty(), "opens and compiles");
    same(edit.links().size(), 2u, "its wires");

    const std::string vary = edit.addNode("Transform.Randomise", {10, 20});
    same(vary, "randomise", "named after its type");
    same(edit.addNode("Transform.Randomise", {}), "randomise2", "a second one");
    edit.undo();
    check(edit.find("randomise2") < 0 && edit.find("randomise") == 3, "added after the others, and undone");
    check(!edit.program(), "its points aren't connected yet");
    same(edit.problems().at(0).node, "randomise", "the problem's node");

    same(edit.connect(out("scatter"), in(vary)), "", "output to input");
    same(edit.connect(in("look"), out(vary)), "", "either way round, replacing the wire that was there");
    same(given(edit, "look", "points"), "randomise.points", "the new wire");
    check(edit.program() != nullptr, "and it compiles again");

    same(edit.connectable(out(vary), in("scatter")), "That would go round in a circle", "no loops");
    same(edit.connectable(out(vary), in(vary)), "A node can't connect to itself", "itself");
    same(edit.connectable(out(vary), out("area")), "Connect an output to an input", "two outputs");
    same(edit.connectable(out(vary), in("scatter", "spacing")), "spacing wants Float, not Points", "types");
    same(edit.connectable(out(vary, "nope"), in("look")), "No such pin", "pins");

    edit.setInput("look", "points", "");
    same(edit.links().size(), 2u, "a wire taken away");
    edit.undo();
    same(given(edit, "look", "points"), "randomise.points", "and back");
    edit.redo();
    same(given(edit, "look", "points"), "(nothing)", "and away");

    // A wire dropped on empty space connects the new node to it.
    const PcgEdit::Pin from = out("scatter");
    const std::string flat = edit.addNode("Filter.Slope", {}, &from);
    same(given(edit, flat, "points"), "scatter.points", "its first pin that fits");
    edit.undo();
    check(edit.find(flat) < 0, "one step for both");
    const PcgEdit::Pin to = in("look");
    const std::string source = edit.addNode("Source.Volume", {}, &to);
    same(given(edit, "look", "points"), source + ".points", "from an input too");
}

void testNodes() {
    PcgEdit edit = opened(kGraph);
    check(edit.renameNode("scatter", "dots"), "renames");
    same(given(edit, "look", "points"), "dots.points", "with the wires from it");
    check(!edit.renameNode("dots", "area") && !edit.renameNode("dots", "two words"), "not to a taken or bad name");
    check(edit.program() != nullptr, "still compiles");

    edit.removeNodes({"area", "nobody"});
    check(edit.find("area") < 0 && given(edit, "dots", "points") == "(nothing)", "goes with its wires");
    same(given(edit, "dots", "spacing"), "gap", "and nothing else");
    edit.undo();
    same(given(edit, "dots", "points"), "area.points", "undone");
    const uint64_t before = edit.revision();
    edit.removeNodes({"nobody"});
    same(edit.revision(), before, "nothing to remove is no change");
    check(edit.canRedo(), "or step");

    // Copies keep the wires among themselves and the params, and lose the others.
    const std::string text = edit.copy({"dots", "look"});
    const auto pasted = edit.paste(text, {40, 40});
    same(pasted.size(), 2u, "two copies");
    same(pasted[0] + " " + pasted[1], "dots2 look2", "their names");
    same(given(edit, "look2", "points"), "dots2.points", "the wire between them");
    same(given(edit, "dots2", "points"), "(nothing)", "not the one from a node left behind");
    same(edit.paste(text, {}).at(0), "dots3", "again");
    PcgEdit other = opened("shockwave_pcg 1\n");
    other.paste(text, {});
    check(other.param("gap") && other.document().nodes.size() == 2, "into another graph, with its param");
    check(other.paste("what's this", {}).empty(), "not a graph");
    check(edit.copy({"nobody"}).empty(), "nothing to copy");
}

void testValuesAndParams() {
    PcgEdit edit = opened(kGraph);
    // A drag is one step.
    for (const char* value : {"3", "3.5", "4"}) edit.setInput("scatter", "spacing", value);
    edit.endStep();
    edit.setInput("scatter", "spacing", "5");
    edit.undo();
    same(given(edit, "scatter", "spacing"), "4", "the second drag");
    edit.undo();
    same(given(edit, "scatter", "spacing"), "gap", "the first");
    check(!edit.canUndo(), "two steps in all");

    edit.setInput("scatter", "spacing", "\"far\"");
    check(!edit.program(), "a wrong value");
    same(edit.problems().at(0).node, "scatter", "shows on its node");
    edit.undo();

    check(edit.renameParam("gap", "metres"), "renames a param");
    same(given(edit, "scatter", "spacing"), "metres", "where it's used");
    check(!edit.addParam("metres", PcgType::Int) && !edit.addParam("p", PcgType::Points), "taken, or not a value");
    check(edit.addParam("count", PcgType::Int), "adds one");
    edit.setParam("count", "7", "how many");
    same(edit.param("count")->comment, "how many", "what it's for");
    edit.setParamType("count", PcgType::Bool);
    check(edit.param("count")->value.empty(), "another type starts over");
    edit.removeParam("metres");
    same(given(edit, "scatter", "spacing"), "2", "what used it keeps its value");
    check(edit.program() != nullptr, "and still compiles");

    // Moving isn't a step, but it is saved.
    edit.saved();
    edit.move("area", {120, -40});
    check(edit.dirty(), "moved");
    PcgEdit again = opened(edit.text());
    check(again.document().nodes[0].position == glm::vec2(120, -40), "read back");
    check(again.document() == edit.document(), "all of it");
    std::string error;
    check(!again.open("Bad.swpcg", "nonsense", {}, error) && !error.empty(), "a file that doesn't read");
    same(again.path(), "Test.swpcg", "leaves the open one alone");
}

// What someone does in the window to make Games/Sample's rocks.
void testRebuild(const fs::path& content) {
    std::ifstream file(content / "Procedural/Rocks.swpcg", std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), {}};
    std::erase(text, '\r');   // git may have checked it out with "\r\n"
    std::string error;
    PcgEdit wanted;
    check(wanted.open("Procedural/Rocks.swpcg", text, content, error), "the Sample's graph: " + error);
    check(wanted.program() != nullptr, "compiles");
    same(wanted.text(), text, "is written as the editor writes it");

    PcgEdit edit;
    check(edit.open("Procedural/Mine.swpcg", "shockwave_pcg 1\n", content, error), error);
    for (const auto& param : wanted.document().params) {
        check(edit.addParam(param.name, param.type), param.name);
        edit.setParam(param.name, param.value, param.comment);
    }
    for (const auto& node : wanted.document().nodes) {
        const std::string name = edit.addNode(node.type, node.position);
        if (name != node.name) check(edit.renameNode(name, node.name), node.name);
    }
    for (const auto& link : wanted.links()) same(edit.connect(link.from, link.to), "", "a wire");
    for (const auto& node : wanted.document().nodes)
        for (const auto& input : node.inputs) edit.setInput(node.name, input.pin, input.text);
    check(edit.program() && edit.problems().empty(), "the copy compiles");
    PcgDocument mine = edit.document();
    mine.description = wanted.document().description;   // the one thing only a text editor writes
    check(mine == wanted.document(), "and is the same graph");
}

void testPreview() {
    PcgPreviewClock clock;
    check(!clock.start(0.0, false), "nothing to show yet");
    clock.change();
    check(clock.start(0.0, false) && !clock.wanted(), "the first at once");
    clock.change();
    check(!clock.start(0.1, false), "the next not within 0.3 s");
    check(clock.start(0.31, false), "then it does");
    // A slow run: a change while it runs stops it, but not before it had its 0.3 s.
    check(!clock.cancel(0.5, true), "up to date");
    clock.change();
    check(!clock.cancel(0.5, true) && clock.cancel(0.7, true), "out of date, once it's had its time");
    check(!clock.cancel(0.7, false), "nothing running");
    check(!clock.start(0.7, true) && clock.start(0.7, false), "the next waits for it to stop");
    check(!clock.cancel(9.0, true), "however long it takes, when nothing changed");

    shockwave::PcgPointSet set;
    check(pcgAttributeStats(set).empty(), "no points, no numbers");
    set.points.resize(4);
    for (size_t i = 0; i < 4; ++i) set.points[i].density = float(i) * 0.25f;
    float* clump = set.addAttribute("clump", 1.0f);
    clump[2] = -3.0f;
    const auto stats = pcgAttributeStats(set);
    same(stats.size(), 2u, "density and an attribute");
    check(
        stats[0].name == "density" && stats[0].min == 0 && stats[0].max == 0.75f && stats[0].mean == 0.375f, "density");
    check(stats[1].name == "clump" && stats[1].min == -3 && stats[1].max == 1 && stats[1].mean == 0, "clump");
}

// Graphs as nodes, and what a graph shows when it's one.
void testGraphs(const fs::path& content) {
    std::string error;
    PcgEdit inner;
    check(inner.open("Procedural/Inner.swpcg", kGraph, content, error), error);
    check(
        inner.addPort(false, "ground", PcgType::Points) && !inner.addPort(false, "ground", PcgType::Float), "an input");
    check(
        !inner.addPort(false, "gap", PcgType::Float) && !inner.addParam("ground", PcgType::Float),
        "one name, one thing");
    inner.setInput("scatter", "points", "ground");
    check(inner.addPort(true, "made", PcgType::Float) && !inner.program(), "an output that comes from nothing");
    inner.setOutputSource("made", "scatter.points");
    check(inner.program() != nullptr, inner.problems().empty() ? "" : inner.problems()[0].message);
    check(inner.document().outputs[0].type == PcgType::Points, "an output is what it comes from");
    check(
        inner.renameNode("scatter", "spread") && inner.document().outputs[0].source == "spread.points",
        "and follows it");
    check(
        inner.renamePort(false, "ground", "floor") && given(inner, "spread", "points") == "floor",
        "renamed where used");
    inner.setParamRange("gap", true, {1, 4});
    inner.setParamRange("gap", true, {4, 1});
    check(inner.document().params[0].range == glm::vec2(1, 4), "a slider goes from low to high");
    const std::string text = inner.text();
    inner.removeNodes({"spread"});
    check(inner.document().outputs[0].source.empty(), "an output of a removed node");
    inner.undo();
    same(inner.text(), text, "one step");
    inner.removePort(false, "floor");
    same(given(inner, "spread", "points"), std::string("(nothing)"), "an input that's gone");
    inner.undo();
    std::ofstream(content / "Procedural/Inner.swpcg", std::ios::binary) << text;

    PcgEdit edit;
    check(edit.open("Procedural/Outer.swpcg", "shockwave_pcg 1\n\nnode area Source.Volume\n", content, error), error);
    const PcgEdit::Pin area = out("area");
    const std::string node = edit.addNode("Graph Procedural/Inner.swpcg", {200, 0}, &area);
    same(node, std::string("inner"), "named after its file");
    same(given(edit, "inner", "floor"), std::string("area.points"), "connected to the input that fits");
    check(
        edit.desc("inner")->inputs.size() == 2 && edit.connectable(out("inner", "made"), in("area")) != "", "its pins");
    const PcgEdit::Pin made = out("inner", "made");
    edit.addNode("Output.Debug", {400, 0}, &made);
    check(edit.program() && edit.program()->groups.size() == 1, "it compiles");
    same(edit.links().size(), size_t(2), "wires to and from it");

    // The inner graph changes: known after refresh, without a step or unsaved changes.
    edit.saved();
    std::string changed = text;
    changed.replace(changed.find("output made"), 11, "output done");
    std::ofstream(content / "Procedural/Inner.swpcg", std::ios::binary) << changed;
    edit.refresh();
    check(!edit.program() && !edit.dirty(), "a pin that's gone is a problem");
    same(edit.problems().at(0).node, std::string("debug"), "of the node that used it");
    edit.release();
    std::ofstream(content / "Procedural/Inner.swpcg", std::ios::binary) << text;
    edit.refresh();
    check(edit.program() != nullptr, "and back");
}

}   // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: pcg_edit_test <Games/Sample/Content>");
        testWires();
        testNodes();
        testValuesAndParams();
        testRebuild(argv[1]);
        testPreview();
        const fs::path content = fs::temp_directory_path() / "shockwave-pcg-edit-test";
        fs::remove_all(content);
        fs::create_directories(content / "Procedural");
        testGraphs(content);
        fs::remove_all(content);
        std::cout << "pcg edit: ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
