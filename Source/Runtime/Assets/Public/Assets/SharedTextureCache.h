#pragma once

// A second, shared texture cache (TW6, docs/TeamWorkflow.md#shared-texture-cache): a folder
// on a network share or a synced folder where compressed textures are kept for a whole
// team, so the first person (or the build machine) compresses a texture and everyone else
// copies the result instead of spending minutes on it.
//
// Lookup order (AssetFolder): the local cache (Saved/Cache/Textures); then this one, whose
// entry is copied into the local cache on a hit; otherwise the texture is compressed and
// stored locally, and here too when writes() is on (off for people, on for the build
// machine).
//
// Entries are named by the texture's cache key alone (textureCacheKey: the source bytes,
// the compression mode, colour or data, the coverage cutoff and the encoder version), so
// two identical files at different paths share one entry. Each entry carries a header with
// the SHA-256 of what follows; one that doesn't match is ignored and rebuilt, never
// trusted. Entries are written to a temporary name and renamed.
//
// A folder that can't be reached costs one 2 s wait in the whole process, then is skipped
// until restart, with one log line.
//
// Off (no SHOCKWAVE_SHARED_CACHE and no editor preference): there is no SharedTextureCache
// and nothing here runs.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace shockwave {

class SharedTextureCache {
public:
    SharedTextureCache(std::filesystem::path folder, bool write);

    const std::filesystem::path& folder() const { return m_folder; }
    bool writes() const { return m_write; }

    // The folder answers within 2 s (asked once per folder per process; the answer is kept).
    // False also logs, once, that it's skipped until restart.
    bool reachable() const;
    // The entry's .ktx2 bytes, when there is one and its hash matches. A damaged entry is
    // reported once and treated as missing.
    bool read(uint64_t key, std::vector<uint8_t>& ktx2) const;
    bool contains(uint64_t key) const;
    // Stores an entry (only when writes()). False with why.
    bool store(uint64_t key, std::span<const uint8_t> ktx2, std::string& error) const;

    // How long a reachability check waits. Tests shorten it.
    static void setReachTimeout(double seconds);

private:
    std::filesystem::path m_folder;
    bool m_write = false;
};

// <folder>/<16 hex digits of key>.swtex
std::filesystem::path sharedTextureCachePath(const std::filesystem::path& folder, uint64_t key);
// An entry's bytes: a header ("SWSHTEX1", the payload size, its SHA-256) and the payload.
std::vector<uint8_t> encodeSharedEntry(std::span<const uint8_t> ktx2);
// False when the header is wrong or the hash doesn't match.
bool decodeSharedEntry(std::span<const uint8_t> entry, std::vector<uint8_t>& ktx2);

// From the environment: SHOCKWAVE_SHARED_CACHE names the folder, SHOCKWAVE_SHARED_CACHE_WRITE
// (1, true or on) lets this process add entries. Null when the folder isn't set.
std::shared_ptr<SharedTextureCache> sharedTextureCacheFromEnvironment();
// The editor's preferences win over the environment: a folder there (or, when it's empty,
// the environment's), written to when the preference or the environment says so.
std::shared_ptr<SharedTextureCache> sharedTextureCacheFor(const std::string& folder, bool write);

// A cache folder's size, for player --cache-info.
struct CacheFolderInfo {
    size_t entries = 0;
    uintmax_t bytes = 0;
};
CacheFolderInfo cacheFolderInfo(const std::filesystem::path& folder, std::string_view extension);
// Removes the least recently used local cache entries (.ktx2, oldest modification time
// first; a hit touches its file) until the folder holds at most maxBytes. Returns how many
// were removed.
size_t trimCacheFolder(const std::filesystem::path& folder, uintmax_t maxBytes, uintmax_t* removedBytes = nullptr);

}   // namespace shockwave
