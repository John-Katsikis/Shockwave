// Procedural graphs without a GPU (PG1, docs/Procedural.md): the file format and compiler,
// the random numbers and noise every level depends on, each core node on hand-made points,
// and baking: the same result every time, and nothing placed by hand touched.
#include <Assets/Assets.h>
#include <Core/Jobs.h>
#include <Engine/Components.h>
#include <Engine/Foliage.h>
#include <Engine/Hierarchy.h>
#include <Engine/Levels.h>
#include <Engine/Prefab.h>
#include <Engine/SceneFile.h>
#include <Engine/Terrain.h>
#include <Engine/SplineMath.h>
#include <GameFramework/PcgBake.h>
#include <GameFramework/PlaySession.h>
#include <Multiplayer/NetworkComponents.h>
#include <Procedural/PcgCells.h>
#include <Procedural/PcgComponents.h>
#include <Procedural/Random.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {

// A node of a game's own, registered before main: possibly before anything else in the
// engine is set up, which must not cost the core nodes any of their pins.
SW_PCG_NODE("Test", "Early", [](PcgCall& call) {
    call.output() = call.points(0);
    return true;
});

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
void near(float got, float expected, const std::string& what, float tolerance = 1e-5f) {
    check(
        std::abs(got - expected) <= tolerance,
        what + ": expected " + std::to_string(expected) + ", got " + std::to_string(got));
}

// ---- The file and the compiler ----------------------------------------------------------------

const char* kExample = R"(shockwave_pcg 1
# Posts on gentle ground, thicker where the noise says.
# Kept in clumps.

param density Float 0.45   # how much is left out
param post Asset "Post.swprefab"

node area Source.Volume

node scatter Sample.Poisson
  in points = area.points
  in spacing = 1.5   # a comment here is fine

node ground Transform.ProjectToGround
  in points = scatter.points
  in align = true

node flat Filter.Slope
  in points = ground.points
  in max_degrees = 25

node noise Attribute.Noise
  in points = flat.points
  in name = "clump # not a comment"
  in frequency = 0.05

node thin Filter.Attribute
  in points = noise.points
  in name = "clump # not a comment"
  in above = density

node vary Transform.Randomise
  in points = thin.points
  in yaw = 0 360
  in scale = 0.7 1.4

node place Output.Prefab
  in points = vary.points
  in prefab = post

editor
  area -600 0
  scatter -400.5 20
  @note thin "Leaves \"gaps\""
end
)";

PcgDocument parse(const std::string& text) {
    PcgDocument document;
    std::string error;
    check(parsePcgText(text, "test.swpcg", document, error), error);
    return document;
}

void parseError(const std::string& text, const std::string& expected) {
    PcgDocument document;
    std::string error;
    check(!parsePcgText(text, "test.swpcg", document, error), "should not parse: " + expected);
    check(error.find(expected) != std::string::npos, "expected '" + expected + "', got '" + error + "'");
}

void testFile() {
    const PcgDocument document = parse(kExample);
    same(document.nodes.size(), size_t(8), "nodes");
    same(document.description, "Posts on gentle ground, thicker where the noise says.\nKept in clumps.", "description");
    same(document.params[0].comment, "how much is left out", "a param's comment");
    same(document.params[0].value, "0.45", "a param's value");
    same(document.nodes[1].inputs[1].text, "1.5", "a value before a comment");
    same(document.nodes[4].inputs[1].text, "\"clump # not a comment\"", "a # in quotes");
    std::ostringstream out;
    writePcg(out, document);
    check(parse(out.str()) == document, "writing and reading gives the same document");
    std::ostringstream again;
    writePcg(again, parse(out.str()));
    same(again.str(), out.str(), "writing is stable");

    const std::string head = "shockwave_pcg 1\n";
    parseError("nonsense\n", "test.swpcg:1: expected shockwave_pcg 1 first");
    parseError("shockwave_pcg 2\n", ":1: unsupported procedural graph version 2");
    parseError(head + "param a Points\n", ":2: a param can't be Points");
    parseError(head + "param a Float 1\nparam a Float 2\n", ":3: param 'a' is declared twice");
    parseError(head + "node a Source.Volume\nnode a Source.Volume\n", ":3: node 'a' is defined twice");
    parseError(head + "in x = 1\n", ":2: 'in' belongs under a node");
    parseError(head + "node a Source.Volume\n  in x =\n", ":3: pin 'x' has nothing after =");
    parseError(head + "node a Source.Volume\n  exec b.then\n", ":3: unknown line 'exec'");
    parseError(head + "editor\n  a 1 2\nend\n", ":3: the editor block places unknown node 'a'");
    parseError(head + "editor\n", "the editor block has no end");

    const auto params = parsePcgParams(R"( a=1 ; b = "x; y=z" ;; c=0 2 )");
    same(params.size(), size_t(3), "params");
    same(params[1].second, "\"x; y=z\"", "a quoted ;");
    same(formatPcgParams(params), "a=1; b=\"x; y=z\"; c=0 2", "formatting params");
}

std::vector<PcgProblem> problemsOf(const std::string& body) {
    std::vector<PcgProblem> problems;
    compilePcg(parse("shockwave_pcg 1\n" + body), "test.swpcg", {}, problems);
    return problems;
}

void compileError(const std::string& body, int line, const std::string& expected) {
    for (const PcgProblem& problem : problemsOf(body))
        if (!problem.warning && problem.line == line && problem.message.find(expected) != std::string::npos) return;
    std::string got;
    for (const PcgProblem& problem : problemsOf(body))
        got += "\n  " + std::to_string(problem.line) + ": " + problem.message;
    throw std::runtime_error("expected '" + expected + "' on line " + std::to_string(line) + ", got:" + got);
}

void testCompiler() {
    std::vector<PcgProblem> problems;
    const auto program = compilePcg(parse(kExample), "test.swpcg", {}, problems);
    check(program != nullptr, problems.empty() ? "the example compiles" : problems.front().message);
    check(problems.empty(), "the example has no warnings");
    same(program->steps.size(), size_t(8), "steps");
    same(program->slots, 2u, "slots are used again once nothing reads them");
    check(
        dumpPcg(*program).find("Sample.Poisson  points=%0  spacing=1.5  -> %1") != std::string::npos,
        dumpPcg(*program));

    const std::string area = "node area Source.Volume\n";   // line 2
    compileError("node a Sample.Poison\n", 2, "unknown node type 'Sample.Poison'; did you mean Sample.Poisson?");
    compileError(area + "node a Sample.Grid\n  in points = area.points\n  in gap = 1\n", 5, "has no input 'gap'");
    compileError(area + "node a Sample.Grid\n  in points = area.points\n  in spacing = \"x\"\n", 5, "isn't a number");
    compileError(
        area + "node a Sample.Grid\n  in points = area.points\n  in spacing = area.points\n", 5,
        "is Points, and the pin takes Float: one value for the whole set");
    compileError(area + "node a Sample.Grid\n", 3, "node 'a' needs its input 'points'");
    compileError(area + "node a Sample.Grid\n  in points = nobody.points\n", 4, "there's no node 'nobody'");
    compileError(
        area + "node a Sample.Grid\n  in points = area.out\n", 4, "'area' has no output 'out' (it has points)");
    compileError(area + "node a Sample.Grid\n  in points = area.points\n  in spacing = gap\n", 5, "no param 'gap'");
    compileError(
        "param on Bool true\n" + area + "node a Sample.Grid\n  in points = area.points\n  in spacing = on\n", 6,
        "param 'on' is Bool, and the pin takes Float");
    compileError(
        area + "node a Transform.Randomise\n  in points = area.points\n  in yaw = 360 0\n", 5, "goes from high to low");
    compileError(
        area + "node a Filter.SelfPrune\n  in points = area.points\n  in by = \"size\"\n", 5,
        "isn't one of \"bounds\"");
    compileError(
        area + "node a Output.Prefab\n  in points = area.points\n  in prefab = \"rock.png\"\n", 5, "isn't a prefab");
    compileError(
        area + "node a Output.Prefab\n  in points = area.points\n  in prefab = \"../Rock.swprefab\"\n", 5,
        "isn't a path inside Content");
    compileError(
        "node a Filter.InsideVolume\n  in points = c.points\nnode b Filter.InsideVolume\n  in points = a.points\n"
        "node c Filter.InsideVolume\n  in points = b.points\nnode d Filter.InsideVolume\n  in points = c.points\n",
        2, "in a loop: a, b, c");

    // An Int goes into a Float; what leads nowhere is a warning.
    const auto warnings = problemsOf(
        "param n Int 2\n" + area + "node a Sample.Grid\n  in points = area.points\n  in spacing = n\n" +
        "node out Output.Debug\n  in points = area.points\n");
    same(warnings.size(), size_t(1), "one warning");
    check(warnings[0].warning && warnings[0].line == 4, "the unused node's line");
    check(warnings[0].message.find("leads to no output") != std::string::npos, warnings[0].message);

    // A game's own node, and taking it away again.
    PcgNodeDesc mine;
    mine.id = "Test.Mine";
    mine.category = "Test";
    mine.output = true;
    mine.run = [](PcgCall&) { return true; };
    const uint64_t token = registerPcgNode(mine);
    check(problemsOf("node a Test.Mine\n").empty(), "a registered node compiles");
    unregisterPcgNode("Test.Mine", token + 1);
    check(findPcgNode("Test.Mine") != nullptr, "another token doesn't remove it");
    unregisterPcgNode("Test.Mine", token);
    check(findPcgNode("Test.Mine") == nullptr, "its token removes it");
}

// ---- Random numbers ------------------------------------------------------------------------------

void testRandom() {
    // Written once from the first run (and the PCG32 numbers match O'Neill's reference
    // program, seed 42, stream 54). If these change, every generated level does.
    Pcg32 random(42);
    for (const uint32_t expected : {0xa15c02b7u, 0x7b47f409u, 0xba1d3330u, 0x83d2f293u, 0xbfa4784bu, 0xcbed606eu})
        same(random.next(), expected, "PCG32");
    same(pcgPointSeed(1, 2, {1.0f, -2.5f, 3.25f}), 3673061016u, "a point's seed");
    same(pcgPointSeed(1, 2, {1.0001f, -2.5f, 3.25f}), 3673061016u, "positions count to the millimetre");
    check(pcgPointSeed(1, 3, {1.0f, -2.5f, 3.25f}) != pcgPointSeed(1, 2, {1.0f, -2.5f, 3.25f}), "nodes differ");
    const PcgNoise noise(7);
    near(noise.value(glm::vec2(1.3f, -4.7f)), 0.373014629f, "value noise 2D");
    near(noise.value(glm::vec3(1.3f, -4.7f, 9.1f)), 0.757358551f, "value noise 3D");
    near(noise.gradient(glm::vec2(1.3f, -4.7f)), 0.464022517f, "gradient noise 2D");
    near(noise.gradient(glm::vec3(1.3f, -4.7f, 9.1f)), 0.574722171f, "gradient noise 3D");
    near(noise.fractal(glm::vec3(1.3f, -4.7f, 9.1f), 4), 0.584999621f, "fractal noise");
    float low = 1.0f, high = 0.0f;
    for (int i = 0; i < 20000; ++i) {
        const glm::vec3 p = random.inBox(glm::vec3(-1000.0f), glm::vec3(1000.0f));
        for (const float n : {noise.gradient(p), noise.gradient(glm::vec2(p)), noise.value(p), noise.fractal(p, 3)}) {
            check(n >= 0.0f && n <= 1.0f, "noise stays within 0 to 1");
            low = std::min(low, n);
            high = std::max(high, n);
        }
        check(std::abs(noise.gradient(p) - noise.gradient(p + glm::vec3(1e-3f, 0, 0))) < 0.02f, "noise is smooth");
    }
    check(low < 0.1f && high > 0.9f, "noise uses its range");
}

// ---- Nodes ----------------------------------------------------------------------------------------

// Runs one node on the given sets, with its other inputs as literals.
struct NodeRun {
    PcgContext context;
    PcgResult result;
    std::string error;

    NodeRun() { context.seed = 1; }
    std::vector<PcgValue>
    run(const std::string& id, const std::vector<PcgPointSet>& sets,
        const std::map<std::string, std::string>& values = {}, uint64_t key = 1) {
        const auto node = findPcgNode(id);
        check(node != nullptr, "no node " + id);
        std::vector<PcgValue> inputs(node->inputs.size()), outputs(node->outputs.size());
        std::vector<const PcgValue*> given(node->inputs.size());
        size_t set = 0;
        for (size_t i = 0; i < node->inputs.size(); ++i) {
            const PcgPinDesc& pin = node->inputs[i];
            if (pin.type == PcgType::Points) {
                check(set < sets.size(), id + " needs more points");
                inputs[i].type = PcgType::Points;
                inputs[i].points = std::make_shared<const PcgPointSet>(sets[set++]);
            } else {
                const auto value = values.find(pin.name);
                const std::string& text = value == values.end() ? pin.defaultValue : value->second;
                if (text.empty()) continue;
                std::string why;
                check(parsePcgValue(text, pin.type, pin.range, inputs[i], why), id + ": " + why);
            }
            given[i] = &inputs[i];
        }
        PcgCall call{context, *node, key, pcgNodeSeed(context.seed, key), given, outputs, result};
        const bool ok = node->run(call);
        error = call.error;
        check(ok == error.empty(), id + ": a node that fails says why");
        return outputs;
    }
    PcgPointSet points(
        const std::string& id, const std::vector<PcgPointSet>& sets,
        const std::map<std::string, std::string>& values = {}) {
        const auto outputs = run(id, sets, values);
        check(error.empty(), id + ": " + error);
        return *outputs.at(0).points;
    }
};

// Points at these places, whose attribute "id" is their number.
PcgPointSet at(const std::vector<glm::vec3>& places) {
    PcgPointSet set;
    for (const glm::vec3& place : places) {
        PcgPoint point;
        point.position = place;
        point.seed = pcgPointSeed(9, 9, place);
        set.points.push_back(point);
    }
    float* ids = set.addAttribute("id", 0.0f);
    for (size_t i = 0; i < places.size(); ++i) ids[i] = float(i);
    return set;
}

std::string ids(const PcgPointSet& set) {
    std::string out;
    const float* values = set.attribute("id");
    for (size_t i = 0; i < set.size(); ++i) out += (i ? " " : "") + std::to_string(int(values[i]));
    return out;
}

PcgPointSet area(const glm::vec3& half) {
    PcgPointSet set;
    PcgPoint point;
    point.boundsMin = -half;
    point.boundsMax = half;
    set.points.push_back(point);
    return set;
}

void testSampling() {
    NodeRun node;
    const PcgPointSet poisson = node.points("Sample.Poisson", {area({10, 1, 10})}, {{"spacing", "1"}});
    check(poisson.size() >= 230 && poisson.size() <= 320, "Poisson fills 20 x 20 m: " + std::to_string(poisson.size()));
    for (size_t i = 0; i < poisson.size(); ++i) {
        const glm::vec3& p = poisson.points[i].position;
        check(std::abs(p.x) <= 10 && std::abs(p.z) <= 10 && p.y == 0, "inside, at the middle height");
        for (size_t j = 0; j < i; ++j)
            check(glm::distance(p, poisson.points[j].position) >= 1.0f - 1e-5f, "never closer than spacing");
    }
    const PcgPointSet grid = node.points("Sample.Grid", {area({2, 1, 1})}, {{"spacing", "1"}});
    same(grid.size(), size_t(8), "a 4 x 2 m grid");
    check(grid.points[0].position == glm::vec3(-1.5f, 0, -0.5f), "cells' middles");
    same(node.points("Sample.Grid", {area({2, 1, 1})}, {{"height_spacing", "1"}}).size(), size_t(16), "two layers");
    same(node.points("Sample.Random", {area({2, 1, 1})}, {{"count", "37"}}).size(), size_t(37), "count");
    const size_t dense = node.points("Sample.Random", {area({10, 1, 10})}, {{"per_m2", "0.5"}}).size();
    check(dense == 200 || dense == 201, "half a point to the square metre");
    node.run("Sample.Random", {area({1, 1, 1})});
    check(node.error.find("count or a per_m2") != std::string::npos, node.error);
    node.run("Sample.Grid", {area({1000, 1, 1000})}, {{"spacing", "0.1"}});
    check(node.error.find("more than 2000000 points") != std::string::npos, node.error);
    node.run("Sample.Poisson", {area({1000, 1, 1000})}, {{"spacing", "0.01"}});
    check(node.error.find("more than 2000000 points") != std::string::npos, node.error);
    node.run("Sample.Poisson", {area({1, 1, 1})}, {{"spacing", "0"}});
    check(node.error.find("more than 0") != std::string::npos, node.error);
}

void testFilters() {
    NodeRun node;
    const PcgPointSet row = at({{0, 0, 0}, {1, 5, 0}, {2, 10, 0}, {3, 0, 0}, {30, 0, 0}});
    same(ids(node.points("Filter.Height", {row}, {{"min", "1"}, {"max", "9"}})), "1", "height");
    same(ids(node.points("Filter.Height", {row}, {{"max", "9"}})), "0 1 3 4", "height without a floor");
    same(
        ids(node.points("Filter.Attribute", {row}, {{"name", "\"id\""}, {"above", "1"}, {"below", "3"}})), "1 2 3",
        "attribute");
    node.run("Filter.Attribute", {row}, {{"name", "\"none\""}});
    check(node.error.find("no attribute 'none'") != std::string::npos, node.error);
    node.context.volumeHalfExtents = glm::vec3(2.0f);
    same(ids(node.points("Filter.InsideVolume", {row})), "0", "inside the volume");
    const PcgPointSet others = at({{0, 0, 0}, {30, 40, 0}});
    same(ids(node.points("Filter.DistanceTo", {row, others}, {{"min", "3"}})), "1 2 3 4", "distance");
    same(ids(node.points("Filter.DistanceTo", {row, others}, {{"min", "3"}, {"flat", "true"}})), "3", "flat distance");
    same(ids(node.points("Filter.DistanceTo", {row, others}, {{"max", "2"}, {"flat", "true"}})), "0 1 2 4", "near");
    same(ids(node.points("Filter.DistanceTo", {row, PcgPointSet()}, {{"min", "3"}})), "0 1 2 3 4", "from nothing");
    same(ids(node.points("Filter.DistanceTo", {row, PcgPointSet()}, {{"max", "3"}})), "", "near nothing");

    PcgPointSet slopes = at({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}});
    slopes.points[1].rotation = glm::angleAxis(glm::radians(20.0f), glm::vec3(1, 0, 0));
    slopes.points[2].rotation = glm::angleAxis(glm::radians(60.0f), glm::vec3(0, 0, 1));
    same(ids(node.points("Filter.Slope", {slopes}, {{"max_degrees", "25"}})), "0 1", "gentle slopes");
    same(ids(node.points("Filter.Slope", {slopes}, {{"min_degrees", "20"}})), "1 2", "steep slopes");

    // Boxes 1 m across: 0 and 1 overlap, 2 touches 1, 3 is alone; the densest stays.
    PcgPointSet boxes = at({{0, 0, 0}, {0.9f, 0, 0}, {1.9f, 0, 0}, {9, 0, 0}});
    boxes.points[0].density = 0.5f;
    same(ids(node.points("Filter.SelfPrune", {boxes})), "1 2 3", "overlapping boxes");
    boxes.points[1].density = 0.2f;
    same(ids(node.points("Filter.SelfPrune", {boxes})), "0 2 3", "the denser stays");
    same(ids(node.points("Filter.SelfPrune", {boxes}, {{"by", "\"spheres\""}})), "0 2 3", "by spheres");
    // Turned 45 degrees a corner reaches 0.71 m, which a plain box test would call an overlap.
    PcgPointSet turned = at({{0, 0, 0}, {1.02f, 0, 1.02f}});
    for (PcgPoint& point : turned.points) point.rotation = glm::angleAxis(glm::radians(45.0f), glm::vec3(0, 1, 0));
    same(ids(node.points("Filter.SelfPrune", {turned})), "0 1", "turned boxes that don't touch");
    PcgPointSet large = at({{2.4f, 0, 0}});
    large.points[0].scale = glm::vec3(3.0f);   // from 0.9 to 3.9
    same(ids(node.points("Set.Difference", {boxes, large})), "0 3", "difference");

    const PcgPointSet many = node.points("Sample.Random", {area({50, 0, 50})}, {{"count", "10000"}});
    const size_t kept = node.points("Filter.Density", {many}, {{"keep", "0.3"}}).size();
    check(kept > 2800 && kept < 3200, "about the density is kept: " + std::to_string(kept));
    const auto halves = node.run("Set.Split", {many}, {{"fraction", "0.25"}});
    same(halves[0].points->size() + halves[1].points->size(), size_t(10000), "a split loses nothing");
    check(halves[0].points->size() > 2300 && halves[0].points->size() < 2700, "a quarter goes to a");
}

void testSetsAndAttributes() {
    NodeRun node;
    PcgPointSet a = at({{0, 0, 0}, {1, 0, 0}}), b = at({{5, 0, 0}});
    b.addAttribute("extra", 7.0f);
    const PcgPointSet both = node.points("Set.Merge", {a, b});
    same(ids(both), "0 1 0", "merged points");
    check(both.attribute("extra")[0] == 0.0f && both.attribute("extra")[2] == 7.0f, "attributes only one side has");
    same(node.run("Set.Count", {both})[0].i, 3, "count");
    const PcgPointSet far = node.points("Attribute.Distance", {a, b}, {{"name", "\"d\""}});
    check(far.attribute("d")[0] == 5.0f && far.attribute("d")[1] == 4.0f, "distances");
    const PcgPointSet remapped =
        node.points("Attribute.Remap", {far}, {{"name", "\"d\""}, {"from", "4 6"}, {"to_low", "1"}, {"to_high", "0"}});
    near(remapped.attribute("d")[0], 0.5f, "remapped");
    near(remapped.attribute("d")[1], 1.0f, "remapped downwards");
    near(node.points("Attribute.ToDensity", {remapped}, {{"name", "\"d\""}}).points[0].density, 0.5f, "to density");
    PcgPointSet full = a;
    for (int i = 0; i < 15; ++i) check(full.addAttribute("a" + std::to_string(i), 0) != nullptr, "sixteen attributes");
    node.run("Attribute.Noise", {full}, {{"name", "\"more\""}});
    check(node.error.find("at most 16 attributes") != std::string::npos, node.error);
    // No points isn't a mistake: everything after them still runs.
    const PcgPointSet none = node.points("Attribute.Noise", {PcgPointSet{}}, {{"name", "\"n\""}});
    same(node.points("Filter.Attribute", {none}, {{"name", "\"n\""}, {"above", "0.5"}}).size(), 0u, "no points");
    same(node.points("Attribute.Remap", {none}, {{"name", "\"n\""}}).size(), 0u, "no points remapped");
}

void testTransforms() {
    NodeRun node;
    const PcgPointSet one = at({{1, 2, 3}});
    const auto moved = node.points("Transform.Offset", {one}, {{"offset", "1 0 0"}}).points[0];
    check(moved.position == glm::vec3(2, 2, 3), "offset");
    const auto side = node.points("Transform.AlignTo", {one}, {{"direction", "1 0 0"}});
    near(glm::distance(side.points[0].up(), glm::vec3(1, 0, 0)), 0.0f, "aligned");
    const auto under = node.points("Transform.AlignTo", {one}, {{"direction", "0 -2 0"}});
    near(glm::distance(under.points[0].up(), glm::vec3(0, -1, 0)), 0.0f, "aligned upside down");
    const auto local = node.points("Transform.Offset", {side}, {{"offset", "0 1 0"}, {"local", "true"}});
    near(glm::distance(local.points[0].position, glm::vec3(2, 2, 3)), 0.0f, "offset along its own axes");
    const PcgPointSet many = node.points("Sample.Random", {area({5, 0, 5})}, {{"count", "500"}});
    const auto varied =
        node.points("Transform.Randomise", {many}, {{"offset", "-1 0 0 1 0 0"}, {"yaw", "0 90"}, {"scale", "0.5 2"}});
    const auto scaled = node.points("Transform.Randomise", {many}, {{"scale", "0.5 2"}});
    for (size_t i = 0; i < many.size(); ++i) {
        const PcgPoint& p = varied.points[i];
        check(std::abs(p.position.x - many.points[i].position.x) <= 1.0f, "within the offset");
        check(p.position.z == many.points[i].position.z, "only along x");
        check(p.scale.x >= 0.5f && p.scale.x < 2.0f && p.scale.x == p.scale.y, "one scale, in range");
        check(p.scale == scaled.points[i].scale, "one range doesn't change another's results");
        const glm::vec3 ahead = p.rotation * glm::vec3(0, 0, 1);
        check(ahead.x >= -1e-4f && ahead.z >= -1e-4f, "yaw within 0 to 90");
    }
}

// ---- Baking ---------------------------------------------------------------------------------------

struct Level {
    fs::path content = fs::path("PcgContent");
    Assets assets;
    JobSystem jobs{2};
    World world;
    Entity volume, floor, mine;

    void write(const std::string& name, const std::string& text) {
        std::ofstream(content / name, std::ios::binary) << text;
        pcgLibrary().clear();
    }
    Level() {
        fs::remove_all(content);
        fs::create_directories(content);
        write(
            "Post.swprefab", "shockwave_prefab 1\n\nentity \"Post\"\n  Transform\n    scale 0.2 1 0.2\n"
                             "  Collider\n    shape Box\nend\n\nentity \"Lamp\"\n  Parent\n    entity \"Post\"\n"
                             "  Transform\n    position 0 1 0\nend\n");
        write("Posts.swpcg", kExample);
        prefabs().setup(content, &assets);
        floor = world.create();
        world.add<Name>(floor, {"Floor"});
        Transform t;
        t.position = {0, -0.5f, 0};
        t.scale = {40, 1, 40};
        world.add<Transform>(floor, t);
        world.add<Collider>(floor);
        volume = world.create();
        world.add<Name>(volume, {"Volume"});
        world.add<Transform>(volume, {glm::vec3(2, 1, 0)});
        world.add<PersistentIdentity>(volume, {"11111111-2222-4333-8444-555555555555"});
        PcgVolume v;
        v.graph = "Posts.swpcg";
        v.seed = 3;
        world.add<PcgVolume>(volume, v);
        mine = world.create();
        world.add<Name>(mine, {"By hand"});
        world.add<Transform>(mine);
        world.add<Parent>(mine, {volume});
    }
    ~Level() {
        prefabs().setup({}, nullptr);
        pcgLibrary().clear();
    }
    PcgGenerateResult bake() {
        const PcgSource source(world, assets, jobs);
        PcgGenerateResult result = generatePcgVolume(world, assets, source, volume);
        for (const std::string& problem : result.problems) std::cerr << problem << "\n";
        return result;
    }
    std::string text() {
        std::ostringstream out;
        writeScene(out, world, assets);
        return out.str();
    }
    std::vector<Entity> generated() {
        std::vector<Entity> out;
        world.each<const PcgGenerated>([&](Entity e, const PcgGenerated&) { out.push_back(e); });
        return out;
    }
};

void testBake() {
    Level level;
    World& world = level.world;
    const auto first = level.bake();
    check(first.ok && first.bake.made > 40, "the volume fills: " + std::to_string(first.bake.made));
    same(first.run.nodes.size(), size_t(8), "a line per node");
    const std::string text = level.text();
    std::set<std::string> identities;
    for (const Entity e : level.generated()) {
        const Transform t = Transform::fromMatrix(worldMatrix(world, e));
        near(t.position.y, 0.0f, "on the floor", 1e-3f);
        check(std::abs(t.position.x - 2) <= 10.001f && std::abs(t.position.z) <= 10.001f, "inside the volume");
        check(t.scale.y >= 0.699f && t.scale.y <= 1.401f, "the point's size");
        near(t.scale.x / t.scale.y, 0.2f, "times the prefab's own", 1e-3f);
        check(parentOf(world, e) == level.volume, "under the volume");
        check(world.has<PrefabInstance>(e) && childrenOf(world, e).size() == 1, "a whole prefab");
        const std::string& id = world.get<PersistentIdentity>(e)->id;
        check(validPersistentId(id) && identities.insert(id).second, "its own identity: " + id);
    }
    same(identities.size(), first.bake.made, "one entity for every spawn");

    // Again, from nothing or over the last one: the same, to the byte.
    const auto second = level.bake();
    same(second.bake.removed, first.bake.made, "the last bake is replaced");
    check(level.text() == text, "generating again gives the same scene");
    {
        std::istringstream in(text);
        std::string error;
        World loaded;
        check(readScene(loaded, level.assets, in, "saved", error, {}), error);
        std::string saved, now;
        world.each<const PcgVolume>(
            [&](Entity e, const PcgVolume&) { now = pcgVolumeHash(world, level.assets, e, error); });
        loaded.each<const PcgVolume>([&](Entity e, const PcgVolume& v) {
            same(pcgVolumeHash(loaded, level.assets, e, error), v.bakedHash, "up to date after saving and loading");
            saved = v.bakedHash;
        });
        same(saved, now, "the hash");
    }

    // A node's name doesn't matter; the seed does.
    std::string renamed = kExample;
    for (size_t i = 0; (i = renamed.find("scatter", i)) != std::string::npos; i += 8) renamed.replace(i, 7, "sprinkle");
    level.write("Posts.swpcg", renamed);
    level.bake();
    std::set<std::string> after;
    for (const Entity e : level.generated()) after.insert(world.get<PersistentIdentity>(e)->id);
    check(after == identities, "renaming a node changes nothing");
    std::string error;
    std::string moved = renamed;
    moved.replace(moved.find("# Kept in clumps."), 17, "# Close together.");
    if (const size_t at = moved.find("\neditor\n"); at != std::string::npos) moved.resize(at + 1);
    level.write("Posts.swpcg", moved + "editor\n  area 40 -40\nend\n");
    pcgLibrary().clear();
    same(
        pcgVolumeHash(world, level.assets, level.volume, error), world.get<PcgVolume>(level.volume)->bakedHash,
        "comments and layout leave it up to date");
    world.get<PcgVolume>(level.volume)->seed = 4;
    check(
        pcgVolumeHash(world, level.assets, level.volume, error) != world.get<PcgVolume>(level.volume)->bakedHash,
        "out of date");
    level.bake();
    after.clear();
    for (const Entity e : level.generated()) after.insert(world.get<PersistentIdentity>(e)->id);
    check(after != identities, "another seed, another result");

    // What was put there by hand stays, also under something generated.
    const Entity generated = level.generated().front();
    const Entity bird = world.create();
    world.add<Name>(bird, {"Bird"});
    world.add<Transform>(bird, {glm::vec3(0, 2, 0)});
    world.add<Parent>(bird, {generated});
    const glm::vec3 place(worldMatrix(world, bird)[3]);
    level.bake();
    check(world.alive(level.mine) && world.alive(bird), "things placed by hand stay");
    check(parentOf(world, bird) == level.volume, "the bird moves up to the volume");
    near(glm::distance(place, glm::vec3(worldMatrix(world, bird)[3])), 0.0f, "and stays where it was", 1e-3f);

    // Params, a broken param, and switched off.
    const size_t before = level.generated().size();
    world.get<PcgVolume>(level.volume)->params = "density=0.6";
    level.bake();
    check(level.generated().size() < before, "a higher threshold leaves fewer");
    const size_t fewer = level.generated().size();
    world.get<PcgVolume>(level.volume)->params = "nothing=1";
    const auto refused =
        generatePcgVolume(world, level.assets, PcgSource(world, level.assets, level.jobs), level.volume);
    check(!refused.ok && refused.problems.at(0).find("no param 'nothing'") != std::string::npos, "an unknown param");
    same(level.generated().size(), fewer, "an error leaves the scene alone");
    world.get<PcgVolume>(level.volume)->params.clear();
    world.get<PcgVolume>(level.volume)->enabled = false;
    check(level.bake().skipped, "off");
    same(level.generated().size(), fewer, "off leaves the scene alone");
    world.get<PcgVolume>(level.volume)->enabled = true;

    // A copied volume owns its copies; one copied post is just a post.
    const Entity copy = cloneWithChildren(world, level.volume);
    renewPersistentIds(world, subtree(world, copy), true);
    relinkPcgGenerated(world, subtree(world, copy));
    same(clearPcgVolume(world, copy), fewer, "the copy's own");
    same(level.generated().size(), fewer, "the original's stay");
    const Entity post = cloneWithChildren(world, level.generated().front());
    relinkPcgGenerated(world, subtree(world, post));
    check(!world.has<PcgGenerated>(post), "a copied post");

    // Orphans.
    check(pcgOrphans(world).empty(), "no orphans yet");
    for (const Entity e : level.generated()) setParent(world, e, kNullEntity);
    world.destroy(level.volume);
    same(pcgOrphans(world).size(), fewer, "orphans");
    same(removePcgOrphans(world), fewer, "cleaned");
    check(world.alive(post) && world.alive(level.mine), "only them");
}

// Ground found, tags, entities, surfaces and models, in a scene.
void testScene() {
    Level level;
    World& world = level.world;
    auto model = std::make_shared<ModelAsset>();
    ModelMesh mesh;   // 2 x 1 m, facing up
    for (const glm::vec2 corner :
         {glm::vec2(-1, -0.5f), glm::vec2(-1, 0.5f), glm::vec2(1, 0.5f), glm::vec2(1, -0.5f)}) {
        Vertex vertex{};
        vertex.position = {corner.x, 0, corner.y};
        mesh.data.vertices.push_back(vertex);
    }
    mesh.data.indices = {0, 1, 2, 0, 2, 3};
    model->data.meshes.push_back(mesh);
    model->data.nodes.push_back({"root", -1, glm::mat4(1.0f), glm::mat4(1.0f), {0}});
    model->data.bounds = {{-1, 0, -0.5f}, {1, 0, 0.5f}};
    level.write("Slab.glb", "not read here");
    ModelRenderer renderer;
    renderer.model = level.assets.addModel("Slab.glb", model);
    const Entity slab = world.create();
    world.add<Name>(slab, {"Slab 1"});
    world.add<Transform>(slab, {glm::vec3(0, 3, 0)});
    world.get<Transform>(slab)->scale = glm::vec3(10, 1, 10);
    world.add<ModelRenderer>(slab, renderer);

    level.write("Posts.swpcg", R"(shockwave_pcg 1
node slab Source.Entities
  in tag = "Slab"
node over Source.MeshSurface
  in entity = "Slab 1"
  in per_m2 = 1
node down Transform.ProjectToGround
  in points = over.points
node floor Filter.Tag
  in points = down.points
  in tag = "Floor"
node place Output.Model
  in points = floor.points
  in model = "Slab.glb"
node look Output.Debug
  in points = slab.points
)");
    const auto result = level.bake();
    check(result.ok, "the scene's graph runs");
    same(result.run.spawns.size(), result.bake.made, "a model at each point");
    check(result.bake.made > 185 && result.bake.made < 215, "200 square metres: " + std::to_string(result.bake.made));
    const PcgPoint& found = result.run.debug.at(0).points->points.at(0);
    check(found.boundsMax == glm::vec3(1, 0, 0.5f) && found.scale.x > 9.99f, "an entity's bounds");
    for (const Entity e : level.generated()) {
        same(world.get<ModelRenderer>(e)->model.id, renderer.model.id, "the model");
        near(worldMatrix(world, e)[3].y, 0.0f, "on the floor", 1e-3f);
    }
    // A node that fails, or being told to stop, leaves nothing half done.
    level.write(
        "Bad.swpcg", "shockwave_pcg 1\nnode a Source.MeshSurface\n  in entity = \"Nobody\"\n"
                     "node b Output.Debug\n  in points = a.points\n");
    const PcgSource source(world, level.assets, level.jobs);
    const auto bad = executePcg(*pcgLibrary().load("Bad.swpcg"), source.context(level.volume));
    check(!bad.ok && bad.problems.at(0).line == 2, "the failing node's line");
    same(bad.problems[0].message, "node 'a': there's no entity called 'Nobody'", "why");
    std::atomic<bool> stop{true};
    PcgExecuteOptions options;
    options.cancel = &stop;
    const auto stopped = executePcg(*pcgLibrary().load("Posts.swpcg"), source.context(level.volume), {}, options);
    check(stopped.cancelled && !stopped.ok && stopped.spawns.empty(), "cancelled");
}

// ---- Splines ----------------------------------------------------------------------------------

void testSplineMath() {
    std::vector<glm::vec3> points;
    std::string error;
    check(parseSplinePoints("0 0 0; 10 2.5 -3e0 ;20 0 0;", points, error) && points.size() == 3, error);
    check(points[1] == glm::vec3(10, 2.5f, -3), "a point");
    same(formatSplinePoints(points), "0 0 0; 10 2.5 -3; 20 0 0", "written back");
    for (const auto& [text, why] : std::map<std::string, std::string>{
             {"", "2 to 256 points, not 0"},
             {"1 2 3", "not 1"},
             {"0 0 0; 1 2", "point 2 isn't three numbers"},
             {"0 0 0, 1 1 1", "expected ; after point 1"},
             {"0 0 0; a b c", "point 2"},
             {"0 0 0; 1 nan 1", "point 2"}}) {
        check(!parseSplinePoints(text, points, error), text + " isn't a spline");
        check(error.find(why) != std::string::npos, "'" + text + "': " + error);
    }

    const SplineCurve straight({{1, 2, 3}, {4, 6, 3}}, false);
    near(straight.length(), 5.0f, "two points are a straight line", 1e-4f);
    check(glm::distance(straight.evaluate(0.5f), {2.5f, 4, 3}) < 1e-4f, "its middle");
    check(glm::distance(straight.tangent(0), {0.6f, 0.8f, 0}) < 1e-3f, "its direction");

    // Uneven, with two points on top of each other and a sharp turn.
    const std::vector<glm::vec3> bend{{0, 0, 0}, {8, 1, 1}, {9, 0, 12}, {9, 0, 12}, {-4, 3, 9}, {-20, 0, 1}};
    for (const bool closed : {false, true}) {
        const SplineCurve curve(bend, closed);
        same(curve.spans(), bend.size() - (closed ? 0 : 1), "spans");
        for (size_t i = 0; i < bend.size(); ++i) {
            check(curve.evaluate(float(i)) == bend[i], "through every point");
            check(glm::distance(curve.evaluate(float(i) + 1e-4f), bend[i]) < 0.02f, "without a jump");
        }
        float brute = 0.0f;
        constexpr int kSteps = 10000;
        std::vector<glm::vec3> samples;
        for (int i = 0; i <= kSteps; ++i) samples.push_back(curve.evaluate(float(curve.spans()) * float(i) / kSteps));
        for (int i = 1; i <= kSteps; ++i) brute += glm::distance(samples[size_t(i)], samples[size_t(i - 1)]);
        near(curve.length() / brute, 1.0f, "length", 1e-3f);
        Pcg32 random(5);
        for (int n = 0; n < 40; ++n) {
            const glm::vec3 p(random.range(-30.0f, 20.0f), random.range(-5.0f, 5.0f), random.range(-10.0f, 20.0f));
            for (const bool flat : {false, true}) {
                const glm::vec3 use(1, flat ? 0 : 1, 1);
                float best = 1e9f, t = 0, distance = 0;
                for (const glm::vec3& s : samples) best = std::min(best, glm::length((s - p) * use));
                const glm::vec3 found = curve.closestPoint(p, t, distance, flat);
                check(distance <= best + 1e-3f && distance >= best - 0.01f, "the nearest point");
                check(found == curve.evaluate(t), "and its place");
            }
        }
        // Even steps, to 1 percent of the spacing.
        const auto along = curve.sampleByDistance(0.5f);
        for (size_t i = 1; i < along.size(); ++i) {
            float walked = 0.0f;
            glm::vec3 from = along[i - 1].position;
            for (int k = 1; k <= 64; ++k) {
                const glm::vec3 to = curve.evaluate(glm::mix(along[i - 1].t, along[i].t, float(k) / 64));
                walked += glm::distance(from, to);
                from = to;
            }
            near(walked, 0.5f, "a step along it", 0.005f);
        }
        const auto fitted = curve.sampleByDistance(0.7f, true);
        const glm::vec3 last = curve.evaluate(curve.atDistance(curve.length()));
        check(
            closed ? glm::distance(last, bend[0]) < 1e-3f : glm::distance(fitted.back().position, last) < 1e-3f, "fit");
        if (closed) check(glm::distance(fitted.back().position, bend[0]) > 0.6f, "not twice at the start");
    }
}

void testSplines() {
    testSplineMath();
    Level level;
    World& world = level.world;
    const auto spline = [&](const char* name, const char* points, bool closed, float width) {
        const Entity e = world.create();
        world.add<Name>(e, {name});
        world.add<Transform>(e, {glm::vec3(2, 0, 0)});
        world.add<Spline>(e, {points, closed, width});
        return e;
    };
    const Entity road = spline("Road", "-20 0 -6; -4 0 3; 5 0 -2; 20 0 4", false, 3.0f);
    const Entity yard = spline("Yard", "-5 1 -5; -5 1 5; 5 1 5; 5 1 -5", true, 0.0f);
    const auto points = [&](const std::string& graph) {
        level.write("Posts.swpcg", "shockwave_pcg 1\n" + graph + "node look Output.Debug\n  in points = last.points\n");
        const auto result = level.bake();
        check(result.ok, "the graph runs");
        return *result.run.debug.at(0).points;
    };
    const SplineCurve curve = *splineCurve(world, road);
    check(curve.points()[0] == glm::vec3(-18, 0, -6), "in the world, where its entity puts it");

    // A fence: posts along the road, 2 m to its right.
    const PcgPointSet posts =
        points("node road Source.Spline\n  in entity = \"Road\"\n"
               "node last Sample.AlongSpline\n  in spline = road.spline\n  in spacing = 1.5\n  in offset = 2\n");
    same(posts.size(), size_t(curve.length() / 1.5f) + 1, "a post every 1.5 m");
    for (const PcgPoint& post : posts.points) {
        float t = 0, distance = 0;
        const glm::vec3 on = curve.closestPoint(post.position, t, distance, true);
        near(distance, 2.0f, "beside it", 0.02f);
        const glm::vec3 forward = post.rotation * glm::vec3(0, 0, -1), right = post.rotation * glm::vec3(1, 0, 0);
        check(glm::dot(forward, curve.tangent(t)) > 0.99f, "facing along");
        check(glm::dot(right, post.position - on) > 1.9f, "on the right");
        near(post.up().y, 1.0f, "upright", 1e-4f);
    }

    // Inside a closed one, and nowhere else.
    const PcgPointSet inside = points("node yard Source.Spline\n  in entity = \"Yard\"\n"
                                      "node last Sample.InsideSpline\n  in spline = yard.spline\n  in spacing = 0.8\n");
    check(inside.size() > 100, "fills the yard: " + std::to_string(inside.size()));
    const SplineOutline outline(*splineCurve(world, yard));
    for (const PcgPoint& p : inside.points)
        check(outline.contains({p.position.x, p.position.z}) && p.position.y == 1.0f, "inside the yard");
    check(outline.contains({2, 0}) && !outline.contains({-20, 0}) && !outline.contains({2, 30}), "its outline");

    // A road through a forest: no tree on it, and all the others still there.
    const std::string forest =
        "node area Source.Volume\nnode trees Sample.Poisson\n  in points = area.points\n  in spacing = 1\n"
        "node road Source.Spline\n  in entity = \"Road\"\n";
    const std::string near_ = "node last Filter.NearSpline\n  in points = trees.points\n  in spline = road.spline\n";
    const PcgPointSet clear = points(forest + near_ + "  in min = 1.5\n");
    const PcgPointSet covered = points(forest + near_);
    const PcgPointSet all = points(forest + "node last Filter.Density\n  in points = trees.points\n  in keep = 1\n");
    for (const PcgPoint& tree : clear.points) {
        float t = 0, distance = 0;
        curve.closestPoint(tree.position, t, distance, true);
        check(distance >= 1.5f, "no tree on the road");
    }
    check(covered.size() > 20, "some would have been");
    same(clear.size() + covered.size(), all.size(), "the rest stay");
    const PcgPointSet shore = points(
        forest + "node yard Source.Spline\n  in entity = \"Yard\"\n"
                 "node last Attribute.SplineDistance\n  in points = trees.points\n  in spline = yard.spline\n"
                 "  in name = \"shore\"\n");
    for (size_t i = 0; i < shore.size(); ++i) {
        const glm::vec3& p = shore.points[i].position;
        check((shore.attribute("shore")[i] < 0) == outline.contains({p.x, p.z}), "less than 0 inside");
    }

    // Reshaping a spline the graph names makes the volume out of date; another one doesn't.
    level.write(
        "Posts.swpcg", "shockwave_pcg 1\n" + forest + near_ + "node look Output.Debug\n  in points = last.points\n");
    std::string error;
    const std::string hash = pcgVolumeHash(world, level.assets, level.volume, error);
    world.get<Spline>(yard)->points = "0 0 0; 1 0 0; 1 0 1";
    same(pcgVolumeHash(world, level.assets, level.volume, error), hash, "the yard isn't in it");
    world.get<Spline>(road)->points = "-20 0 -6; 20 0 4";
    check(pcgVolumeHash(world, level.assets, level.volume, error) != hash, "the road is");

    // What can go wrong says so.
    const auto fails = [&](const std::string& entity, const std::string& type, const std::string& why) {
        level.write(
            "Posts.swpcg", "shockwave_pcg 1\nnode road Source.Spline\n  in entity = \"" + entity + "\"\nnode all " +
                               type +
                               "\n  in spline = road.spline\nnode look Output.Debug\n  in points = all.points\n");
        const PcgSource source(world, level.assets, level.jobs);
        const auto result = generatePcgVolume(world, level.assets, source, level.volume);
        check(!result.ok && result.problems.at(0).find(why) != std::string::npos, "says " + why);
    };
    fails("Nowhere", "Sample.AlongSpline", "there's no entity called 'Nowhere'");
    fails("Floor", "Sample.AlongSpline", "'Floor': it has no Spline");
    fails("Road", "Sample.InsideSpline", "isn't closed");
}

// ---- Graphs in graphs -------------------------------------------------------------------------

void testSubgraphs() {
    Level level;
    // Ground in, clumps out: with a setting, an Int going into a Float pin, and an output of its own.
    const std::string clump =
        "shockwave_pcg 1\n# Clumps on the ground.\n\n"
        "param apart Float 2 range 0.5 10   # metres\nparam lift Vec3 0 1 0\n\n"
        "input ground Points\noutput clumps Points = up.points   # what's left\noutput rest Points = deal.b\n\n"
        "node fill Sample.Poisson\n  in points = ground.points\n  in spacing = apart\n\n"
        "node deal Set.Split\n  in points = fill.points\n\n"
        "node up Transform.Offset\n  in points = deal.a\n  in offset = lift\n";
    const auto fixed = [&] {   // an input is used by its name, as a param is
        std::string text = clump;
        text.replace(text.find("ground.points"), 13, "ground");
        return text;
    }();
    level.write("Clump.swpcg", fixed);
    PcgDocument document;
    std::string error;
    check(parsePcgText(fixed, "Clump.swpcg", document, error), error);
    check(document.params[0].hasRange && document.params[0].range == glm::vec2(0.5f, 10), "a param's range");
    same(document.params[0].value, "2", "and its value");
    same(document.outputs[0].comment, "what's left", "an output's comment");
    std::ostringstream written;
    writePcg(written, document);
    same(written.str(), fixed, "inputs, outputs and ranges are written as they were");

    // Used twice, in one graph: its nodes run under its name, and each use has its own points.
    const std::string twice =
        "shockwave_pcg 1\nparam gap Int 3\nnode area Source.Volume\n"
        "node one Graph \"Clump.swpcg\"\n  in ground = area.points\n  in apart = gap\n"
        "node two Graph \"Clump.swpcg\"\n  in ground = area.points\n  in apart = gap\n  in lift = 0 5 0\n"
        "node both Set.Merge\n  in a = one.clumps\n  in b = two.clumps\n"
        "node look Output.Debug\n  in points = both.points\n";
    level.write("Posts.swpcg", twice);
    const auto first = level.bake();
    check(first.ok, "a graph of graphs runs");
    const auto again = level.bake();
    const PcgPointSet& made = *first.run.debug.at(0).points;
    const PcgPointSet& remade = *again.run.debug.at(0).points;
    check(
        std::equal(
            made.points.begin(), made.points.end(), remade.points.begin(), remade.points.end(),
            [](const PcgPoint& a, const PcgPoint& b) { return a.position == b.position && a.seed == b.seed; }),
        "the same points every run");
    std::vector<glm::vec2> one, two;
    for (const PcgPoint& p : made.points) {
        check(p.position.y == 2.0f || p.position.y == 6.0f, "each with its own settings");
        (p.position.y == 2.0f ? one : two).push_back({p.position.x, p.position.z});
    }
    check(one.size() > 8 && two.size() > 8, "both made some");
    size_t shared = 0;
    for (const glm::vec2& a : one) shared += std::count(two.begin(), two.end(), a);
    same(shared, size_t(0), "two uses of one graph differ");
    std::string names;
    for (const auto& run : first.run.nodes) names += run.name + " ";
    same(names, "area one/fill one/deal one/up two/fill two/deal two/up both look ", "its nodes by path");

    const auto program = pcgLibrary().load("Posts.swpcg");
    same(program->graphs.size(), size_t(1), "it knows what it uses");
    same(program->groups.at(1).name + " " + program->groups[1].outputs.at(1).first, "two two/deal", "and its outputs");

    // Editing the graph inside makes a volume out of date, and compiles the outer one again.
    const std::string hash = pcgVolumeHash(level.world, level.assets, level.volume, error);
    std::string changed = fixed;
    changed.replace(changed.find("0 1 0"), 5, "0 2 0");
    std::ofstream(level.content / "Clump.swpcg", std::ios::binary) << changed;
    fs::last_write_time(level.content / "Clump.swpcg", fs::file_time_type::clock::now() + std::chrono::seconds(5));
    const auto recompiled = pcgLibrary().poll(1.0);
    check(std::count(recompiled.begin(), recompiled.end(), "Posts.swpcg") == 1, "compiled again");
    check(pcgVolumeHash(level.world, level.assets, level.volume, error) != hash, "out of date");

    // Problems name the file they're in, on the line of the node that is that file.
    const auto problems = [&](const std::string& posts) {
        level.write("Posts.swpcg", posts);
        std::vector<std::string> out;
        const auto compiled = pcgLibrary().load("Posts.swpcg", &out);
        check(!compiled, "it doesn't compile");
        std::string all;
        for (const std::string& each : out) all += each + "\n";
        return all;
    };
    const auto expect = [&](const std::string& posts, const std::string& expected) {
        const std::string got = problems(posts);
        check(got.find(expected) != std::string::npos, "expected '" + expected + "' in:\n" + got);
    };
    const std::string use = "shockwave_pcg 1\nnode a Source.Volume\nnode c Graph \"Clump.swpcg\"\n";
    const std::string look = "node look Output.Debug\n  in points = c.clumps\n";
    expect(use + look, "Posts.swpcg:3: node 'c' needs its input 'ground'");
    expect(
        use + "  in ground = a.points\n  in apart = \"x\"\n" + look,
        ":5: node 'c', pin 'apart': '\"x\"' isn't a number");
    expect(use + "  in ground = 3\n" + look, "Points can only come from another node");
    expect(
        use + "  in ground = a.points\n  in gap = 3\n" + look,
        "Clump.swpcg has no input 'gap' (it has ground, apart, lift)");
    expect(
        use + "  in ground = a.points\nnode look Output.Debug\n  in points = c.points\n", "'c' has no output 'points'");
    expect("shockwave_pcg 1\nnode c Graph \"Gone.swpcg\"\n", "node 'c': 'Gone.swpcg' isn't in Content");
    expect("shockwave_pcg 1\nnode c Graph \"../Clump.swpcg\"\n", "isn't a path inside Content");
    expect("shockwave_pcg 1\nnode c Graph \"Post.swprefab\"\n", "isn't a procedural graph");
    expect("shockwave_pcg 1\nnode c Graph \"Posts.swpcg\"\n", "Posts.swpcg can't be a node in itself");
    level.write("Bad.swpcg", "shockwave_pcg 1\noutput out Points\nnode a Sample.Grid\n");
    expect(
        "shockwave_pcg 1\nnode b Graph \"Bad.swpcg\"\n",
        "Posts.swpcg:2: Bad.swpcg:3: node 'b/a' needs its input 'points'");
    expect("shockwave_pcg 1\nnode b Graph \"Bad.swpcg\"\n", "Bad.swpcg:2: output 'out': it comes from nothing yet");
    level.write("A.swpcg", "shockwave_pcg 1\nnode b Graph \"B.swpcg\"\n");
    level.write("B.swpcg", "shockwave_pcg 1\nnode a Graph \"A.swpcg\"\n");
    expect("shockwave_pcg 1\nnode a Graph \"A.swpcg\"\n", "B.swpcg uses A.swpcg, which leads back to it");
    for (int i = 0; i < 9; ++i)
        level.write(
            "Deep" + std::to_string(i) + ".swpcg",
            i == 8 ? std::string("shockwave_pcg 1\nnode a Source.Volume\n")
                   : "shockwave_pcg 1\nnode d Graph \"Deep" + std::to_string(i + 1) + ".swpcg\"\n");
    expect("shockwave_pcg 1\nnode d Graph \"Deep0.swpcg\"\n", "graphs are nested more than 8 deep");
    // Through a graph and back is still a loop.
    expect(
        "shockwave_pcg 1\nnode c Graph \"Clump.swpcg\"\n  in ground = c.clumps\nnode look Output.Debug\n"
        "  in points = c.clumps\n",
        "these nodes feed each other in a loop: c/fill, c/deal, c/up");

    // On its own it compiles, for --check, and says why it doesn't run.
    level.write("Posts.swpcg", fixed);
    const PcgSource source(level.world, level.assets, level.jobs);
    const auto alone = generatePcgVolume(level.world, level.assets, source, level.volume);
    check(
        !alone.ok &&
            alone.problems.at(0).find("it has an input, 'ground', so it only runs as a node") != std::string::npos,
        "a graph with inputs doesn't run alone");
    PcgDocument::Node node;
    node.type = kPcgGraphNode;
    node.graph = "Clump.swpcg";
    const auto desc = pcgNodeDesc(node, level.content, error);
    check(desc && desc->inputs.size() == 3 && desc->inputs[0].required && desc->outputs.size() == 2, "as a node");
    same(desc->description, "Clumps on the ground.", "described by its own first lines");
}

// ---- Terrain and foliage (PG4) ----

constexpr const char* kMeadow = R"(shockwave_pcg 1
param grass Asset "meadow.swfoliage"
node grid Source.Terrain
  in spacing = 0.5
node painted Attribute.TerrainLayer
  in points = grid.points
  in layer = 1
  in name = "grass"
node there Filter.Attribute
  in points = painted.points
  in name = "grass"
  in above = 0.5
node vary Transform.Randomise
  in points = there.points
  in yaw = 0 360
  in scale = 0.8 1.2
node place Output.Foliage
  in points = vary.points
  in foliage = grass
  in type = "grass"
)";

// Hills, 64 m a side, with layer 1 painted from 20 to 40 m each way.
std::shared_ptr<TerrainData> hills() {
    auto data = std::make_shared<TerrainData>(flatTerrain(65, 1.0f, 0.0f, 50.0f, 10.0f));
    for (uint32_t z = 0; z < 65; ++z)
        for (uint32_t x = 0; x < 65; ++x)
            data->heights[z * 65 + x] =
                data->value(10.0f + 4.0f * std::sin(float(x) * 0.2f) + 3.0f * std::cos(float(z) * 0.15f));
    std::string error;
    check(addTerrainLayer(*data, "", 4.0f, error) >= 0, error);
    for (uint32_t z = 20; z <= 40; ++z)
        for (uint32_t x = 20; x <= 40; ++x) {
            uint8_t* at = &data->weights[(z * 65 + x) * 4];
            at[0] = 0;
            at[1] = 255;
        }
    return data;
}

void testTerrain() {
    Level level;
    World& world = level.world;
    const glm::vec3 corner(100, 5, -20);
    auto publish = [&](std::shared_ptr<TerrainData> data) {
        auto asset = std::make_shared<TerrainAsset>();
        asset->data = std::move(data);
        level.assets.addTerrain("hills.swterrain", asset);
    };
    publish(hills());
    const Entity ground = world.create();
    world.add<Transform>(ground, {corner});
    world.add<Terrain>(ground, {"hills.swterrain"});
    auto grass = std::make_shared<FoliageData>();
    grass->version = 2;
    grass->instancesFile = "meadow.instances";
    grass->types = {{"rock.glb"}, {"models/grass.glb"}};
    grass->instances.push_back({1, {1, 2, 3}, 0.5f, 1.0f});
    finishFoliageEdit(*grass);
    std::string error;
    check(writeFoliage(level.content / "meadow.swfoliage", level.content, *grass, error), error);
    level.assets.addFoliage("meadow.swfoliage", grass);
    const Entity shown = world.create();
    Transform turned{glm::vec3(3, 1, -2)};
    turned.rotation = glm::angleAxis(0.7f, glm::vec3(0, 1, 0));
    world.add<Transform>(shown, turned);
    world.add<Foliage>(shown, {"meadow.swfoliage"});

    level.write("Posts.swpcg", kMeadow);
    *world.get<Transform>(level.volume) = {corner + glm::vec3(32, 0, 32)};
    world.get<PcgVolume>(level.volume)->halfExtents = {40, 5, 40};   // wider than the terrain
    const auto terrain = level.assets.terrain("hills.swterrain")->data;

    // On the ground, over the terrain alone, and the painted share is 1 inside, 0 outside.
    {
        const auto program = pcgLibrary().load("Posts.swpcg");
        check(program != nullptr, "the graph compiles");
        const PcgSource source(world, level.assets, level.jobs);
        PcgExecuteOptions options;
        options.keepOutputs = true;
        const PcgResult run = executePcg(*program, source.context(level.volume), {}, options);
        check(run.ok, "it runs");
        const PcgPointSet& points = *run.nodes[1].outputs[0].points;
        check(points.size() > 10000, "points all over: " + std::to_string(points.size()));
        const float* share = points.attribute("grass");
        for (size_t i = 0; i < points.size(); ++i) {
            const glm::vec3 p = points.points[i].position - corner;
            check(p.x >= 0 && p.z >= 0 && p.x <= 64 && p.z <= 64, "on the terrain");
            near(p.y, terrainHeight(*terrain, p.x, p.z), "at its height", 0.01f);
            if (p.x >= 20 && p.x <= 40 && p.z >= 20 && p.z <= 40) near(share[i], 1.0f, "painted", 1e-4f);
            if (p.x <= 19 || p.x >= 41 || p.z <= 19 || p.z >= 41) near(share[i], 0.0f, "not painted", 1e-4f);
        }
    }
    level.write("Drop.swpcg", R"(shockwave_pcg 1
node area Source.Volume
node spread Sample.Poisson
  in points = area.points
  in spacing = 3
node down Transform.ProjectToTerrain
  in points = spread.points
  in align = true
node show Output.Debug
  in points = down.points
)");
    {
        const auto program = pcgLibrary().load("Drop.swpcg");
        const PcgSource source(world, level.assets, level.jobs);
        PcgContext context = source.context(level.volume);
        const PcgResult run = executePcg(*program, context);
        check(run.ok && run.debug.at(0).points->size() > 100, "points drop onto terrain");
        for (const PcgPoint& point : run.debug[0].points->points) {
            const glm::vec3 p = point.position - corner;
            near(p.y, terrainHeight(*terrain, p.x, p.z), "at its height", 0.01f);
            near(glm::dot(point.up(), terrainNormal(*terrain, p.x, p.z)), 1.0f, "standing on the slope", 1e-4f);
        }
        context.terrains.clear();
        const PcgResult none = executePcg(*program, context);
        check(!none.ok && none.problems.at(0).message.find("no terrain") != std::string::npos, "no terrain is said");
    }

    // Baked: instances in the foliage's own space, in a file of the volume's.
    const std::string id = world.get<PersistentIdentity>(level.volume)->id;
    auto bake = [&] {
        const auto result = level.bake();
        check(result.ok, "it bakes");
        for (const auto& [asset, data] : result.bake.foliage) {
            level.assets.addFoliage(asset, data);
            check(writeFoliage(level.content / asset, level.content, *data, error), error);
        }
        return result;
    };
    const auto first = bake();
    check(first.bake.made == 0 && first.bake.instances > 1000, "grass, and no entities");
    auto now = level.assets.foliage("meadow.swfoliage");
    same(generatedFoliageCount(*now, id), first.bake.instances, "in the foliage");
    same(now->instances.size(), first.bake.instances + 1, "beside what was painted");
    const glm::mat4 place = worldMatrix(world, shown);
    for (const FoliageInstance& in : now->instances) {
        if (in.source == 0) continue;
        same(int(in.type), 1, "the named type");
        const glm::vec3 p = glm::vec3(place * glm::vec4(in.position, 1.0f)) - corner;
        near(p.y, terrainHeight(*terrain, p.x, p.z), "on the ground in the world", 0.01f);
        check(p.x > 19 && p.x < 41 && p.z > 19 && p.z < 41, "where the grass is painted");
        check(in.scale > 0.79f && in.scale < 1.21f, "the point's size");
    }
    const fs::path file = level.content / generatedFoliageFile(*now, id);
    check(fs::exists(file), "its file");
    check(bake().bake.foliage.empty(), "again: nothing changes");
    auto upToDate = [&] {
        const std::string hash = pcgVolumeHash(world, level.assets, level.volume, error);
        check(error.empty(), error);
        return hash == world.get<PcgVolume>(level.volume)->bakedHash;
    };
    check(upToDate(), "up to date");
    check(pcgOverTerrain(world, level.assets, level.volume), "it's over the terrain");

    // Sculpting or painting under it puts it out of date; undoing that brings it back.
    auto sculpted = hills();
    TerrainBrushStroke stroke;
    stroke.centre = {30, 30};
    stroke.dt = 1.0f;
    check(applyTerrainBrush(*sculpted, stroke).x <= 40, "a stroke");
    publish(sculpted);
    check(!upToDate(), "sculpted: out of date");
    publish(hills());
    check(upToDate(), "undone: up to date");
    auto repainted = hills();
    repainted->weights[(30 * 65 + 30) * 4] = 255;
    repainted->weights[(30 * 65 + 30) * 4 + 1] = 0;
    publish(repainted);
    check(!upToDate(), "painted: out of date");
    publish(hills());
    world.get<Transform>(level.volume)->position.x += 200;
    check(!pcgOverTerrain(world, level.assets, level.volume), "beside the terrain");
    world.get<Transform>(level.volume)->position.x -= 200;

    // Mistakes say what there is.
    std::string text = kMeadow;
    text.replace(text.find("type = \"grass\""), 14, "type = \"moss\"");
    level.write("Posts.swpcg", text);
    pcgLibrary().clear();
    {
        const PcgSource source(world, level.assets, level.jobs);
        const auto wrong = generatePcgVolume(world, level.assets, source, level.volume);
        check(
            !wrong.ok && wrong.problems.at(0).find("has no type 'moss'; it has rock, grass") != std::string::npos,
            wrong.problems.empty() ? "no problem" : wrong.problems[0]);
        same(generatedFoliageCount(*level.assets.foliage("meadow.swfoliage"), id), first.bake.instances, "all kept");
    }

    // A graph that stops making grass takes it away; so does clearing.
    level.write("Posts.swpcg", kMeadow);
    pcgLibrary().clear();
    for (const auto& [asset, data] : clearPcgFoliage(level.assets, id)) {
        level.assets.addFoliage(asset, data);
        check(writeFoliage(level.content / asset, level.content, *data, error), error);
    }
    check(!fs::exists(file), "cleared: the file is gone");
    std::ifstream header(level.content / "meadow.swfoliage");
    const std::string left((std::istreambuf_iterator<char>(header)), {});
    check(left.find("generated") == std::string::npos, "and its line");
    same(level.assets.foliage("meadow.swfoliage")->instances.size(), size_t(1), "what was painted stays");
}

void testFlatten() {
    Level level;
    World& world = level.world;
    const glm::vec3 corner(-32, 0, -32);
    auto asset = std::make_shared<TerrainAsset>();
    asset->data = hills();
    level.assets.addTerrain("hills.swterrain", asset);
    const Entity ground = world.create();
    world.add<Transform>(ground, {corner});
    world.add<Terrain>(ground, {"hills.swterrain"});
    const Entity road = world.create();
    world.add<Name>(road, {"Road"});
    world.add<Transform>(road);
    world.add<Spline>(road, {"-28 12 0; 0 14 6; 28 12 0", false, 6.0f});
    level.write("Posts.swpcg", R"(shockwave_pcg 1
node road Source.Spline
  in entity = "Road"
node level Terrain.FlattenAlong
  in spline = road.spline
  in falloff = 5
)");
    const auto program = pcgLibrary().load("Posts.swpcg");
    check(program && pcgFlattens(*program), "it says it levels ground");
    const auto result = level.bake();
    check(result.ok && result.run.flatten.size() == 1, "generating only notes it");
    check(level.assets.terrain("hills.swterrain")->data->heights == hills()->heights, "and leaves the terrain alone");

    const TerrainData before = *asset->data;
    TerrainData after = before;
    glm::ivec4 rect;
    check(applyPcgFlatten(after, corner, result.run.flatten[0], rect), "applying changes it");
    const SplineCurve& curve = result.run.flatten[0].spline->curve;
    for (uint32_t z = 0; z < 65; ++z)
        for (uint32_t x = 0; x < 65; ++x) {
            const glm::vec3 at = corner + glm::vec3(x, 0, z);
            float t = 0, distance = 0;
            const glm::vec3 nearest = curve.closestPoint(at, t, distance, true);
            const float height = after.at(x, z), old = before.at(x, z);
            if (distance <= 3.0f) near(height, nearest.y, "level with the road", 0.01f);
            if (distance >= 8.0f) near(height, old, "untouched beyond the falloff", 1e-6f);
            check(
                height >= std::min(old, nearest.y) - 0.01f && height <= std::max(old, nearest.y) + 0.01f, "in between");
            if (height != old)
                check(int(x) >= rect.x && int(x) <= rect.z && int(z) >= rect.y && int(z) <= rect.w, "inside the rect");
        }
    // One terrain undo step puts it back.
    const TerrainEdit edit = makeTerrainEdit("hills.swterrain", before, after, rect);
    applyTerrainEdit(after, edit, false);
    check(after.heights == before.heights, "undo");
}

// ---- Large volumes in cells ---------------------------------------------------------------------

// Everything that looks across an edge, on ground with things on it.
const char* kLarge = R"(shockwave_pcg 1
node area Source.Volume
node trees Sample.Poisson
  in points = area.points
  in spacing = 4
node down Transform.ProjectToGround
  in points = trees.points
node onfloor Filter.Tag
  in points = down.points
  in tag = "Floor"
node sized Transform.SetBounds
  in points = onfloor.points
  in min = -2.2 0 -2.2
  in max = 2.2 2 2.2
node turned Transform.Randomise
  in points = sized.points
  in yaw = 0 360
node kept Filter.SelfPrune
  in points = turned.points
node plants Sample.Grid
  in points = area.points
  in spacing = 3
node loose Transform.Randomise
  in points = plants.points
  in offset = -1 0 -1 1 0 1
node clear Filter.DistanceTo
  in points = loose.points
  in others = kept.points
  in min = 2.5
  in flat = true
node huts Source.Entities
  in tag = "Hut"
node away Filter.DistanceTo
  in points = clear.points
  in others = huts.points
  in min = 6
  in flat = true
node place Output.Model
  in points = kept.points
  in model = "tree.glb"
node plant Output.Model
  in points = away.points
  in model = "plant.glb"
)";

std::map<std::string, std::vector<glm::vec3>> placesOf(const PcgResult& run) {
    std::map<std::string, std::vector<glm::vec3>> places;
    for (const PcgSpawn& spawn : run.spawns) places[spawn.model].push_back(glm::vec3(spawn.transform[3]));
    return places;
}
// The least distance across the ground from a point of a to one of b, itself left out.
float closest(const std::vector<glm::vec3>& a, const std::vector<glm::vec3>& b) {
    std::vector<glm::vec3> sorted = b;
    std::ranges::sort(sorted, {}, &glm::vec3::x);
    float best = 1e9f;
    for (const glm::vec3& p : a)
        for (auto it = std::ranges::lower_bound(sorted, p.x - best, {}, &glm::vec3::x);
             it != sorted.end() && it->x < p.x + best; ++it)
            if (const float d = glm::length(glm::vec2(p.x - it->x, p.z - it->z)); d > 0.0f) best = std::min(best, d);
    return best;
}
void sameRun(const PcgResult& a, const PcgResult& b, const std::string& what) {
    check(a.ok && b.ok, what + ": both run");
    same(a.spawns.size(), b.spawns.size(), what + ": spawns");
    for (size_t i = 0; i < a.spawns.size(); ++i)
        check(
            a.spawns[i].transform == b.spawns[i].transform && a.spawns[i].seed == b.spawns[i].seed &&
                a.spawns[i].model == b.spawns[i].model,
            what + ": spawn " + std::to_string(i));
}

void testCells() {
    Level level;
    World& world = level.world;
    for (const char* model : {"tree.glb", "plant.glb"}) level.write(model, "");
    level.write("Posts.swpcg", kLarge);
    world.get<Transform>(level.floor)->scale = {600, 1, 600};
    PcgVolume& volume = *world.get<PcgVolume>(level.volume);
    volume.halfExtents = {256, 4, 256};
    *world.get<Transform>(level.volume) = {glm::vec3(3, 1, -7)};
    world.get<Transform>(level.volume)->rotation = glm::angleAxis(0.4f, glm::vec3(0, 1, 0));
    auto add = [&](const std::string& name, const glm::vec3& at) {
        const Entity e = world.create();
        world.add<Name>(e, {name});
        Transform t{at};
        t.scale = glm::vec3(3);
        world.add<Transform>(e, t);
        world.add<Collider>(e);
        return e;
    };
    // From the volume's middle, turned as it is.
    auto at = [&](float x, float z) { return glm::vec3(worldMatrix(world, level.volume) * glm::vec4(x, 0, z, 1)); };
    const Entity rock = add("Rock", at(32, 32));   // the middle of a cell
    add("Hut 1", at(-64, 10));
    add("Hut 2", at(100, 64));
    const auto program = pcgLibrary().load("Posts.swpcg");
    check(program != nullptr, "the large graph compiles");

    PcgCellCache cache;
    auto run = [&](float cellSize, JobSystem* jobs, bool keep) {
        const PcgSource source(world, level.assets, level.jobs);
        PcgContext context = source.context(level.volume);
        context.cellSize = cellSize;
        context.jobs = jobs;
        PcgExecuteOptions options;
        if (keep) {
            options.cells = &cache.volume("v");
            options.cellsHash = pcgCellsHash(world, level.assets, level.volume);
            check(!options.cellsHash.empty(), "its cells can be kept");
        }
        PcgResult result = executePcg(*program, context, {}, options);
        for (const PcgProblem& problem : result.problems) check(false, problem.message);
        return result;
    };

    // The same as in one piece, near enough, with nothing too close across an edge.
    const PcgResult whole = run(512, nullptr, false), cells = run(64, &level.jobs, false);
    same(whole.cells, 1u, "512 m in one piece");
    same(cells.cells, 64u, "512 m in cells of 64");
    const auto one = placesOf(whole), many = placesOf(cells);
    for (const auto& [model, places] : one) {
        const double ratio = double(many.at(model).size()) / double(places.size());
        check(places.size() > 3000, model + ": there are plenty: " + std::to_string(places.size()));
        check(std::abs(ratio - 1.0) < 0.02, model + ": within 2 percent: " + std::to_string(ratio));
    }
    for (const auto* places : {&one, &many}) {
        check(closest(places->at("tree.glb"), places->at("tree.glb")) >= 4.0f - 1e-3f, "trees keep their spacing");
        check(closest(places->at("tree.glb"), places->at("plant.glb")) >= 2.5f - 1e-3f, "plants keep clear of trees");
    }
    {
        // Pruning works across edges: turned boxes 4.4 m wide never overlap.
        PcgPointSet set;
        for (const PcgSpawn& spawn : cells.spawns)
            if (spawn.model == "tree.glb") {
                PcgPoint p;
                p.position = glm::vec3(spawn.transform[3]);
                p.rotation = glm::quat_cast(glm::mat3(spawn.transform));
                p.boundsMin = {-2.2f, 0, -2.2f};
                p.boundsMax = {2.2f, 2, 2.2f};
                p.seed = spawn.seed;
                set.points.push_back(p);
            }
        same(NodeRun().points("Filter.SelfPrune", {set}).size(), set.size(), "no two trees overlap");
    }

    // Any number of threads, the same bytes.
    JobSystem four(4);
    sameRun(run(64, nullptr, false), cells, "without a job system");
    sameRun(run(64, &four, false), cells, "on four threads");

    // Only what changed runs again, and the result is what running everything gives.
    auto again = [&](const std::string& what, size_t least, size_t most) {
        const PcgResult kept = run(64, &four, true);
        sameRun(kept, run(64, &four, false), what);
        check(
            kept.cellsRun >= least && kept.cellsRun <= most,
            what + ": ran " + std::to_string(kept.cellsRun) + " cells");
    };
    again("the first time", 64, 64);
    again("nothing changed", 0, 0);
    world.get<Transform>(rock)->position = at(36, 30);
    again("a rock moved within its cell", 1, 1);
    world.get<Transform>(rock)->position = at(-96, 32);
    again("a rock moved to another cell", 2, 2);
    world.get<Name>(rock)->value = "Floor rock";
    again("a rock renamed, so trees may stand on it", 1, 1);
    Pcg32 random(9);
    for (int i = 0; i < 12; ++i) {
        // Often right at an edge, where it can matter to the cells across it.
        const float x = std::floor(random.range(-3, 3)) * 64 + (i % 2 ? 0.0f : random.range(-3, 3));
        world.get<Transform>(rock)->position = at(x, random.range(-250, 250));
        again("a rock moved anywhere, " + std::to_string(i), 1, 30);
    }
    add("Hut 3", at(-160, -160));
    again("a hut built", 1, 9);
    volume.seed = 4;
    again("another seed", 64, 64);

    // From a file, or not at all when that's damaged.
    std::string error;
    const fs::path file = PcgCellCache::fileFor(level.content / "large.swscene");
    same(file.filename().string(), std::string("large.pcgcache"), "beside the scene");
    check(cache.save(file, error), error);
    PcgCellCache loaded;
    check(loaded.load(file), "it loads");
    cache = loaded;
    again("from the file", 0, 0);
    std::string bytes;
    {
        std::ifstream in(file, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), {});
    }
    bytes[bytes.size() / 2] ^= 1;
    std::ofstream(file, std::ios::binary) << bytes;
    check(!cache.load(file) && cache.size() == 0, "a damaged file isn't used");
    again("without the file", 64, 64);

    // Making points: the same ones as in one piece, each in one cell.
    level.write("Same.swpcg", R"(shockwave_pcg 1
node area Source.Volume
node grid Sample.Grid
  in points = area.points
  in spacing = 5
node random Sample.Random
  in points = area.points
  in count = 5000
node huts Source.Entities
  in tag = "Hut"
node round Sample.Random
  in points = huts.points
  in count = 50
node a Set.Merge
  in a = grid.points
  in b = random.points
node b Set.Merge
  in a = a.points
  in b = round.points
node c Set.Merge
  in a = b.points
  in b = huts.points
node place Output.Model
  in points = c.points
  in model = "tree.glb"
)");
    auto sorted = [&](const char* graph, float cellSize, size_t expected) {
        const PcgSource source(world, level.assets, level.jobs);
        PcgContext context = source.context(level.volume);
        context.cellSize = cellSize;
        const PcgResult result = executePcg(*pcgLibrary().load(graph), context);
        check(result.ok, "it runs");
        same(result.cells, expected, "cells");
        std::vector<std::pair<uint32_t, float>> all;
        for (const PcgSpawn& spawn : result.spawns) all.emplace_back(spawn.seed, spawn.transform[3].x);
        std::ranges::sort(all);
        return all;
    };
    check(sorted("Same.swpcg", 64, 64) == sorted("Same.swpcg", 512, 1), "the same points, each once");

    // A node that needs every point at once: in one piece, and it says why.
    level.write("Count.swpcg", R"(shockwave_pcg 1
node area Source.Volume
node grid Sample.Grid
  in points = area.points
  in spacing = 50
node count Set.Count
  in points = grid.points
node random Sample.Random
  in points = area.points
  in count = count.count
node place Output.Model
  in points = random.points
  in model = "tree.glb"
)");
    {
        const PcgSource source(world, level.assets, level.jobs);
        const PcgResult result = executePcg(*pcgLibrary().load("Count.swpcg"), source.context(level.volume));
        check(result.ok && result.cells == 1 && result.together == "count", "Set.Count needs one piece");
        same(result.spawns.size(), 100u, "as many as it counted");
    }
}

// Sculpting reruns the cells on that ground and no others.
void testCellsOnTerrain() {
    Level level;
    auto data = hills();
    data->spacing = 4.0f;   // 256 m
    auto publish = [&](const TerrainData& from) {
        auto asset = std::make_shared<TerrainAsset>();
        asset->data = std::make_shared<TerrainData>(from);
        level.assets.addTerrain("hills.swterrain", asset);
    };
    publish(*data);
    const Entity ground = level.world.create();
    level.world.add<Transform>(ground, {glm::vec3(-128, 0, -128)});
    level.world.add<Terrain>(ground, {"hills.swterrain"});
    level.write("tree.glb", "");
    level.write("Posts.swpcg", R"(shockwave_pcg 1
node ground Source.Terrain
  in spacing = 4
node place Output.Model
  in points = ground.points
  in model = "tree.glb"
)");
    *level.world.get<Transform>(level.volume) = {};
    level.world.get<PcgVolume>(level.volume)->halfExtents = {128, 5, 128};
    PcgCellCache cache;
    auto run = [&] {
        const PcgSource source(level.world, level.assets, level.jobs);
        PcgExecuteOptions options;
        options.cells = &cache.volume("v");
        options.cellsHash = pcgCellsHash(level.world, level.assets, level.volume);
        const PcgResult result =
            executePcg(*pcgLibrary().load("Posts.swpcg"), source.context(level.volume), {}, options);
        check(result.ok, "it runs");
        return result;
    };
    same(run().cellsRun, 16u, "every cell at first");
    same(run().cellsRun, 0u, "none again");
    data->heights[size_t(8) * data->samples + 8] = 9999;   // 32 m in from the corner: the middle of a cell
    publish(*data);
    const PcgResult sculpted = run();
    same(sculpted.cellsRun, 1u, "the one with the bump");
    cache.clear();
    sameRun(sculpted, run(), "after sculpting");
}

// ---- At play ---------------------------------------------------------------------------------------

using Made = std::map<std::string, glm::mat4>;   // by identity
Made madeIn(const World& world) {
    Made made;
    world.forEachEntity([&](Entity e) {
        if (!world.has<PcgGenerated>(e)) return;
        check(made.emplace(world.get<PersistentIdentity>(e)->id, worldMatrix(world, e)).second, "one of each");
    });
    return made;
}

void testAtPlay() {
    Level level;
    World& world = level.world;
    level.write("Posts.swpcg", kExample);
    world.get<PcgVolume>(level.volume)->mode = PcgVolume::Mode::AtPlay;
    const auto baked = level.bake();
    check(baked.ok && baked.skipped && madeIn(world).empty(), "baking leaves it alone");
    const size_t authored = world.entityCount();
    const fs::path saves = fs::path("PcgSaves");
    fs::remove_all(saves);
    GameInstance instance;
    auto play = [&](std::optional<uint32_t> seed, const std::function<void(PlaySession&)>& during = {}) {
        PlaySession session(world, level.jobs, instance);
        session.setAssets(&level.assets);
        session.setAudioDevice(false);
        session.setSaveFolder(saves, "Scenes/pcg.swscene");
        session.setLevelSeed(seed);
        session.start();
        for (const std::string& problem : session.procedural().problems) check(false, problem);
        const Made made = madeIn(world);
        same(session.procedural().made, made.size(), "it says how many");
        if (during) during(session);
        session.stop();
        same(world.entityCount(), authored, "none are left after Stop");
        return made;
    };
    const Made first = play(5), own = play(std::nullopt);
    check(first.size() > 10, "it fills the volume: " + std::to_string(first.size()));
    check(play(5) == first, "the same seed makes the same");
    check(play(6) != first, "another seed doesn't");
    check(own != first && play(std::nullopt) == own, "without one, the volume's own seed");

    // They aren't in saves, and a save loaded into the level has each of them once.
    check(
        play(
            5,
            [&](PlaySession& session) {
                check(session.saves()->save("slot"), "it saves");
                session.saves()->wait();
                for (const auto& entry : fs::recursive_directory_iterator(saves)) {
                    if (!entry.is_regular_file()) continue;
                    std::ifstream in(entry.path(), std::ios::binary);
                    const std::string text{std::istreambuf_iterator<char>(in), {}};
                    check(text.find("PcgGenerated") == std::string::npos, "the save doesn't have them");
                    check(text.find("\"Lamp") == std::string::npos, "nor their parts");
                    check(text.find("PcgVolume") != std::string::npos, "it has the volume");
                }
                check(session.saves()->load("slot"), "it loads");
                for (int i = 0; i < 10; ++i) session.update(1.0 / 60.0);
                check(madeIn(world) == first, "the same ones, once each");
                size_t bodies = 0;
                for (const auto& [id, matrix] : first) {
                    const auto hit =
                        session.physics()->raycast(glm::vec3(matrix[3]) + glm::vec3(0, 9, 0), {0, -1, 0}, 9.0f);
                    bodies += hit && world.has<PcgGenerated>(hit->entity) ? 1 : 0;
                }
                same(bodies, first.size(), "with their colliders");
            }) == first,
        "and that start made the same");

    // What can't be made at play is refused, and said.
    auto refused = [&](const std::string& why) {
        const auto problems = pcgAtPlayProblems(world, level.volume);
        check(problems.size() == 1 && problems[0].find(why) != std::string::npos, "refused: " + why);
        World copy = world;
        const PcgPlayReport report = generatePcgAtPlay(copy, level.assets, level.jobs, 5);
        check(report.made == 0 && report.problems.size() == 1 && madeIn(copy).empty(), "nothing made: " + why);
    };
    level.write("Post.swprefab", "shockwave_prefab 1\n\nentity \"Post\"\n  Transform\n  NetworkObject\nend\n");
    prefabs().setup(level.content, &level.assets);
    refused("has a NetworkObject");
    world.get<PcgVolume>(level.volume)->mode = PcgVolume::Mode::Baked;
    check(pcgAtPlayProblems(world, level.volume).empty(), "a baked one can have it");
}

}   // namespace

int main() {
    try {
        registerProceduralComponents();
        net::registerNetworkComponents();
        testFile();
        testCompiler();
        testRandom();
        testSampling();
        testFilters();
        testSetsAndAttributes();
        testTransforms();
        testBake();
        testScene();
        testSplines();
        testSubgraphs();
        testTerrain();
        testFlatten();
        testCells();
        testCellsOnTerrain();
        testAtPlay();
        std::cout << "pcg: ok\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
