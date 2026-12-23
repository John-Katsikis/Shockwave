#include "PcgEdit.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

namespace editor {

using shockwave::PcgDocument;
using shockwave::PcgNodeDesc;
using shockwave::PcgPinDesc;
using shockwave::PcgType;

namespace {

bool identifier(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(
        s.begin(), s.end(), [](char ch) { return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_'; });
}

// "node.pin" -> its two halves. Numbers ("2.5") aren't links.
bool splitLink(std::string_view text, std::string& node, std::string& pin) {
    const size_t dot = text.find('.');
    if (dot == std::string_view::npos || !identifier(text.substr(0, dot)) || !identifier(text.substr(dot + 1)))
        return false;
    node = text.substr(0, dot);
    pin = text.substr(dot + 1);
    return true;
}

// "Transform.ProjectToGround" -> "project_to_ground".
std::string baseName(const std::string& type) {
    const size_t dot = type.rfind('.');
    std::string name;
    for (const char ch : dot == std::string::npos ? type : type.substr(dot + 1)) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isupper(c) && !name.empty() && name.back() != '_') name += '_';
        name += std::isalnum(c) ? static_cast<char>(std::tolower(c)) : '_';
    }
    return identifier(name) ? name : "node";
}

const PcgPinDesc* pinOf(const std::vector<PcgPinDesc>& pins, std::string_view name) {
    const auto it = std::find_if(pins.begin(), pins.end(), [&](const PcgPinDesc& pin) { return pin.name == name; });
    return it == pins.end() ? nullptr : &*it;
}

bool fits(PcgType from, PcgType to) { return from == to || (from == PcgType::Int && to == PcgType::Float); }

}   // namespace

// ---- The file ----------------------------------------------------------------------------

bool PcgEdit::open(std::string path, const std::string& text, std::filesystem::path content, std::string& error) {
    PcgDocument document;
    if (!shockwave::parsePcgText(text, path, document, error)) return false;
    const uint64_t revision = m_revision;
    *this = {};
    m_revision = revision;
    m_path = std::move(path);
    m_content = std::move(content);
    m_document = std::move(document);
    changed();
    m_dirty = false;
    return true;
}

std::string PcgEdit::text() const {
    std::ostringstream out;
    shockwave::writePcg(out, m_document);
    return out.str();
}

void PcgEdit::step(const std::string& joining) {
    if (!joining.empty() && joining == m_joining) return;
    m_joining = joining;
    m_undo.push_back(m_document);
    if (m_undo.size() > 200) m_undo.erase(m_undo.begin());
    m_redo.clear();
}

void PcgEdit::changed() {
    m_dirty = true;
    compile();
}

void PcgEdit::refresh() {
    m_graphs.clear();
    if (!m_path.empty()) compile();
}

void PcgEdit::release() {
    m_program.reset();
    m_graphs.clear();
}

void PcgEdit::compile() {
    ++m_revision;
    m_problems.clear();
    m_program.reset();
    // Compiled from the text a save would write, so lines, and so problems, are of this
    // version, and what doesn't survive writing shows up here and not on the next open.
    PcgDocument written;
    std::string error;
    if (!shockwave::parsePcgText(text(), m_path, written, error)) {
        m_problems.push_back({{}, error, false});
        return;
    }
    std::vector<shockwave::PcgProblem> problems;
    m_program = shockwave::compilePcg(written, m_path, m_content, problems);
    for (const shockwave::PcgProblem& problem : problems) {
        std::string about;
        for (const auto& node : written.nodes)
            if (node.line > 0 && problem.line >= node.line) about = node.name;
        m_problems.push_back({about, problem.message, problem.warning});
    }
}

void PcgEdit::undo() {
    if (m_undo.empty()) return;
    m_redo.push_back(std::move(m_document));
    m_document = std::move(m_undo.back());
    m_undo.pop_back();
    m_joining.clear();
    changed();
}

void PcgEdit::redo() {
    if (m_redo.empty()) return;
    m_undo.push_back(std::move(m_document));
    m_document = std::move(m_redo.back());
    m_redo.pop_back();
    m_joining.clear();
    changed();
}

// ---- Looking -----------------------------------------------------------------------------

int PcgEdit::find(std::string_view node) const {
    for (size_t i = 0; i < m_document.nodes.size(); ++i)
        if (m_document.nodes[i].name == node) return static_cast<int>(i);
    return -1;
}

PcgDocument::Node* PcgEdit::node(std::string_view name) {
    const int i = find(name);
    return i < 0 ? nullptr : &m_document.nodes[static_cast<size_t>(i)];
}

const std::string* PcgEdit::input(std::string_view node, std::string_view pin) const {
    const int i = find(node);
    if (i < 0) return nullptr;
    for (const auto& input : m_document.nodes[static_cast<size_t>(i)].inputs)
        if (input.pin == pin) return &input.text;
    return nullptr;
}

const PcgDocument::Param* PcgEdit::param(std::string_view name) const {
    for (const auto& param : m_document.params)
        if (param.name == name) return &param;
    return nullptr;
}

const PcgType* PcgEdit::named(std::string_view name) const {
    if (const auto* found = param(name)) return &found->type;
    for (const auto& input : m_document.inputs)
        if (input.name == name) return &input.type;
    return nullptr;
}

std::shared_ptr<const PcgNodeDesc> PcgEdit::descOf(const PcgDocument::Node& node) const {
    if (node.type != shockwave::kPcgGraphNode) return shockwave::findPcgNode(node.type);
    const auto [it, added] = m_graphs.try_emplace(node.graph);
    std::string error;   // the compiler says it
    if (added) it->second = shockwave::pcgNodeDesc(node, m_content, error);
    return it->second;
}

std::shared_ptr<const PcgNodeDesc> PcgEdit::desc(std::string_view name) const {
    const int i = find(name);
    return i < 0 ? nullptr : descOf(m_document.nodes[static_cast<size_t>(i)]);
}

std::vector<PcgEdit::Link> PcgEdit::links() const {
    std::vector<Link> links;
    for (const auto& node : m_document.nodes) {
        for (const auto& input : node.inputs) {
            std::string source, output;
            if (!splitLink(input.text, source, output)) continue;
            const int from = find(source);
            if (from < 0) continue;
            const auto desc = descOf(m_document.nodes[static_cast<size_t>(from)]);
            const PcgPinDesc* pin = desc ? pinOf(desc->outputs, output) : nullptr;
            if (pin) links.push_back({{source, output, true}, {node.name, input.pin, false}, pin->type});
        }
    }
    return links;
}

// ---- Wires -------------------------------------------------------------------------------

std::string PcgEdit::connectable(Pin a, Pin b) const {
    if (a.output == b.output) return "Connect an output to an input";
    if (!a.output) std::swap(a, b);
    if (a.node == b.node) return "A node can't connect to itself";
    const int from = find(a.node), to = find(b.node);
    if (from < 0 || to < 0) return "No such node";
    const auto source = descOf(m_document.nodes[static_cast<size_t>(from)]);
    const auto target = descOf(m_document.nodes[static_cast<size_t>(to)]);
    if (!source || !target) return "Unknown node type";
    const PcgPinDesc* output = pinOf(source->outputs, a.pin);
    const PcgPinDesc* input = pinOf(target->inputs, b.pin);
    if (!output || !input) return "No such pin";
    if (!fits(output->type, input->type))
        return input->name + " wants " + shockwave::pcgTypeName(input->type) + ", not " +
               shockwave::pcgTypeName(output->type);
    // The target mustn't already lead to the source.
    std::multimap<std::string, std::string> next;
    for (const Link& link : links()) next.emplace(link.from.node, link.to.node);
    std::set<std::string> seen;
    std::vector<std::string> open{b.node};
    while (!open.empty()) {
        const std::string at = std::move(open.back());
        open.pop_back();
        if (!seen.insert(at).second) continue;
        if (at == a.node) return "That would go round in a circle";
        const auto [begin, end] = next.equal_range(at);
        for (auto it = begin; it != end; ++it) open.push_back(it->second);
    }
    return {};
}

std::string PcgEdit::connect(const Pin& a, const Pin& b) {
    std::string why = connectable(a, b);
    if (!why.empty()) return why;
    const Pin& from = a.output ? a : b;
    const Pin& to = a.output ? b : a;
    endStep();
    setInput(to.node, to.pin, from.node + "." + from.pin);
    endStep();
    return {};
}

void PcgEdit::setInput(const std::string& name, const std::string& pin, const std::string& value) {
    PcgDocument::Node* target = node(name);
    if (!target) return;
    const std::string* now = input(name, pin);
    if (now ? *now == value : value.empty()) return;
    step(name + "." + pin);
    auto& inputs = target->inputs;
    const auto it = std::find_if(inputs.begin(), inputs.end(), [&](const auto& input) { return input.pin == pin; });
    if (value.empty())
        inputs.erase(it);
    else if (it != inputs.end())
        it->text = value;
    else {
        // In the order the node lists its pins, however they were given.
        inputs.push_back({pin, value, 0});
        if (const auto desc = descOf(*target))
            std::stable_sort(inputs.begin(), inputs.end(), [&](const auto& a, const auto& b) {
                return pinOf(desc->inputs, a.pin) < pinOf(desc->inputs, b.pin);
            });
    }
    changed();
}

// ---- Nodes -------------------------------------------------------------------------------

std::string PcgEdit::unusedName(const std::string& base) const {
    if (find(base) < 0) return base;
    for (int n = 2;; ++n) {
        std::string name = base + std::to_string(n);
        if (find(name) < 0) return name;
    }
}

std::string PcgEdit::addNode(const std::string& type, glm::vec2 position, const Pin* wire) {
    step();
    PcgDocument::Node added;
    added.type = type;
    if (type.starts_with(std::string(shockwave::kPcgGraphNode) + " ")) {
        added.type = shockwave::kPcgGraphNode;
        added.graph = type.substr(added.type.size() + 1);
    }
    // "Procedural/Forest.swpcg" -> "forest".
    added.name =
        unusedName(baseName(added.graph.empty() ? type : std::filesystem::path(added.graph).stem().generic_string()));
    added.position = position;
    added.placed = true;
    const std::string name = added.name;
    m_document.nodes.push_back(std::move(added));
    if (const auto desc = wire ? descOf(m_document.nodes.back()) : nullptr) {
        for (const PcgPinDesc& pin : wire->output ? desc->inputs : desc->outputs) {
            const Pin end{name, pin.name, !wire->output};
            if (!connectable(*wire, end).empty()) continue;
            const Pin& from = wire->output ? *wire : end;
            const Pin& to = wire->output ? end : *wire;
            m_joining = to.node + "." + to.pin;   // the same step
            setInput(to.node, to.pin, from.node + "." + from.pin);
            break;
        }
    }
    m_joining.clear();
    changed();
    return name;
}

void PcgEdit::removeNodes(const std::set<std::string>& names) {
    if (std::none_of(names.begin(), names.end(), [&](const std::string& name) { return find(name) >= 0; })) return;
    step();
    std::erase_if(m_document.nodes, [&](const auto& node) { return names.contains(node.name); });
    for (auto& node : m_document.nodes)
        std::erase_if(node.inputs, [&](const auto& input) {
            std::string source, output;
            return splitLink(input.text, source, output) && names.contains(source);
        });
    for (auto& port : m_document.outputs) {
        std::string source, output;
        if (splitLink(port.source, source, output) && names.contains(source)) port.source.clear();
    }
    changed();
}

bool PcgEdit::renameNode(const std::string& from, const std::string& to) {
    PcgDocument::Node* target = node(from);
    if (!target || !identifier(to) || find(to) >= 0) return false;
    step();
    target->name = to;
    for (auto& node : m_document.nodes)
        for (auto& input : node.inputs) {
            std::string source, output;
            if (splitLink(input.text, source, output) && source == from) input.text = to + "." + output;
        }
    for (auto& port : m_document.outputs) {
        std::string source, output;
        if (splitLink(port.source, source, output) && source == from) port.source = to + "." + output;
    }
    changed();
    return true;
}

void PcgEdit::move(const std::string& name, glm::vec2 position) {
    PcgDocument::Node* target = node(name);
    if (!target || (target->placed && target->position == position)) return;
    target->position = position;
    target->placed = true;
    m_dirty = true;
}

void PcgEdit::setNote(const std::string& name, const std::string& note) {
    PcgDocument::Node* target = node(name);
    if (!target || target->note == note) return;
    step(name + " note");
    target->note = note;
    changed();
}

// ---- Params ------------------------------------------------------------------------------

bool PcgEdit::addParam(const std::string& name, PcgType type) {
    if (!identifier(name) || named(name) || !shockwave::pcgLiteral(type)) return false;
    step();
    PcgDocument::Param added;
    added.name = name;
    added.type = type;
    m_document.params.push_back(std::move(added));
    changed();
    return true;
}

void PcgEdit::removeParam(const std::string& name) {
    const PcgDocument::Param* found = param(name);
    if (!found) return;
    step();
    std::string value = found->value;
    if (value.empty() && found->type != PcgType::Asset) {
        shockwave::PcgValue zero;
        zero.type = found->type;
        value = shockwave::formatPcgValue(zero, false);
    }
    for (auto& node : m_document.nodes) {
        for (auto& input : node.inputs)
            if (input.text == name) input.text = value;
        std::erase_if(node.inputs, [](const auto& input) { return input.text.empty(); });
    }
    std::erase_if(m_document.params, [&](const auto& each) { return each.name == name; });
    changed();
}

bool PcgEdit::renameParam(const std::string& from, const std::string& to) {
    if (!param(from) || !identifier(to) || named(to)) return false;
    step();
    for (auto& each : m_document.params)
        if (each.name == from) each.name = to;
    for (auto& node : m_document.nodes)
        for (auto& input : node.inputs)
            if (input.text == from) input.text = to;
    changed();
    return true;
}

void PcgEdit::setParam(const std::string& name, const std::string& value, const std::string& comment) {
    for (auto& each : m_document.params) {
        if (each.name != name || (each.value == value && each.comment == comment)) continue;
        step(name + " param");
        each.value = value;
        each.comment = comment;
        changed();
        return;
    }
}

void PcgEdit::setParamType(const std::string& name, PcgType type) {
    for (auto& each : m_document.params) {
        if (each.name != name || each.type == type || !shockwave::pcgLiteral(type)) continue;
        step();
        each.type = type;
        each.value.clear();
        each.hasRange = false;
        changed();
        return;
    }
}

void PcgEdit::setParamRange(const std::string& name, bool on, glm::vec2 range) {
    for (auto& each : m_document.params) {
        if (each.name != name || (on && range.x >= range.y)) continue;
        if (each.hasRange == on && (!on || each.range == range)) return;
        step(name + " range");
        each.hasRange = on;
        each.range = range;
        changed();
        return;
    }
}

// ---- Inputs and outputs ------------------------------------------------------------------

PcgDocument::Port* PcgEdit::port(bool output, std::string_view name) {
    for (auto& each : output ? m_document.outputs : m_document.inputs)
        if (each.name == name) return &each;
    return nullptr;
}

bool PcgEdit::addPort(bool output, const std::string& name, PcgType type) {
    if (!identifier(name) || (output ? port(true, name) != nullptr : named(name) != nullptr)) return false;
    step();
    PcgDocument::Port added;
    added.name = name;
    added.type = type;
    (output ? m_document.outputs : m_document.inputs).push_back(std::move(added));
    changed();
    return true;
}

void PcgEdit::removePort(bool output, const std::string& name) {
    if (!port(output, name)) return;
    step();
    std::erase_if(output ? m_document.outputs : m_document.inputs, [&](const auto& each) { return each.name == name; });
    if (!output)
        for (auto& node : m_document.nodes)
            std::erase_if(node.inputs, [&](const auto& input) { return input.text == name; });
    changed();
}

bool PcgEdit::renamePort(bool output, const std::string& from, const std::string& to) {
    if (!port(output, from) || !identifier(to) || (output ? port(true, to) != nullptr : named(to) != nullptr))
        return false;
    step();
    port(output, from)->name = to;
    if (!output)
        for (auto& node : m_document.nodes)
            for (auto& input : node.inputs)
                if (input.text == from) input.text = to;
    changed();
    return true;
}

void PcgEdit::setPort(bool output, const std::string& name, PcgType type, const std::string& comment) {
    PcgDocument::Port* target = port(output, name);
    if (!target || (target->type == type && target->comment == comment)) return;
    step(name + (output ? " output" : " input"));
    target->type = type;
    target->comment = comment;
    changed();
}

void PcgEdit::setOutputSource(const std::string& name, const std::string& source) {
    PcgDocument::Port* target = port(true, name);
    if (!target || target->source == source) return;
    step();
    target->source = source;
    std::string from, pin;
    if (splitLink(source, from, pin))
        if (const auto node = desc(from))
            if (const PcgPinDesc* output = pinOf(node->outputs, pin)) target->type = output->type;
    changed();
}

// ---- Clipboard ---------------------------------------------------------------------------

std::string PcgEdit::copy(const std::set<std::string>& names) const {
    PcgDocument part;
    for (const auto& input : m_document.inputs)   // and the params and inputs they use, for another graph
        if (std::ranges::any_of(m_document.nodes, [&](const auto& node) {
                return names.contains(node.name) &&
                       std::ranges::any_of(node.inputs, [&](const auto& each) { return each.text == input.name; });
            }))
            part.inputs.push_back(input);
    for (const auto& node : m_document.nodes) {
        if (!names.contains(node.name)) continue;
        part.nodes.push_back(node);
        for (const auto& input : node.inputs)
            if (const auto* used = param(input.text);
                used && std::none_of(part.params.begin(), part.params.end(), [&](const auto& p) {
                    return p.name == used->name;
                }))
                part.params.push_back(*used);
    }
    if (part.nodes.empty()) return {};
    std::ostringstream out;
    shockwave::writePcg(out, part);
    return out.str();
}

std::vector<std::string> PcgEdit::paste(const std::string& text, glm::vec2 offset) {
    PcgDocument part;
    std::string error;
    if (!shockwave::parsePcgText(text, "clipboard", part, error) || part.nodes.empty()) return {};
    step();
    for (const auto& each : part.params)
        if (!named(each.name)) m_document.params.push_back(each);
    for (const auto& each : part.inputs)
        if (!named(each.name)) m_document.inputs.push_back(each);
    std::map<std::string, std::string> renamed;
    std::vector<std::string> names;
    const size_t first = m_document.nodes.size();
    for (auto& node : part.nodes) {
        // rocks2 pasted again is rocks3, not rocks22.
        std::string base = node.name;
        while (base.size() > 1 && std::isdigit(static_cast<unsigned char>(base.back()))) base.pop_back();
        const std::string name = find(node.name) < 0 ? node.name : unusedName(base);
        renamed[node.name] = name;
        node.name = name;
        node.position += offset;
        names.push_back(name);
        m_document.nodes.push_back(node);
    }
    for (size_t i = first; i < m_document.nodes.size(); ++i)
        std::erase_if(m_document.nodes[i].inputs, [&](auto& input) {
            std::string source, output;
            if (!splitLink(input.text, source, output)) return false;
            const auto it = renamed.find(source);
            if (it == renamed.end()) return true;
            input.text = it->second + "." + output;
            return false;
        });
    changed();
    return names;
}

// ---- Preview -----------------------------------------------------------------------------

bool PcgPreviewClock::start(double now, bool running) {
    if (!m_wanted || running || now - m_started < kInterval) return false;
    m_wanted = false;
    m_started = now;
    return true;
}

std::vector<PcgAttributeStats> pcgAttributeStats(const shockwave::PcgPointSet& set) {
    std::vector<PcgAttributeStats> stats;
    if (set.points.empty()) return stats;
    const auto add = [&](const std::string& name, auto&& value) {
        PcgAttributeStats each{name, value(0), value(0), 0.0f};
        double sum = 0.0;
        for (size_t i = 0; i < set.size(); ++i) {
            const float v = value(i);
            each.min = std::min(each.min, v);
            each.max = std::max(each.max, v);
            sum += static_cast<double>(v);
        }
        each.mean = static_cast<float>(sum / static_cast<double>(set.size()));
        stats.push_back(std::move(each));
    };
    add("density", [&](size_t i) { return set.points[i].density; });
    for (const auto& [name, values] : set.attributes) add(name, [&](size_t i) { return values[i]; });
    return stats;
}

}   // namespace editor
