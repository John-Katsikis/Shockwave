#pragma once

// The nodes procedural graphs are made of, registered by id ("Sample.Poisson"). The core
// ones are in PcgNodesCore.cpp.

#include <Assets/AssetGraph.h>
#include <Procedural/PcgGraph.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct PcgContext;
struct PcgResult;
struct PcgNodeDesc;

struct PcgPinDesc {
    std::string name;
    PcgType type = PcgType::Points;
    std::string defaultValue{};   // literal text; empty: none (the node asks has())
    bool required = false;   // must be connected or given a value
    bool range = false;   // Float and Vec3: a low and a high (0 360)
    AssetKind asset = AssetKind::Other;   // Asset: what the file must be
    std::vector<std::string> options{};   // String: the only values it takes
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

}   // namespace shockwave
