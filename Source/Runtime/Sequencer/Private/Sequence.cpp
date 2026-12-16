// Sequences (.swsequence): the parser, the writer and the checks against a scene. See
// Sequence.h and docs/Sequences.md.
#include <Sequencer/Sequence.h>

#include <Assets/Assets.h>
#include <Engine/Components.h>
#include <Engine/SceneFile.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

namespace shockwave {
namespace {

// Splits a line into words, keeping "quoted text" (with \" and \\) as one. Stops at an
// unquoted #. False on an unclosed quote.
bool splitLine(std::string_view line, std::vector<std::string>& words) {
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

// The line without its comment (a # outside quotes) and surrounding blanks.
std::string withoutComment(std::string_view line) {
    bool quoted = false;
    size_t end = line.size();
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && quoted) {
            ++i;
            continue;
        }
        if (line[i] == '"') quoted = !quoted;
        if (line[i] == '#' && !quoted) {
            end = i;
            break;
        }
    }
    std::string text(line.substr(0, end));
    const size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

bool number(const std::string& text, float& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value)) return false;
    out = value;
    return true;
}

bool identifier(const std::string& name) {
    if (name.empty() || name.size() > 64 || name == "none") return false;
    if (std::isdigit(static_cast<unsigned char>(name[0]))) return false;
    for (const char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.')) return false;
    return true;
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

std::string numberText(float value) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%g", static_cast<double>(value));
    return buffer;
}

const char* interpName(SequenceInterp interp) {
    switch (interp) {
    case SequenceInterp::Step: return "step";
    case SequenceInterp::Linear: return "linear";
    case SequenceInterp::Smooth: return "smooth";
    case SequenceInterp::Default: break;
    }
    return "";
}

}   // namespace

const SequenceBinding* SequenceData::binding(std::string_view alias) const {
    for (const SequenceBinding& b : bindings)
        if (b.alias == alias) return &b;
    return nullptr;
}

size_t SequenceData::keyCount() const {
    size_t count = 0;
    for (const SequenceTrack& t : tracks) count += t.keys.size();
    return count;
}

bool parseSequence(std::string_view text, const std::string& shown, SequenceData& out, Diagnostic& error) {
    SequenceData data;
    auto fail = [&](int line, std::string message) {
        error = Diagnostic{};
        error.code = "SequenceSyntax";
        error.file = shown;
        error.line = line;
        error.message = std::move(message);
        return false;
    };
    std::vector<std::string> words;
    bool version = false, haveDuration = false;
    SequenceTrack* track = nullptr;   // the track key lines go under
    int lineNumber = 0;
    int lastLine = 1;   // the last line with something on it
    size_t at = 0;
    // Times are checked against the duration at the end: it may come after them.
    struct Timed {
        float time;
        int line;
    };
    std::vector<Timed> timed;
    while (at <= text.size()) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string_view raw = text.substr(at, end - at);
        at = end + 1;
        ++lineNumber;
        if (!splitLine(raw, words)) return fail(lineNumber, "a quote isn't closed");
        if (words.empty()) {
            if (end == text.size()) break;
            continue;
        }
        lastLine = lineNumber;
        const bool indented = !raw.empty() && (raw[0] == ' ' || raw[0] == '\t');
        const std::string& word = words[0];
        auto timeOf = [&](const std::string& t, float& value) {
            if (!number(t, value) || value < 0) return false;
            timed.push_back({value, lineNumber});
            return true;
        };
        if (!version) {
            if (word != "swsequence" || words.size() != 2)
                return fail(lineNumber, "the first line must be \"swsequence 1\"");
            if (words[1] != "1") return fail(lineNumber, "this build reads swsequence 1, not " + words[1]);
            version = true;
            continue;
        }
        if (word == "key") {
            if (!indented || !track) return fail(lineNumber, "a key line goes indented under a track line");
            if (words.size() < 3) return fail(lineNumber, "key <time> <value> [step|linear|smooth]");
            SequenceKey key;
            key.line = lineNumber;
            if (!timeOf(words[1], key.time)) return fail(lineNumber, "a key's time is a number of seconds from 0");
            // The value is the rest of the line as written, so quotes stay for string fields.
            const std::string whole = withoutComment(raw);   // "key <time> <value...>"
            size_t p = whole.find("key") + 3;   // past the indent and the word
            while (p < whole.size() && (whole[p] == ' ' || whole[p] == '\t')) ++p;
            while (p < whole.size() && whole[p] != ' ' && whole[p] != '\t') ++p;
            std::string rest = withoutComment(std::string_view(whole).substr(p));
            const size_t space = rest.find_last_of(" \t");
            const std::string last = space == std::string::npos ? rest : rest.substr(space + 1);
            if (last == "step" || last == "linear" || last == "smooth") {
                key.interp = last == "step"     ? SequenceInterp::Step
                             : last == "linear" ? SequenceInterp::Linear
                                                : SequenceInterp::Smooth;
                rest = space == std::string::npos ? std::string{} : withoutComment(rest.substr(0, space));
            }
            if (rest.empty()) return fail(lineNumber, "a key needs a value after its time");
            key.value = rest;
            if (!track->keys.empty() && key.time <= track->keys.back().time)
                return fail(lineNumber, "key times must increase down a track");
            if (data.keyCount() + 1 > kSequenceMaxKeys)
                return fail(lineNumber, "a sequence has at most " + std::to_string(kSequenceMaxKeys) + " keys");
            track->keys.push_back(std::move(key));
            continue;
        }
        if (indented) return fail(lineNumber, "only key lines are indented");
        if (track && track->keys.empty())
            return fail(
                track->line, "track " + track->alias + " " + track->component + "." + track->field + " has no keys");
        track = nullptr;
        if (word == "duration") {
            if (haveDuration) return fail(lineNumber, "duration is given twice");
            if (words.size() != 2 || !number(words[1], data.duration) || data.duration <= 0 ||
                data.duration > kSequenceMaxDuration)
                return fail(lineNumber, "duration <seconds>: more than 0, at most 3600");
            haveDuration = true;
        } else if (word == "bind") {
            SequenceBinding b;
            b.line = lineNumber;
            if (words.size() < 4)
                return fail(lineNumber, "bind <alias> entity \"<Name>\" or bind <alias> spawn \"<prefab>\" [at x y z]");
            b.alias = words[1];
            if (!identifier(b.alias))
                return fail(lineNumber, "\"" + b.alias + "\" isn't an alias: letters, digits and _, at most 64");
            if (data.binding(b.alias)) return fail(lineNumber, "alias " + b.alias + " is bound twice");
            if (data.bindings.size() >= kSequenceMaxBindings)
                return fail(lineNumber, "a sequence has at most " + std::to_string(kSequenceMaxBindings) + " bindings");
            b.target = words[3];
            if (b.target.empty()) return fail(lineNumber, "an empty name");
            if (words[2] == "entity") {
                if (words.size() != 4)
                    return fail(lineNumber, "bind <alias> entity \"<Name>\": nothing after the name");
            } else if (words[2] == "spawn") {
                b.kind = SequenceBinding::Kind::Spawn;
                if (words.size() == 8 && words[4] == "at") {
                    b.hasAt = true;
                    if (!number(words[5], b.at.x) || !number(words[6], b.at.y) || !number(words[7], b.at.z))
                        return fail(lineNumber, "at x y z: three numbers");
                } else if (words.size() != 4) {
                    return fail(lineNumber, "bind <alias> spawn \"<prefab>\" [at x y z]");
                }
            } else {
                return fail(lineNumber, "bind <alias> entity ... or bind <alias> spawn ..., not \"" + words[2] + "\"");
            }
            data.bindings.push_back(std::move(b));
        } else if (word == "track") {
            if (words.size() != 3) return fail(lineNumber, "track <alias> <Component>.<field>");
            if (!data.binding(words[1])) return fail(lineNumber, "alias " + words[1] + " isn't bound above");
            const size_t dot = words[2].find('.');
            if (dot == std::string::npos || dot == 0 || dot + 1 == words[2].size())
                return fail(lineNumber, "track <alias> <Component>.<field>, like Transform.position");
            if (data.tracks.size() >= kSequenceMaxTracks)
                return fail(lineNumber, "a sequence has at most " + std::to_string(kSequenceMaxTracks) + " tracks");
            SequenceTrack t;
            t.alias = words[1];
            t.component = words[2].substr(0, dot);
            t.field = words[2].substr(dot + 1);
            t.line = lineNumber;
            for (const SequenceTrack& other : data.tracks)
                if (other.alias == t.alias && other.component == t.component && other.field == t.field)
                    return fail(lineNumber, "this field already has a track, on line " + std::to_string(other.line));
            data.tracks.push_back(std::move(t));
            track = &data.tracks.back();
        } else if (word == "event") {
            SequenceEvent e;
            e.line = lineNumber;
            if (words.size() != 3 || !timeOf(words[1], e.time)) return fail(lineNumber, "event <time> <name>");
            e.name = words[2];
            if (!identifier(e.name))
                return fail(lineNumber, "\"" + e.name + "\" isn't an event name: letters, digits, _ and .");
            data.events.push_back(std::move(e));
        } else if (word == "camera") {
            SequenceCamera c;
            c.line = lineNumber;
            if ((words.size() != 3 && words.size() != 5) || !timeOf(words[1], c.time))
                return fail(lineNumber, "camera <time> <alias|none> [blend <seconds>]");
            if (words[2] != "none") {
                if (!data.binding(words[2])) return fail(lineNumber, "alias " + words[2] + " isn't bound above");
                c.alias = words[2];
            }
            if (words.size() == 5 && (words[3] != "blend" || !number(words[4], c.blend) || c.blend < 0))
                return fail(lineNumber, "blend <seconds>, from 0");
            if (!data.cameras.empty() && c.time <= data.cameras.back().time)
                return fail(lineNumber, "camera times must increase");
            data.cameras.push_back(std::move(c));
        } else if (word == "letterbox") {
            SequenceLetterbox l;
            l.line = lineNumber;
            if ((words.size() != 3 && words.size() != 5) || !timeOf(words[1], l.time) ||
                (words[2] != "on" && words[2] != "off"))
                return fail(lineNumber, "letterbox <time> <on|off> [fade <seconds>]");
            l.on = words[2] == "on";
            if (words.size() == 5 && (words[3] != "fade" || !number(words[4], l.fade) || l.fade < 0))
                return fail(lineNumber, "fade <seconds>, from 0");
            if (!data.letterbox.empty() && l.time <= data.letterbox.back().time)
                return fail(lineNumber, "letterbox times must increase");
            data.letterbox.push_back(l);
        } else if (word == "audio") {
            SequenceAudio a;
            a.line = lineNumber;
            if (words.size() < 3 || !timeOf(words[1], a.time))
                return fail(
                    lineNumber, "audio <time> \"<clip>\" [category <name>] [volume <v>] [on <alias>] [subtitle <key> "
                                "for <seconds>]");
            a.clip = words[2];
            if (a.clip.empty()) return fail(lineNumber, "an empty clip path");
            for (size_t i = 3; i < words.size(); i += 2) {
                const std::string& option = words[i];
                if (i + 1 >= words.size()) return fail(lineNumber, option + " needs a value");
                const std::string& value = words[i + 1];
                if (option == "category") {
                    if (value != "effects" && value != "music" && value != "voice" && value != "ui")
                        return fail(lineNumber, "category is effects, music, voice or ui");
                    a.category = value;
                } else if (option == "volume") {
                    if (!number(value, a.volume) || a.volume < 0 || a.volume > 4)
                        return fail(lineNumber, "volume is a number from 0 to 4");
                } else if (option == "on") {
                    if (!data.binding(value)) return fail(lineNumber, "alias " + value + " isn't bound above");
                    a.on = value;
                } else if (option == "subtitle") {
                    if (i + 3 >= words.size() || words[i + 2] != "for" || !number(words[i + 3], a.subtitleFor) ||
                        a.subtitleFor <= 0)
                        return fail(lineNumber, "subtitle <key> for <seconds>");
                    if (!identifier(value)) return fail(lineNumber, "\"" + value + "\" isn't a text key");
                    a.subtitle = value;
                    i += 2;
                } else {
                    return fail(lineNumber, "unknown audio option \"" + option + "\"");
                }
            }
            data.audio.push_back(std::move(a));
        } else if (word == "subtitle") {
            SequenceSubtitle s;
            s.line = lineNumber;
            if (words.size() != 5 || !timeOf(words[1], s.time) || words[3] != "for" || !number(words[4], s.duration) ||
                s.duration <= 0)
                return fail(lineNumber, "subtitle <time> <key> for <seconds>");
            s.key = words[2];
            if (!identifier(s.key)) return fail(lineNumber, "\"" + s.key + "\" isn't a text key");
            data.subtitles.push_back(std::move(s));
        } else {
            return fail(lineNumber, "unknown line \"" + word + "\"");
        }
    }
    if (!version) return fail(1, "the first line must be \"swsequence 1\"");
    if (track && track->keys.empty())
        return fail(
            track->line, "track " + track->alias + " " + track->component + "." + track->field + " has no keys");
    if (!haveDuration) return fail(lastLine, "a duration line is required");
    for (const Timed& t : timed)
        if (t.time > data.duration)
            return fail(t.line, "time " + numberText(t.time) + " is past the duration, " + numberText(data.duration));
    out = std::move(data);
    return true;
}

bool readSequence(const std::filesystem::path& file, const std::string& shown, SequenceData& out, Diagnostic& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = Diagnostic{};
        error.code = "SequenceMissing";
        error.file = shown;
        error.message = "can't open the file";
        return false;
    }
    std::stringstream text;
    text << in.rdbuf();
    return parseSequence(text.str(), shown, out, error);
}

std::string sequenceText(const SequenceData& data) {
    std::string out = "swsequence 1\nduration " + numberText(data.duration) + "\n";
    if (!data.bindings.empty()) out += "\n";
    for (const SequenceBinding& b : data.bindings) {
        out +=
            "bind " + b.alias + (b.kind == SequenceBinding::Kind::Entity ? " entity " : " spawn ") + quoted(b.target);
        if (b.hasAt) out += " at " + numberText(b.at.x) + " " + numberText(b.at.y) + " " + numberText(b.at.z);
        out += "\n";
    }
    for (const SequenceTrack& t : data.tracks) {
        out += "\ntrack " + t.alias + " " + t.component + "." + t.field + "\n";
        for (const SequenceKey& k : t.keys) {
            out += "  key " + numberText(k.time) + " " + k.value;
            if (k.interp != SequenceInterp::Default) out += std::string(" ") + interpName(k.interp);
            out += "\n";
        }
    }
    if (!data.cameras.empty() || !data.letterbox.empty()) out += "\n";
    for (const SequenceCamera& c : data.cameras) {
        out += "camera " + numberText(c.time) + " " + (c.alias.empty() ? "none" : c.alias);
        if (c.blend > 0) out += " blend " + numberText(c.blend);
        out += "\n";
    }
    for (const SequenceLetterbox& l : data.letterbox) {
        out += "letterbox " + numberText(l.time) + (l.on ? " on" : " off");
        if (l.fade > 0) out += " fade " + numberText(l.fade);
        out += "\n";
    }
    if (!data.audio.empty() || !data.subtitles.empty()) out += "\n";
    for (const SequenceAudio& a : data.audio) {
        out += "audio " + numberText(a.time) + " " + quoted(a.clip);
        if (a.category != "effects") out += " category " + a.category;
        if (a.volume != 1) out += " volume " + numberText(a.volume);
        if (!a.on.empty()) out += " on " + a.on;
        if (!a.subtitle.empty()) out += " subtitle " + a.subtitle + " for " + numberText(a.subtitleFor);
        out += "\n";
    }
    for (const SequenceSubtitle& s : data.subtitles)
        out += "subtitle " + numberText(s.time) + " " + s.key + " for " + numberText(s.duration) + "\n";
    if (!data.events.empty()) out += "\n";
    for (const SequenceEvent& e : data.events) out += "event " + numberText(e.time) + " " + e.name + "\n";
    return out;
}

SequenceInterp resolvedInterp(SequenceInterp interp, const Field& field) {
    const bool numeric = field.type == FieldType::Float || field.type == FieldType::Vec2 ||
                         field.type == FieldType::Vec3 || field.type == FieldType::Color ||
                         field.type == FieldType::Rotation;
    if (!numeric) return SequenceInterp::Step;
    return interp == SequenceInterp::Default ? SequenceInterp::Linear : interp;
}

bool keyableField(const Field& field) {
    return field.type != FieldType::Entity && field.type != FieldType::MaterialOverrides;
}

const ComponentInfo* trackComponent(const SequenceTrack& track) { return findComponent(track.component); }

const Field* trackField(const SequenceTrack& track) {
    const ComponentInfo* info = trackComponent(track);
    if (!info) return nullptr;
    for (const Field& f : info->fields)
        if (f.name == track.field) return &f;
    return nullptr;
}

void validateSequence(
    const SequenceData& data, const World& world, const Assets* assets, const std::string& file,
    std::vector<Diagnostic>& problems) {
    auto problem = [&](int line, std::string code, std::string message, bool error = true) {
        Diagnostic d;
        d.code = std::move(code);
        d.severity = error ? DiagnosticSeverity::Error : DiagnosticSeverity::Warning;
        d.file = file;
        d.line = line;
        d.message = std::move(message);
        problems.push_back(std::move(d));
    };
    auto named = [&](const std::string& name) {
        Entity found;
        world.forEachEntity([&](Entity e) {
            const Name* n = world.get<Name>(e);
            if (!found.valid() && n && n->value == name) found = e;
        });
        return found;
    };
    for (const SequenceBinding& b : data.bindings)
        if (b.kind == SequenceBinding::Kind::Entity && !named(b.target).valid())
            problem(b.line, "SequenceBindingMissing", "no entity in the scene is named \"" + b.target + "\"");
    static const Assets none;
    for (const SequenceTrack& t : data.tracks) {
        const ComponentInfo* info = trackComponent(t);
        const std::string what = t.component + "." + t.field;
        if (!info) {
            problem(t.line, "SequenceUnknownComponent", "no component is named " + t.component);
            continue;
        }
        const Field* f = trackField(t);
        if (!f) {
            std::string list;
            for (const Field& field : info->fields) list += (list.empty() ? "" : ", ") + field.name;
            problem(
                t.line, "SequenceUnknownField", t.component + " has no field " + t.field + " (it has " + list + ")");
            continue;
        }
        if (!keyableField(*f)) {
            problem(
                t.line, "SequenceFieldNotKeyable", what + " can't be keyed (entity links and material lists can't)");
            continue;
        }
        // Each value parses as the field, into a scratch component.
        World scratch;
        const Entity e = scratch.create();
        info->add(scratch, e);
        char* component = static_cast<char*>(info->get(scratch, e));
        for (const SequenceKey& k : t.keys) {
            std::vector<std::string> warnings;
            if (!parseFieldValue(*f, k.value, component + f->offset, assets ? *assets : none, warnings))
                problem(k.line, "SequenceBadValue", "\"" + k.value + "\" isn't a value for " + what);
            else if (assets)
                for (const std::string& w : warnings) problem(k.line, "SequenceBadValue", w);
            if (resolvedInterp(k.interp, *f) == SequenceInterp::Step && k.interp != SequenceInterp::Default &&
                k.interp != SequenceInterp::Step)
                problem(k.line, "SequenceStepOnly", what + " only steps: linear and smooth need a number field");
        }
        const SequenceBinding* b = data.binding(t.alias);
        if (b && b->kind == SequenceBinding::Kind::Entity) {
            const Entity target = named(b->target);
            if (target.valid() && !info->has(world, target))
                problem(
                    t.line, "SequenceMissingComponent",
                    "\"" + b->target + "\" has no " + t.component + ": the track is skipped unless game code adds one",
                    false);
        }
    }
    // A camera line's alias must be a camera.
    const ComponentInfo* cameraInfo = findComponent("Camera");
    for (const SequenceCamera& c : data.cameras) {
        const SequenceBinding* b = c.alias.empty() ? nullptr : data.binding(c.alias);
        if (!b || b->kind != SequenceBinding::Kind::Entity || !cameraInfo) continue;
        const Entity target = named(b->target);
        if (target.valid() && !cameraInfo->has(world, target))
            problem(c.line, "SequenceNotCamera", "\"" + b->target + "\" has no Camera to cut or blend to");
    }
}

}   // namespace shockwave
