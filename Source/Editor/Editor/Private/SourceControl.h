#pragma once

// Git status and Git LFS locks for the Content panel (TW4, docs/TeamWorkflow.md#locking),
// with the editor preference source_control git. git runs on a background thread only, at
// most every 10 seconds and after each save, with a 5 second timeout, through runProcess
// (an argument list, never a shell string, so a file name can't become a command). A
// folder that isn't a repository, or a machine without git or git-lfs, gives one note and
// no marks. The parsers are free functions so the unit test (source_control) feeds them
// fixed text without running git.

#include <Core/Process.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace editor {

struct FileStatus {
    bool modified = false, added = false, untracked = false;
    bool lockedByMe = false;
    std::string lockedBy;   // someone else's lock: their name
};

// `git status --porcelain` (v1): path (repository-relative, forward slashes) -> its two
// status letters. Renames give the new path; quoted paths are unquoted.
std::map<std::string, std::string> parseGitStatus(std::string_view text);

struct LfsLock {
    std::string path, owner;
    bool ours = false;
};
// `git lfs locks --verify --json` ({"ours": [...], "theirs": [...]}) or `git lfs locks
// --json` (an array; ours unknown). Each lock's "path" and "owner": {"name"}.
std::vector<LfsLock> parseLfsLocks(std::string_view text);

// The marks for each file, keyed by path relative to the project folder.
std::map<std::string, FileStatus> combineStatus(
    const std::map<std::string, std::string>& status, const std::vector<LfsLock>& locks, std::string_view prefix,
    std::string_view me);

class SourceControl {
public:
    struct Snapshot {
        bool available = false;   // a repository, git found
        std::map<std::string, FileStatus> files;   // project-relative paths
        int generation = 0;   // bumps on every refresh
    };

    explicit SourceControl(std::filesystem::path projectFolder);
    ~SourceControl();
    SourceControl(const SourceControl&) = delete;
    SourceControl& operator=(const SourceControl&) = delete;

    void refreshSoon();   // after a save
    Snapshot snapshot() const;
    // Lines for the Console since the last call: why there are no marks, a lock's result.
    std::vector<std::string> takeMessages();
    // Runs `git lfs lock|unlock <path>` in the background; the result comes back through takeMessages.
    void lock(const std::string& projectPath, bool unlock);

private:
    void run();
    bool git(std::vector<std::string> arguments, std::string& out);
    void refresh();

    std::filesystem::path m_folder;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    Snapshot m_snapshot;
    std::vector<std::string> m_messages;
    bool m_saidNoLocks = false;
    std::vector<std::pair<std::string, bool>> m_lockRequests;
    bool m_refreshRequested = true;
    std::atomic<bool> m_stop{false};
    std::string m_prefix, m_me;
    bool m_checkedRepository = false;
    std::thread m_thread;
};

}   // namespace editor
