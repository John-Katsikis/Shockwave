#pragma once

// The nodes procedural graphs are made of, registered by id ("Sample.Poisson"). The core
// ones are in PcgNodesCore.cpp.

#include <Assets/AssetGraph.h>
#include <Procedural/PcgGraph.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct PcgCell;
struct PcgContext;
struct PcgResult;
struct PcgNodeDesc;

// What a node reads of the scene's terrain, so that sculpting or painting it puts the volumes
// that depend on it out of date.
enum class PcgTerrainUse : uint8_t { None, Heights, Layers };

// How a node takes part when a large volume runs in cells (PcgCells.h).
enum class PcgCells : uint8_t {
    Together,   // looks at all its points at once: a graph that gives it a cell's share runs in one piece
    Each,   // each point by itself (and its other pins)
    Make,   // makes points: once, and then each cell gets those that lie in it
    MakePart,   // makes points where call.cell says, so cells share the work
    MakeApart,   // that, and keeps clear of call.cell->neighbours
    Apart,   // chooses among its points, clear of call.cell->neighbours
};
// How far across a cell's edge a Points pin that others are measured against sees.
enum class PcgAcross : uint8_t { None, Seam, Reach };

struct PcgPinDesc {
    std::string name;
    PcgType type = PcgType::Points;
    std::string defaultValue{};   // literal text; empty: none (the node asks has())
    bool required = false;   // must be connected or given a value
    bool range = false;   // Float and Vec3: a low and a high (0 360)
    AssetKind asset = AssetKind::Other;   // Asset: what the file must be
    std::vector<std::string> options{};   // String: the only values it takes
    PcgAcross across = PcgAcross::None;
    std::vector<size_t> upTo{};   // Reach: the pins that say how far is of interest; none: as far as it goes
};

// A node running: typed access to its pins, by their order in the description.
struct PcgCall {
    const PcgContext& context;
    const PcgNodeDesc& node;
    uint64_t key = 0;   // PcgProgram::Step::key
    uint32_t nodeSeed = 0;   // the node's own, for randomness that isn't per point
    std::span<const PcgValue* const> inputs;   // null: not given and no default
    std::span<PcgValue> outputs;
    PcgResult& result;   // output nodes add to it
    std::string error{};
    const PcgCell* cell = nullptr;   // for the PcgCells kinds that say so, in a volume with cells
    float reach = std::numeric_limits<float>::infinity();   // how far away PcgAcross::Reach pins have points from

    bool has(size_t pin) const { return inputs[pin] != nullptr; }
    float number(size_t pin) const { return has(pin) ? inputs[pin]->low.x : 0.0f; }
    glm::vec2 range(size_t pin) const {
        return has(pin) ? glm::vec2(inputs[pin]->low.x, inputs[pin]->high.x) : glm::vec2(0.0f);
    }
    glm::vec3 vec3(size_t pin) const { return has(pin) ? inputs[pin]->low : glm::vec3(0.0f); }
    int32_t integer(size_t pin) const { return has(pin) ? inputs[pin]->i : 0; }
    bool boolean(size_t pin) const { return integer(pin) != 0; }
    const std::string& text(size_t pin) const;
    const PcgPointSet& points(size_t pin) const;   // empty when not connected

    const PcgSpline* spline(size_t pin) const { return has(pin) ? inputs[pin]->spline.get() : nullptr; }

    // A new, empty set on this output pin, to fill before run returns.
    PcgPointSet& output(size_t pin = 0);
    void outputInt(size_t pin, int32_t value);
    void outputSpline(size_t pin, PcgSpline value);
    // The seed for a point this node makes at this place.
    uint32_t pointSeed(const glm::vec3& position) const;
    // The number to seed a Pcg32 with for this node's choices about this point.
    uint64_t choice(const PcgPoint& point) const { return uint64_t(point.seed) << 32u | nodeSeed; }
    bool fail(std::string message);   // sets error; returns false
};

// False (with call.error) stops the graph. Reads only its inputs and the context: nodes
// have no state, so several can run at once.
using PcgNodeFn = std::function<bool(PcgCall&)>;

struct PcgNodeDesc {
    std::string id;   // "Sample.Poisson": the type written after `node <name>`
    std::string category;
    std::string description;
    std::vector<PcgPinDesc> inputs, outputs;
    PcgNodeFn run;
    bool output = false;   // places something: what a graph is run for
    PcgTerrainUse terrain = PcgTerrainUse::None;
    PcgCells cells = PcgCells::Together;
    bool core = false;   // built in: what it made last time still holds (PcgCellCache)
};

// Registers a node, replacing one with the same id. The token unregisters it.
uint64_t registerPcgNode(PcgNodeDesc node);
// Removes the node if it's still the one registered with this token.
void unregisterPcgNode(std::string_view id, uint64_t token);
std::shared_ptr<const PcgNodeDesc> findPcgNode(std::string_view id);
std::vector<std::shared_ptr<const PcgNodeDesc>> allPcgNodes();   // sorted by id
uint64_t pcgNodeVersion();   // changes when nodes are registered or removed
// The Markdown reference player --pcg-schema writes (docs/PcgNodes.md).
void writePcgSchema(std::ostream& out);

// Pins for SW_PCG_NODE.
struct PcgPin {
    PcgPinDesc desc;
    bool output = false;
};
inline PcgPin pcgIn(std::string name, PcgType type, std::string defaultValue = {}) {
    PcgPin pin;
    pin.desc.name = std::move(name);
    pin.desc.type = type;
    pin.desc.defaultValue = std::move(defaultValue);
    return pin;
}
inline PcgPin pcgNeeds(std::string name, PcgType type) {   // must be given
    PcgPin pin = pcgIn(std::move(name), type);
    pin.desc.required = true;
    return pin;
}
inline PcgPin pcgOut(std::string name, PcgType type = PcgType::Points) {
    PcgPin pin = pcgIn(std::move(name), type);
    pin.output = true;
    return pin;
}

namespace detail {

inline void addPcgPart(PcgNodeDesc& node, PcgPin pin) {
    (pin.output ? node.outputs : node.inputs).push_back(std::move(pin.desc));
}
inline void addPcgPart(PcgNodeDesc& node, const char* description) { node.description = description; }
inline void addPcgPart(PcgNodeDesc& node, PcgCells cells) { node.cells = cells; }

template <class... Parts>
PcgNodeDesc pcgFunctionNode(const char* category, const char* name, PcgNodeFn run, Parts&&... parts) {
    PcgNodeDesc node;
    node.id = std::string(category) + "." + name;
    node.category = category;
    node.run = std::move(run);
    (addPcgPart(node, std::forward<Parts>(parts)), ...);
    // Without pins of its own it takes points and gives points.
    if (node.inputs.empty() && node.outputs.empty()) {
        addPcgPart(node, pcgNeeds("points", PcgType::Points));
        addPcgPart(node, pcgOut("points"));
    }
    return node;
}

// One per SW_PCG_NODE: registers when the game module loads, unregisters when it unloads.
struct AutoPcgNode {
    std::string id;
    uint64_t token = 0;
    explicit AutoPcgNode(PcgNodeDesc node) : id(node.id), token(registerPcgNode(std::move(node))) {}
    ~AutoPcgNode() { unregisterPcgNode(id, token); }
    AutoPcgNode(const AutoPcgNode&) = delete;
    AutoPcgNode& operator=(const AutoPcgNode&) = delete;
};

}   // namespace detail
}   // namespace shockwave

#define SW_PCG_NODE_CONCAT_INNER(a, b) a##b
#define SW_PCG_NODE_CONCAT(a, b) SW_PCG_NODE_CONCAT_INNER(a, b)

// A C++ function, bool(PcgCall&), as a node in every procedural graph:
//   SW_PCG_NODE("Game", "EveryOther", everyOther, "Keeps every other point.");
// Pins follow it in the order the function counts them, inputs and outputs apart:
//   pcgNeeds("points", PcgType::Points), pcgIn("step", PcgType::Int, "2"), pcgOut("points")
// A function that treats each point by itself says so with PcgCells::Each, and large volumes
// using it can run in cells.
#define SW_PCG_NODE(category, name, ...)                                                                               \
    static const ::shockwave::detail::AutoPcgNode SW_PCG_NODE_CONCAT(swPcgNode_, __COUNTER__){                         \
        ::shockwave::detail::pcgFunctionNode(category, name, __VA_ARGS__)};
