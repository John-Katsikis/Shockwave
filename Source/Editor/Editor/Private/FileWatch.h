#pragma once

// What the editor loaded, so it notices when a file changes on disk under it (TW5,
// docs/TeamWorkflow.md#outside-changes): after a git pull, or another program saving. Size and
// modification time say "maybe"; a hash of the bytes confirms, so a file touched without a
// change in content isn't reported. ImGui-free, so the unit test (file_watch) uses it as is.

#include <Network/Sha256.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace editor {

class FileWatch {
public:
    enum class Change { None, Modified, Deleted };

    // The file as it is now (after a load or a save). A missing file is remembered as missing.
    void remember(const std::filesystem::path& path) { m_files[key(path)] = stamp(path); }
    void forget(const std::filesystem::path& path) { m_files.erase(key(path)); }
    bool watching(const std::filesystem::path& path) const { return m_files.count(key(path)) != 0; }

    // Whether it differs from what was remembered. A changed time with the same bytes isn't a
    // change: the new time is remembered, so the file isn't hashed again next time.
    Change changed(const std::filesystem::path& path) {
        const auto it = m_files.find(key(path));
        if (it == m_files.end()) return Change::None;
        Stamp now = quickStamp(path);
        if (!now.exists) return it->second.exists ? Change::Deleted : Change::None;
        if (it->second.exists && now.size == it->second.size && now.time == it->second.time) return Change::None;
        now.hash = hashOf(path);
        if (it->second.exists && now.hash == it->second.hash) {
            it->second = now;   // touched, same bytes
            return Change::None;
        }
        return Change::Modified;
    }

    // Every watched file that changed, in path order.
    std::vector<std::pair<std::filesystem::path, Change>> changes() {
        std::vector<std::pair<std::filesystem::path, Change>> out;
        for (const auto& entry : m_files) {
            const Change c = changed(entry.first);
            if (c != Change::None) out.push_back({entry.first, c});
        }
        return out;
    }

private:
    struct Stamp {
        bool exists = false;
        uintmax_t size = 0;
        std::filesystem::file_time_type time{};
        std::string hash;
    };
    static std::filesystem::path key(const std::filesystem::path& path) {
        return std::filesystem::absolute(path).lexically_normal();
    }
    static Stamp quickStamp(const std::filesystem::path& path) {
        Stamp s;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) return s;
        s.size = std::filesystem::file_size(path, ec);
        if (ec) return s;
        s.time = std::filesystem::last_write_time(path, ec);
        s.exists = !ec;
        return s;
    }
    static std::string hashOf(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return shockwave::net::toHex(shockwave::net::sha256(bytes));
    }
    static Stamp stamp(const std::filesystem::path& path) {
        Stamp s = quickStamp(path);
        if (s.exists) s.hash = hashOf(path);
        return s;
    }
    std::map<std::filesystem::path, Stamp> m_files;
};

}   // namespace editor
