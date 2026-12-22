// Rename and move assets with every reference fixed (TW3, docs/TeamWorkflow.md#moving-assets).
#include <GameFramework/AssetMove.h>

#include <Assets/AssetGraph.h>
#include <Assets/ImportSettings.h>
#include <Core/SafePath.h>
#include <GameFramework/LevelAssets.h>
#include <Projects/Project.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>

namespace shockwave {
namespace fs = std::filesystem;

namespace {

// How a reference was written, so the new one is written the same way.
enum class Form { Content, ContentRooted, Relative, Project };

struct Token {
    size_t start = 0, length = 0;
};

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Lines without their "\n"; a "\r" stays with its line (the edit keeps it).
std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t end = text.find('\n', at);
        if (end == std::string::npos) {
            if (at < text.size()) lines.push_back(text.substr(at));
            break;
        }
        lines.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return lines;
}

bool hashComments(const fs::path& file) {
    const std::string ext = file.extension().string();
    return ext.starts_with(".sw") || ext == ".mtl";
}

// The words of a line that could be paths: split at spaces, quotes and punctuation a path
// in these formats never holds. A "#" comment (Shockwave's text formats) ends the line.
std::vector<Token> tokens(const std::string& line, bool comments) {
    static const std::string stops = " \t\r\"'()<>,;=[]{}";
    std::vector<Token> out;
    bool quoted = false;
    size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];
        if (c == '"') quoted = !quoted;
        if (comments && c == '#' && !quoted) break;
        if (stops.find(c) != std::string::npos) {
            ++i;
            continue;
        }
        const size_t start = i;
        while (i < line.size() && stops.find(line[i]) == std::string::npos && !(comments && !quoted && line[i] == '#'))
            ++i;
        out.push_back({start, i - start});
    }
    return out;
}

std::string normal(const fs::path& p) { return p.lexically_normal().generic_string(); }

// Whether word, written in the file `from` (an id), names target; how, in form.
bool resolves(
    const AssetGraph& graph, const std::string& from, const std::string& word, const std::string& target,
    bool projectOnly, Form& form) {
    if (word.empty() || word.find("://") != std::string::npos) return false;
    if (word == target) {
        form = Form::Project;
        return true;
    }
    if (projectOnly) return false;
    if (std::string why; !checkRelativePath(word.front() == '/' ? word.substr(1) : word, why)) {
        // Relative names may climb ("../textures/a.png"); those are checked below.
        if (word.find("..") == std::string::npos) return false;
    }
    if (word.front() == '/') {
        if (graph.contentId(word.substr(1)) == target) {
            form = Form::ContentRooted;
            return true;
        }
        return false;
    }
    if (word.find("..") == std::string::npos && graph.contentId(word) == target) {
        form = Form::Content;
        return true;
    }
    if (normal(fs::path(from).parent_path() / word) == target) {
        form = Form::Relative;
        return true;
    }
    return false;
}

std::string written(const AssetGraph& graph, Form form, const std::string& file, const std::string& target) {
    switch (form) {
    case Form::Content: return graph.contentName(target);
    case Form::ContentRooted: return "/" + graph.contentName(target);
    case Form::Relative: return fs::path(target).lexically_relative(fs::path(file).parent_path()).generic_string();
    case Form::Project: return target;
    }
    return target;
}

Diagnostic problem(const char* code, std::string message, std::string file = {}, int line = 0) {
    Diagnostic d;
    d.code = code;
    d.file = std::move(file);
    d.line = line;
    d.message = std::move(message);
    return d;
}

bool skippedFolder(const fs::path& name) {
    const std::string n = name.string();
    return n == "Saved" || n == ".git" || n.starts_with("build");
}

bool writeBytes(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
    out.close();
    return bool(out);
}

bool writable(const fs::path& path) {
    std::error_code ec;
    const fs::perms p = fs::status(path, ec).permissions();
    return !ec && (p & fs::perms::owner_write) != fs::perms::none;
}

}   // namespace

size_t AssetMovePlan::files() const {
    std::set<fs::path> files;
    for (const AssetMoveEdit& e : edits) files.insert(e.file);
    return files.size();
}

AssetMovePlan planAssetMove(
    const Project& project, const std::string& fromName, const std::string& toName, const AssetFolder* folder) {
    AssetMovePlan plan;
    auto refuse = [&](const char* code, std::string message) {
        plan.problems.push_back(problem(code, std::move(message)));
        return plan;
    };
    const std::string from = normal(fs::path(fromName)), to = normal(fs::path(toName));
    for (const std::string* p : {&from, &to})
        if (std::string why; p->empty() || !checkRelativePath(*p, why) || p->starts_with(".."))
            return refuse("AssetMoveOutside", "'" + *p + "' isn't a path inside Content");
    if (from == to) return refuse("AssetMoveSame", "'" + from + "' is already there");
    const fs::path source = project.assetFolder / from, target = project.assetFolder / to;
    std::error_code ec;
    if (!fs::exists(source, ec)) return refuse("AssetMoveMissing", "Content has no '" + from + "'");
    if (fs::exists(target, ec)) return refuse("AssetMoveTargetExists", "'" + to + "' already exists in Content");
    const bool folderMove = fs::is_directory(source, ec);
    if (folderMove && (to + "/").starts_with(from + "/"))
        return refuse("AssetMoveOutside", "a folder can't move into itself");

    // What moves: the file and its import settings, or every file under the folder.
    if (folderMove) {
        std::vector<fs::path> files;
        for (auto it = fs::recursive_directory_iterator(source, ec); !ec && it != fs::recursive_directory_iterator();
             it.increment(ec))
            if (it->is_regular_file()) files.push_back(it->path());
        std::sort(files.begin(), files.end());
        for (const fs::path& f : files) {
            const std::string rel = normal(f.lexically_relative(source));
            plan.moves.push_back({from + "/" + rel, to + "/" + rel});
        }
    } else {
        plan.moves.push_back({from, to});
        if (fs::is_regular_file(importSettingsPath(source), ec))
            plan.moves.push_back({from + ".swimport", to + ".swimport"});
    }

    // The graph over every file a provider reads, plus text model files and the project.
    auto graph = makeProjectAssetGraph(project, folder, nullptr);
    std::vector<fs::path> scanned;   // read whole, for relative names (no provider gives lines)
    for (auto it = fs::recursive_directory_iterator(project.root, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (it->is_directory() && skippedFolder(it->path().filename())) {
            it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file()) continue;
        std::string ext = it->path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (!assetProviders(ext).empty()) graph->add(graph->idFor(it->path()));
        if (ext == ".gltf" || ext == ".mtl" || it->path() == project.file) scanned.push_back(it->path());
    }
    std::map<std::string, std::string> moved;   // id -> new id
    for (const auto& [a, b] : plan.moves) moved[graph->contentId(a)] = graph->contentId(b);
    auto after = [&](const std::string& id) {
        const auto it = moved.find(id);
        return it == moved.end() ? id : it->second;
    };

    // Per referring file: which targets it names, on which line (0: anywhere).
    struct Want {
        std::string target;
        int line = 0;
        std::string via;
        bool projectOnly = false;
    };
    std::map<std::string, std::vector<Want>> wanted;   // referring id -> references to rewrite
    for (const auto& [id, node] : graph->nodes()) {
        if (!node.exists) continue;
        for (const AssetEdge& e : node.edges) {
            if (e.to.starts_with("builtin:")) continue;
            if (after(id) == id && after(e.to) == e.to) continue;   // nothing about it moves
            wanted[id].push_back({e.to, e.line, e.via, false});
        }
    }
    for (const fs::path& file : scanned) {
        const std::string id = graph->idFor(file);
        const bool projectFile = file == project.file;
        for (const auto& [old, now] : moved) wanted[id].push_back({old, 0, "", projectFile});
        // A moving model's own relative names (a .gltf's buffers and textures).
        if (!projectFile && after(id) != id) {
            const std::string text = readFile(file);
            for (const std::string& line : splitLines(text))
                for (const Token& t : tokens(line, hashComments(file))) {
                    const std::string word = line.substr(t.start, t.length);
                    const std::string resolved = normal(fs::path(id).parent_path() / word);
                    Form form;
                    if (word.find('.') != std::string::npos && graph->pathOf(resolved) != fs::path() &&
                        fs::is_regular_file(graph->pathOf(resolved), ec) && resolved != id &&
                        resolves(*graph, id, word, resolved, false, form) && form == Form::Relative)
                        wanted[id].push_back({resolved, 0, "", false});
                }
        }
    }

    for (const auto& [id, wants] : wanted) {
        const fs::path file = graph->pathOf(id);
        const std::string text = readFile(file);
        const std::vector<std::string> lines = splitLines(text);
        const bool comments = hashComments(file);
        std::map<int, std::map<size_t, std::pair<size_t, std::string>>> changes;   // line -> start -> (length, new)
        const std::string newId = after(id);
        for (const Want& w : wants) {
            const std::string newTarget = after(w.target);
            bool found = false;
            const int first = w.line > 0 ? w.line : 1, last = w.line > 0 ? w.line : int(lines.size());
            for (int n = first; n <= last && n <= int(lines.size()); ++n) {
                const std::string& line = lines[size_t(n - 1)];
                for (const Token& t : tokens(line, comments)) {
                    Form form;
                    if (!resolves(*graph, id, line.substr(t.start, t.length), w.target, w.projectOnly, form)) continue;
                    found = true;
                    const std::string now = written(*graph, form, newId, newTarget);
                    if (now != line.substr(t.start, t.length)) changes[n][t.start] = {t.length, now};
                }
            }
            if (!found && w.line > 0 && !w.projectOnly)
                plan.problems.push_back(problem(
                    "AssetMoveUnfound",
                    "the reference to " + w.target + (w.via.empty() ? "" : " (" + w.via + ")") +
                        " isn't on this line in a form the move can rewrite: fix it by hand, then move",
                    graph->idFor(file), w.line));
        }
        for (const auto& [n, edits] : changes) {
            const std::string& before = lines[size_t(n - 1)];
            std::string line = before;
            for (auto it = edits.rbegin(); it != edits.rend(); ++it)   // right to left keeps the starts
                line.replace(it->first, it->second.first, it->second.second);
            auto shown = [](std::string s) {
                if (!s.empty() && s.back() == '\r') s.pop_back();
                return s;
            };
            plan.edits.push_back({file, n, shown(before), shown(line)});
        }
    }
    std::sort(plan.edits.begin(), plan.edits.end(), [](const AssetMoveEdit& a, const AssetMoveEdit& b) {
        return a.file != b.file ? a.file < b.file : a.line < b.line;
    });
    return plan;
}

bool applyAssetMove(const Project& project, const AssetMovePlan& plan, Diagnostic& error) {
    if (hasErrors(plan.problems)) {
        error = problem("AssetMoveRefused", "the plan has problems: nothing was changed");
        return false;
    }
    // Tests force a failure part-way (docs/TeamWorkflow.md#moving-assets).
    int failAfter = -1;
    if (const char* v = std::getenv("SHOCKWAVE_TEST_ASSET_MOVE_FAIL_AFTER")) failAfter = std::atoi(v);

    std::map<fs::path, std::vector<const AssetMoveEdit*>> byFile;
    for (const AssetMoveEdit& e : plan.edits) byFile[e.file].push_back(&e);
    std::vector<std::pair<fs::path, std::string>> originals;   // written so far
    std::vector<std::pair<fs::path, fs::path>> movedSoFar;
    auto rollback = [&]() {
        std::error_code ec;
        for (auto it = movedSoFar.rbegin(); it != movedSoFar.rend(); ++it) fs::rename(it->second, it->first, ec);
        for (const auto& [file, bytes] : originals) writeBytes(file, bytes);
    };
    int written = 0;
    for (const auto& [file, edits] : byFile) {
        if (failAfter >= 0 && written >= failAfter) {
            rollback();
            error = problem(
                "AssetMoveFailed", "stopped for a test after " + std::to_string(written) + " files: all put back");
            return false;
        }
        const std::string bytes = readFile(file);
        std::vector<std::string> lines = splitLines(bytes);
        for (const AssetMoveEdit* e : edits) {
            std::string& line = lines[size_t(e->line - 1)];
            const bool cr = !line.empty() && line.back() == '\r';
            line = e->after + (cr ? "\r" : "");
        }
        std::string text;
        for (size_t i = 0; i < lines.size(); ++i)
            text += lines[i] + (i + 1 < lines.size() || bytes.ends_with('\n') ? "\n" : "");
        if (!writable(file) || !writeBytes(file, text)) {
            originals.push_back({file, bytes});   // a partial write is put back too
            rollback();
            error = problem(
                "AssetMoveFailed", "can't write " + project.relative(file) + ": every file was put back",
                project.relative(file));
            return false;
        }
        originals.push_back({file, bytes});
        ++written;
    }
    std::error_code ec;
    std::set<fs::path> sourceFolders;
    for (const auto& [a, b] : plan.moves) {
        const fs::path from = project.assetFolder / a, to = project.assetFolder / b;
        fs::create_directories(to.parent_path(), ec);
        fs::rename(from, to, ec);
        if (ec) {
            rollback();
            error = problem(
                "AssetMoveFailed", "can't move " + a + " to " + b + " (" + ec.message() + "): every file was put back");
            return false;
        }
        movedSoFar.push_back({from, to});
        sourceFolders.insert(from.parent_path());
    }
    // A moved folder leaves empty folders behind: remove them, deepest first.
    for (auto it = sourceFolders.rbegin(); it != sourceFolders.rend(); ++it)
        for (fs::path f = *it; f != project.assetFolder && f.has_parent_path() && fs::is_empty(f, ec);
             f = f.parent_path())
            fs::remove(f, ec);
    return true;
}

std::string assetMovePlanText(const Project& project, const AssetMovePlan& plan) {
    std::ostringstream out;
    out << plan.edits.size() << (plan.edits.size() == 1 ? " reference" : " references") << " in " << plan.files()
        << (plan.files() == 1 ? " file" : " files") << " will be updated; " << plan.moves.size()
        << (plan.moves.size() == 1 ? " file moves" : " files move") << "\n";
    for (const auto& [a, b] : plan.moves) out << "  move " << a << " -> " << b << "\n";
    for (const AssetMoveEdit& e : plan.edits)
        out << "  " << project.relative(e.file) << ":" << e.line << ": " << e.before << "\n"
            << "  " << std::string(project.relative(e.file).size() + std::to_string(e.line).size() + 2, ' ') << "-> "
            << e.after << "\n";
    for (const Diagnostic& d : plan.problems) out << d.text() << "\n";
    return out.str();
}

std::string assetMovePlanJson(const Project& project, const AssetMovePlan& plan, bool applied) {
    std::ostringstream out;
    out << "{\n  \"applied\": " << (applied ? "true" : "false") << ",\n  \"moves\": [";
    for (size_t i = 0; i < plan.moves.size(); ++i)
        out << (i ? ", " : "") << "{\"from\": " << diagnosticJsonString(plan.moves[i].first)
            << ", \"to\": " << diagnosticJsonString(plan.moves[i].second) << "}";
    out << "],\n  \"edits\": [";
    for (size_t i = 0; i < plan.edits.size(); ++i) {
        const AssetMoveEdit& e = plan.edits[i];
        out << (i ? ",\n" : "\n") << "    {\"file\": " << diagnosticJsonString(project.relative(e.file))
            << ", \"line\": " << e.line << ", \"before\": " << diagnosticJsonString(e.before)
            << ", \"after\": " << diagnosticJsonString(e.after) << "}";
    }
    out << "\n  ],\n  \"problems\": [";
    for (size_t i = 0; i < plan.problems.size(); ++i)
        out << (i ? ", " : "") << "{\"code\": " << diagnosticJsonString(plan.problems[i].code)
            << ", \"file\": " << diagnosticJsonString(plan.problems[i].file) << ", \"line\": " << plan.problems[i].line
            << ", \"message\": " << diagnosticJsonString(plan.problems[i].message) << "}";
    out << "]\n}\n";
    return out.str();
}

}   // namespace shockwave
