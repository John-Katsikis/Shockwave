// Git status and Git LFS locks for the Content panel (TW4, docs/TeamWorkflow.md#locking).
#include "SourceControl.h"

#include <algorithm>
#include <utility>

namespace editor {

namespace fs = std::filesystem;

namespace {

// A path git printed in quotes ("a \"b\".png", with C escapes) as plain text.
std::string unquote(std::string_view s) {
    if (s.size() < 2 || s.front() != '"' || s.back() != '"') return std::string(s);
    std::string out;
    for (size_t i = 1; i + 1 < s.size(); ++i) {
        if (s[i] == '\\' && i + 2 < s.size()) {
            const char c = s[++i];
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            out += s[i];
        }
    }
    return out;
}

// The JSON string starting at s[at] (a quote), unescaped; at moves past it.
std::string jsonString(std::string_view s, size_t& at) {
    std::string out;
    for (++at; at < s.size() && s[at] != '"'; ++at) {
        if (s[at] == '\\' && at + 1 < s.size()) {
            const char c = s[++at];
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            out += s[at];
        }
    }
    ++at;
    return out;
}

// Each object of a JSON array of locks between begin and end: its "path" and the "name"
// inside its "owner". Tolerant: keys may come in any order, other keys are skipped.
void readLocks(std::string_view s, size_t begin, size_t end, bool ours, std::vector<LfsLock>& out) {
    int depth = 0;
    LfsLock lock;
    bool inOwner = false;
    int ownerDepth = 0;
    std::string lastKey;
    for (size_t i = begin; i < end && i < s.size();) {
        const char c = s[i];
        if (c == '"') {
            const std::string text = jsonString(s, i);
            size_t j = i;
            while (j < s.size() && (s[j] == ' ' || s[j] == '\n' || s[j] == '\r' || s[j] == '\t')) ++j;
            if (j < s.size() && s[j] == ':') {
                lastKey = text;
                i = j + 1;
                continue;
            }
            if (depth == 1 && lastKey == "path") lock.path = text;
            if (inOwner && lastKey == "name") lock.owner = text;
            continue;
        }
        if (c == '{') {
            ++depth;
            if (depth == 1) lock = {};
            if (lastKey == "owner" && depth == 2) {
                inOwner = true;
                ownerDepth = depth;
            }
        } else if (c == '}') {
            if (inOwner && depth == ownerDepth) inOwner = false;
            if (depth == 1 && !lock.path.empty()) {
                lock.ours = ours;
                out.push_back(lock);
            }
            --depth;
        }
        ++i;
    }
}

}   // namespace

std::map<std::string, std::string> parseGitStatus(std::string_view text) {
    std::map<std::string, std::string> out;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.size() < 4) continue;
        const std::string code(line.substr(0, 2));
        std::string_view path = line.substr(3);
        if (const size_t arrow = path.find(" -> "); arrow != std::string_view::npos) path = path.substr(arrow + 4);
        out[unquote(path)] = code;
    }
    return out;
}

std::vector<LfsLock> parseLfsLocks(std::string_view text) {
    std::vector<LfsLock> out;
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return out;
    auto arrayAfter = [&](std::string_view key, size_t& begin, size_t& end) {
        const size_t k = text.find("\"" + std::string(key) + "\"");
        if (k == std::string_view::npos) return false;
        begin = text.find('[', k);
        if (begin == std::string_view::npos) return false;
        int depth = 0;
        for (end = begin; end < text.size(); ++end) {
            if (text[end] == '[') ++depth;
            if (text[end] == ']' && --depth == 0) break;
        }
        ++begin;
        return true;
    };
    if (text[first] == '[') {   // git lfs locks --json
        readLocks(text, first + 1, text.size(), false, out);
        return out;
    }
    size_t begin = 0, end = 0;
    if (arrayAfter("ours", begin, end)) readLocks(text, begin, end, true, out);
    if (arrayAfter("theirs", begin, end)) readLocks(text, begin, end, false, out);
    return out;
}

std::map<std::string, FileStatus> combineStatus(
    const std::map<std::string, std::string>& status, const std::vector<LfsLock>& locks, std::string_view prefix,
    std::string_view me) {
    std::map<std::string, FileStatus> out;
    auto local = [&](const std::string& path) -> std::string {
        if (!path.starts_with(prefix)) return {};
        return path.substr(prefix.size());
    };
    for (const auto& [path, code] : status) {
        const std::string p = local(path);
        if (p.empty()) continue;
        FileStatus& f = out[p];
        f.untracked = code == "??";
        f.added = code[0] == 'A';
        f.modified = !f.untracked && !f.added && code != "  ";
    }
    for (const LfsLock& lock : locks) {
        const std::string p = local(lock.path);
        if (p.empty()) continue;
        FileStatus& f = out[p];
        if (lock.ours || (!me.empty() && lock.owner == me))
            f.lockedByMe = true;
        else
            f.lockedBy = lock.owner.empty() ? "someone" : lock.owner;
    }
    return out;
}

SourceControl::SourceControl(fs::path projectFolder) : m_folder(std::move(projectFolder)) {
    m_thread = std::thread([this] { run(); });
}

SourceControl::~SourceControl() {
    m_stop = true;
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void SourceControl::refreshSoon() {
    {
        std::lock_guard lock(m_mutex);
        m_refreshRequested = true;
    }
    m_wake.notify_all();
}

SourceControl::Snapshot SourceControl::snapshot() const {
    std::lock_guard lock(m_mutex);
    return m_snapshot;
}

std::vector<std::string> SourceControl::takeMessages() {
    std::lock_guard lock(m_mutex);
    return std::exchange(m_messages, {});
}

void SourceControl::lock(const std::string& projectPath, bool unlock) {
    {
        std::lock_guard lock(m_mutex);
        m_lockRequests.push_back({projectPath, unlock});
        m_refreshRequested = true;
    }
    m_wake.notify_all();
}

bool SourceControl::git(std::vector<std::string> arguments, std::string& out) {
    out.clear();
    shockwave::ProcessOptions run;
    run.executable = "git";
    run.arguments = std::move(arguments);
    run.workingDirectory = m_folder;
    run.timeoutSeconds = 5;
    run.cancel = &m_stop;
    run.onLine = [&](std::string_view line) {
        out.append(line);
        out += '\n';
    };
    const shockwave::ProcessResult result = shockwave::runProcess(run);
    if (!result.started) out = result.error;
    if (result.timedOut) out = "timed out after 5 s";
    return result.ok();
}

void SourceControl::refresh() {
    Snapshot next;
    std::string out;
    if (!m_checkedRepository) {
        if (!git({"rev-parse", "--show-prefix"}, out)) {
            std::lock_guard lock(m_mutex);
            m_snapshot.available = false;
            m_messages.push_back(
                out.find("not a git repository") != std::string::npos || out.find("fatal") == 0
                    ? "Source control: the project folder isn't a git repository, so there are no marks"
                    : "Source control: git didn't run (" + out.substr(0, out.find('\n')) + ")");
            ++m_snapshot.generation;
            m_stop = true;   // nothing to watch until the preference is set again
            return;
        }
        m_prefix = out.substr(0, out.find('\n'));
        if (git({"config", "user.name"}, out)) m_me = out.substr(0, out.find('\n'));
        m_checkedRepository = true;
    }
    if (!git({"status", "--porcelain", "--untracked-files=all", "--", "."}, out)) {
        std::lock_guard lock(m_mutex);
        m_messages.push_back("Source control: git status failed: " + out.substr(0, out.find('\n')));
        return;
    }
    const auto status = parseGitStatus(out);
    std::vector<LfsLock> locks;
    std::string lfsNote;
    if (git({"lfs", "locks", "--verify", "--json"}, out) || git({"lfs", "locks", "--json"}, out))
        locks = parseLfsLocks(out);
    else
        lfsNote = "Source control: Git LFS locks aren't available here (" + out.substr(0, out.find('\n')) +
                  "); showing changes only";
    next.available = true;
    next.files = combineStatus(status, locks, m_prefix, m_me);
    std::lock_guard lock(m_mutex);
    if (!lfsNote.empty() && !m_saidNoLocks) m_messages.push_back(lfsNote);
    m_saidNoLocks = m_saidNoLocks || !lfsNote.empty();
    next.generation = m_snapshot.generation + 1;
    m_snapshot = std::move(next);
}

void SourceControl::run() {
    auto last = std::chrono::steady_clock::now() - std::chrono::seconds(60);
    while (!m_stop) {
        std::vector<std::pair<std::string, bool>> requests;
        {
            std::unique_lock lock(m_mutex);
            m_wake.wait_until(lock, last + std::chrono::seconds(10), [&] { return m_stop || m_refreshRequested; });
            if (m_stop) return;
            requests.swap(m_lockRequests);
            m_refreshRequested = false;
        }
        for (const auto& [path, unlock] : requests) {
            std::string out;
            const bool ok = git({"lfs", unlock ? "unlock" : "lock", "--", path}, out);
            std::lock_guard lock(m_mutex);
            m_messages.push_back(
                std::string("Source control: ") + (unlock ? "unlocked " : "locked ") + path +
                (ok ? "" : " failed: " + out.substr(0, out.find('\n'))));
        }
        refresh();
        last = std::chrono::steady_clock::now();
    }
}

}   // namespace editor
