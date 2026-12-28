#pragma once

// How the built-in nodes are written down: pins, pure nodes, actions and events. Shared by
// CircuitNodes.cpp and CircuitGameplayNodes.cpp.

#include <Circuits/CircuitNodes.h>

#include <Assets/Assets.h>

#include <string>
#include <utility>
#include <vector>

namespace shockwave::nodes {

inline PinDesc pin(std::string name, PinType type, std::string defaultValue = {}, bool required = false) {
    PinDesc p;
    p.name = std::move(name);
    p.type = type;
    p.defaultValue = std::move(defaultValue);
    p.required = required;
    return p;
}
inline PinDesc required(std::string name, PinType type) { return pin(std::move(name), type, {}, true); }
inline PinDesc self(std::string name = "target") { return pin(std::move(name), PinType::Entity, "self"); }

inline NodeDesc
pure(std::string id, std::string description, std::vector<PinDesc> inputs, std::vector<PinDesc> outputs, NodeFn run) {
    NodeDesc node;
    node.category = id.substr(0, id.find('.'));
    node.id = std::move(id);
    node.description = std::move(description);
    node.inputs = std::move(inputs);
    node.outputs = std::move(outputs);
    node.run = std::move(run);
    return node;
}

inline NodeDesc action(
    std::string id, std::string description, std::vector<PinDesc> inputs, std::vector<PinDesc> outputs, NodeFn run,
    std::vector<std::string> execOutputs = {"then"}, std::vector<std::string> execInputs = {"exec"}) {
    NodeDesc node = pure(std::move(id), std::move(description), std::move(inputs), std::move(outputs), std::move(run));
    node.execInputs = std::move(execInputs);
    node.execOutputs = std::move(execOutputs);
    return node;
}

inline NodeDesc event(
    std::string id, CircuitEvent kind, std::string description, std::vector<PinDesc> outputs,
    std::vector<PinDesc> constants = {}) {
    for (PinDesc& p : constants) p.constant = p.required = true;
    NodeDesc node =
        pure(std::move(id), std::move(description), std::move(constants), std::move(outputs), [](CircuitCall&) {
            return 0;
        });
    node.event = kind;
    node.execOutputs = {"then"};
    return node;
}

// A Material value made real: a quoted path looked up in the assets, or a handle a node
// passed along. Invalid (no material) when it's neither.
inline MaterialHandle materialOf(const CircuitHost& host, const Value& v) {
    if (!v.text.empty()) return host.assets ? host.assets->findMaterial(v.text) : MaterialHandle{};
    return v.i >= 0 ? MaterialHandle{static_cast<uint32_t>(v.i)} : MaterialHandle{};
}
inline Value materialValue(MaterialHandle handle) {
    Value v = defaultValue(PinType::Material);
    if (handle.valid()) v.i = static_cast<int32_t>(handle.id);
    return v;
}

// Animation, destructibles, surfaces, AI, effects and replays (CircuitGameplayNodes.cpp).
void addGameplayNodes(std::vector<NodeDesc>& list);

}   // namespace shockwave::nodes
