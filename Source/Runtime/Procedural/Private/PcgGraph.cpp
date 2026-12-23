// Values and the .swpcg text format.
#include <Procedural/PcgGraph.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <sstream>

namespace shockwave {

namespace {
constexpr const char* kTypes[] = {"Points", "Spline", "Float", "Int", "Bool", "Vec3", "String", "Asset"};

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// Every number in text, at most count of them.
bool parseFloats(std::string_view text, float* out, size_t count, size_t& read) {
    read = 0;
    text = trim(text);
    while (!text.empty() && read < count) {
        float value = 0;
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc{} || !std::isfinite(value)) return false;
        const auto used = static_cast<size_t>(end - text.data());
        if (used < text.size() && !std::isspace(static_cast<unsigned char>(text[used]))) return false;
        out[read++] = value;
        text = trim(text.substr(used));
    }
    return text.empty();
}

std::string quote(std::string_view text) {
    std::ostringstream out;
    out << std::quoted(std::string(text));
    return out.str();
}

std::string formatFloat(float f) {
    char buffer[32];
    const auto [end, ec] = std::to_chars(buffer, buffer + sizeof(buffer), f);
    return ec == std::errc{} ? std::string(buffer, end) : std::string("0");
}

bool identifier(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(
        s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

// Calls fn(index, character) for every character outside quotes.
template <class Fn>
void outsideQuotes(std::string_view text, Fn&& fn) {
    bool quoted = false, escaped = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
        } else if (c == '"') {
            quoted = true;
        } else {
            fn(i, c);
        }
    }
}

// Splits "text   # comment"; a # inside quotes is text.
std::string_view withoutComment(std::string_view line, std::string_view& comment) {
    size_t at = std::string_view::npos;
    outsideQuotes(line, [&](size_t i, char c) {
        if (c == '#' && at == std::string_view::npos) at = i;
    });
    comment = at == std::string_view::npos ? std::string_view() : trim(line.substr(at + 1));
    return trim(line.substr(0, at));
}
}   // namespace

const char* pcgTypeName(PcgType type) {
    const auto index = static_cast<size_t>(type);
    return index < std::size(kTypes) ? kTypes[index] : "?";
}

bool parsePcgType(std::string_view name, PcgType& type) {
    for (size_t i = 0; i < std::size(kTypes); ++i) {
        if (name != kTypes[i]) continue;
        type = static_cast<PcgType>(i);
        return true;
    }
    return false;
}

bool pcgLiteral(PcgType type) { return type != PcgType::Points && type != PcgType::Spline; }

bool parsePcgValue(std::string_view text, PcgType type, bool range, PcgValue& value, std::string& error) {
    text = trim(text);
    value = {};
    value.type = type;
    auto fail = [&](const char* expected) {
        error = "'" + std::string(text) + "' isn't " + expected;
        return false;
    };
    float f[6] = {};
    size_t read = 0;
    switch (type) {
    case PcgType::Points:
    case PcgType::Spline: error = std::string(pcgTypeName(type)) + " can only come from another node"; return false;
    case PcgType::Bool:
        if (text != "true" && text != "false" && text != "1" && text != "0") return fail("true or false");
        value.i = text == "true" || text == "1" ? 1 : 0;
        return true;
    case PcgType::Int: {
        const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value.i);
        if (ec != std::errc{} || end != text.data() + text.size()) return fail("a whole number");
        return true;
    }
    case PcgType::Float:
        if (!parseFloats(text, f, range ? 2 : 1, read) || read == 0)
            return fail(range ? "a number, or two (from to)" : "a number");
        value.low.x = f[0];
        value.high.x = read == 2 ? f[1] : f[0];
        break;
    case PcgType::Vec3:
        if (!parseFloats(text, f, range ? 6 : 3, read) || (read != 3 && read != 6))
            return fail(range ? "three numbers (x y z), or six (from to)" : "three numbers (x y z)");
        value.low = {f[0], f[1], f[2]};
        value.high = read == 6 ? glm::vec3(f[3], f[4], f[5]) : value.low;
        break;
    case PcgType::String:
    case PcgType::Asset: {
        std::istringstream in{std::string(text)};
        if (text.empty() || text.front() != '"' || !(in >> std::quoted(value.text))) return fail("quoted text");
        in >> std::ws;
        if (in.peek() != std::istringstream::traits_type::eof()) return fail("quoted text");
        return true;
    }
    }
    for (int axis = 0; axis < 3; ++axis) {
        if (value.low[axis] <= value.high[axis]) continue;
        error = "'" + std::string(text) + "' goes from high to low";
        return false;
    }
    return true;
}

std::string formatPcgValue(const PcgValue& value, bool range) {
    auto vec3 = [](const glm::vec3& v) { return formatFloat(v.x) + " " + formatFloat(v.y) + " " + formatFloat(v.z); };
    switch (value.type) {
    case PcgType::Points:
    case PcgType::Spline: return "";
    case PcgType::Bool: return value.i ? "true" : "false";
    case PcgType::Int: return std::to_string(value.i);
    case PcgType::Float: return formatFloat(value.low.x) + (range ? " " + formatFloat(value.high.x) : "");
    case PcgType::Vec3: return vec3(value.low) + (range ? " " + vec3(value.high) : "");
    case PcgType::String:
    case PcgType::Asset: return quote(value.text);
    }
    return "";
}

std::vector<std::pair<std::string, std::string>> parsePcgParams(std::string_view text) {
    std::vector<std::pair<std::string, std::string>> result;
    auto add = [&](std::string_view item) {
        size_t equals = std::string_view::npos;
        outsideQuotes(item, [&](size_t i, char c) {
            if (c == '=' && equals == std::string_view::npos) equals = i;
        });
        const std::string_view name = trim(item.substr(0, equals));
        const std::string_view value = equals == std::string_view::npos ? "" : trim(item.substr(equals + 1));
        if (!name.empty()) result.emplace_back(name, value);
    };
    size_t begin = 0;
    outsideQuotes(text, [&](size_t i, char c) {
        if (c != ';') return;
        add(text.substr(begin, i - begin));
        begin = i + 1;
    });
    add(text.substr(begin));
    return result;
}

std::string formatPcgParams(const std::vector<std::pair<std::string, std::string>>& params) {
    std::string out;
    for (const auto& [name, value] : params) {
        if (!out.empty()) out += "; ";
        out += name + "=" + value;
    }
    return out;
}

bool parsePcg(std::istream& in, const std::string& file, PcgDocument& document, std::string& error) {
    PcgDocument result;
    std::string line;
    int number = 0;
    bool header = false, inEditor = false, started = false;
    PcgDocument::Node* node = nullptr;
    auto fail = [&](const std::string& message) {
        error = file + ":" + std::to_string(number) + ": " + message;
        return false;
    };
    auto findNode = [&](std::string_view name) {
        return std::find_if(result.nodes.begin(), result.nodes.end(), [&](const auto& n) { return n.name == name; });
    };
    auto named = [](const auto& list, std::string_view name) {
        return std::any_of(list.begin(), list.end(), [&](const auto& each) { return each.name == name; });
    };
    while (std::getline(in, line)) {
        ++number;
        std::string_view comment;
        const std::string_view text = withoutComment(line, comment);
        if (text.empty()) {
            if (header && !started && !comment.empty())
                result.description += (result.description.empty() ? "" : "\n") + std::string(comment);
            continue;
        }
        std::istringstream row{std::string(text)};
        std::string keyword;
        row >> keyword;
        auto rest = [&] {
            std::string s;
            std::getline(row, s);
            return std::string(trim(s));
        };
        if (!header) {
            int version = 0;
            if (keyword != "shockwave_pcg" || !(row >> version)) return fail("expected shockwave_pcg 1 first");
            if (version != 1) return fail("unsupported procedural graph version " + std::to_string(version));
            if (!rest().empty()) return fail("unexpected text after shockwave_pcg 1");
            header = true;
            continue;
        }
        if (inEditor) {
            if (keyword == "end") {
                inEditor = false;
                continue;
            }
            if (keyword == "@note") {
                std::string name, note;
                if (!(row >> name >> std::quoted(note)) || !rest().empty())
                    return fail("@note lines are: @note <node> \"text\"");
                const auto found = findNode(name);
                if (found == result.nodes.end()) return fail("@note names unknown node '" + name + "'");
                found->note = std::move(note);
                continue;
            }
            const auto found = findNode(keyword);
            if (found == result.nodes.end()) return fail("the editor block places unknown node '" + keyword + "'");
            float xy[2];
            size_t read = 0;
            if (!parseFloats(rest(), xy, 2, read) || read != 2) return fail("editor lines are: <node> <x> <y>");
            found->position = {xy[0], xy[1]};
            found->placed = true;
            continue;
        }
        if (keyword == "param") {
            node = nullptr;
            PcgDocument::Param param;
            std::string type;
            if (!(row >> param.name >> type)) return fail("param lines are: param <name> <Type> <default>");
            if (!identifier(param.name) || param.name == "true" || param.name == "false")
                return fail("'" + param.name + "' isn't a param name (letters, digits, _)");
            if (!parsePcgType(type, param.type)) return fail("unknown type '" + type + "'");
            if (!pcgLiteral(param.type)) return fail("a param can't be " + type);
            if (named(result.params, param.name)) return fail("param '" + param.name + "' is declared twice");
            if (named(result.inputs, param.name)) return fail("'" + param.name + "' is an input already");
            param.value = rest();
            if (param.type == PcgType::Float || param.type == PcgType::Int) {
                if (const size_t at = param.value.find("range"); at != std::string::npos) {
                    float ends[2];
                    size_t read = 0;
                    if (!parseFloats(std::string_view(param.value).substr(at + 5), ends, 2, read) || read != 2 ||
                        ends[0] >= ends[1])
                        return fail("a param's range is two numbers, from low to high: range 0 1");
                    param.hasRange = true;
                    param.range = {ends[0], ends[1]};
                    param.value = std::string(trim(std::string_view(param.value).substr(0, at)));
                }
            }
            param.comment = std::string(comment);
            param.line = number;
            result.params.push_back(std::move(param));
        } else if (keyword == "input" || keyword == "output") {
            node = nullptr;
            const bool output = keyword == "output";
            const std::string lines = output ? "output lines are: output <name> <Type> = <node>.<pin>"
                                             : "input lines are: input <name> <Type>";
            PcgDocument::Port port;
            std::string type;
            if (!(row >> port.name >> type)) return fail(lines);
            if (!identifier(port.name) || port.name == "true" || port.name == "false")
                return fail("'" + port.name + "' isn't an " + keyword + " name (letters, digits, _)");
            if (!parsePcgType(type, port.type)) return fail("unknown type '" + type + "'");
            auto& ports = output ? result.outputs : result.inputs;
            if (named(ports, port.name)) return fail(keyword + " '" + port.name + "' is declared twice");
            if (!output && named(result.params, port.name)) return fail("'" + port.name + "' is a param already");
            port.source = rest();
            if (!port.source.empty()) {
                if (!output || port.source[0] != '=') return fail(lines);
                port.source = std::string(trim(std::string_view(port.source).substr(1)));
                const size_t dot = port.source.find('.');
                if (dot == std::string::npos || !identifier(std::string_view(port.source).substr(0, dot)) ||
                    !identifier(std::string_view(port.source).substr(dot + 1)))
                    return fail(lines);
            }
            port.comment = std::string(comment);
            port.line = number;
            ports.push_back(std::move(port));
        } else if (keyword == "node") {
            PcgDocument::Node next;
            if (!(row >> next.name >> next.type)) return fail("node lines are: node <name> <Type>");
            const std::string graph = rest();
            if (next.type == kPcgGraphNode) {
                PcgValue path;
                std::string why;
                if (!parsePcgValue(graph, PcgType::Asset, false, path, why))
                    return fail("a graph's node lines are: node <name> Graph \"<file>.swpcg\"");
                next.graph = path.text;
            } else if (!graph.empty()) {
                return fail("node lines are: node <name> <Type>");
            }
            if (!identifier(next.name)) return fail("'" + next.name + "' isn't a node name (letters, digits, _)");
            if (findNode(next.name) != result.nodes.end()) return fail("node '" + next.name + "' is defined twice");
            next.line = number;
            result.nodes.push_back(std::move(next));
            node = &result.nodes.back();
        } else if (keyword == "in") {
            if (!node) return fail("'in' belongs under a node");
            const std::string assignment = rest();
            const size_t equals = assignment.find('=');
            if (equals == std::string::npos) return fail("in lines are: in <pin> = <value, param or node.pin>");
            PcgDocument::Input input;
            input.pin = std::string(trim(std::string_view(assignment).substr(0, equals)));
            input.text = std::string(trim(std::string_view(assignment).substr(equals + 1)));
            input.line = number;
            if (!identifier(input.pin)) return fail("'" + input.pin + "' isn't a pin name");
            if (input.text.empty()) return fail("pin '" + input.pin + "' has nothing after =");
            if (std::any_of(
                    node->inputs.begin(), node->inputs.end(), [&](const auto& i) { return i.pin == input.pin; }))
                return fail("pin '" + input.pin + "' is given twice");
            node->inputs.push_back(std::move(input));
        } else if (keyword == "editor") {
            node = nullptr;
            inEditor = true;
        } else {
            return fail("unknown line '" + keyword + "' (expected param, input, output, node, in or editor)");
        }
        started = true;
    }
    if (in.bad()) return fail("error reading the file");
    if (!header) {
        number = 1;
        return fail("expected shockwave_pcg 1 first");
    }
    if (inEditor) return fail("the editor block has no end");
    document = std::move(result);
    error.clear();
    return true;
}

bool parsePcgText(std::string_view text, const std::string& file, PcgDocument& document, std::string& error) {
    std::istringstream in{std::string(text)};
    return parsePcg(in, file, document, error);
}

void writePcg(std::ostream& out, const PcgDocument& document) {
    out << "shockwave_pcg 1\n";
    std::istringstream lines(document.description);
    for (std::string line; std::getline(lines, line);) out << "# " << line << "\n";
    if (!document.params.empty()) out << "\n";
    for (const auto& param : document.params) {
        out << "param " << param.name << " " << pcgTypeName(param.type);
        if (!param.value.empty()) out << " " << param.value;
        if (param.hasRange) out << " range " << formatFloat(param.range.x) << " " << formatFloat(param.range.y);
        if (!param.comment.empty()) out << "   # " << param.comment;
        out << "\n";
    }
    if (!document.inputs.empty() || !document.outputs.empty()) out << "\n";
    for (const auto* ports : {&document.inputs, &document.outputs})
        for (const auto& port : *ports) {
            out << (ports == &document.inputs ? "input " : "output ") << port.name << " " << pcgTypeName(port.type);
            if (!port.source.empty()) out << " = " << port.source;
            if (!port.comment.empty()) out << "   # " << port.comment;
            out << "\n";
        }
    for (const auto& node : document.nodes) {
        out << "\nnode " << node.name << " " << node.type;
        if (node.type == kPcgGraphNode) out << " " << quote(node.graph);
        out << "\n";
        for (const auto& input : node.inputs) out << "  in " << input.pin << " = " << input.text << "\n";
    }
    // Positions last, so moving nodes in the editor doesn't touch the logic above.
    if (std::none_of(
            document.nodes.begin(), document.nodes.end(), [](const auto& n) { return n.placed || !n.note.empty(); }))
        return;
    out << "\neditor\n";
    for (const auto& node : document.nodes)
        if (node.placed)
            out << "  " << node.name << " " << formatFloat(node.position.x) << " " << formatFloat(node.position.y)
                << "\n";
    for (const auto& node : document.nodes)
        if (!node.note.empty()) out << "  @note " << node.name << " " << quote(node.note) << "\n";
    out << "end\n";
}

}   // namespace shockwave
