#include <Assets/SharedTextureCache.h>

#include <Core/Log.h>
#include <Network/Sha256.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>

namespace fs = std::filesystem;

namespace shockwave {

SW_LOG_CATEGORY(LogSharedCache);

namespace {

constexpr char kMagic[8] = {'S', 'W', 'S', 'H', 'T', 'E', 'X', '1'};
constexpr size_t kHeader = 8 + 8 + 32;

std::atomic<double> g_reachTimeout{2.0};

struct Reachability {
    std::mutex mutex;
    std::map<fs::path, bool> answers;   // per folder, for the whole process
    std::set<fs::path> damaged;   // entries reported once
};
Reachability& reachability() {
    static Reachability* state = new Reachability();   // outlives a probe thread still waiting at exit
    return *state;
}

bool truthy(const char* value) {
    if (!value) return false;
    const std::string text(value);
    return text == "1" || text == "true" || text == "on" || text == "yes";
}

}   // namespace

SharedTextureCache::SharedTextureCache(fs::path folder, bool write) : m_folder(std::move(folder)), m_write(write) {}

void SharedTextureCache::setReachTimeout(double seconds) { g_reachTimeout = seconds; }

bool SharedTextureCache::reachable() const {
    Reachability& state = reachability();
    {
        std::lock_guard lock(state.mutex);
        if (const auto it = state.answers.find(m_folder); it != state.answers.end()) return it->second;
    }
    // A share that's gone can block a file system call for a long time, so ask on a thread
    // of its own and stop waiting after the timeout. The thread is left to finish alone.
    auto answer = std::make_shared<std::promise<bool>>();
    std::future<bool> result = answer->get_future();
    std::thread([answer, folder = m_folder, write = m_write] {
        std::error_code ec;
        if (write) fs::create_directories(folder, ec);
        answer->set_value(fs::is_directory(folder, ec));
    }).detach();
    const auto wait = std::chrono::duration<double>(g_reachTimeout.load());
    const bool ok = result.wait_for(wait) == std::future_status::ready && result.get();
    std::lock_guard lock(state.mutex);
    if (const auto it = state.answers.find(m_folder); it != state.answers.end()) return it->second;
    state.answers[m_folder] = ok;
    if (!ok)
        SW_LOG(
            LogSharedCache, Warning, "The shared texture cache {} can't be reached: skipped until restart",
            m_folder.string());
    return ok;
}

fs::path sharedTextureCachePath(const fs::path& folder, uint64_t key) {
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(key));
    return folder / (std::string(hex) + ".swtex");
}

std::vector<uint8_t> encodeSharedEntry(std::span<const uint8_t> ktx2) {
    std::vector<uint8_t> entry(kHeader + ktx2.size());
    std::memcpy(entry.data(), kMagic, 8);
    const uint64_t size = ktx2.size();
    for (int i = 0; i < 8; ++i) entry[8 + i] = static_cast<uint8_t>(size >> (8 * i));   // little-endian
    const net::Sha256Digest digest = net::sha256(ktx2);
    std::memcpy(entry.data() + 16, digest.data(), digest.size());
    if (!ktx2.empty()) std::memcpy(entry.data() + kHeader, ktx2.data(), ktx2.size());
    return entry;
}

bool decodeSharedEntry(std::span<const uint8_t> entry, std::vector<uint8_t>& ktx2) {
    if (entry.size() < kHeader || std::memcmp(entry.data(), kMagic, 8) != 0) return false;
    uint64_t size = 0;
    for (int i = 0; i < 8; ++i) size |= uint64_t(entry[8 + i]) << (8 * i);
    if (size != entry.size() - kHeader) return false;
    const std::span<const uint8_t> payload = entry.subspan(kHeader);
    const net::Sha256Digest digest = net::sha256(payload);
    if (std::memcmp(digest.data(), entry.data() + 16, digest.size()) != 0) return false;
    ktx2.assign(payload.begin(), payload.end());
    return true;
}

bool SharedTextureCache::read(uint64_t key, std::vector<uint8_t>& ktx2) const {
    if (!reachable()) return false;
    const fs::path file = sharedTextureCachePath(m_folder, key);
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    const std::vector<uint8_t> entry((std::istreambuf_iterator<char>(in)), {});
    if (decodeSharedEntry(entry, ktx2)) return true;
    Reachability& state = reachability();
    std::lock_guard lock(state.mutex);
    if (state.damaged.insert(file).second)
        SW_LOG(
            LogSharedCache, Warning, "{} in the shared texture cache is damaged: ignored, and compressed again",
            file.string());
    return false;
}

bool SharedTextureCache::contains(uint64_t key) const {
    if (!reachable()) return false;
    std::error_code ec;
    return fs::is_regular_file(sharedTextureCachePath(m_folder, key), ec);
}

bool SharedTextureCache::store(uint64_t key, std::span<const uint8_t> ktx2, std::string& error) const {
    error.clear();
    if (!m_write) {
        error = "this process doesn't write to the shared cache";
        return false;
    }
    if (!reachable()) {
        error = "the shared cache can't be reached";
        return false;
    }
    const fs::path file = sharedTextureCachePath(m_folder, key);
    // A name of its own per writer, so two machines storing one entry never mix bytes.
    static std::atomic<uint64_t> counter{0};
    const fs::path temp = file.string() + "." +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                          std::to_string(counter++) + ".tmp";
    const std::vector<uint8_t> entry = encodeSharedEntry(ktx2);
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(entry.data()), static_cast<std::streamsize>(entry.size()));
        if (!out) {
            error = "can't write " + temp.string();
            std::error_code ec;
            fs::remove(temp, ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(temp, file, ec);
    if (ec) {
        error = "can't write " + file.string() + ": " + ec.message();
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

std::shared_ptr<SharedTextureCache> sharedTextureCacheFromEnvironment() { return sharedTextureCacheFor("", false); }

std::shared_ptr<SharedTextureCache> sharedTextureCacheFor(const std::string& folder, bool write) {
    std::string where = folder;
    if (where.empty())
        if (const char* value = std::getenv("SHOCKWAVE_SHARED_CACHE")) where = value;
    if (where.empty()) return nullptr;
    const bool writes = write || truthy(std::getenv("SHOCKWAVE_SHARED_CACHE_WRITE"));
    return std::make_shared<SharedTextureCache>(fs::path(where), writes);
}

CacheFolderInfo cacheFolderInfo(const fs::path& folder, std::string_view extension) {
    CacheFolderInfo info;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (entry.path().extension() != extension || !entry.is_regular_file(ec)) continue;
        ++info.entries;
        info.bytes += entry.file_size(ec);
    }
    return info;
}

size_t trimCacheFolder(const fs::path& folder, uintmax_t maxBytes, uintmax_t* removedBytes) {
    struct Entry {
        fs::path path;
        fs::file_time_type used;
        uintmax_t bytes;
    };
    std::vector<Entry> entries;
    uintmax_t total = 0;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (entry.path().extension() != ".ktx2" || !entry.is_regular_file(ec)) continue;
        entries.push_back({entry.path(), entry.last_write_time(ec), entry.file_size(ec)});
        total += entries.back().bytes;
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.used != b.used ? a.used < b.used : a.path < b.path;
    });
    size_t removed = 0;
    if (removedBytes) *removedBytes = 0;
    for (const Entry& entry : entries) {
        if (total <= maxBytes) break;
        if (!fs::remove(entry.path, ec)) continue;
        total -= entry.bytes;
        ++removed;
        if (removedBytes) *removedBytes += entry.bytes;
    }
    return removed;
}

}   // namespace shockwave
