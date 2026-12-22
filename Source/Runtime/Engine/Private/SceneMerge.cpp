// Scene diff and three-way merge (TW1): see Engine/SceneMerge.h and docs/TeamWorkflow.md.
#include <Engine/SceneMerge.h>

#include <Engine/Components.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>

namespace shockwave {

namespace {

std::string quote(const std::string& s) {
    std::ostringstream out;
    out << std::quoted(s);
    return out.str();
}

std::string trim(std::string_view s) {
    const size_t a = s.find_first_not_of(" \t");
    if (a == std::string_view::npos) return {};
    const size_t b = s.find_last_not_of(" \t");
    return std::string(s.substr(a, b - a + 1));
}

// The words of a value: quoted strings stay one word (with their quotes).
std::vector<std::string> words(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        std::string w;
        if (s[i] == '"') {
            w += s[i++];
            while (i < s.size() && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < s.size()) w += s[i++];
                w += s[i++];
            }
            if (i < s.size()) w += s[i++];
        } else {
            while (i < s.size() && s[i] != ' ' && s[i] != '\t') w += s[i++];
        }
        out.push_back(std::move(w));
    }
    return out;
}

bool number(const std::string& w, double& v) {
    const char* begin = w.data();
    if (!w.empty() && w[0] == '+') ++begin;
    const auto [end, ec] = std::from_chars(begin, w.data() + w.size(), v);
    return ec == std::errc{} && end == w.data() + w.size();
}

// Two values as a scene loader would read them: words, numbers by value.
bool sameValue(const std::string& a, const std::string& b) {
    if (a == b) return true;
    const auto wa = words(a), wb = words(b);
    if (wa.size() != wb.size()) return false;
    for (size_t i = 0; i < wa.size(); ++i) {
        if (wa[i] == wb[i]) continue;
        double x = 0, y = 0;
        if (!number(wa[i], x) || !number(wb[i], y)) return false;
        if (std::abs(x - y) > 1e-6 * std::max(1.0, std::abs(x))) return false;
    }
    return true;
}

bool isEntityField(const std::string& component, const std::string& field) {
    for (const ComponentInfo& info : registeredComponents()) {
        if (info.name != component) continue;
        for (const Field& f : info.fields)
            if (f.name == field) return f.type == FieldType::Entity;
        return false;
    }
    return false;
}

std::string unquote(const std::string& w) {
    if (w.size() < 2 || w.front() != '"') return w;
    std::istringstream in(w);
    std::string out;
    in >> std::quoted(out);
    return out;
}

// ---- Matching ---------------------------------------------------------------------------

// For each entity of a, the index of its match in b (or -1), and how it matched.
struct Matching {
    std::vector<int> aToB, bToA;
    std::vector<std::string> how;   // per a entity: "@...", "by name", "by position"
};

std::string shortId(const std::string& id) { return "@" + id.substr(0, std::min<size_t>(8, id.size())) + "..."; }

Matching match(const SceneText& a, const SceneText& b, bool positions) {
    Matching m;
    m.aToB.assign(a.entities.size(), -1);
    m.bToA.assign(b.entities.size(), -1);
    m.how.assign(a.entities.size(), {});
    auto link = [&](size_t i, size_t j, std::string how) {
        m.aToB[i] = int(j);
        m.bToA[j] = int(i);
        m.how[i] = std::move(how);
    };
    std::unordered_map<std::string, std::vector<size_t>> idsB, namesA, namesB;
    for (size_t j = 0; j < b.entities.size(); ++j)
        if (const std::string id = b.entities[j].identity(); !id.empty()) idsB[id].push_back(j);
    for (size_t i = 0; i < a.entities.size(); ++i) {
        const std::string id = a.entities[i].identity();
        if (id.empty()) continue;
        const auto found = idsB.find(id);
        if (found != idsB.end() && found->second.size() == 1 && m.bToA[found->second[0]] < 0)
            link(i, found->second[0], shortId(id));
    }
    for (size_t i = 0; i < a.entities.size(); ++i)
        if (m.aToB[i] < 0 && a.entities[i].named) namesA[a.entities[i].name].push_back(i);
    for (size_t j = 0; j < b.entities.size(); ++j)
        if (m.bToA[j] < 0 && b.entities[j].named) namesB[b.entities[j].name].push_back(j);
    for (size_t i = 0; i < a.entities.size(); ++i) {
        if (m.aToB[i] >= 0 || !a.entities[i].named) continue;
        const auto& name = a.entities[i].name;
        const auto found = namesB.find(name);
        if (namesA[name].size() == 1 && found != namesB.end() && found->second.size() == 1) {
            // An entity with an identity on one side only is still the same entity.
            link(i, found->second[0], "by name");
        }
    }
    if (!positions) return m;
    std::vector<size_t> leftA, leftB;
    for (size_t i = 0; i < a.entities.size(); ++i)
        if (m.aToB[i] < 0 && a.entities[i].identity().empty()) leftA.push_back(i);
    for (size_t j = 0; j < b.entities.size(); ++j)
        if (m.bToA[j] < 0 && b.entities[j].identity().empty()) leftB.push_back(j);
    for (size_t k = 0; k < std::min(leftA.size(), leftB.size()); ++k) link(leftA[k], leftB[k], "by position");
    return m;
}

// ---- Values in a comparable form ----------------------------------------------------------

// One entity's values keyed "Component.field" ("Component" alone marks presence), with links
// by block position replaced by the key of the record they point at, so files with blocks in
// a different order compare equal.
using Values = std::map<std::string, std::string>;

std::string entityLabel(const SceneTextEntity& e, size_t index) {
    return e.named ? quote(e.name) : "entity " + std::to_string(index);
}

struct Side {
    const SceneText* scene;
    std::vector<int> record;   // per entity: its record in the merge/diff, -1 none
    std::unordered_map<std::string, std::vector<size_t>> ids, names;   // filled by index()

    Side(const SceneText* s) : scene(s), record(s->entities.size(), -1) {
        for (size_t i = 0; i < s->entities.size(); ++i) {
            if (const std::string id = s->entities[i].identity(); !id.empty()) ids[id].push_back(i);
            if (s->entities[i].named) names[s->entities[i].name].push_back(i);
        }
    }
    // The entity a link names in this file: by block position, "@id" or a unique name.
    int target(const std::string& value) const {
        int ordinal = -1;
        const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), ordinal);
        if (ec == std::errc{} && end == value.data() + value.size())
            return ordinal >= 0 && size_t(ordinal) < scene->entities.size() ? ordinal : -1;
        const auto& map = value.size() > 1 && value[0] == '@' ? ids : names;
        const auto found = map.find(value[0] == '@' ? value.substr(1) : unquote(value));
        return found != map.end() && found->second.size() == 1 ? int(found->second[0]) : -1;
    }
};

std::string linkKey(int record) { return "\x01record " + std::to_string(record); }

Values valuesOf(const Side& side, size_t index) {
    Values out;
    const SceneTextEntity& e = side.scene->entities[index];
    out["(name)"] = e.named ? quote(e.name) : "(none)";
    for (const SceneTextComponent& c : e.components) {
        out[c.name] = "";
        for (const SceneTextField& f : c.fields) {
            std::string value = f.value;
            // Links compare by what they point at, however they were written.
            if (value != "none" && isEntityField(c.name, f.name))
                if (const int target = side.target(value); target >= 0 && side.record[size_t(target)] >= 0)
                    value = linkKey(side.record[size_t(target)]);
            out[c.name + "." + f.name] = value;
        }
    }
    return out;
}

bool sameValues(const std::optional<std::string>& a, const std::optional<std::string>& b) {
    if (!a || !b) return !a && !b;
    return sameValue(*a, *b);
}

std::optional<std::string> lookup(const Values& v, const std::string& key) {
    const auto it = v.find(key);
    if (it == v.end()) return std::nullopt;
    return it->second;
}

std::vector<std::string> keysInOrder(const std::vector<const Values*>& sets) {
    // Component presence keys sort before their fields ("Light" < "Light.color").
    std::set<std::string> keys;
    for (const Values* v : sets)
        for (const auto& [k, _] : *v) keys.insert(k);
    return {keys.begin(), keys.end()};
}

std::string shown(const std::optional<std::string>& v, const std::vector<std::string>& recordLabels) {
    if (!v) return "(none)";
    if (v->rfind("\x01record ", 0) == 0) {
        const int r = std::stoi(v->substr(8));
        return r >= 0 && size_t(r) < recordLabels.size() ? recordLabels[size_t(r)] : "(an entity)";
    }
    return *v;
}

}   // namespace

std::string SceneTextEntity::identity() const {
    for (const SceneTextComponent& c : components) {
        if (c.name != "PersistentIdentity") continue;
        for (const SceneTextField& f : c.fields)
            if (f.name == "id") return unquote(trim(f.value));
    }
    return {};
}

bool parseSceneText(std::string_view text, const std::string& path, SceneText& out, std::string& error) {
    out = {};
    bool versionSeen = false;
    SceneTextEntity* entity = nullptr;
    SceneTextComponent* component = nullptr;
    std::vector<std::string> pendingComments;
    int lineNumber = 0;
    size_t at = 0;
    auto fail = [&](const std::string& why) {
        error = path + ":" + std::to_string(lineNumber) + ": " + why;
        return false;
    };
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(at, end - at));
        at = end + 1;
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::string body = trim(line);
        if (body.empty()) {
            if (end == text.size()) break;
            continue;
        }
        const bool indented = line[0] == ' ' || line[0] == '\t';
        if (body[0] == '#') {
            if (entity)
                entity->comments.push_back(body);
            else if (versionSeen && !out.entities.empty())
                pendingComments.push_back(body);
            if (end == text.size()) break;
            continue;
        }
        const std::vector<std::string> w = words(body);
        if (!indented && (w[0] == "shockwave_scene" || w[0] == "shockwave_prefab")) {
            int version = 0;
            if (w.size() < 2 || !std::from_chars(w[1].data(), w[1].data() + w[1].size(), version).ptr)
                return fail("bad version line");
            out.prefab = w[0] == "shockwave_prefab";
            out.version = version;
            if (!out.prefab && (version < 2 || version > 3))
                return fail(
                    "scene version " + std::to_string(version) +
                    " can't be compared or merged; open and save it in the editor first");
            versionSeen = true;
        } else if (!versionSeen) {
            return fail("not a Shockwave scene");
        } else if (!indented && w[0] == "entity") {
            out.entities.emplace_back();
            entity = &out.entities.back();
            entity->line = lineNumber;
            entity->comments = std::move(pendingComments);
            pendingComments.clear();
            component = nullptr;
            if (w.size() > 1) {
                entity->name = unquote(w[1]);
                entity->named = true;
            }
        } else if (!indented && w[0] == "end") {
            entity = nullptr;
            component = nullptr;
        } else if (!indented) {
            if (!out.entities.empty() || entity) return fail("'" + w[0] + "' outside an entity");
            out.header.push_back(body);
        } else if (!entity) {
            return fail("an indented line outside an entity");
        } else if (w.size() == 1) {
            entity->components.push_back({w[0], {}});
            component = &entity->components.back();
        } else if (!component) {
            return fail("'" + w[0] + "' outside a component");
        } else {
            component->fields.push_back({w[0], trim(std::string_view(body).substr(w[0].size()))});
        }
        if (end == text.size()) break;
    }
    if (!versionSeen) return fail("not a Shockwave scene");
    return true;
}

std::string writeSceneText(const SceneText& scene) {
    std::ostringstream out;
    if (scene.prefab) {
        out << "# Shockwave prefab: the first entity is the root, the rest hang under it\n";
        out << "shockwave_prefab " << scene.version << "\n";
    } else {
        out << "# Shockwave scene\n";
        out << "shockwave_scene " << scene.version << "\n";
    }
    for (const std::string& h : scene.header) out << h << "\n";
    for (const SceneTextEntity& e : scene.entities) {
        out << "\n";
        for (const std::string& c : e.comments) out << c << "\n";
        out << "entity";
        if (e.named) out << ' ' << quote(e.name);
        out << "\n";
        for (const SceneTextComponent& c : e.components) {
            out << "  " << c.name << "\n";
            for (const SceneTextField& f : c.fields) out << "    " << f.name << ' ' << f.value << "\n";
        }
        out << "end\n";
    }
    return out.str();
}

// ---- Diff -----------------------------------------------------------------------------------

SceneDiff diffScenes(const SceneText& before, const SceneText& after) {
    SceneDiff diff;
    const Matching m = match(before, after, true);
    // Records: one per matched pair, then the unmatched of each side.
    Side a(&before), b(&after);
    std::vector<std::string> labels;
    for (size_t i = 0; i < before.entities.size(); ++i) {
        a.record[i] = int(labels.size());
        if (m.aToB[i] >= 0) b.record[size_t(m.aToB[i])] = int(labels.size());
        labels.push_back(entityLabel(before.entities[i], i));
    }
    for (size_t j = 0; j < after.entities.size(); ++j)
        if (b.record[j] < 0) {
            b.record[j] = int(labels.size());
            labels.push_back(entityLabel(after.entities[j], j));
        }
    auto matchOf = [](const SceneTextEntity& e) {
        const std::string id = e.identity();
        return id.empty() ? std::string(e.named ? "by name" : "by position") : shortId(id);
    };
    for (size_t j = 0; j < after.entities.size(); ++j) {
        if (m.bToA[j] >= 0) continue;
        diff.entities.push_back({'+', entityLabel(after.entities[j], j), matchOf(after.entities[j]), {}});
        ++diff.added;
    }
    for (size_t i = 0; i < before.entities.size(); ++i) {
        if (m.aToB[i] < 0) {
            diff.entities.push_back({'-', entityLabel(before.entities[i], i), matchOf(before.entities[i]), {}});
            ++diff.removed;
            continue;
        }
        const Values va = valuesOf(a, i), vb = valuesOf(b, size_t(m.aToB[i]));
        SceneEntityDiff d{'~', entityLabel(after.entities[size_t(m.aToB[i])], size_t(m.aToB[i])), m.how[i], {}};
        for (const std::string& key : keysInOrder({&va, &vb})) {
            const auto x = lookup(va, key), y = lookup(vb, key);
            if (sameValues(x, y)) continue;
            const size_t dot = key.find('.');
            SceneFieldChange change;
            change.component = key.substr(0, dot);
            change.field = dot == std::string::npos ? std::string() : key.substr(dot + 1);
            if (change.field.empty() && key != "(name)") {   // a component added or removed
                change.before = x ? "present" : "(none)";
                change.after = y ? "present" : "(none)";
            } else {
                change.before = shown(x, labels);
                change.after = shown(y, labels);
            }
            d.changes.push_back(std::move(change));
        }
        if (d.changes.empty()) continue;
        diff.entities.push_back(std::move(d));
        ++diff.changed;
    }
    return diff;
}

std::string sceneDiffText(const std::string& shownName, const SceneDiff& diff) {
    std::ostringstream out;
    out << shownName << ": ";
    if (diff.equal()) {
        out << "no differences\n";
        return out.str();
    }
    out << diff.added << " added, " << diff.removed << " removed, " << diff.changed << " changed\n";
    for (const SceneEntityDiff& e : diff.entities) {
        out << e.kind << " entity " << (e.label.rfind("entity ", 0) == 0 ? e.label.substr(7) : e.label) << " ("
            << e.match << ")\n";
        for (const SceneFieldChange& c : e.changes) {
            if (c.component == "(name)")
                out << "  name " << c.before << " -> " << c.after << "\n";
            else if (c.field.empty())
                out << "  " << (c.after == "(none)" ? "- " : "+ ") << c.component << "\n";
            else
                out << "  " << c.component << "." << c.field << " " << c.before << " -> " << c.after << "\n";
        }
    }
    return out.str();
}

namespace {
std::string json(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
            out += buffer;
        } else {
            out += c;
        }
    }
    return out + "\"";
}
}   // namespace

std::string sceneDiffJson(const std::string& before, const std::string& after, const SceneDiff& diff) {
    std::ostringstream out;
    out << "{\n  \"format\": 1,\n  \"mode\": \"diff-scene\",\n  \"old\": " << json(before)
        << ",\n  \"new\": " << json(after) << ",\n  \"equal\": " << (diff.equal() ? "true" : "false")
        << ",\n  \"added\": " << diff.added << ",\n  \"removed\": " << diff.removed
        << ",\n  \"changed\": " << diff.changed << ",\n  \"entities\": [";
    for (size_t i = 0; i < diff.entities.size(); ++i) {
        const SceneEntityDiff& e = diff.entities[i];
        out << (i ? "," : "") << "\n    {\"kind\": "
            << json(
                   e.kind == '+'   ? "added"
                   : e.kind == '-' ? "removed"
                                   : "changed")
            << ", \"entity\": " << json(e.label) << ", \"match\": " << json(e.match) << ", \"changes\": [";
        for (size_t k = 0; k < e.changes.size(); ++k) {
            const SceneFieldChange& c = e.changes[k];
            out << (k ? ", " : "") << "{\"component\": " << json(c.component) << ", \"field\": " << json(c.field)
                << ", \"old\": " << json(c.before) << ", \"new\": " << json(c.after) << "}";
        }
        out << "]}";
    }
    out << (diff.entities.empty() ? "" : "\n  ") << "]\n}\n";
    return out.str();
}

// ---- Merge ----------------------------------------------------------------------------------

SceneMergeResult mergeScenes(const SceneText& base, const SceneText& ours, const SceneText& theirs) {
    SceneMergeResult result;
    const Matching bo = match(base, ours, true), bt = match(base, theirs, true);
    // Additions on both sides are one entity only when their identities match.
    Side b(&base), o(&ours), t(&theirs);
    struct Record {
        int base = -1, ours = -1, theirs = -1;
        std::string label;
    };
    std::vector<Record> records;
    for (size_t i = 0; i < base.entities.size(); ++i) {
        Record r{int(i), bo.aToB[i], bt.aToB[i], entityLabel(base.entities[i], i)};
        b.record[i] = int(records.size());
        if (r.ours >= 0) o.record[size_t(r.ours)] = int(records.size());
        if (r.theirs >= 0) t.record[size_t(r.theirs)] = int(records.size());
        records.push_back(r);
    }
    std::unordered_map<std::string, int> addedIds;
    for (size_t j = 0; j < ours.entities.size(); ++j) {
        if (o.record[j] >= 0) continue;
        o.record[j] = int(records.size());
        if (const std::string id = ours.entities[j].identity(); !id.empty()) addedIds[id] = int(records.size());
        records.push_back({-1, int(j), -1, entityLabel(ours.entities[j], j)});
    }
    for (size_t j = 0; j < theirs.entities.size(); ++j) {
        if (t.record[j] >= 0) continue;
        const std::string id = theirs.entities[j].identity();
        if (const auto found = id.empty() ? addedIds.end() : addedIds.find(id); found != addedIds.end()) {
            t.record[j] = found->second;
            records[size_t(found->second)].theirs = int(j);
            continue;
        }
        t.record[j] = int(records.size());
        records.push_back({-1, -1, int(j), entityLabel(theirs.entities[j], j)});
    }
    std::vector<std::string> labels;
    for (const Record& r : records) {
        const std::string id = r.ours >= 0     ? ours.entities[size_t(r.ours)].identity()
                               : r.theirs >= 0 ? theirs.entities[size_t(r.theirs)].identity()
                                               : base.entities[size_t(r.base)].identity();
        labels.push_back(
            (r.label.rfind("entity ", 0) == 0 ? r.label : "entity " + r.label) +
            (id.empty() ? "" : " (" + shortId(id) + ")"));
    }
    auto conflict = [&](size_t record, std::string field, std::optional<std::string> vb, std::optional<std::string> vo,
                        std::optional<std::string> vt) {
        result.conflicts.push_back(
            {labels[record], std::move(field), shown(vb, labels), shown(vo, labels), shown(vt, labels)});
    };

    // Each record's merged values (empty optional: left out of the output).
    std::vector<std::optional<Values>> merged(records.size());
    std::vector<const SceneTextEntity*> shape(records.size(), nullptr);   // whose comments and order
    for (size_t r = 0; r < records.size(); ++r) {
        const Record& rec = records[r];
        const std::optional<Values> vb = rec.base >= 0 ? std::optional(valuesOf(b, size_t(rec.base))) : std::nullopt;
        const std::optional<Values> vo = rec.ours >= 0 ? std::optional(valuesOf(o, size_t(rec.ours))) : std::nullopt;
        const std::optional<Values> vt =
            rec.theirs >= 0 ? std::optional(valuesOf(t, size_t(rec.theirs))) : std::nullopt;
        shape[r] = rec.ours >= 0     ? &ours.entities[size_t(rec.ours)]
                   : rec.theirs >= 0 ? &theirs.entities[size_t(rec.theirs)]
                                     : nullptr;
        auto same = [](const std::optional<Values>& x, const std::optional<Values>& y) {
            if (!x || !y) return !x && !y;
            for (const std::string& key : keysInOrder({&*x, &*y}))
                if (!sameValues(lookup(*x, key), lookup(*y, key))) return false;
            return true;
        };
        if (vb && (!vo || !vt)) {   // removed on at least one side
            if (!vo && !vt) continue;
            const bool oursKept = vo.has_value();
            const std::optional<Values>& kept = oursKept ? vo : vt;
            if (same(vb, kept)) continue;   // unchanged on the side that kept it: removed
            conflict(r, "(entity)", "present", oursKept ? "changed" : "(removed)", oursKept ? "(removed)" : "changed");
            if (oursKept) merged[r] = vo;   // ours' value: kept as ours changed it
            continue;
        }
        if (!vb && vo && vt && !same(vo, vt)) {   // added on both sides with one identity
            Values out;
            for (const std::string& key : keysInOrder({&*vo, &*vt})) {
                const auto x = lookup(*vo, key), y = lookup(*vt, key);
                if (x && y && !sameValue(*x, *y)) conflict(r, key, std::nullopt, x, y);
                if (x)
                    out[key] = *x;
                else if (y)
                    out[key] = *y;
            }
            merged[r] = std::move(out);
            continue;
        }
        if (!vb) {
            merged[r] = vo ? vo : vt;
            continue;
        }
        // In all three: component by component, field by field.
        Values out;
        std::set<std::string> components;
        for (const Values* v : {&*vb, &*vo, &*vt})
            for (const auto& [key, _] : *v)
                if (key.find('.') == std::string::npos) components.insert(key);
        for (const std::string& comp : components) {
            const bool inB = vb->count(comp), inO = vo->count(comp), inT = vt->count(comp);
            auto fieldsOf = [&](const Values& v) {
                Values f;
                for (const auto& [key, value] : v)
                    if (key == comp || key.rfind(comp + ".", 0) == 0) f[key] = value;
                return f;
            };
            const Values fb = fieldsOf(*vb), fo = fieldsOf(*vo), ft = fieldsOf(*vt);
            if (inB && (!inO || !inT)) {   // removed on a side
                if (!inO && !inT) continue;
                const Values& kept = inO ? fo : ft;
                if (same(fb, kept)) continue;
                conflict(r, comp, "present", inO ? "changed" : "(removed)", inO ? "(removed)" : "changed");
                if (inO) out.insert(fo.begin(), fo.end());
                continue;
            }
            if (!inO && !inT) continue;
            for (const std::string& key : keysInOrder({&fb, &fo, &ft})) {
                const auto x = lookup(fb, key), y = lookup(fo, key), z = lookup(ft, key);
                std::optional<std::string> pick;
                if (sameValues(x, y))
                    pick = z;
                else if (sameValues(x, z) || sameValues(y, z))
                    pick = y;
                else {
                    conflict(r, key, x, y, z);
                    pick = y;
                }
                if (pick) out[key] = *pick;
            }
        }
        merged[r] = std::move(out);
    }

    // Order: base order, then ours' additions and theirs' after the entity they followed.
    std::vector<int> order;
    for (size_t r = 0; r < records.size(); ++r)
        if (records[r].base >= 0) order.push_back(int(r));
    auto place = [&](const Side& side, bool oursSide) {
        for (size_t j = 0; j < side.scene->entities.size(); ++j) {
            const int r = side.record[j];
            const Record& rec = records[size_t(r)];
            if (rec.base >= 0 || std::find(order.begin(), order.end(), r) != order.end()) continue;
            if (!oursSide && rec.ours >= 0) continue;   // added on both: ours placed it
            size_t at = 0;   // first in its file: first in the output
            if (j > 0) {
                at = order.size();   // the entity it followed is gone: the end
                const int before = side.record[j - 1];
                const auto found = std::find(order.begin(), order.end(), before);
                if (found != order.end()) at = size_t(found - order.begin()) + 1;
            }
            // Theirs go after ours' additions at the same place.
            while (!oursSide && at < order.size() && records[size_t(order[at])].base < 0 &&
                   records[size_t(order[at])].ours >= 0)
                ++at;
            order.insert(order.begin() + std::ptrdiff_t(at), r);
        }
    };
    place(o, true);
    place(t, false);

    // Write it out: a link to a record is "@id" when the target has a unique identity, else
    // its name when unique, else its block position (what writeScene does).
    std::vector<std::string> linkText(records.size(), "none");
    {
        std::unordered_map<std::string, int> idCount, nameCount;
        for (int r : order)
            if (merged[size_t(r)]) {
                if (const auto id = lookup(*merged[size_t(r)], "PersistentIdentity.id"); id && unquote(*id) != "")
                    ++idCount[unquote(*id)];
                if (const auto name = lookup(*merged[size_t(r)], "(name)"); name && *name != "(none)")
                    ++nameCount[*name];
            }
        int next = 0;
        for (int r : order) {
            if (!merged[size_t(r)]) continue;
            const Values& v = *merged[size_t(r)];
            const auto id = lookup(v, "PersistentIdentity.id");
            const auto name = lookup(v, "(name)");
            if (!ours.prefab && id && !unquote(*id).empty() && idCount[unquote(*id)] == 1 &&
                unquote(*id).find_first_of(" \t\"") == std::string::npos)
                linkText[size_t(r)] = "@" + unquote(*id);
            else if (name && *name != "(none)" && nameCount[*name] == 1)
                linkText[size_t(r)] = *name;
            else
                linkText[size_t(r)] = std::to_string(next);
            ++next;
        }
    }
    result.merged.prefab = ours.prefab;
    result.merged.version = ours.prefab ? ours.version : 3;
    result.merged.header = ours.header;
    for (int r : order) {
        if (!merged[size_t(r)]) continue;
        const Values& v = *merged[size_t(r)];
        SceneTextEntity e;
        if (shape[size_t(r)]) e.comments = shape[size_t(r)]->comments;
        if (const auto name = lookup(v, "(name)"); name && *name != "(none)") {
            e.named = true;
            e.name = unquote(*name);
        }
        // Component order: as the shaping side wrote them, then any others.
        std::vector<std::string> comps;
        if (shape[size_t(r)])
            for (const SceneTextComponent& c : shape[size_t(r)]->components)
                if (v.count(c.name)) comps.push_back(c.name);
        for (const auto& [key, _] : v)
            if (key != "(name)" && key.find('.') == std::string::npos &&
                std::find(comps.begin(), comps.end(), key) == comps.end())
                comps.push_back(key);
        for (const std::string& comp : comps) {
            SceneTextComponent c{comp, {}};
            std::vector<std::string> fieldOrder;
            const SceneTextComponent* written = nullptr;
            if (shape[size_t(r)])
                for (const SceneTextComponent& sc : shape[size_t(r)]->components)
                    if (sc.name == comp) written = &sc;
            if (written)
                for (const SceneTextField& f : written->fields) fieldOrder.push_back(f.name);
            for (const auto& [key, _] : v)
                if (key.rfind(comp + ".", 0) == 0) {
                    const std::string field = key.substr(comp.size() + 1);
                    if (std::find(fieldOrder.begin(), fieldOrder.end(), field) == fieldOrder.end())
                        fieldOrder.push_back(field);
                }
            for (const std::string& field : fieldOrder) {
                const auto value = lookup(v, comp + "." + field);
                if (!value) continue;
                std::string text = *value;
                if (text.rfind("\x01record ", 0) == 0) {
                    const int target = std::stoi(text.substr(8));
                    text = target >= 0 && size_t(target) < linkText.size() ? linkText[size_t(target)] : "none";
                }
                c.fields.push_back({field, text});
            }
            e.components.push_back(std::move(c));
        }
        result.merged.entities.push_back(std::move(e));
    }
    return result;
}

std::string sceneConflictsText(const std::string& oursName, const std::vector<SceneMergeConflict>& conflicts) {
    std::ostringstream out;
    out << "# " << conflicts.size() << " conflict" << (conflicts.size() == 1 ? "" : "s") << " merging " << oursName
        << ". The scene has ours' value at each; fix them in the editor or by hand.\n"
        << "# entity | component.field | base | ours | theirs\n";
    for (const SceneMergeConflict& c : conflicts)
        out << c.entity << " | " << c.field << " | " << c.base << " | " << c.ours << " | " << c.theirs << "\n";
    return out.str();
}

}   // namespace shockwave
