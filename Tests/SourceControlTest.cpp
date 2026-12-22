// The editor's source-control marks (TW4, docs/TeamWorkflow.md#large-files-and-locking): git
// status and Git LFS lock output parsed from fixed text, combined into marks for files inside
// the project folder; then, where git is installed, a real repository in a temporary folder
// gives modified and new marks, and a folder outside any repository gives one note.
#include "SourceControl.h"

#include <Core/Process.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;
using namespace editor;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

bool git(const fs::path& folder, std::vector<std::string> arguments) {
    shockwave::ProcessOptions run;
    run.executable = "git";
    run.arguments = std::move(arguments);
    run.workingDirectory = folder;
    run.timeoutSeconds = 30;
    return shockwave::runProcess(run).ok();
}

// Waits for the background thread's first refresh (or its note).
SourceControl::Snapshot settle(SourceControl& control, std::vector<std::string>& messages) {
    for (int i = 0; i < 200; ++i) {
        for (auto& m : control.takeMessages()) messages.push_back(m);
        SourceControl::Snapshot s = control.snapshot();
        if (s.generation > 0 || !messages.empty()) return s;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return control.snapshot();
}

void parsers() {
    const auto status = parseGitStatus(" M Game/Content/a.png\n"
                                       "?? Game/Content/new file.png\r\n"
                                       "A  Game/Content/added.swmaterial\n"
                                       "R  Game/Content/old.png -> Game/Content/renamed.png\n"
                                       " M \"Game/Content/qu\\\"ote.png\"\n"
                                       " M Other/outside.png\n");
    check(status.size() == 6, "status: six entries");
    check(status.count("Game/Content/a.png") && status.at("Game/Content/a.png") == " M", "status: modified code");
    check(status.count("Game/Content/new file.png"), "status: a space in a name, CRLF stripped");
    check(
        status.count("Game/Content/renamed.png") && !status.count("Game/Content/old.png"), "status: rename's new path");
    check(status.count("Game/Content/qu\"ote.png"), "status: quoted path unquoted");

    const auto verified = parseLfsLocks(R"({"ours":[{"id":"1","path":"Game/Content/a.png","owner":{"name":"Ana"},
        "locked_at":"2026-12-21T10:00:00Z"}],"theirs":[{"owner":{"name":"Ben Ng"},"path":"Game/Content/big.fbx","id":"2"}]})");
    check(verified.size() == 2, "locks --verify: two locks");
    check(verified.size() == 2 && verified[0].ours && verified[0].path == "Game/Content/a.png", "locks: ours");
    check(
        verified.size() == 2 && !verified[1].ours && verified[1].owner == "Ben Ng", "locks: theirs, keys in any order");

    const auto plain = parseLfsLocks(R"([{"id":"3","path":"Game/Content/x.png","owner":{"name":"Ana"}}])");
    check(plain.size() == 1 && plain[0].owner == "Ana" && !plain[0].ours, "locks --json: array form");
    check(parseLfsLocks("").empty() && parseLfsLocks("{\"ours\":[],\"theirs\":[]}").empty(), "locks: none");

    auto marks = combineStatus(status, verified, "Game/", "Ana");
    check(
        marks.count("Content/a.png") && marks["Content/a.png"].modified && marks["Content/a.png"].lockedByMe,
        "combine: modified and locked by me");
    check(marks["Content/new file.png"].untracked && !marks["Content/new file.png"].modified, "combine: untracked");
    check(marks["Content/added.swmaterial"].added, "combine: added");
    check(marks["Content/big.fbx"].lockedBy == "Ben Ng", "combine: someone else's lock named");
    check(!marks.count("Other/outside.png") && !marks.count("../Other/outside.png"), "combine: outside the project");
    auto byName = combineStatus({}, plain, "Game/", "Ana");
    check(byName["Content/x.png"].lockedByMe, "combine: array form, mine by user.name");
}

void live(const fs::path& temp) {
    if (!git(temp, {"--version"})) {
        std::printf("skip: git isn't installed\n");
        return;
    }
    // Outside any repository: one note, no marks.
    const fs::path loose = temp / "loose";
    fs::create_directories(loose);
    {
        SourceControl control(loose);
        std::vector<std::string> messages;
        const auto s = settle(control, messages);
        check(
            !s.available && messages.size() == 1 && messages[0].find("isn't a git repository") != std::string::npos,
            "not a repository: one note");
    }

    const fs::path repo = temp / "repo";
    write(repo / "Game" / "Content" / "a.txt", "one\n");
    write(repo / "Game" / "Content" / "b.txt", "two\n");
    bool ok = git(repo, {"init", "-q"}) && git(repo, {"config", "user.name", "Tester"}) &&
              git(repo, {"config", "user.email", "tester@example.invalid"}) && git(repo, {"add", "."}) &&
              git(repo, {"commit", "-q", "-m", "first"});
    check(ok, "live: repository made");
    if (!ok) return;
    write(repo / "Game" / "Content" / "a.txt", "changed\n");
    write(repo / "Game" / "Content" / "c.txt", "new\n");
    SourceControl control(repo / "Game");
    std::vector<std::string> messages;
    const auto s = settle(control, messages);
    check(s.available, "live: available");
    check(s.files.count("Content/a.txt") && s.files.at("Content/a.txt").modified, "live: a.txt modified");
    check(s.files.count("Content/c.txt") && s.files.at("Content/c.txt").untracked, "live: c.txt new");
    check(!s.files.count("Content/b.txt"), "live: b.txt unchanged, no mark");
}

}   // namespace

int main() {
    const fs::path temp = fs::temp_directory_path() / "shockwave_source_control_test";
    std::error_code ec;
    fs::remove_all(temp, ec);
    fs::create_directories(temp);
    // So git never finds a repository above the temporary folder.
#ifdef _WIN32
    _putenv_s("GIT_CEILING_DIRECTORIES", temp.string().c_str());
#else
    setenv("GIT_CEILING_DIRECTORIES", temp.string().c_str(), 1);
#endif
    parsers();
    live(temp);
    fs::remove_all(temp, ec);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
