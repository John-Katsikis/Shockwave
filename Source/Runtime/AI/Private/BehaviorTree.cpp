// Behaviour tree files (.swbt): parsing, the action and condition registry, and argument
// helpers. Running a tree is in AIBrains.cpp; the built-in leaves in AIBuiltinLeaves.cpp.
// See BehaviorTree.h and docs/AI.md#behaviour-trees.
#include <AI/BehaviorTree.h>

#include "AIBuiltinLeaves.h"

#include <AI/AIComponents.h>
#include <AI/AIWorld.h>

#include <Engine/Hierarchy.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace shockwave {

const char* aiArgumentKindName(AIArgumentKind kind) {
    switch (kind) {
    case AIArgumentKind::Number: return "number";
    case AIArgumentKind::Text: return "text";
    case AIArgumentKind::Position: return "position";
    case AIArgumentKind::Value: return "value";
    case AIArgumentKind::Any: return "any";
    }
    return "?";
}

const char* aiValueTypeName(AIValueType type) {
    switch (type) {
    case AIValueType::Int: return "int";
    case AIValueType::Float: return "float";
    case AIValueType::Bool: return "bool";
    case AIValueType::Vec3: return "vec3";
    case AIValueType::Entity: return "entity";
    }
    return "?";
}

const char* aiNodeKindName(AINodeKind kind) {
    switch (kind) {
    case AINodeKind::Selector: return "selector";
    case AINodeKind::Sequence: return "sequence";
    case AINodeKind::Parallel: return "parallel";
    case AINodeKind::Invert: return "invert";
    case AINodeKind::Cooldown: return "cooldown";
    case AINodeKind::Repeat: return "repeat";
    case AINodeKind::Timeout: return "timeout";
    case AINodeKind::Condition: return "condition";
    case AINodeKind::Action: return "action";
    }
    return "?";
}

// ---- Registry --------------------------------------------------------------------------------

namespace {

struct Leaf {
    std::vector<AIArgumentKind> args;
    AIActionFn action = nullptr;
    AIConditionFn condition = nullptr;
    uint64_t token = 0;
    bool builtin = false;
};

struct Registry {
    std::mutex mutex;
    std::map<std::string, Leaf, std::less<>> actions, conditions;
    uint64_t nextToken = 1;
    uint64_t version = 1;
};

Registry& registry() {
    static Registry r;
    static std::once_flag builtins;
    std::call_once(builtins, [] {
        // Registered straight into the maps: registerAI* would lock and call registry() again.
        ai::forEachBuiltinLeaf(
            [&](const char* name, std::vector<AIArgumentKind> args, AIActionFn action, AIConditionFn condition) {
                Leaf leaf{std::move(args), action, condition, 0, true};
                (condition ? r.conditions : r.actions)[name] = std::move(leaf);
            });
    });
    return r;
}

uint64_t
add(bool condition, std::string name, std::vector<AIArgumentKind> args, AIActionFn action, AIConditionFn test) {
    Registry& r = registry();
    std::lock_guard lock(r.mutex);
    const uint64_t token = r.nextToken++;
    (condition ? r.conditions : r.actions)[std::move(name)] = Leaf{std::move(args), action, test, token, false};
    ++r.version;
    return token;
}

void remove(bool condition, std::string_view name, uint64_t token) {
    Registry& r = registry();
    std::lock_guard lock(r.mutex);
    auto& map = condition ? r.conditions : r.actions;
    const auto it = map.find(name);
    if (it == map.end() || it->second.token != token || it->second.builtin) return;
    map.erase(it);
    ++r.version;
}

}   // namespace

uint64_t registerAIAction(std::string name, std::vector<AIArgumentKind> args, AIActionFn fn) {
    return add(false, std::move(name), std::move(args), fn, nullptr);
}
uint64_t registerAICondition(std::string name, std::vector<AIArgumentKind> args, AIConditionFn fn) {
    return add(true, std::move(name), std::move(args), nullptr, fn);
}
void unregisterAIAction(std::string_view name, uint64_t token) { remove(false, name, token); }
void unregisterAICondition(std::string_view name, uint64_t token) { remove(true, name, token); }

uint64_t aiRegistryVersion() {
    Registry& r = registry();
    std::lock_guard lock(r.mutex);
    return r.version;
}

std::vector<AILeafInfo> aiLeaves() {
    Registry& r = registry();
    std::lock_guard lock(r.mutex);
    std::vector<AILeafInfo> out;
    for (const auto& [name, leaf] : r.conditions) out.push_back({name, leaf.args, true, leaf.builtin});
    for (const auto& [name, leaf] : r.actions) out.push_back({name, leaf.args, false, leaf.builtin});
    return out;
}

// ---- Arguments --------------------------------------------------------------------------------

double AIActionCall::number(size_t i) const {
    if (i >= args.size()) return 0;
    const AIArgument& a = args[i];
    if (a.value >= 0 && size_t(a.value) < values.size()) return values[size_t(a.value)].number;
    return a.number;
}

std::string_view AIActionCall::text(size_t i) const { return i < args.size() ? std::string_view(args[i].text) : ""; }

AIValue* AIActionCall::value(size_t i) const {
    if (i >= args.size() || args[i].value < 0 || size_t(args[i].value) >= values.size()) return nullptr;
    return &values[size_t(args[i].value)];
}

std::optional<glm::vec3> AIActionCall::position(size_t i) const {
    if (i >= args.size()) return std::nullopt;
    const AIArgument& a = args[i];
    auto at = [&](Entity e) -> std::optional<glm::vec3> {
        if (!e.valid() || !world.alive(e)) return std::nullopt;
        return glm::vec3(worldMatrix(world, e)[3]);
    };
    const AIMemory* memory = world.get<AIMemory>(agent);
    switch (a.builtin) {
    case AIArgument::Builtin::Self: return at(agent);
    case AIArgument::Builtin::Target: return memory ? at(memory->target) : std::nullopt;
    case AIArgument::Builtin::LastKnown:
        if (memory && (memory->target.valid() || memory->awareness > 0)) return memory->lastKnown;
        return std::nullopt;
    case AIArgument::Builtin::None: break;
    }
    if (const AIValue* v = value(i); v && v->set) {
        if (v->type == AIValueType::Vec3) return v->vector;
        if (v->type == AIValueType::Entity) return at(v->entity);
    }
    return std::nullopt;
}

void AIActionCall::storePosition(const glm::vec3& p) const {
    if (store < 0 || size_t(store) >= values.size()) return;
    AIValue& v = values[size_t(store)];
    if (v.type != AIValueType::Vec3) return;
    v.vector = p;
    v.set = true;
}

// ---- Parsing ----------------------------------------------------------------------------------

namespace {

struct Token {
    std::string text;
    bool quoted = false;
};

// Words and "quoted strings", up to a # outside quotes. False on an unclosed quote.
bool tokenize(std::string_view line, std::vector<Token>& out) {
    out.clear();
    size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
        } else if (c == '#') {
            break;
        } else if (c == '"') {
            const size_t end = line.find('"', i + 1);
            if (end == std::string_view::npos) return false;
            out.push_back({std::string(line.substr(i + 1, end - i - 1)), true});
            i = end + 1;
        } else {
            size_t end = i;
            while (end < line.size() && line[end] != ' ' && line[end] != '\t' && line[end] != '\r' && line[end] != '#')
                ++end;
            out.push_back({std::string(line.substr(i, end - i)), false});
            i = end;
        }
    }
    return true;
}

bool toNumber(const std::string& s, double& out) {
    if (s.empty()) return false;
    const char* first = s.data();
    if (*first == '+') ++first;
    const auto [ptr, ec] = std::from_chars(first, s.data() + s.size(), out);
    return ec == std::errc() && ptr == s.data() + s.size() && std::isfinite(out);
}

bool parseKind(const std::string& word, AINodeKind& kind) {
    static const std::pair<const char*, AINodeKind> kinds[] = {
        {"selector", AINodeKind::Selector}, {"sequence", AINodeKind::Sequence},   {"parallel", AINodeKind::Parallel},
        {"invert", AINodeKind::Invert},     {"cooldown", AINodeKind::Cooldown},   {"repeat", AINodeKind::Repeat},
        {"timeout", AINodeKind::Timeout},   {"condition", AINodeKind::Condition}, {"action", AINodeKind::Action},
    };
    for (const auto& [name, k] : kinds)
        if (word == name) {
            kind = k;
            return true;
        }
    return false;
}

bool composite(AINodeKind k) {
    return k == AINodeKind::Selector || k == AINodeKind::Sequence || k == AINodeKind::Parallel;
}
bool decorator(AINodeKind k) {
    return k == AINodeKind::Invert || k == AINodeKind::Cooldown || k == AINodeKind::Repeat || k == AINodeKind::Timeout;
}

}   // namespace

bool parseAITree(std::string_view text, const std::string& path, AITree& tree, std::vector<Diagnostic>& problems) {
    tree = AITree{};
    tree.path = path;
    const size_t before = problems.size();
    auto problem = [&](int line, std::string code, std::string message) {
        Diagnostic d;
        d.code = std::move(code);
        d.file = path;
        d.line = line;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    std::vector<Token> tokens;
    std::vector<int> open;   // by depth
    bool header = false, rooted = false;
    int lineNumber = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNumber;
        if (!tokenize(line, tokens)) {
            problem(lineNumber, "AITreeSyntax", "a quoted string isn't closed");
            continue;
        }
        if (tokens.empty()) {
            if (end == text.size()) break;
            continue;
        }
        size_t indent = 0;
        while (indent < line.size() && line[indent] == ' ') ++indent;
        if (indent < line.size() && line[indent] == '\t') {
            problem(lineNumber, "AITreeIndent", "indent with spaces, two per level, not tabs");
            continue;
        }
        const std::string& word = tokens[0].text;
        if (!header) {
            if (word != "swbt" || tokens.size() != 2 || tokens[1].text != "1") {
                problem(lineNumber, "AITreeHeader", "the first line must be: swbt 1");
                return false;
            }
            header = true;
            continue;
        }
        if (!rooted && indent == 0 && word == "value") {
            // value <name> <type> [default]
            if (tokens.size() < 3) {
                problem(
                    lineNumber, "AITreeSyntax",
                    "value needs a name and a type: value <name> int|float|bool|vec3|entity");
                continue;
            }
            AIValueDecl decl;
            decl.name = tokens[1].text;
            decl.line = lineNumber;
            const std::string& type = tokens[2].text;
            if (type == "int")
                decl.initial.type = AIValueType::Int;
            else if (type == "float")
                decl.initial.type = AIValueType::Float;
            else if (type == "bool")
                decl.initial.type = AIValueType::Bool;
            else if (type == "vec3")
                decl.initial.type = AIValueType::Vec3;
            else if (type == "entity")
                decl.initial.type = AIValueType::Entity;
            else {
                problem(
                    lineNumber, "AITreeSyntax", "unknown value type '" + type + "': int, float, bool, vec3 or entity");
                continue;
            }
            const size_t extra = tokens.size() - 3;
            bool ok = true;
            if (extra > 0) {
                switch (decl.initial.type) {
                case AIValueType::Int:
                case AIValueType::Float:
                    ok = extra == 1 && toNumber(tokens[3].text, decl.initial.number);
                    if (ok && decl.initial.type == AIValueType::Int)
                        decl.initial.number = std::round(decl.initial.number);
                    break;
                case AIValueType::Bool:
                    ok = extra == 1 && (tokens[3].text == "true" || tokens[3].text == "false");
                    decl.initial.number = tokens[3].text == "true" ? 1 : 0;
                    break;
                case AIValueType::Vec3: {
                    double x = 0, y = 0, z = 0;
                    ok = extra == 3 && toNumber(tokens[3].text, x) && toNumber(tokens[4].text, y) &&
                         toNumber(tokens[5].text, z);
                    decl.initial.vector = glm::vec3(float(x), float(y), float(z));
                    break;
                }
                case AIValueType::Entity: ok = false; break;
                }
                decl.initial.set = ok;
            }
            if (!ok) {
                problem(
                    lineNumber, "AITreeSyntax",
                    "value '" + decl.name + "': a " + type + " default is " +
                        (decl.initial.type == AIValueType::Vec3     ? "three numbers"
                         : decl.initial.type == AIValueType::Bool   ? "true or false"
                         : decl.initial.type == AIValueType::Entity ? "not allowed (entities start unset)"
                                                                    : "one number"));
                continue;
            }
            const bool known = std::any_of(
                tree.values.begin(), tree.values.end(), [&](const AIValueDecl& v) { return v.name == decl.name; });
            if (known) {
                problem(lineNumber, "AITreeDuplicateValue", "value '" + decl.name + "' is declared twice");
                continue;
            }
            if (decl.name == "target" || decl.name == "last_known" || decl.name == "self") {
                problem(lineNumber, "AITreeSyntax", "'" + decl.name + "' is a built-in name, not a value");
                continue;
            }
            if (tree.values.size() >= kAITreeMaxValues) {
                problem(lineNumber, "AITreeLimit", "more than 32 values");
                continue;
            }
            tree.values.push_back(std::move(decl));
            continue;
        }
        // A node. The root line starts "root"; every other is indented under it.
        size_t first = 0;
        int depth = 0;
        if (!rooted) {
            if (indent != 0 || word != "root") {
                problem(lineNumber, "AITreeNoRoot", "expected 'root <node>' (after any value lines)");
                return false;
            }
            rooted = true;
            first = 1;
        } else {
            if (indent == 0) {
                problem(lineNumber, "AITreeSyntax", "only one root: every node after it is indented under it");
                continue;
            }
            if (indent % 2 != 0) {
                problem(lineNumber, "AITreeIndent", "indentation is two spaces per level");
                continue;
            }
            depth = int(indent / 2);
            const int parentDepth = tree.nodes.empty() ? -1 : tree.nodes.back().depth;
            if (depth > parentDepth + 1) {
                problem(lineNumber, "AITreeIndent", "indented more than one level below the line above");
                continue;
            }
        }
        if (first >= tokens.size()) {
            problem(lineNumber, "AITreeSyntax", "root needs a node: root selector, root sequence ...");
            continue;
        }
        AINode node;
        node.line = lineNumber;
        node.depth = depth;
        if (!parseKind(tokens[first].text, node.kind)) {
            problem(
                lineNumber, "AITreeUnknownKind",
                "unknown node '" + tokens[first].text +
                    "': selector, sequence, parallel, invert, cooldown, repeat, timeout, condition or action");
            continue;
        }
        const std::vector<Token> rest(tokens.begin() + std::ptrdiff_t(first) + 1, tokens.end());
        bool ok = true;
        switch (node.kind) {
        case AINodeKind::Selector:
        case AINodeKind::Sequence:
        case AINodeKind::Parallel:
            if (rest.size() > 1 || (rest.size() == 1 && !rest[0].quoted)) {
                problem(
                    lineNumber, "AITreeSyntax",
                    std::string(aiNodeKindName(node.kind)) + " takes only an optional \"label\"");
                ok = false;
            } else if (rest.size() == 1) {
                node.label = rest[0].text;
            }
            break;
        case AINodeKind::Invert:
            if (!rest.empty()) {
                problem(lineNumber, "AITreeSyntax", "invert takes nothing after it");
                ok = false;
            }
            break;
        case AINodeKind::Cooldown:
        case AINodeKind::Timeout:
            if (rest.size() != 1 || !toNumber(rest[0].text, node.param) || node.param <= 0) {
                problem(
                    lineNumber, "AITreeSyntax",
                    std::string(aiNodeKindName(node.kind)) + " needs a time in seconds, more than 0");
                ok = false;
            }
            break;
        case AINodeKind::Repeat:
            if (rest.size() > 1 || (rest.size() == 1 && (!toNumber(rest[0].text, node.param) || node.param < 1 ||
                                                         node.param != std::floor(node.param)))) {
                problem(lineNumber, "AITreeSyntax", "repeat takes an optional whole count, 1 or more");
                ok = false;
            }
            break;
        case AINodeKind::Condition:
        case AINodeKind::Action: {
            size_t i = 0;
            if (node.kind == AINodeKind::Condition && i < rest.size() && !rest[i].quoted && rest[i].text == "not") {
                node.negate = true;
                ++i;
            }
            if (i >= rest.size() || rest[i].quoted) {
                problem(lineNumber, "AITreeSyntax", std::string(aiNodeKindName(node.kind)) + " needs a name");
                ok = false;
                break;
            }
            node.label = rest[i++].text;
            for (; i < rest.size(); ++i) {
                const Token& t = rest[i];
                if (node.kind == AINodeKind::Action && !t.quoted && t.text == "store") {
                    if (i + 2 != rest.size()) {
                        problem(lineNumber, "AITreeSyntax", "store comes last: store <value>");
                        ok = false;
                        break;
                    }
                    const std::string& name = rest[i + 1].text;
                    const auto it = std::find_if(
                        tree.values.begin(), tree.values.end(), [&](const AIValueDecl& v) { return v.name == name; });
                    if (it == tree.values.end()) {
                        problem(lineNumber, "AITreeUnknownValue", "store: no value named '" + name + "'");
                        ok = false;
                    } else {
                        node.store = int(it - tree.values.begin());
                    }
                    break;
                }
                AIArgument arg;
                arg.text = t.text;
                if (t.quoted) {
                    arg.kind = AIArgumentKind::Text;
                } else if (toNumber(t.text, arg.number)) {
                    arg.kind = AIArgumentKind::Number;
                } else if (t.text == "target") {
                    arg.builtin = AIArgument::Builtin::Target;
                } else if (t.text == "last_known") {
                    arg.builtin = AIArgument::Builtin::LastKnown;
                } else if (t.text == "self") {
                    arg.builtin = AIArgument::Builtin::Self;
                } else {
                    const auto it = std::find_if(
                        tree.values.begin(), tree.values.end(), [&](const AIValueDecl& v) { return v.name == t.text; });
                    if (it != tree.values.end()) {
                        arg.kind = AIArgumentKind::Value;
                        arg.value = int(it - tree.values.begin());
                    }
                }
                node.args.push_back(std::move(arg));
            }
            break;
        }
        }
        if (!ok) continue;
        if (tree.nodes.size() >= kAITreeMaxNodes) {
            problem(lineNumber, "AITreeLimit", "more than 512 nodes");
            return false;
        }
        if (depth >= kAITreeMaxDepth) {
            problem(lineNumber, "AITreeLimit", "deeper than 32 levels");
            continue;
        }
        // Parent and sibling links: open[d] is the last node at depth d still taking children.
        const int index = int(tree.nodes.size());
        if (depth > 0) {
            node.parent = open[size_t(depth - 1)];
            ++tree.nodes[size_t(node.parent)].children;
        }
        if (size_t(depth) < open.size()) {
            const int previous = open[size_t(depth)];
            if (previous >= 0 && tree.nodes[size_t(previous)].parent == node.parent)
                tree.nodes[size_t(previous)].next = index;
        }
        open.resize(size_t(depth) + 1, -1);
        open[size_t(depth)] = index;
        tree.nodes.push_back(std::move(node));
    }
    if (!header) {
        problem(1, "AITreeHeader", "the first line must be: swbt 1");
        return false;
    }
    if (!rooted) {
        problem(lineNumber, "AITreeNoRoot", "no 'root' line");
        return false;
    }
    for (const AINode& n : tree.nodes) {
        const std::string what = std::string(aiNodeKindName(n.kind));
        if (decorator(n.kind) && n.children != 1)
            problem(
                n.line, "AITreeChildren",
                what + " needs exactly one child, indented under it (it has " + std::to_string(n.children) + ")");
        else if (composite(n.kind) && n.children == 0)
            problem(n.line, "AITreeChildren", what + " needs at least one child, indented under it");
        else if (n.kind == AINodeKind::Parallel && n.children > 64)
            problem(n.line, "AITreeLimit", "parallel has more than 64 children");
        else if ((n.kind == AINodeKind::Condition || n.kind == AINodeKind::Action) && n.children > 0)
            problem(n.line, "AITreeChildren", what + " " + n.label + " can't have children");
    }
    return problems.size() == before;
}

bool resolveAITree(AITree& tree, std::vector<Diagnostic>& problems) {
    Registry& r = registry();
    std::lock_guard lock(r.mutex);
    const size_t before = problems.size();
    auto problem = [&](const AINode& n, std::string code, std::string message) {
        Diagnostic d;
        d.code = std::move(code);
        d.file = tree.path;
        d.line = n.line;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    for (AINode& n : tree.nodes) {
        if (n.kind != AINodeKind::Action && n.kind != AINodeKind::Condition) continue;
        const bool isCondition = n.kind == AINodeKind::Condition;
        const auto& map = isCondition ? r.conditions : r.actions;
        const auto it = map.find(n.label);
        n.action = nullptr;
        n.condition = nullptr;
        if (it == map.end()) {
            const bool other = (isCondition ? r.actions : r.conditions).count(n.label) > 0;
            problem(
                n, isCondition ? "AITreeUnknownCondition" : "AITreeUnknownAction",
                std::string("unknown ") + (isCondition ? "condition" : "action") + " '" + n.label + "'" +
                    (other ? std::string(" (it's ") + (isCondition ? "an action" : "a condition") + ")" : ""));
            continue;
        }
        const Leaf& leaf = it->second;
        std::string usage = n.label;
        for (AIArgumentKind k : leaf.args) usage += std::string(" <") + aiArgumentKindName(k) + ">";
        if (n.args.size() != leaf.args.size()) {
            problem(
                n, "AITreeArguments",
                n.label + " takes " + std::to_string(leaf.args.size()) + " argument" +
                    (leaf.args.size() == 1 ? "" : "s") + ", not " + std::to_string(n.args.size()) + ": " + usage);
            continue;
        }
        bool ok = true;
        for (size_t i = 0; i < n.args.size(); ++i) {
            const AIArgument& a = n.args[i];
            const AIValueType* type = a.value >= 0 ? &tree.values[size_t(a.value)].initial.type : nullptr;
            const bool numeric =
                type && (*type == AIValueType::Int || *type == AIValueType::Float || *type == AIValueType::Bool);
            const bool positional = a.builtin != AIArgument::Builtin::None ||
                                    (type && (*type == AIValueType::Vec3 || *type == AIValueType::Entity));
            bool fits = true;
            std::string code = "AITreeArguments";
            switch (leaf.args[i]) {
            case AIArgumentKind::Number: fits = a.kind == AIArgumentKind::Number || numeric; break;
            case AIArgumentKind::Text: fits = a.builtin == AIArgument::Builtin::None; break;
            case AIArgumentKind::Position:
                fits = positional;
                if (!fits && a.kind == AIArgumentKind::Text && !a.text.empty() && a.value < 0)
                    code = "AITreeUnknownValue";
                break;
            case AIArgumentKind::Value:
                fits = a.kind == AIArgumentKind::Value;
                if (!fits) code = "AITreeUnknownValue";
                break;
            case AIArgumentKind::Any: fits = true; break;
            }
            if (!fits) {
                ok = false;
                problem(
                    n, code,
                    code == "AITreeUnknownValue"
                        ? n.label + ": no value named '" + a.text + "' (declare it: value " + a.text + " <type>)"
                        : n.label + ": argument " + std::to_string(i + 1) + " ('" + a.text + "') must be a " +
                              aiArgumentKindName(leaf.args[i]) + ": " + usage);
            }
        }
        if (ok && leaf.builtin && n.label == "find_position" && n.args[0].text != "flank" &&
            n.args[0].text != "retreat" && n.args[0].text != "search") {
            ok = false;
            problem(n, "AITreeArguments", "find_position takes flank, retreat or search, not '" + n.args[0].text + "'");
        }
        if (ok && leaf.builtin && n.label == "fire" && n.args[0].text != "burst") {
            ok = false;
            problem(n, "AITreeArguments", "fire takes 'burst <shots>', not '" + n.args[0].text + "'");
        }
        if (ok && leaf.builtin && n.label == "role" && n.args[0].text != "assault" && n.args[0].text != "flank" &&
            n.args[0].text != "cover") {
            ok = false;
            problem(n, "AITreeArguments", "role takes assault, flank or cover, not '" + n.args[0].text + "'");
        }
        if (!ok) continue;
        n.action = leaf.action;
        n.condition = leaf.condition;
    }
    tree.registryVersion = r.version;
    return problems.size() == before;
}

bool loadAITree(
    const std::filesystem::path& file, const std::string& path, AITree& tree, std::vector<Diagnostic>& problems) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        Diagnostic d;
        d.code = "AITreeMissing";
        d.file = path;
        d.message = "can't read the behaviour tree " + path;
        problems.push_back(std::move(d));
        tree = AITree{};
        tree.path = path;
        return false;
    }
    std::ostringstream text;
    text << in.rdbuf();
    const bool parsed = parseAITree(text.str(), path, tree, problems);
    // Leaves are checked even when the shape has problems, so one run reports both.
    const bool resolved = tree.nodes.empty() || resolveAITree(tree, problems);
    return parsed && resolved;
}

std::string describeAINode(const AITree& tree, const AINode& n) {
    std::string out = aiNodeKindName(n.kind);
    switch (n.kind) {
    case AINodeKind::Selector:
    case AINodeKind::Sequence:
    case AINodeKind::Parallel:
        if (!n.label.empty()) out += " \"" + n.label + "\"";
        break;
    case AINodeKind::Cooldown:
    case AINodeKind::Timeout: {
        std::ostringstream s;
        s << " " << n.param;
        out += s.str();
        break;
    }
    case AINodeKind::Repeat:
        if (n.param > 0) out += " " + std::to_string(int(n.param));
        break;
    case AINodeKind::Invert: break;
    case AINodeKind::Condition:
    case AINodeKind::Action:
        if (n.negate) out += " not";
        out += " " + n.label;
        for (const AIArgument& a : n.args) {
            if (a.kind == AIArgumentKind::Text && a.builtin == AIArgument::Builtin::None &&
                a.text.find(' ') != std::string::npos)
                out += " \"" + a.text + "\"";
            else
                out += " " + a.text;
        }
        if (n.store >= 0) out += " store " + tree.values[size_t(n.store)].name;
        break;
    }
    return out;
}

std::string describeAITree(const AITree& tree) {
    std::ostringstream out;
    for (const AIValueDecl& v : tree.values) {
        out << "value " << v.name << " " << aiValueTypeName(v.initial.type);
        if (v.initial.set) {
            if (v.initial.type == AIValueType::Vec3)
                out << " " << v.initial.vector.x << " " << v.initial.vector.y << " " << v.initial.vector.z;
            else if (v.initial.type == AIValueType::Bool)
                out << (v.initial.number != 0 ? " true" : " false");
            else
                out << " " << v.initial.number;
        }
        out << "\n";
    }
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
        const AINode& n = tree.nodes[i];
        out << std::string(size_t(n.depth) * 2, ' ') << (i == 0 ? "root " : "") << describeAINode(tree, n) << "\n";
    }
    return out.str();
}

bool aiTreeNeedsNavAgent(const AITree& tree) {
    return std::any_of(tree.nodes.begin(), tree.nodes.end(), [](const AINode& n) {
        return n.kind == AINodeKind::Action && (n.label == "move_to" || n.label == "patrol" || n.label == "stop");
    });
}

}   // namespace shockwave
