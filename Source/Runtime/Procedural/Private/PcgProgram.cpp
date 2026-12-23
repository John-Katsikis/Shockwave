// The compiler, and the library that keeps compiled graphs.
#include <Procedural/PcgProgram.h>

#include <Core/SafePath.h>
#include <Engine/Prefab.h>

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

std::shared_ptr<const PcgProgram> compilePcg(
    const PcgDocument& document, std::string path, const std::filesystem::path& content,
    std::vector<PcgProblem>& problems) {
    bool ok = true;
    auto fail = [&](int line, std::string message) {
        problems.push_back({line, std::move(message), false});
        ok = false;
    };
    auto program = std::make_shared<PcgProgram>();
    program->path = std::move(path);
    program->nodeVersion = pcgNodeVersion();
    const size_t count = document.nodes.size();
    if (count > PcgProgram::kMaxNodes) {
        fail(
            document.nodes[PcgProgram::kMaxNodes].line,
            "a graph can have at most " + std::to_string(PcgProgram::kMaxNodes) + " nodes");
        return nullptr;
    }

    for (const auto& param : document.params) {
        PcgProgram::Param made;
        made.name = param.name;
        made.comment = param.comment;
        made.line = param.line;
        made.value.type = param.type;
        std::string error;
        if (!param.value.empty() && !parsePcgValue(param.value, param.type, false, made.value, error))
            fail(param.line, "param '" + param.name + "': " + error);
        program->params.push_back(std::move(made));
    }

    // What every node is, and where its inputs come from.
    struct Wire {
        size_t node = SIZE_MAX, pin = 0;   // SIZE_MAX: not a wire
    };
    std::vector<std::shared_ptr<const PcgNodeDesc>> types(count);
    std::vector<std::vector<PcgProgram::Input>> inputs(count);
    std::vector<std::vector<Wire>> wires(count);
    std::map<std::string, size_t, std::less<>> byName;
    for (size_t n = 0; n < count; ++n) {
        const auto& node = document.nodes[n];
        byName.emplace(node.name, n);
        types[n] = findPcgNode(node.type);
        if (!types[n]) {
            const std::string closest = closestNode(node.type);
            fail(
                node.line,
                "unknown node type '" + node.type + "'" + (closest.empty() ? "" : "; did you mean " + closest + "?"));
        }
    }
    std::vector<bool> paramUsed(program->params.size());
    for (size_t n = 0; n < count; ++n) {
        if (!types[n]) continue;
        const auto& node = document.nodes[n];
        const std::vector<PcgPinDesc>& pins = types[n]->inputs;
        inputs[n].resize(pins.size());
        wires[n].resize(pins.size());
        std::vector<bool> given(pins.size());
        for (const auto& input : node.inputs) {
            const size_t p = pinIndex(pins, input.pin);
            const std::string where = "node '" + node.name + "', pin '" + input.pin + "': ";
            if (p == pins.size()) {
                fail(input.line, node.type + " has no input '" + input.pin + "' (it has " + pinNames(pins) + ")");
                continue;
            }
            given[p] = true;
            const PcgPinDesc& pin = pins[p];
            PcgProgram::Input& made = inputs[n][p];
            // A type going into this pin; only Int converts.
            auto accepts = [&](PcgType from, const std::string& source) {
                if (from == pin.type) return true;
                if (from == PcgType::Int && pin.type == PcgType::Float) {
                    made.toFloat = true;
                    return true;
                }
                std::string message =
                    where + source + " is " + pcgTypeName(from) + ", and the pin takes " + pcgTypeName(pin.type);
                if (from == PcgType::Points && pcgLiteral(pin.type))
                    message += ": one value for the whole set. Use an attribute for a value per point";
                fail(input.line, message);
                return false;
            };
            const size_t dot = input.text.find('.');
            const std::string_view text = input.text;
            if (dot != std::string_view::npos && isWord(text.substr(0, dot)) && isWord(text.substr(dot + 1))) {
                const auto source = byName.find(text.substr(0, dot));
                if (source == byName.end()) {
                    fail(input.line, where + "there's no node '" + std::string(text.substr(0, dot)) + "'");
                    continue;
                }
                if (!types[source->second]) continue;   // already reported
                const auto& outputs = types[source->second]->outputs;
                const size_t o = pinIndex(outputs, text.substr(dot + 1));
                if (o == outputs.size()) {
                    fail(
                        input.line, where + "'" + source->first + "' has no output '" +
                                        std::string(text.substr(dot + 1)) + "' (it has " + pinNames(outputs) + ")");
                    continue;
                }
                if (accepts(outputs[o].type, "'" + input.text + "'")) {
                    made.kind = PcgProgram::Input::Kind::Slot;
                    wires[n][p] = {source->second, o};
                }
                continue;
            }
            if (isWord(text) && text != "true" && text != "false") {
                const PcgProgram::Param* found = program->findParam(text);
                if (!found) {
                    fail(input.line, where + "there's no param '" + input.text + "'");
                    continue;
                }
                const auto index = static_cast<size_t>(found - program->params.data());
                paramUsed[index] = true;
                if (!accepts(found->value.type, "param '" + input.text + "'")) continue;
                PcgProgram::Param& param = program->params[index];
                made.kind = PcgProgram::Input::Kind::Param;
                made.index = static_cast<uint32_t>(index);
                std::string error;
                if (pin.type == PcgType::Asset && pin.asset != AssetKind::Other) {
                    if (param.asset != AssetKind::Other && param.asset != pin.asset)
                        fail(
                            input.line, where + "param '" + param.name + "' is already used as a " +
                                            assetKindName(param.asset) + ", and this needs a " +
                                            assetKindName(pin.asset));
                    param.asset = pin.asset;
                }
                if (pin.type == PcgType::String && !checkOption(pin, param.value, error))
                    fail(input.line, where + error);
                continue;
            }
            PcgValue value;
            std::string error;
            if (!parsePcgValue(text, pin.type, pin.range, value, error) || !checkOption(pin, value, error) ||
                (pin.type == PcgType::Asset && !checkAsset(value.text, pin.asset, content, error))) {
                fail(input.line, where + error);
                continue;
            }
            made.kind = PcgProgram::Input::Kind::Constant;
            made.index = static_cast<uint32_t>(program->constants.size());
            program->constants.push_back(std::move(value));
        }
        for (size_t p = 0; p < pins.size(); ++p) {
            if (given[p]) continue;
            if (pins[p].required) {
                fail(node.line, "node '" + node.name + "' needs its input '" + pins[p].name + "'");
            } else if (!pins[p].defaultValue.empty()) {
                PcgValue value;
                std::string error;
                if (!parsePcgValue(pins[p].defaultValue, pins[p].type, pins[p].range, value, error)) {
                    fail(node.line, node.type + "'s default for '" + pins[p].name + "': " + error);
                    continue;
                }
                inputs[n][p].kind = PcgProgram::Input::Kind::Constant;
                inputs[n][p].index = static_cast<uint32_t>(program->constants.size());
                program->constants.push_back(std::move(value));
            }
        }
    }
    for (size_t i = 0; i < program->params.size(); ++i) {
        const PcgProgram::Param& param = program->params[i];
        std::string error;
        if (param.value.type == PcgType::Asset && paramUsed[i] &&
            !checkAsset(param.value.text, param.asset, content, error))
            fail(param.line, "param '" + param.name + "': " + error);
        if (!paramUsed[i]) problems.push_back({param.line, "param '" + param.name + "' isn't used", true});
    }

    // Kahn's order; ties go to the node written first, so the order is the file's own.
    std::vector<size_t> waiting(count), order;
    for (size_t n = 0; n < count; ++n)
        for (const Wire& wire : wires[n]) waiting[n] += wire.node != SIZE_MAX;
    std::vector<bool> done(count);
    while (order.size() < count) {
        size_t next = 0;
        while (next < count && (done[next] || waiting[next] > 0)) ++next;
        if (next == count) break;
        done[next] = true;
        order.push_back(next);
        for (size_t n = 0; n < count; ++n)
            for (const Wire& wire : wires[n])
                if (wire.node == next) --waiting[n];
    }
    if (order.size() < count) {
        // Only the loop itself: nodes after it wait too, but every one in it feeds another.
        std::vector<bool> loop(count);
        for (size_t n = 0; n < count; ++n) loop[n] = !done[n];
        for (bool changed = true; changed;) {
            changed = false;
            for (size_t n = 0; n < count; ++n) {
                if (!loop[n]) continue;
                bool feeds = false;
                for (size_t m = 0; m < count; ++m)
                    for (const Wire& wire : wires[m]) feeds = feeds || (loop[m] && wire.node == n);
                if (feeds) continue;
                loop[n] = false;
                changed = true;
            }
        }
        std::string names;
        int line = 0;
        for (size_t n = 0; n < count; ++n) {
            if (!loop[n]) continue;
            names += (names.empty() ? "" : ", ") + document.nodes[n].name;
            if (line == 0) line = document.nodes[n].line;
        }
        fail(line, "these nodes feed each other in a loop: " + names);
    }
    if (!ok) return nullptr;

    std::vector<bool> used(count);
    bool anyOutput = false;
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        used[*it] = used[*it] || types[*it]->output;
        anyOutput = anyOutput || types[*it]->output;
        if (!used[*it]) continue;
        for (const Wire& wire : wires[*it])
            if (wire.node != SIZE_MAX) used[wire.node] = true;
    }
    if (!anyOutput)
        problems.push_back({1, "the graph has no output node, so it places nothing", true});
    else
        for (size_t n = 0; n < count; ++n)
            if (!used[n])
                problems.push_back(
                    {document.nodes[n].line,
                     "node '" + document.nodes[n].name + "' leads to no output, so it isn't run", true});

    // Slots, free again after their last reader.
    std::vector<std::vector<uint32_t>> slotOf(count);
    std::vector<std::vector<size_t>> lastRead(count);
    for (size_t n = 0; n < count; ++n) lastRead[n].assign(types[n]->outputs.size(), SIZE_MAX);
    for (size_t at = 0; at < order.size(); ++at)
        for (const Wire& wire : wires[order[at]])
            if (wire.node != SIZE_MAX) lastRead[wire.node][wire.pin] = at;
    std::vector<uint32_t> freeSlots;
    std::vector<std::vector<uint32_t>> freedAt(order.size());
    for (size_t at = 0; at < order.size(); ++at) {
        const size_t n = order[at];
        PcgProgram::Step step;
        step.node = types[n];
        step.name = document.nodes[n].name;
        step.line = document.nodes[n].line;
        step.key = n + 1;
        step.used = used[n];
        step.inputs = std::move(inputs[n]);
        for (size_t p = 0; p < step.inputs.size(); ++p)
            if (wires[n][p].node != SIZE_MAX) step.inputs[p].index = slotOf[wires[n][p].node][wires[n][p].pin];
        for (size_t o = 0; o < types[n]->outputs.size(); ++o) {
            uint32_t slot = program->slots;
            if (freeSlots.empty()) {
                ++program->slots;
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
        program->steps.push_back(std::move(step));
    }
    return program;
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
            if (!ec && modified == entry.modified) continue;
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
