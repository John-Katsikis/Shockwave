// player --doctor (TW7, docs/TeamWorkflow.md#doctor): the checks a new team member trips
// over, one line each, with what to do. It reads git's configuration and the repository,
// and never writes either.

#include "Player.h"

#include <Assets/SharedTextureCache.h>
#include <Core/Process.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <regex>
#include <sstream>

namespace player {

namespace {

enum class Status { Ok, Fail, Skip };

struct Check {
    std::string name;
    Status status = Status::Ok;
    std::string detail;   // what was found
    std::string fix;   // what to do, for a failure
};

const char* statusWord(Status status) {
    switch (status) {
    case Status::Ok: return "ok";
    case Status::Fail: return "FAIL";
    case Status::Skip: return "skip";
    }
    return "?";
}

struct Git {
    fs::path executable;   // empty: git isn't installed
    fs::path folder;   // where git runs (the project's folder)

    // Runs git with these arguments; its output (trimmed), or nullopt when it failed.
    std::optional<std::string> run(const std::vector<std::string>& arguments) const {
        if (executable.empty()) return std::nullopt;
        shockwave::ProcessOptions options;
        options.executable = executable;
        options.arguments = arguments;
        options.workingDirectory = folder;
        options.timeoutSeconds = 10;
        std::string text;
        options.onLine = [&](std::string_view line) {
            if (!text.empty()) text += '\n';
            text += line;
        };
        const shockwave::ProcessResult result = shockwave::runProcess(options);
        if (!result.ok()) return std::nullopt;
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
        return text;
    }
};

std::string readText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return in ? std::string((std::istreambuf_iterator<char>(in)), {}) : std::string();
}

// The .gitattributes rules that apply to the project: its own and the repository root's.
std::string gitAttributes(const fs::path& projectRoot, const std::optional<fs::path>& repositoryRoot) {
    std::string text = readText(projectRoot / ".gitattributes");
    if (repositoryRoot) {
        std::error_code ec;
        if (!fs::equivalent(*repositoryRoot, projectRoot, ec))
            text += "\n" + readText(*repositoryRoot / ".gitattributes");
    }
    // Comments don't count.
    std::istringstream in(text);
    std::string out, line;
    while (std::getline(in, line)) {
        const size_t start = line.find_first_not_of(" \t");
        if (start == std::string::npos || line[start] == '#') continue;
        out += line + "\n";
    }
    return out;
}

std::vector<fs::path> splitFolders(const std::string& text) {
    std::vector<fs::path> folders;
    std::istringstream in(text);
    std::string item;
    while (std::getline(in, item, ';'))
        if (!item.empty()) folders.push_back(fs::path(item).lexically_normal());
    return folders;
}

// The game folders the repository's CMakeLists.txt builds by default (SHOCKWAVE_DEFAULT_GAMES),
// or nullopt when it can't be read.
std::optional<std::vector<fs::path>> repositoryDefaultGames(const fs::path& source) {
    const std::string text = readText(source / "CMakeLists.txt");
    static const std::regex line(R"re(set\(SHOCKWAVE_DEFAULT_GAMES\s+"([^"]*)"\))re");
    std::smatch match;
    if (!std::regex_search(text, match, line)) return std::nullopt;
    std::string list = match[1].str();
    const std::string variable = "${CMAKE_CURRENT_SOURCE_DIR}";
    for (size_t at; (at = list.find(variable)) != std::string::npos;)
        list.replace(at, variable.size(), source.generic_string());
    return splitFolders(list);
}

bool sameFolder(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    return a.lexically_normal() == b.lexically_normal();
}

void checkGit(const shockwave::Project& project, std::vector<Check>& checks) {
    Git git;
    git.executable = shockwave::findExecutable("git");
    git.folder = project.root;
    std::optional<fs::path> repository;
    if (git.executable.empty()) {
        checks.push_back({"git", Status::Skip, "git isn't installed: the git checks are skipped", ""});
    } else if (const auto top = git.run({"rev-parse", "--show-toplevel"})) {
        repository = fs::path(*top);
        checks.push_back({"git", Status::Ok, "repository " + fs::path(*top).string(), ""});
    } else {
        checks.push_back(
            {"git", Status::Skip, "the project isn't in a git repository: the git checks are skipped", ""});
    }
    const std::string attributes = gitAttributes(project.root, repository);

    // Git LFS, when the repository sends files through it.
    if (!repository) {
    } else if (attributes.find("filter=lfs") == std::string::npos) {
        checks.push_back({"git lfs", Status::Skip, "no .gitattributes rule uses Git LFS", ""});
    } else if (const auto version = git.run({"lfs", "version"})) {
        checks.push_back({"git lfs", Status::Ok, *version, ""});
    } else {
        checks.push_back(
            {"git lfs", Status::Fail, ".gitattributes sends files through Git LFS, but Git LFS isn't installed",
             "install Git LFS (https://git-lfs.com), then run: git lfs install && git lfs pull"});
    }

    // The scene diff and merge drivers, when .gitattributes names them.
    if (!repository) return;
    const bool wantsDiff = attributes.find("diff=swscene") != std::string::npos;
    const bool wantsMerge = attributes.find("merge=swscene") != std::string::npos;
    if (!wantsDiff && !wantsMerge) {
        checks.push_back(
            {"scene merge", Status::Skip,
             ".gitattributes doesn't send scenes to the scene diff and merge "
             "(docs/TeamWorkflow.md#scene-diff-and-merge)",
             ""});
        return;
    }
    std::vector<std::string> missing;
    if (wantsDiff && !git.run({"config", "--get", "diff.swscene.command"})) missing.push_back("diff.swscene.command");
    if (wantsMerge && !git.run({"config", "--get", "merge.swscene.driver"})) missing.push_back("merge.swscene.driver");
    if (missing.empty()) {
        checks.push_back({"scene merge", Status::Ok, "the scene diff and merge drivers are set up", ""});
        return;
    }
    std::string names;
    for (const std::string& name : missing) names += (names.empty() ? "" : ", ") + name;
    std::string fix;
    if (wantsDiff)
        fix += "git config diff.swscene.command \"sh -c 'player --diff-scene \\\"$2\\\" \\\"$5\\\"; true' --\"";
    if (wantsMerge)
        fix += std::string(fix.empty() ? "" : " && ") +
               "git config merge.swscene.driver \"player --merge-scene %O %A %B --out %A\"";
    checks.push_back(
        {"scene merge", Status::Fail, ".gitattributes uses the scene drivers, but git has no " + names, "run: " + fix});
}

void checkPointers(const shockwave::Project& project, std::vector<Check>& checks) {
    const std::vector<fs::path> pointers = shockwave::findLfsPointers(project.assetFolder);
    if (pointers.empty()) {
        checks.push_back({"lfs pointers", Status::Ok, "no Git LFS pointer files in Content", ""});
        return;
    }
    std::string detail = std::to_string(pointers.size()) + " Git LFS pointer file" + (pointers.size() == 1 ? "" : "s") +
                         " instead of the real ones:";
    for (size_t i = 0; i < pointers.size() && i < 5; ++i)
        detail += " " + pointers[i].lexically_relative(project.root).generic_string();
    if (pointers.size() > 5) detail += " ...";
    checks.push_back({"lfs pointers", Status::Fail, detail, "install Git LFS, then run: git lfs pull"});
}

void checkGames(std::vector<Check>& checks) {
    const fs::path source = buildSourceFolder();
    std::error_code ec;
    if (source.empty() || !fs::is_regular_file(source / "CMakeLists.txt", ec)) {
        checks.push_back({"games", Status::Skip, "the engine folder this player was built from isn't here", ""});
        return;
    }
    const auto wanted = repositoryDefaultGames(source);
    if (!wanted) {
        checks.push_back({"games", Status::Skip, "can't read SHOCKWAVE_DEFAULT_GAMES from CMakeLists.txt", ""});
        return;
    }
    const std::vector<fs::path> built = splitFolders(buildGameFolders());
    std::vector<std::string> missing;
    for (const fs::path& game : *wanted) {
        bool found = false;
        for (const fs::path& b : built) found = found || sameFolder(game, b);
        if (!found) missing.push_back(game.filename().string());
    }
    if (missing.empty()) {
        checks.push_back({"games", Status::Ok, "this build builds every game the repository lists", ""});
        return;
    }
    std::string names;
    for (const std::string& name : missing) names += (names.empty() ? "" : ", ") + name;
    checks.push_back(
        {"games", Status::Fail, "this build leaves out " + names + " (its build folder keeps an older games list)",
         "reconfigure with cmake -USHOCKWAVE_GAMES <build folder>, or add the folders to SHOCKWAVE_EXTRA_GAMES "
         "(docs/Projects.md)"});
}

void checkGpu(const std::string& renderer, std::vector<Check>& checks) {
    if (renderer == "null") {
        checks.push_back({"gpu", Status::Skip, "--renderer null", ""});
        return;
    }
    try {
        // As --gpus: the Vulkan renderer in a hidden window, just to see which GPU it takes.
        shockwave::EngineConfig config;
        config.window = {"Shockwave doctor", 320, 240, false};
        config.window.hidden = true;
        config.renderer = "vulkan";
        shockwave::Engine engine(config);
        const shockwave::GpuChoice* choice = engine.renderer().gpuChoice();
        const shockwave::GpuCandidate* gpu = choice ? choice->chosenGpu() : nullptr;
        if (!gpu) {
            checks.push_back(
                {"gpu", Status::Fail, "no GPU here can run Shockwave",
                 "update the GPU driver; player --gpus says why each GPU was turned down (docs/GPU.md)"});
            return;
        }
        std::string first = shockwave::describeGpuChoice(*choice);
        first = first.substr(0, first.find('\n'));
        checks.push_back({"gpu", Status::Ok, first, ""});
    } catch (const std::exception& error) {
        checks.push_back(
            {"gpu", Status::Fail, std::string("the renderer didn't start: ") + error.what(),
             "update the GPU driver; it needs Vulkan 1.3 (docs/GPU.md)"});
    }
}

void checkSharedCache(std::vector<Check>& checks) {
    const auto shared = shockwave::sharedTextureCacheFromEnvironment();
    if (!shared) {
        checks.push_back({"shared cache", Status::Skip, "SHOCKWAVE_SHARED_CACHE isn't set (it's optional)", ""});
        return;
    }
    if (shared->reachable()) {
        checks.push_back(
            {"shared cache", Status::Ok,
             shared->folder().string() + (shared->writes() ? " (adding new textures)" : " (read only)"), ""});
        return;
    }
    checks.push_back(
        {"shared cache", Status::Fail, shared->folder().string() + " can't be reached",
         "connect the share or synced folder, or unset SHOCKWAVE_SHARED_CACHE"});
}

std::string jsonString(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\')
            out += std::string("\\") + c;
        else if (static_cast<unsigned char>(c) < 0x20) {
            char escaped[8];
            std::snprintf(escaped, sizeof escaped, "\\u%04x", c);
            out += escaped;
        } else
            out += c;
    }
    return out + "\"";
}

}   // namespace

int doctor(const fs::path& manifest, const std::string& renderer, const fs::path& json) {
    shockwave::Project project;
    std::string error;
    if (!shockwave::loadProject(manifest, project, error)) throw std::runtime_error(error);

    std::vector<Check> checks;
    checkGit(project, checks);
    checkPointers(project, checks);
    checkGames(checks);
    checkGpu(renderer, checks);
    checkSharedCache(checks);

    bool failed = false;
    for (const Check& check : checks) failed = failed || check.status == Status::Fail;
    if (!json.empty()) {
        std::string text = "{\n  \"project\": " + jsonString(project.file.generic_string()) +
                           ",\n  \"ok\": " + (failed ? "false" : "true") + ",\n  \"checks\": [";
        for (size_t i = 0; i < checks.size(); ++i) {
            const Check& c = checks[i];
            text += std::string(i ? "," : "") + "\n    {\"name\": " + jsonString(c.name) +
                    ", \"status\": " + jsonString(statusWord(c.status)) + ", \"detail\": " + jsonString(c.detail) +
                    ", \"fix\": " + jsonString(c.fix) + "}";
        }
        text += "\n  ]\n}\n";
        if (json == "-") {
            std::fputs(text.c_str(), stdout);
            return failed ? 1 : 0;
        }
        std::ofstream(json, std::ios::binary) << text;
    }
    std::printf("%s\n", project.file.string().c_str());
    for (const Check& c : checks) {
        std::printf("%-5s %-13s %s\n", statusWord(c.status), c.name.c_str(), c.detail.c_str());
        if (!c.fix.empty()) std::printf("      %-13s fix: %s\n", "", c.fix.c_str());
    }
    std::printf("%s\n", failed ? "doctor: something needs a fix (above)" : "doctor: all good");
    return failed ? 1 : 0;
}

namespace {
std::string sizeText(uintmax_t bytes) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f MB", double(bytes) / (1024.0 * 1024.0));
    return text;
}
}   // namespace

int cacheInfo(const fs::path& manifest, const fs::path& json) {
    shockwave::Project project;
    std::string error;
    if (!shockwave::loadProject(manifest, project, error)) throw std::runtime_error(error);
    const fs::path local = project.statePath() / "Cache" / "Textures";
    const shockwave::CacheFolderInfo localInfo = shockwave::cacheFolderInfo(local, ".ktx2");
    const auto shared = shockwave::sharedTextureCacheFromEnvironment();
    shockwave::CacheFolderInfo sharedInfo;
    const bool reachable = shared && shared->reachable();
    if (reachable) sharedInfo = shockwave::cacheFolderInfo(shared->folder(), ".swtex");
    if (!json.empty()) {
        std::string text = "{\n  \"local\": {\"folder\": " + jsonString(local.generic_string()) +
                           ", \"entries\": " + std::to_string(localInfo.entries) +
                           ", \"bytes\": " + std::to_string(localInfo.bytes) + "},\n  \"shared\": ";
        if (!shared)
            text += "null";
        else
            text += "{\"folder\": " + jsonString(shared->folder().generic_string()) +
                    ", \"reachable\": " + (reachable ? "true" : "false") +
                    ", \"writes\": " + (shared->writes() ? "true" : "false") +
                    ", \"entries\": " + std::to_string(sharedInfo.entries) +
                    ", \"bytes\": " + std::to_string(sharedInfo.bytes) + "}";
        text += "\n}\n";
        if (json == "-") {
            std::fputs(text.c_str(), stdout);
            return 0;
        }
        std::ofstream(json, std::ios::binary) << text;
    }
    std::printf(
        "local   %s: %zu entries, %s\n", project.relative(local).c_str(), localInfo.entries,
        sizeText(localInfo.bytes).c_str());
    if (!shared)
        std::printf("shared  off (SHOCKWAVE_SHARED_CACHE isn't set)\n");
    else if (!reachable)
        std::printf("shared  %s: can't be reached\n", shared->folder().string().c_str());
    else
        std::printf(
            "shared  %s: %zu entries, %s%s\n", shared->folder().string().c_str(), sharedInfo.entries,
            sizeText(sharedInfo.bytes).c_str(), shared->writes() ? " (this machine adds to it)" : "");
    return 0;
}

int cacheTrim(const fs::path& manifest, double gib) {
    shockwave::Project project;
    std::string error;
    if (!shockwave::loadProject(manifest, project, error)) throw std::runtime_error(error);
    const fs::path local = project.statePath() / "Cache" / "Textures";
    const auto limit = static_cast<uintmax_t>(gib * 1024.0 * 1024.0 * 1024.0);
    uintmax_t removedBytes = 0;
    const size_t removed = shockwave::trimCacheFolder(local, limit, &removedBytes);
    const shockwave::CacheFolderInfo after = shockwave::cacheFolderInfo(local, ".ktx2");
    std::printf(
        "removed %zu entries (%s); %s now holds %zu entries, %s\n", removed, sizeText(removedBytes).c_str(),
        project.relative(local).c_str(), after.entries, sizeText(after.bytes).c_str());
    return 0;
}

}   // namespace player
