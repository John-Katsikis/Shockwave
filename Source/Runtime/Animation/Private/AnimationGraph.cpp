// Animation graphs (.swanim): the parser, the checks against a model, and a shared cache
// that reads a file again when it changes. See AnimationGraph.h and docs/Animation.md.
#include <Animation/AnimationGraph.h>

#include <Assets/Assets.h>
#include <Assets/Model.h>
#include <Engine/Components.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace shockwave {
namespace {

// Splits a line into words, keeping "quoted text" (with \" and \\) as one. Stops at an
// unquoted #. False on an unclosed quote.
bool splitLine(const std::string& line, std::vector<std::string>& words) {
    words.clear();
    size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '#') break;
        std::string word;
        if (c == '"') {
            ++i;
            bool closed = false;
            while (i < line.size()) {
                if (line[i] == '\\' && i + 1 < line.size()) {
                    word += line[i + 1];
                    i += 2;
                } else if (line[i] == '"') {
                    closed = true;
                    ++i;
                    break;
                } else {
                    word += line[i++];
                }
            }
            if (!closed) return false;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') word += line[i++];
        }
        words.push_back(std::move(word));
    }
    return true;
}

bool number(const std::string& text, float& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) return false;
    out = value;
    return true;
}

bool validName(const std::string& name) {
    if (name.empty() || name == "any") return false;
    for (const char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) return false;
    return true;
}

std::string clipList(const ModelData& model) {
    std::string list;
    for (const auto& clip : model.animations) list += (list.empty() ? "" : ", ") + clip.name;
    return list.empty() ? "(none)" : list;
}

}   // namespace

int AnimationGraphData::param(std::string_view name) const {
    for (size_t i = 0; i < params.size(); ++i)
        if (params[i].name == name) return int(i);
    return -1;
}

int AnimationGraphData::state(std::string_view name) const {
    for (size_t i = 0; i < states.size(); ++i)
        if (states[i].name == name) return int(i);
    return -1;
}

int AnimationGraphData::mask(std::string_view name) const {
    for (size_t i = 0; i < masks.size(); ++i)
        if (masks[i].name == name) return int(i);
    return -1;
}

bool parseAnimationGraph(
    const std::string& text, const std::string& shown, AnimationGraphData& out, Diagnostic& error) {
    AnimationGraphData graph;
    auto fail = [&](int line, std::string object, std::string message) {
        error = Diagnostic{};
        error.code = "AnimationGraphSyntax";
        error.file = shown;
        error.line = line;
        error.object = std::move(object);
        error.message = std::move(message);
        return false;
    };
    // Transitions name states that may come later in the file: resolve them at the end.
    struct PendingTransition {
        std::string from, to;
        GraphTransition transition;
        std::vector<std::vector<std::string>> conditions;
    };
    // The base layer (section 0) and one per layer line, in file order.
    struct Section {
        std::string startName;
        int startLine = 0;
        std::vector<PendingTransition> pending;
    };
    std::vector<Section> sections(1);
    auto statesOf = [&](size_t section) -> std::vector<GraphState>& {
        return section == 0 ? graph.states : graph.layers[section - 1].states;
    };
    auto stateIn = [&](size_t section, const std::string& name) {
        const auto& states = statesOf(section);
        for (size_t i = 0; i < states.size(); ++i)
            if (states[i].name == name) return int(i);
        return -1;
    };
    auto where = [&](size_t section) {
        return section == 0 ? std::string("the base layer") : "layer " + graph.layers[section - 1].name;
    };

    std::istringstream in(text);
    std::string line;
    std::vector<std::string> words;
    int lineNumber = 0;
    bool header = false;
    int blendState = -1;   // the blend state (in the current section) whose points may follow
    auto closeBlend = [&]() {
        if (blendState >= 0) {
            const GraphState& state = statesOf(sections.size() - 1)[size_t(blendState)];
            if (state.points.size() < 2)
                return fail(state.line, state.name, "a blend state needs two to eight point lines under it");
        }
        blendState = -1;
        return true;
    };
    while (std::getline(in, line)) {
        ++lineNumber;
        if (!splitLine(line, words)) return fail(lineNumber, "", "a quote isn't closed");
        if (words.empty()) continue;
        const bool indented = line[0] == ' ' || line[0] == '\t';
        const std::string& word = words[0];
        if (!header) {
            if (words.size() != 2 || word != "swanim")
                return fail(lineNumber, "", "the first line must be \"swanim 1\"");
            if (words[1] != "1")
                return fail(
                    lineNumber, "swanim", "version " + words[1] + " isn't supported (this build reads version 1)");
            header = true;
            continue;
        }
        const size_t section = sections.size() - 1;
        const bool inLayer = section > 0;
        if (word == "point") {
            if (!indented || blendState < 0)
                return fail(lineNumber, word, "a point line goes indented under a \"state <Name> blend <param>\" line");
            GraphState& state = statesOf(section)[size_t(blendState)];
            GraphBlendPoint point;
            if (words.size() != 3 || !number(words[1], point.value))
                return fail(lineNumber, word, "expected: point <value> \"<clip>\"");
            if (state.points.size() >= 8) return fail(lineNumber, word, "a blend state has at most eight points");
            if (!state.points.empty() && point.value <= state.points.back().value)
                return fail(
                    lineNumber, word,
                    "point values must strictly increase (this one isn't above " +
                        std::to_string(state.points.back().value) + ")");
            point.clip = words[2];
            state.points.push_back(std::move(point));
            continue;
        }
        if (!closeBlend()) return false;
        const bool layerLine = word == "state" || word == "start" || word == "transition";
        if (indented && !(layerLine && inLayer))
            return fail(
                lineNumber, word,
                inLayer ? "only a layer's state, start, transition and point lines are indented"
                        : "only point lines are indented here, under a blend state (or a layer's lines, under a "
                          "layer line)");
        if (!indented && layerLine && inLayer)
            return fail(
                lineNumber, word,
                "base layer lines go before the first layer line; indent this one to put it in " + where(section));

        if (word == "model") {
            if (!graph.model.empty()) return fail(lineNumber, word, "model is given twice");
            if (words.size() != 2) return fail(lineNumber, word, "expected: model <path of the model>");
            graph.model = words[1];
            graph.modelLine = lineNumber;
        } else if (word == "param") {
            if (words.size() < 3) return fail(lineNumber, word, "expected: param <name> float|bool|trigger [default]");
            GraphParam param;
            param.name = words[1];
            param.line = lineNumber;
            if (!validName(param.name))
                return fail(lineNumber, param.name, "a parameter name is letters, digits and _ (and not \"any\")");
            if (graph.param(param.name) >= 0)
                return fail(lineNumber, param.name, "parameter " + param.name + " is given twice");
            if (graph.params.size() >= kMaxGraphParams)
                return fail(lineNumber, param.name, "a graph has at most 32 parameters");
            const std::string& type = words[2];
            if (type == "float") {
                param.type = GraphParamType::Float;
                if (words.size() != 4 || !number(words[3], param.defaultFloat))
                    return fail(lineNumber, param.name, "expected: param <name> float <default number>");
            } else if (type == "bool") {
                param.type = GraphParamType::Bool;
                if (words.size() != 4 || (words[3] != "true" && words[3] != "false"))
                    return fail(lineNumber, param.name, "expected: param <name> bool true|false");
                param.defaultBool = words[3] == "true";
            } else if (type == "trigger") {
                param.type = GraphParamType::Trigger;
                if (words.size() != 3)
                    return fail(lineNumber, param.name, "a trigger takes no default: param <name> trigger");
            } else {
                return fail(lineNumber, type, "a parameter is float, bool or trigger, not \"" + type + "\"");
            }
            graph.params.push_back(std::move(param));
        } else if (word == "event") {
            AnimationEvent event;
            event.line = lineNumber;
            if (words.size() != 4 || !number(words[2], event.time) || words[1].empty())
                return fail(lineNumber, word, "expected: event \"<clip>\" <seconds> <name>");
            if (event.time < 0) return fail(lineNumber, words[2], "an event's time is 0 or more seconds into the clip");
            if (!validName(words[3]))
                return fail(lineNumber, words[3], "an event name is letters, digits and _ (and not \"any\")");
            if (graph.events.size() >= kMaxGraphEvents) return fail(lineNumber, word, "a graph has at most 256 events");
            event.clip = words[1];
            event.name = words[3];
            graph.events.push_back(std::move(event));
        } else if (word == "root_motion") {
            if (!graph.rootMotion.empty()) return fail(lineNumber, word, "root_motion is given twice");
            if (words.size() != 2 || words[1].empty())
                return fail(lineNumber, word, "expected: root_motion \"<joint>\"");
            graph.rootMotion = words[1];
            graph.rootMotionLine = lineNumber;
        } else if (word == "mask") {
            auto usage = [&] {
                return fail(
                    lineNumber, word,
                    "expected: mask <Name> from \"<joint>\" [weight], or mask <Name> also \"<joint>\" <weight>");
            };
            if (words.size() < 4 || words.size() > 5) return usage();
            GraphMaskEntry entry;
            entry.line = lineNumber;
            entry.joint = words[3];
            if (words[2] == "from")
                entry.descendants = true;
            else if (words[2] == "also") {
                entry.descendants = false;
                if (words.size() != 5) return usage();
            } else
                return usage();
            if (words.size() == 5 && (!number(words[4], entry.weight) || entry.weight < 0 || entry.weight > 1))
                return fail(lineNumber, words[4], "a mask weight is a number from 0 to 1");
            if (entry.joint.empty()) return usage();
            if (!validName(words[1]))
                return fail(lineNumber, words[1], "a mask name is letters, digits and _ (and not \"any\")");
            int index = graph.mask(words[1]);
            if (index < 0) {
                if (graph.masks.size() >= 16) return fail(lineNumber, words[1], "a graph has at most 16 masks");
                GraphMask mask;
                mask.name = words[1];
                mask.line = lineNumber;
                graph.masks.push_back(std::move(mask));
                index = int(graph.masks.size() - 1);
            }
            GraphMask& mask = graph.masks[size_t(index)];
            if (mask.entries.size() >= 64) return fail(lineNumber, mask.name, "a mask has at most 64 lines");
            mask.entries.push_back(std::move(entry));
        } else if (word == "layer") {
            if (words.size() < 2)
                return fail(
                    lineNumber, word, "expected: layer <Name> [mask <Mask>] [additive] [weight <param|number>]");
            if (graph.layers.size() >= kMaxGraphLayers)
                return fail(lineNumber, words[1], "a graph has at most four layers besides the base");
            GraphLayer layer;
            layer.name = words[1];
            layer.line = lineNumber;
            if (!validName(layer.name))
                return fail(lineNumber, layer.name, "a layer name is letters, digits and _ (and not \"any\")");
            for (const GraphLayer& other : graph.layers)
                if (other.name == layer.name)
                    return fail(lineNumber, layer.name, "layer " + layer.name + " is given twice");
            for (size_t i = 2; i < words.size(); ++i) {
                if (words[i] == "additive") {
                    layer.additive = true;
                } else if (words[i] == "mask" && i + 1 < words.size()) {
                    layer.mask = graph.mask(words[++i]);
                    if (layer.mask < 0)
                        return fail(
                            lineNumber, words[i], "unknown mask " + words[i] + " (declare it with a mask line first)");
                } else if (words[i] == "weight" && i + 1 < words.size()) {
                    const std::string& weight = words[++i];
                    if (number(weight, layer.weight)) {
                        if (layer.weight < 0 || layer.weight > 1)
                            return fail(lineNumber, weight, "a layer weight is a number from 0 to 1");
                    } else {
                        layer.weightParam = graph.param(weight);
                        if (layer.weightParam < 0)
                            return fail(
                                lineNumber, weight,
                                "unknown parameter " + weight +
                                    " (declare it with a param line first, or give a "
                                    "number from 0 to 1)");
                        if (graph.params[size_t(layer.weightParam)].type != GraphParamType::Float)
                            return fail(
                                lineNumber, weight, "a layer weight needs a float parameter; " + weight + " isn't one");
                    }
                } else {
                    return fail(
                        lineNumber, words[i],
                        "expected: layer <Name> [mask <Mask>] [additive] [weight <param|number>]");
                }
            }
            graph.layers.push_back(std::move(layer));
            sections.emplace_back();
        } else if (word == "state") {
            // An optional `reference "<clip>"` at the end, for additive layers.
            std::string reference;
            if (words.size() >= 6 && words[words.size() - 2] == "reference") {
                reference = words.back();
                words.resize(words.size() - 2);
                if (!inLayer || !graph.layers[section - 1].additive)
                    return fail(lineNumber, "reference", "reference is only for states in an additive layer");
            }
            if (words.size() < 4)
                return fail(
                    lineNumber, word,
                    "expected: state <Name> clip \"<clip>\" loop|once, or state <Name> blend <param>");
            GraphState state;
            state.name = words[1];
            state.line = lineNumber;
            state.reference = std::move(reference);
            auto& states = statesOf(section);
            if (!validName(state.name))
                return fail(lineNumber, state.name, "a state name is letters, digits and _ (and not \"any\")");
            if (stateIn(section, state.name) >= 0)
                return fail(lineNumber, state.name, "state " + state.name + " is given twice in " + where(section));
            if (states.size() >= kMaxGraphStates) return fail(lineNumber, state.name, "a layer has at most 64 states");
            if (words[2] == "clip") {
                if (words.size() != 5 && words.size() != 7)
                    return fail(
                        lineNumber, state.name, "expected: state <Name> clip \"<clip>\" loop|once [speed <number>]");
                state.clip = words[3];
                if (words[4] != "loop" && words[4] != "once")
                    return fail(lineNumber, words[4], "a clip state is loop or once");
                state.loop = words[4] == "loop";
                if (words.size() == 7 && (words[5] != "speed" || !number(words[6], state.speed)))
                    return fail(lineNumber, words[5], "expected: speed <number>");
            } else if (words[2] == "blend") {
                if (words.size() != 4)
                    return fail(lineNumber, state.name, "expected: state <Name> blend <float parameter>");
                state.blendParam = graph.param(words[3]);
                if (state.blendParam < 0)
                    return fail(
                        lineNumber, words[3],
                        "unknown parameter " + words[3] + " (declare it with a param line first)");
                if (graph.params[size_t(state.blendParam)].type != GraphParamType::Float)
                    return fail(
                        lineNumber, words[3], "a blend state needs a float parameter; " + words[3] + " isn't one");
            } else {
                return fail(lineNumber, words[2], "a state is \"clip\" or \"blend\", not \"" + words[2] + "\"");
            }
            states.push_back(std::move(state));
            if (states.back().blendParam >= 0) blendState = int(states.size() - 1);
        } else if (word == "start") {
            Section& current = sections.back();
            if (!current.startName.empty())
                return fail(lineNumber, word, "start is given twice in " + where(section) + " (each has exactly one)");
            if (words.size() != 2) return fail(lineNumber, word, "expected: start <State>");
            current.startName = words[1];
            current.startLine = lineNumber;
        } else if (word == "transition") {
            Section& current = sections.back();
            if (current.pending.size() >= kMaxGraphTransitions)
                return fail(lineNumber, word, "a layer has at most 256 transitions");
            PendingTransition t;
            t.transition.line = lineNumber;
            auto usage = [&] {
                return fail(
                    lineNumber, word,
                    "expected: transition <From|any> <To> when <condition> [and ...] blend <seconds>, or transition "
                    "<From> <To> at_end blend <seconds>");
            };
            if (words.size() < 6) return usage();
            t.from = words[1];
            t.to = words[2];
            size_t i = 3;
            if (words[i] == "at_end") {
                if (t.from == "any")
                    return fail(lineNumber, "at_end", "an at_end transition needs a state to leave, not \"any\"");
                t.transition.atEnd = true;
                ++i;
            } else if (words[i] == "when") {
                ++i;
                while (true) {
                    std::vector<std::string> condition;
                    while (i < words.size() && words[i] != "and" && words[i] != "blend")
                        condition.push_back(words[i++]);
                    if (condition.empty()) return usage();
                    t.conditions.push_back(std::move(condition));
                    if (t.conditions.size() > kMaxGraphConditions)
                        return fail(lineNumber, word, "a transition joins at most four conditions with and");
                    if (i < words.size() && words[i] == "and") {
                        ++i;
                        continue;
                    }
                    break;
                }
            } else {
                return usage();
            }
            if (i + 2 != words.size() || words[i] != "blend" || !number(words[i + 1], t.transition.blend) ||
                t.transition.blend < 0)
                return usage();
            current.pending.push_back(std::move(t));
        } else {
            return fail(lineNumber, word, "unknown word \"" + word + "\"");
        }
    }
    if (!header) return fail(1, "", "the first line must be \"swanim 1\"");
    if (!closeBlend()) return false;
    if (graph.states.empty()) return fail(lineNumber, "", "a graph needs at least one state");
    for (size_t section = 0; section < sections.size(); ++section) {
        Section& current = sections[section];
        auto& states = statesOf(section);
        const int sectionLine = section == 0 ? lineNumber : graph.layers[section - 1].line;
        const std::string sectionName = section == 0 ? std::string("start") : graph.layers[section - 1].name;
        if (states.empty()) return fail(sectionLine, sectionName, where(section) + " has no states");
        if (current.startName.empty())
            return fail(sectionLine, sectionName, "missing \"start <State>\" in " + where(section));
        const int start = stateIn(section, current.startName);
        if (start < 0)
            return fail(
                current.startLine, current.startName, "unknown state " + current.startName + " in " + where(section));
        std::vector<GraphTransition> transitions;
        for (PendingTransition& t : current.pending) {
            const int at = t.transition.line;
            if (t.from != "any") {
                t.transition.from = stateIn(section, t.from);
                if (t.transition.from < 0) return fail(at, t.from, "unknown state " + t.from + " in " + where(section));
            }
            t.transition.to = stateIn(section, t.to);
            if (t.transition.to < 0) return fail(at, t.to, "unknown state " + t.to + " in " + where(section));
            if (t.transition.atEnd && states[size_t(t.transition.from)].loop)
                return fail(at, "at_end", "at_end needs a \"once\" clip state; " + t.from + " loops or blends");
            for (const auto& words : t.conditions) {
                GraphCondition c;
                const bool negated = words[0] == "not";
                const size_t first = negated ? 1 : 0;
                if (first >= words.size()) return fail(at, "not", "expected: not <bool parameter>");
                c.param = graph.param(words[first]);
                if (c.param < 0) return fail(at, words[first], "unknown parameter " + words[first]);
                const GraphParamType type = graph.params[size_t(c.param)].type;
                if (words.size() == first + 1) {
                    if (type == GraphParamType::Float)
                        return fail(
                            at, words[first],
                            words[first] + " is a float: compare it, as in \"" + words[first] + " > 0.1\"");
                    if (negated && type == GraphParamType::Trigger)
                        return fail(at, words[first], "not works on bool parameters, not triggers");
                    c.op = negated ? GraphOp::False : GraphOp::True;
                } else if (!negated && words.size() == 3) {
                    if (type != GraphParamType::Float) return fail(at, words[0], "only float parameters are compared");
                    const std::string& op = words[1];
                    if (op == ">")
                        c.op = GraphOp::Greater;
                    else if (op == "<")
                        c.op = GraphOp::Less;
                    else if (op == ">=")
                        c.op = GraphOp::GreaterEqual;
                    else if (op == "<=")
                        c.op = GraphOp::LessEqual;
                    else
                        return fail(at, op, "a comparison is >, <, >= or <=, not \"" + op + "\"");
                    if (!number(words[2], c.value)) return fail(at, words[2], "expected a number after " + op);
                } else {
                    return fail(at, words[0], "a condition is <param>, not <param> or <param> <op> <number>");
                }
                t.transition.conditions.push_back(c);
            }
            transitions.push_back(std::move(t.transition));
        }
        if (section == 0) {
            graph.start = start;
            graph.transitions = std::move(transitions);
        } else {
            graph.layers[section - 1].start = start;
            graph.layers[section - 1].transitions = std::move(transitions);
        }
    }
    out = std::move(graph);
    return true;
}

bool readAnimationGraph(
    const std::filesystem::path& path, const std::string& shown, AnimationGraphData& out, Diagnostic& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = Diagnostic{};
        error.code = "AnimationGraphMissing";
        error.file = shown;
        error.message = "can't open " + shown;
        return false;
    }
    std::ostringstream text;
    text << file.rdbuf();
    return parseAnimationGraph(text.str(), shown, out, error);
}

std::vector<AnimationProblem> validateAnimationGraph(const AnimationGraphData& graph, const ModelData& model) {
    std::vector<AnimationProblem> problems;
    auto clip = [&](const std::string& name, int line) {
        if (findAnimation(model, name)) return;
        problems.push_back(
            {"line " + std::to_string(line) + ": the model has no clip \"" + name + "\"; it has: " + clipList(model)});
    };
    // Clips; states no transition reaches; "once" states with no way out.
    auto checkStates = [&](const std::vector<GraphState>& states, int start,
                           const std::vector<GraphTransition>& transitions) {
        for (const GraphState& state : states) {
            if (state.blendParam < 0)
                clip(state.clip, state.line);
            else
                for (const auto& point : state.points) clip(point.clip, state.line);
            if (!state.reference.empty() && !findAnimation(model, state.reference))
                problems.push_back(
                    {"line " + std::to_string(state.line) + ": the reference clip \"" + state.reference +
                     "\" isn't in the model; it has: " + clipList(model)});
        }
        std::vector<uint8_t> reached(states.size(), 0), leaves(states.size(), 0);
        if (start >= 0) reached[size_t(start)] = 1;
        bool anyLeaves = false;
        for (const GraphTransition& t : transitions) {
            if (t.to >= 0 && t.to != t.from) reached[size_t(t.to)] = 1;
            if (t.from >= 0)
                leaves[size_t(t.from)] = 1;
            else
                anyLeaves = true;
        }
        for (size_t i = 0; i < states.size(); ++i) {
            const GraphState& state = states[i];
            if (!reached[i])
                problems.push_back(
                    {"line " + std::to_string(state.line) + ": no transition reaches state " + state.name, true});
            if (!state.loop && state.blendParam < 0 && !leaves[i] && !anyLeaves)
                problems.push_back(
                    {"line " + std::to_string(state.line) + ": state " + state.name +
                         " plays once and no transition leaves it, so it holds its last frame for good",
                     true});
        }
    };
    checkStates(graph.states, graph.start, graph.transitions);
    for (const GraphLayer& layer : graph.layers) checkStates(layer.states, layer.start, layer.transitions);
    auto hasNode = [&](const std::string& name) {
        for (const ModelNode& node : model.nodes)
            if (node.name == name) return true;
        return false;
    };
    // A few joint names, for messages.
    auto someJoints = [&] {
        std::string some;
        size_t shownCount = 0;
        for (const ModelNode& node : model.nodes) {
            if (node.name.empty()) continue;
            if (shownCount == 8) {
                some += ", ...";
                break;
            }
            some += (some.empty() ? "" : ", ") + node.name;
            ++shownCount;
        }
        return some.empty() ? std::string("(none)") : some;
    };
    for (const AnimationEvent& event : graph.events) {
        const ModelAnimation* animation = findAnimation(model, event.clip);
        if (!animation)
            problems.push_back(
                {"line " + std::to_string(event.line) + ": event " + event.name + " is on clip \"" + event.clip +
                 "\", which the model doesn't have; it has: " + clipList(model)});
        else if (event.time > animation->duration)
            problems.push_back(
                {"line " + std::to_string(event.line) + ": event " + event.name + " at " + std::to_string(event.time) +
                     " s is past the end of \"" + event.clip + "\" (" + std::to_string(animation->duration) +
                     " s), so it never fires",
                 true});
    }
    if (!graph.rootMotion.empty() && !hasNode(graph.rootMotion))
        problems.push_back(
            {"line " + std::to_string(graph.rootMotionLine) + ": root_motion names joint \"" + graph.rootMotion +
             "\", which the model doesn't have; it has: " + someJoints()});
    // Mask joints the model lacks, listing a few it has.
    for (const GraphMask& mask : graph.masks)
        for (const GraphMaskEntry& entry : mask.entries)
            if (!hasNode(entry.joint))
                problems.push_back(
                    {"line " + std::to_string(entry.line) + ": mask " + mask.name + " names joint \"" + entry.joint +
                     "\", which the model doesn't have; it has: " + someJoints()});
    return problems;
}

std::vector<float> maskWeights(const GraphMask& mask, const ModelData& model) {
    std::vector<float> weights(model.nodes.size(), 0.0f);
    std::vector<uint8_t> below(model.nodes.size(), 0);
    for (const GraphMaskEntry& entry : mask.entries) {
        for (size_t i = 0; i < model.nodes.size(); ++i) {
            const int parent = model.nodes[i].parent;
            const bool named = model.nodes[i].name == entry.joint;
            // Nodes are parent-first, so a parent is marked before its children.
            below[i] = named || (entry.descendants && parent >= 0 && size_t(parent) < i && below[size_t(parent)]);
            if (below[i] && (named || entry.descendants)) weights[i] = entry.weight;
        }
    }
    return weights;
}

std::shared_ptr<const AnimationGraphData> loadAnimationGraph(const std::filesystem::path& path, std::string* error) {
    struct Entry {
        std::shared_ptr<const AnimationGraphData> graph;
        std::string error;
        std::filesystem::file_time_type written{};
        std::chrono::steady_clock::time_point checked{};
    };
    static std::mutex mutex;
    static std::map<std::filesystem::path, Entry> cache;
    std::lock_guard lock(mutex);
    const auto now = std::chrono::steady_clock::now();
    auto found = cache.find(path);
    if (found != cache.end() && now - found->second.checked < std::chrono::milliseconds(500)) {
        if (error) *error = found->second.error;
        return found->second.graph;
    }
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(path, ec);
    Entry& entry = cache[path];
    entry.checked = now;
    if (found != cache.end() && !ec && written == entry.written && (entry.graph || !entry.error.empty())) {
        if (error) *error = entry.error;
        return entry.graph;
    }
    entry.written = ec ? std::filesystem::file_time_type{} : written;
    auto graph = std::make_shared<AnimationGraphData>();
    Diagnostic problem;
    if (readAnimationGraph(path, path.filename().string(), *graph, problem)) {
        entry.graph = std::move(graph);
        entry.error.clear();
    } else {
        entry.graph = nullptr;
        entry.error = problem.text();
    }
    if (error) *error = entry.error;
    return entry.graph;
}

std::vector<AnimationProblem> validateAnimationGraphComponent(const World& world, Entity e, const Assets& assets) {
    std::vector<AnimationProblem> problems;
    const AnimationGraph* component = world.get<AnimationGraph>(e);
    if (!component || component->graph.empty()) return problems;
    const ModelRenderer* renderer = world.get<ModelRenderer>(e);
    if (!renderer) {
        problems.push_back({"AnimationGraph needs a ModelRenderer on the same entity: it animates that model"});
        return problems;
    }
    std::string error;
    const auto graph = loadAnimationGraph(assets.contentRoot() / component->graph, &error);
    if (!graph) {
        problems.push_back({"AnimationGraph " + component->graph + ": " + error});
        return problems;
    }
    const auto asset = assets.model(renderer->model);
    if (!asset) return problems;   // the ModelRenderer's own problem, reported elsewhere
    const std::string name = assets.modelName(renderer->model);
    if (!graph->model.empty() && graph->model != name)
        problems.push_back(
            {component->graph + " is written for model " + graph->model + ", but this entity's ModelRenderer shows " +
             name});
    if (component->applyRootMotion) {
        const ComponentInfo* network = findComponent("NetworkObject");
        if (network && network->has(world, e))
            problems.push_back(
                {"apply_root_motion is on, but the entity has a NetworkObject: predicted movement must come from "
                 "input commands only, so drive it from game code instead"});
        if (graph->rootMotion.empty())
            problems.push_back(
                {"apply_root_motion is on, but " + component->graph + " has no root_motion line, so nothing moves",
                 true});
    }
    for (AnimationProblem& problem : validateAnimationGraph(*graph, asset->data)) {
        problem.message = component->graph + " " + problem.message;
        problems.push_back(std::move(problem));
    }
    return problems;
}

}   // namespace shockwave
