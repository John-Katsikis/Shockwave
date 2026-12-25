// The compiler, and the library that keeps compiled graphs.
#include <Procedural/PcgProgram.h>

#include <Core/SafePath.h>
#include <Engine/Prefab.h>
#include <Procedural/Random.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <numeric>
#include <sstream>
#include <system_error>

namespace shockwave {

namespace {
size_t editDistance(std::string_view a, std::string_view b) {
    std::vector<size_t> row(b.size() + 1);
    std::iota(row.begin(), row.end(), size_t{0});
    for (size_t i = 0; i < a.size(); ++i) {
        size_t diagonal = row[0];
        row[0] = i + 1;
        for (size_t j = 0; j < b.size(); ++j) {
            const size_t up = row[j + 1];
            row[j + 1] = std::min({up + 1, row[j] + 1, diagonal + (a[i] == b[j] ? 0 : 1)});
            diagonal = up;
        }
    }
    return row.back();
}

std::string closestNode(std::string_view id) {
    std::string best;
    size_t distance = SIZE_MAX;
    for (const auto& node : allPcgNodes()) {
        const size_t d = editDistance(id, node->id);
        if (d >= distance) continue;
        distance = d;
        best = node->id;
    }
    return best;
}

size_t pinIndex(const std::vector<PcgPinDesc>& pins, std::string_view name) {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const PcgPinDesc& pin) { return pin.name == name; });
    return static_cast<size_t>(it - pins.begin());
}

std::string pinNames(const std::vector<PcgPinDesc>& pins) {
    std::string names;
    for (const PcgPinDesc& pin : pins) names += (names.empty() ? "" : ", ") + pin.name;
    return names.empty() ? "none" : names;
}

bool isWord(std::string_view text) {
    return !text.empty() && !(text[0] >= '0' && text[0] <= '9') &&
           text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") ==
               std::string_view::npos;
}

bool checkAsset(const std::string& path, AssetKind kind, const std::filesystem::path& content, std::string& error) {
    if (path.empty()) {
        error = "no file is named";
        return false;
    }
    std::string why;
    if (!checkRelativePath(path, why)) {
        error = "'" + path + "' isn't a path inside Content: " + why;
        return false;
    }
    if (kind != AssetKind::Other && assetKindOf(path) != kind) {
        error = "'" + path + "' isn't a " + assetKindName(kind);
        return false;
    }
    std::error_code ec;
    if (!content.empty() && !std::filesystem::is_regular_file(content / std::filesystem::path(path), ec)) {
        error = "'" + path + "' isn't in Content";
        return false;
    }
    return true;
}

bool checkOption(const PcgPinDesc& pin, const PcgValue& value, std::string& error) {
    if (pin.options.empty() || std::find(pin.options.begin(), pin.options.end(), value.text) != pin.options.end())
        return true;
    error = "'" + value.text + "' isn't one of";
    for (const std::string& option : pin.options) error += " \"" + option + "\"";
    return false;
}
}   // namespace

const PcgProgram::Param* PcgProgram::findParam(std::string_view name) const {
    const auto it = std::find_if(params.begin(), params.end(), [&](const Param& p) { return p.name == name; });
    return it == params.end() ? nullptr : &*it;
}

bool pcgParamValue(
    const PcgProgram::Param& param, std::string_view text, const std::filesystem::path& content, PcgValue& value,
    std::string& error) {
    PcgValue parsed;
    if (!parsePcgValue(text, param.value.type, false, parsed, error)) return false;
    if (parsed.type == PcgType::Asset && !checkAsset(parsed.text, param.asset, content, error)) return false;
    value = std::move(parsed);
    return true;
}

namespace {

// Reads a graph another one uses.
bool readGraph(
    const std::string& path, const std::filesystem::path& content, PcgDocument& document, std::string& error) {
    if (content.empty()) {
        error = "there's no Content folder to find '" + path + "' in";
        return false;
    }
    if (!checkAsset(path, AssetKind::Procedural, content, error)) return false;
    std::ifstream in(content / std::filesystem::path(path), std::ios::binary);
    if (in) return parsePcg(in, path, document, error);
    error = "can't read '" + path + "'";
    return false;
}

std::shared_ptr<PcgNodeDesc> graphDesc(const std::string& path, const PcgDocument& document) {
    auto desc = std::make_shared<PcgNodeDesc>();
    desc->id = std::string(kPcgGraphNode);
    desc->category = "Graphs";
    desc->description = document.description.empty() ? path : document.description;
    for (const auto& input : document.inputs) {
        PcgPinDesc pin;
        pin.name = input.name;
        pin.type = input.type;
        pin.required = true;
        desc->inputs.push_back(std::move(pin));
    }
    for (const auto& param : document.params) {
        PcgPinDesc pin;
        pin.name = param.name;
        pin.type = param.type;
        pin.defaultValue = param.value;
        desc->inputs.push_back(std::move(pin));
    }
    for (const auto& output : document.outputs) {
        PcgPinDesc pin;
        pin.name = output.name;
        pin.type = output.type;
        desc->outputs.push_back(std::move(pin));
    }
    return desc;
}

// Compiles a file with the graphs it uses put in place of their nodes, so what runs is one
// flat list of steps.
class Compiler {
public:
    Compiler(PcgProgram& program, const std::filesystem::path& content, std::vector<PcgProblem>& problems)
        : m_program(program), m_content(content), m_problems(problems) {}

    bool compile(const PcgDocument& document);

private:
    // One use of one file: the top one, or a graph's node.
    struct Scope {
        const PcgDocument* document = nullptr;
        std::string path, prefix;   // "forest/"
        const Scope* parent = nullptr;
        size_t node = 0;   // in parent's document
        int line = 0;   // of the top file's node it's inside
        size_t depth = 0;
        struct Entry {
            std::shared_ptr<const PcgNodeDesc> desc;
            size_t step = SIZE_MAX;   // in m_nodes
            std::unique_ptr<Scope> graph;
        };
        std::vector<Entry> entries;   // per node
        std::map<std::string, size_t, std::less<>> byName;
        PcgDocument own;   // what document is, when it was read here
    };
    struct Node {
        const Scope* scope = nullptr;
        size_t index = 0;
        std::shared_ptr<const PcgNodeDesc> desc;
        uint64_t key = 0;
        std::vector<PcgProgram::Input> inputs;
        const PcgDocument::Node& node() const { return scope->document->nodes[index]; }
        std::string name() const { return scope->prefix + node().name; }
        int line() const { return scope->parent ? scope->line : node().line; }
    };
    struct Wire {
        size_t node = SIZE_MAX, pin = 0;   // SIZE_MAX: not a wire
    };
    // Where a pin's value comes from in the end, through any graphs' inputs and outputs.
    struct Source {
        enum class Kind : uint8_t { None, Param, Wire, Literal };
        Kind kind = Kind::None;   // None: something reported, or an input of the top file
        size_t param = 0;
        Wire wire;
        std::string text;
        PcgType type = PcgType::Float;
    };

    void problem(const Scope& scope, int line, const std::string& message, bool warning = false) {
        if (scope.parent)
            m_problems.push_back({scope.line, scope.path + ":" + std::to_string(line) + ": " + message, warning});
        else
            m_problems.push_back({line, message, warning});
        m_ok = m_ok && warning;
    }
    static std::string pinPlace(const Scope& scope, const PcgDocument::Node& node, const std::string& pin) {
        return "node '" + scope.prefix + node.name + "', pin '" + pin + "': ";
    }
    void expand(Scope& scope, uint64_t key);
    void check(const Scope& scope);
    bool
    checkSource(const Scope& scope, const PcgPinDesc& pin, const std::string& text, int line, const std::string& where);
    Source trace(const Scope& scope, std::string_view text) const;
    void connect(size_t n);
    bool sort();
    void markUsed();
    void allocate();

    PcgProgram& m_program;
    const std::filesystem::path& m_content;
    std::vector<PcgProblem>& m_problems;
    bool m_ok = true;
    Scope m_top;
    std::vector<Node> m_nodes;
    std::vector<std::vector<Wire>> m_wires;   // per node and pin
    std::vector<bool> m_paramUsed, m_used;
    std::vector<size_t> m_order;
};

bool splitWire(std::string_view text, std::string_view& node, std::string_view& pin) {
    const size_t dot = text.find('.');
    if (dot == std::string_view::npos || !isWord(text.substr(0, dot)) || !isWord(text.substr(dot + 1))) return false;
    node = text.substr(0, dot);
    pin = text.substr(dot + 1);
    return true;
}

bool isName(std::string_view text) { return isWord(text) && text != "true" && text != "false"; }

// What every node is, reading the graphs that are nodes.
void Compiler::expand(Scope& scope, uint64_t key) {
    const auto& nodes = scope.document->nodes;
    if (nodes.size() > PcgProgram::kMaxNodes) {
        problem(
            scope, nodes[PcgProgram::kMaxNodes].line,
            "a graph can have at most " + std::to_string(PcgProgram::kMaxNodes) + " nodes");
        return;
    }
    scope.entries.resize(nodes.size());
    for (size_t n = 0; n < nodes.size(); ++n) {
        const auto& node = nodes[n];
        Scope::Entry& entry = scope.entries[n];
        scope.byName.emplace(node.name, n);
        const uint64_t own = scope.parent ? PcgHash().number(key).number(uint64_t{n + 1}).value() : n + 1;
        if (node.type != kPcgGraphNode) {
            entry.desc = findPcgNode(node.type);
            if (!entry.desc) {
                const std::string closest = closestNode(node.type);
                problem(
                    scope, node.line,
                    "unknown node type '" + node.type + "'" +
                        (closest.empty() ? "" : "; did you mean " + closest + "?"));
                continue;
            }
            entry.step = m_nodes.size();
            m_nodes.push_back({&scope, n, entry.desc, own, {}});
            if (m_nodes.size() == PcgProgram::kMaxSteps + 1)
                problem(
                    m_top, scope.parent ? scope.line : node.line,
                    "with the graphs it uses, this one has more than " + std::to_string(PcgProgram::kMaxSteps) +
                        " nodes");
            continue;
        }
        const std::string where = "node '" + scope.prefix + node.name + "': ";
        const Scope* user = &scope;
        while (user && user->path != node.graph) user = user->parent;
        if (user) {
            problem(
                scope, node.line,
                where + (user == &scope ? node.graph + " can't be a node in itself"
                                        : scope.path + " uses " + node.graph + ", which leads back to it"));
            continue;
        }
        if (scope.depth + 1 > PcgProgram::kMaxDepth) {
            problem(
                scope, node.line,
                where + "graphs are nested more than " + std::to_string(PcgProgram::kMaxDepth) + " deep");
            continue;
        }
        if (m_nodes.size() > PcgProgram::kMaxSteps) continue;   // said already
        auto graph = std::make_unique<Scope>();
        std::string error;
        if (!readGraph(node.graph, m_content, graph->own, error)) {
            problem(scope, node.line, where + error);
            continue;
        }
        if (std::find(m_program.graphs.begin(), m_program.graphs.end(), node.graph) == m_program.graphs.end())
            m_program.graphs.push_back(node.graph);
        graph->document = &graph->own;
        graph->path = node.graph;
        graph->prefix = scope.prefix + node.name + "/";
        graph->parent = &scope;
        graph->node = n;
        graph->line = scope.parent ? scope.line : node.line;
        graph->depth = scope.depth + 1;
        entry.desc = graphDesc(node.graph, graph->own);
        entry.graph = std::move(graph);
        expand(*entry.graph, own);
    }
}

// Whether text can go into this pin, as far as this file says.
bool Compiler::checkSource(
    const Scope& scope, const PcgPinDesc& pin, const std::string& text, int line, const std::string& where) {
    const auto accepts = [&](PcgType from, const std::string& source) {
        if (from == pin.type || (from == PcgType::Int && pin.type == PcgType::Float))
            return true;   // only Int converts
        std::string message =
            where + source + " is " + pcgTypeName(from) + ", and the pin takes " + pcgTypeName(pin.type);
        if (from == PcgType::Points && pcgLiteral(pin.type))
            message += ": one value for the whole set. Use an attribute for a value per point";
        problem(scope, line, message);
        return false;
    };
    std::string_view node, output;
    if (splitWire(text, node, output)) {
        const auto source = scope.byName.find(node);
        if (source == scope.byName.end()) {
            problem(scope, line, where + "there's no node '" + std::string(node) + "'");
            return false;
        }
        const auto& desc = scope.entries[source->second].desc;
        if (!desc) return false;   // already reported
        const size_t o = pinIndex(desc->outputs, output);
        if (o == desc->outputs.size()) {
            problem(
                scope, line,
                where + "'" + source->first + "' has no output '" + std::string(output) + "' (it has " +
                    pinNames(desc->outputs) + ")");
            return false;
        }
        return accepts(desc->outputs[o].type, "'" + text + "'");
    }
    if (isName(text)) {
        for (const auto& input : scope.document->inputs)
            if (input.name == text) return accepts(input.type, "input '" + text + "'");
        for (size_t i = 0; i < scope.document->params.size(); ++i) {
            if (scope.document->params[i].name != text) continue;
            if (!scope.parent) m_paramUsed[i] = true;
            return accepts(scope.document->params[i].type, "param '" + text + "'");
        }
        problem(
            scope, line,
            where + "there's no param " + (scope.document->inputs.empty() ? "" : "or input ") + "'" + text + "'");
        return false;
    }
    PcgValue value;
    std::string error;
    if (parsePcgValue(text, pin.type, pin.range, value, error) && checkOption(pin, value, error) &&
        (pin.type != PcgType::Asset || checkAsset(value.text, pin.asset, m_content, error)))
        return true;
    problem(scope, line, where + error);
    return false;
}

// A file's own mistakes: pins that aren't there, or are given the wrong thing or nothing.
void Compiler::check(const Scope& scope) {
    for (size_t n = 0; n < scope.entries.size(); ++n) {
        const Scope::Entry& entry = scope.entries[n];
        const auto& node = scope.document->nodes[n];
        if (!entry.desc) continue;
        const std::string type = node.graph.empty() ? node.type : node.graph;
        std::vector<bool> given(entry.desc->inputs.size());
        for (const auto& input : node.inputs) {
            const size_t p = pinIndex(entry.desc->inputs, input.pin);
            if (p == given.size()) {
                problem(
                    scope, input.line,
                    type + " has no input '" + input.pin + "' (it has " + pinNames(entry.desc->inputs) + ")");
                continue;
            }
            given[p] = true;
            checkSource(scope, entry.desc->inputs[p], input.text, input.line, pinPlace(scope, node, input.pin));
        }
        for (size_t p = 0; p < given.size(); ++p)
            if (!given[p] && entry.desc->inputs[p].required)
                problem(
                    scope, node.line,
                    "node '" + scope.prefix + node.name + "' needs its input '" + entry.desc->inputs[p].name + "'");
        if (entry.graph) check(*entry.graph);
    }
    for (const auto& output : scope.document->outputs) {
        const std::string where = "output '" + output.name + "': ";
        PcgPinDesc pin;
        pin.type = output.type;
        if (output.source.empty())
            problem(scope, output.line, where + "it comes from nothing yet: output <name> <Type> = <node>.<pin>");
        else
            checkSource(scope, pin, output.source, output.line, where);
    }
    for (const auto& param : scope.document->params) {
        PcgValue value;
        std::string error;
        if (!param.value.empty() && !parsePcgValue(param.value, param.type, false, value, error))
            problem(scope, param.line, "param '" + param.name + "': " + error);
    }
}

Compiler::Source Compiler::trace(const Scope& scope, std::string_view text) const {
    Source source;
    std::string_view name, output;
    if (splitWire(text, name, output)) {
        const auto found = scope.byName.find(name);
        if (found == scope.byName.end()) return source;
        const Scope::Entry& entry = scope.entries[found->second];
        if (entry.graph) {
            for (const auto& each : entry.graph->document->outputs)
                if (each.name == output) return trace(*entry.graph, each.source);
            return source;
        }
        const size_t o = entry.desc ? pinIndex(entry.desc->outputs, output) : 0;
        if (!entry.desc || o == entry.desc->outputs.size()) return source;
        source.kind = Source::Kind::Wire;
        source.wire = {entry.step, o};
        source.type = entry.desc->outputs[o].type;
        return source;
    }
    if (!isName(text)) {
        source.kind = text.empty() ? Source::Kind::None : Source::Kind::Literal;
        source.text = std::string(text);
        return source;
    }
    const auto& params = scope.document->params;
    const auto param = std::find_if(params.begin(), params.end(), [&](const auto& p) { return p.name == text; });
    if (!scope.parent) {
        if (param == params.end()) return source;
        source.kind = Source::Kind::Param;
        source.param = static_cast<size_t>(param - params.begin());
        source.type = param->type;
        return source;
    }
    for (const auto& input : scope.parent->document->nodes[scope.node].inputs)
        if (input.pin == text) return trace(*scope.parent, input.text);
    if (param == params.end()) return source;
    PcgValue zero;
    zero.type = param->type;
    source.kind = Source::Kind::Literal;
    source.text = param->value.empty() ? formatPcgValue(zero, false) : param->value;
    return source;
}

// A step's inputs, from wherever they come.
void Compiler::connect(size_t n) {
    Node& at = m_nodes[n];
    const auto& node = at.node();
    const auto& pins = at.desc->inputs;
    at.inputs.resize(pins.size());
    m_wires[n].resize(pins.size());
    for (size_t p = 0; p < pins.size(); ++p) {
        const PcgPinDesc& pin = pins[p];
        PcgProgram::Input& made = at.inputs[p];
        const auto input = std::find_if(
            node.inputs.begin(), node.inputs.end(), [&](const auto& each) { return each.pin == pin.name; });
        const int line = input == node.inputs.end() ? node.line : input->line;
        const std::string where = pinPlace(*at.scope, node, pin.name);
        Source source;
        if (input != node.inputs.end()) {
            source = trace(*at.scope, input->text);
        } else if (!pin.defaultValue.empty()) {
            source.kind = Source::Kind::Literal;
            source.text = pin.defaultValue;
        }
        std::string error;
        switch (source.kind) {
        case Source::Kind::None: break;
        case Source::Kind::Wire:
            made.kind = PcgProgram::Input::Kind::Slot;
            made.toFloat = source.type == PcgType::Int && pin.type == PcgType::Float;
            m_wires[n][p] = source.wire;
            break;
        case Source::Kind::Param: {
            PcgProgram::Param& param = m_program.params[source.param];
            made.kind = PcgProgram::Input::Kind::Param;
            made.index = static_cast<uint32_t>(source.param);
            made.toFloat = source.type == PcgType::Int && pin.type == PcgType::Float;
            if (pin.type == PcgType::Asset && pin.asset != AssetKind::Other) {
                if (param.asset != AssetKind::Other && param.asset != pin.asset)
                    problem(
                        *at.scope, line,
                        where + "param '" + param.name + "' is already used as a " + assetKindName(param.asset) +
                            ", and this needs a " + assetKindName(pin.asset));
                param.asset = pin.asset;
            }
            if (pin.type == PcgType::String && !checkOption(pin, param.value, error))
                problem(*at.scope, line, where + error);
            break;
        }
        case Source::Kind::Literal: {
            PcgValue value;
            const bool parsed = parsePcgValue(source.text, pin.type, pin.range, value, error);
            // What's written on the pin itself was checked where it's written.
            if (!parsed || !checkOption(pin, value, error) ||
                (pin.type == PcgType::Asset && !checkAsset(value.text, pin.asset, m_content, error))) {
                if (input == node.inputs.end())
                    problem(*at.scope, line, node.type + "'s default for '" + pin.name + "': " + error);
                else if (isName(input->text))
                    problem(*at.scope, line, where + error);
                break;
            }
            made.kind = PcgProgram::Input::Kind::Constant;
            made.index = static_cast<uint32_t>(m_program.constants.size());
            m_program.constants.push_back(std::move(value));
            break;
        }
        }
    }
}

// Kahn's order; ties go to the node written first, so the order is the file's own.
bool Compiler::sort() {
    const size_t count = m_nodes.size();
    std::vector<size_t> waiting(count);
    for (size_t n = 0; n < count; ++n)
        for (const Wire& wire : m_wires[n]) waiting[n] += wire.node != SIZE_MAX;
    std::vector<bool> done(count);
    while (m_order.size() < count) {
        size_t next = 0;
        while (next < count && (done[next] || waiting[next] > 0)) ++next;
        if (next == count) break;
        done[next] = true;
        m_order.push_back(next);
        for (size_t n = 0; n < count; ++n)
            for (const Wire& wire : m_wires[n])
                if (wire.node == next) --waiting[n];
    }
    if (m_order.size() == count) return true;
    // Only the loop itself: nodes after it wait too, but every one in it feeds another.
    std::vector<bool> loop(count);
    for (size_t n = 0; n < count; ++n) loop[n] = !done[n];
    for (bool changed = true; changed;) {
        changed = false;
        std::vector<bool> feeds(count);
        for (size_t m = 0; m < count; ++m)
            for (const Wire& wire : m_wires[m])
                if (loop[m] && wire.node != SIZE_MAX) feeds[wire.node] = true;
        for (size_t n = 0; n < count; ++n) {
            if (!loop[n] || feeds[n]) continue;
            loop[n] = false;
            changed = true;
        }
    }
    std::string names;
    int line = 0;
    for (size_t n = 0; n < count; ++n) {
        if (!loop[n]) continue;
        names += (names.empty() ? "" : ", ") + m_nodes[n].name();
        if (line == 0) line = m_nodes[n].line();
    }
    problem(m_top, line, "these nodes feed each other in a loop: " + names);
    return false;
}

void Compiler::markUsed() {
    m_used.assign(m_nodes.size(), false);
    bool any = !m_top.document->outputs.empty();
    for (const auto& output : m_top.document->outputs)
        if (const Source source = trace(m_top, output.source); source.kind == Source::Kind::Wire)
            m_used[source.wire.node] = true;
    for (auto it = m_order.rbegin(); it != m_order.rend(); ++it) {
        m_used[*it] = m_used[*it] || m_nodes[*it].desc->output;
        any = any || m_nodes[*it].desc->output;
        if (!m_used[*it]) continue;
        for (const Wire& wire : m_wires[*it])
            if (wire.node != SIZE_MAX) m_used[wire.node] = true;
    }
    if (!any) {
        problem(m_top, 1, "the graph has no output node, so it places nothing", true);
        return;
    }
    // A graph used as a node may well have parts this one has no use for.
    const auto& nodes = m_top.document->nodes;
    for (size_t top = 0; top < nodes.size(); ++top) {
        const std::string inside = nodes[top].name + "/";
        bool used = false;
        for (size_t n = 0; n < m_nodes.size() && !used; ++n)
            used = m_used[n] && (m_nodes[n].scope == &m_top ? m_nodes[n].index == top
                                                            : m_nodes[n].scope->prefix.starts_with(inside));
        if (!used)
            problem(m_top, nodes[top].line, "node '" + nodes[top].name + "' leads to no output, so it isn't run", true);
    }
}

// Slots, free again after their last reader.
void Compiler::allocate() {
    const size_t count = m_nodes.size();
    std::vector<std::vector<uint32_t>> slotOf(count);
    std::vector<std::vector<size_t>> lastRead(count);
    for (size_t n = 0; n < count; ++n) lastRead[n].assign(m_nodes[n].desc->outputs.size(), SIZE_MAX);
    for (size_t at = 0; at < count; ++at)
        for (const Wire& wire : m_wires[m_order[at]])
            if (wire.node != SIZE_MAX) lastRead[wire.node][wire.pin] = at;
    std::vector<uint32_t> freeSlots;
    std::vector<std::vector<uint32_t>> freedAt(count);
    for (size_t at = 0; at < count; ++at) {
        const size_t n = m_order[at];
        PcgProgram::Step step;
        step.node = m_nodes[n].desc;
        step.name = m_nodes[n].name();
        step.line = m_nodes[n].line();
        step.key = m_nodes[n].key;
        step.used = m_used[n];
        step.inputs = std::move(m_nodes[n].inputs);
        for (size_t p = 0; p < step.inputs.size(); ++p)
            if (m_wires[n][p].node != SIZE_MAX) step.inputs[p].index = slotOf[m_wires[n][p].node][m_wires[n][p].pin];
        for (size_t o = 0; o < step.node->outputs.size(); ++o) {
            uint32_t slot = m_program.slots;
            if (freeSlots.empty()) {
                ++m_program.slots;
            } else {
                slot = freeSlots.back();
                freeSlots.pop_back();
            }
            step.outputs.push_back(slot);
            slotOf[n].push_back(slot);
            freedAt[lastRead[n][o] == SIZE_MAX ? at : lastRead[n][o]].push_back(slot);
        }
        step.frees = freedAt[at];
        freeSlots.insert(freeSlots.end(), step.frees.begin(), step.frees.end());
        m_program.steps.push_back(std::move(step));
    }
}

bool Compiler::compile(const PcgDocument& document) {
    for (const auto& param : document.params) {
        PcgProgram::Param made;
        made.name = param.name;
        made.comment = param.comment;
        made.line = param.line;
        made.hasRange = param.hasRange;
        made.range = param.range;
        made.value.type = param.type;
        std::string error;   // check says it
        if (!param.value.empty()) parsePcgValue(param.value, param.type, false, made.value, error);
        m_program.params.push_back(std::move(made));
    }
    for (const auto& input : document.inputs) m_program.inputs.push_back(input.name);
    m_paramUsed.assign(document.params.size(), false);
    m_top.document = &document;
    m_top.path = m_program.path;
    expand(m_top, 0);
    if (m_top.entries.size() != document.nodes.size() || m_nodes.size() > PcgProgram::kMaxSteps) return false;
    check(m_top);
    m_wires.resize(m_nodes.size());
    for (size_t n = 0; n < m_nodes.size(); ++n) connect(n);
    for (size_t i = 0; i < m_program.params.size(); ++i) {
        const PcgProgram::Param& param = m_program.params[i];
        std::string error;
        if (param.value.type == PcgType::Asset && m_paramUsed[i] &&
            !checkAsset(param.value.text, param.asset, m_content, error))
            problem(m_top, param.line, "param '" + param.name + "': " + error);
        if (!m_paramUsed[i]) problem(m_top, param.line, "param '" + param.name + "' isn't used", true);
    }
    if (!sort() || !m_ok) return false;
    markUsed();
    allocate();
    for (size_t n = 0; n < m_top.entries.size(); ++n) {
        if (!m_top.entries[n].graph) continue;
        PcgProgram::Group group;
        group.name = document.nodes[n].name;
        for (const auto& output : m_top.entries[n].graph->document->outputs) {
            const Source source = trace(*m_top.entries[n].graph, output.source);
            group.outputs.emplace_back(m_nodes[source.wire.node].name(), source.wire.pin);
        }
        m_program.groups.push_back(std::move(group));
    }
    return true;
}

}   // namespace

std::shared_ptr<const PcgProgram> compilePcg(
    const PcgDocument& document, std::string path, const std::filesystem::path& content,
    std::vector<PcgProblem>& problems) {
    auto program = std::make_shared<PcgProgram>();
    program->path = std::move(path);
    program->nodeVersion = pcgNodeVersion();
    return Compiler(*program, content, problems).compile(document) ? program : nullptr;
}

std::shared_ptr<const PcgNodeDesc>
pcgNodeDesc(const PcgDocument::Node& node, const std::filesystem::path& content, std::string& error) {
    if (node.type != kPcgGraphNode) {
        auto desc = findPcgNode(node.type);
        if (!desc) error = "unknown node type '" + node.type + "'";
        return desc;
    }
    PcgDocument document;
    if (!readGraph(node.graph, content, document, error)) return nullptr;
    auto desc = graphDesc(node.graph, document);
    // What an asset's pins need shows only once it's compiled; without that, any file will do.
    std::vector<PcgProblem> problems;
    if (const auto program = compilePcg(document, node.graph, content, problems))
        for (PcgPinDesc& pin : desc->inputs)
            if (const auto* param = program->findParam(pin.name)) pin.asset = param->asset;
    return desc;
}

std::string dumpPcg(const PcgProgram& program) {
    std::ostringstream out;
    out << program.path << ": " << program.steps.size() << " nodes, " << program.slots << " slots\n";
    for (const auto& param : program.params)
        out << "  param " << param.name << " " << pcgTypeName(param.value.type) << " = "
            << formatPcgValue(param.value, false) << "\n";
    for (size_t i = 0; i < program.steps.size(); ++i) {
        const PcgProgram::Step& step = program.steps[i];
        out << "  " << i << "  " << step.name << " " << step.node->id;
        for (size_t p = 0; p < step.inputs.size(); ++p) {
            const PcgProgram::Input& input = step.inputs[p];
            const PcgPinDesc& pin = step.node->inputs[p];
            if (input.kind == PcgProgram::Input::Kind::None) continue;
            out << "  " << pin.name << "=";
            if (input.kind == PcgProgram::Input::Kind::Constant)
                out << formatPcgValue(program.constants[input.index], pin.range);
            if (input.kind == PcgProgram::Input::Kind::Param) out << program.params[input.index].name;
            if (input.kind == PcgProgram::Input::Kind::Slot) out << "%" << input.index;
        }
        for (size_t o = 0; o < step.outputs.size(); ++o) out << (o ? ", %" : "  -> %") << step.outputs[o];
        if (!step.used) out << "  (unused)";
        out << "\n";
    }
    return out.str();
}

// ---- The library -----------------------------------------------------------------------------

std::filesystem::path PcgLibrary::file(std::string_view path) const {
    return (prefabs().contentFolder() / std::filesystem::path(std::string(path))).lexically_normal();
}

PcgLibrary::Entry PcgLibrary::compile(const std::string& path) const {
    Entry entry;
    entry.nodeVersion = pcgNodeVersion();
    std::string why;
    if (!checkRelativePath(path, why)) {
        entry.problems.push_back("'" + path + "' isn't a path inside Content: " + why);
        return entry;
    }
    const std::filesystem::path source = file(path);
    std::error_code ec;
    entry.exists = std::filesystem::is_regular_file(source, ec);
    if (!entry.exists) {
        entry.problems.push_back(path + ": no such procedural graph in Content");
        return entry;
    }
    entry.modified = std::filesystem::last_write_time(source, ec);
    std::ifstream in(source, std::ios::binary);
    PcgDocument document;
    std::string error;
    if (!in || !parsePcg(in, path, document, error)) {
        entry.problems.push_back(error.empty() ? path + ": can't read it" : error);
        return entry;
    }
    std::vector<PcgProblem> problems;
    entry.program = compilePcg(document, path, prefabs().contentFolder(), problems);
    for (const PcgProblem& problem : problems)
        entry.problems.push_back(
            path + ":" + std::to_string(problem.line) + ": " + (problem.warning ? "warning: " : "") + problem.message);
    if (entry.program)
        for (const std::string& graph : entry.program->graphs)
            entry.graphs.emplace_back(graph, std::filesystem::last_write_time(file(graph), ec));
    return entry;
}

std::shared_ptr<const PcgProgram> PcgLibrary::load(std::string_view path, std::vector<std::string>* problems) {
    std::lock_guard lock(m_mutex);
    const std::string key(path);
    auto found = m_entries.find(key);
    if (found == m_entries.end() || found->second.nodeVersion != pcgNodeVersion())
        found = m_entries.insert_or_assign(key, compile(key)).first;
    if (problems) *problems = found->second.problems;
    return found->second.program;
}

std::vector<std::string> PcgLibrary::poll(double frameDt, double interval) {
    std::vector<std::string> changed;
    std::lock_guard lock(m_mutex);
    m_pollTimer += frameDt;
    if (m_pollTimer < interval) return changed;
    m_pollTimer = 0.0;
    for (auto& [path, entry] : m_entries) {
        // One that didn't compile is tried again: the asset it lacks may be there now.
        if (entry.program && entry.nodeVersion == pcgNodeVersion()) {
            std::error_code ec;
            const auto modified = std::filesystem::last_write_time(file(path), ec);
            const bool same = !ec && modified == entry.modified;
            if (same && std::ranges::all_of(entry.graphs, [&](const auto& graph) {
                    return std::filesystem::last_write_time(file(graph.first), ec) == graph.second && !ec;
                }))
                continue;
        }
        Entry next = compile(path);
        const bool same = !entry.program && !next.program && next.problems == entry.problems;
        entry = std::move(next);
        if (same) continue;
        changed.push_back(path);
        for (const std::string& problem : entry.problems) SW_LOG(LogProcedural, Warning, "{}", problem);
    }
    return changed;
}

void PcgLibrary::clear() {
    std::lock_guard lock(m_mutex);
    m_entries.clear();
}

// Never destroyed, like the node registry.
PcgLibrary& pcgLibrary() {
    static PcgLibrary* library = new PcgLibrary();
    return *library;
}

}   // namespace shockwave
