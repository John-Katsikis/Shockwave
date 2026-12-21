// The shared texture cache (TW6, docs/TeamWorkflow.md#shared-texture-cache), on a real
// AssetFolder and the null renderer, with temporary folders as the local and shared caches:
//   - the key is the content and every setting that changes the output, so two identical
//     files at different paths share one shared entry, and a changed setting changes it;
//   - a cold local cache with a warm shared one loads without compressing anything, and
//     the copies it keeps locally are byte-identical to the ones compressed without it;
//   - a damaged shared entry is ignored and rebuilt; an unreachable folder is asked once;
//   - off (no variable, no preference) there's no shared cache at all;
//   - --cache-trim's helper removes the least recently used entries first.

#include <Assets/AssetFolder.h>
#include <Assets/SharedTextureCache.h>
#include <Assets/TextureCompression.h>
#include <Engine/Engine.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool value, const std::string& message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

void writeImage(const fs::path& file, uint32_t size, uint8_t shade) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << "P6\n" << size << " " << size << "\n255\n";
    for (uint32_t i = 0; i < size * size; ++i) out << char(shade + i % 7) << char(255 - shade) << char(i % 251);
}

std::vector<uint8_t> readBytes(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// Every file in a folder with this extension, by name.
std::map<std::string, std::vector<uint8_t>> filesIn(const fs::path& folder, const std::string& extension) {
    std::map<std::string, std::vector<uint8_t>> files;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec))
        if (entry.path().extension() == extension) files[entry.path().filename().string()] = readBytes(entry.path());
    return files;
}

void setEnv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
#endif
}

struct Load {
    uint64_t encodes = 0;   // compressions it took
    size_t fromCache = 0;   // textures that came compressed straight away
};

// Opens content with this local cache and shared cache, and finishes compressing.
Load load(Engine& engine, const fs::path& content, const fs::path& local, std::shared_ptr<SharedTextureCache> shared) {
    const uint64_t before = textureEncodeCount();
    Assets assets;
    AssetFolder folder(engine.renderer(), assets, engine.jobs());
    ImportSettings defaults;
    defaults.compression = TextureCompression::High;
    folder.setImportDefaults(defaults);
    folder.setCacheFolder(local);
    folder.setSharedCache(std::move(shared));
    folder.open(content);
    Load result;
    for (const auto& f : folder.files())
        if (f.kind == AssetFolder::Kind::Texture && f.compressing == 0 && f.compressedFileBytes > 0) ++result.fromCache;
    folder.finishCompressing();
    result.encodes = textureEncodeCount() - before;
    return result;
}

}   // namespace

int main() {
    setEnv("SHOCKWAVE_SHARED_CACHE", nullptr);
    setEnv("SHOCKWAVE_SHARED_CACHE_WRITE", nullptr);
    const fs::path root = fs::temp_directory_path() / "shockwave_shared_cache_test";
    fs::remove_all(root);
    const fs::path content = root / "Content";
    writeImage(content / "a.ppm", 32, 40);
    fs::create_directories(content / "sub");
    fs::copy_file(content / "a.ppm", content / "sub" / "b.ppm");   // the same bytes elsewhere
    const fs::path shared = root / "shared";

    // The key: content and settings, never the path.
    const std::vector<uint8_t> bytes = readBytes(content / "a.ppm");
    const uint64_t key = textureCacheKey(bytes, TextureCompression::High);
    check(
        key == textureCacheKey(readBytes(content / "sub" / "b.ppm"), TextureCompression::High),
        "identical files at different paths have one key");
    check(key != textureCacheKey(bytes, TextureCompression::Small), "the compression mode changes the key");
    check(key != textureCacheKey(bytes, TextureCompression::High, false), "colour or data changes the key");
    check(key != textureCacheKey(bytes, TextureCompression::High, true, 0.5f), "a coverage cutoff changes the key");
    std::vector<uint8_t> edited = bytes;
    edited.back() ^= 1;
    check(key != textureCacheKey(edited, TextureCompression::High), "an edited byte changes the key");

    // The entry format.
    {
        const std::vector<uint8_t> payload = {1, 2, 3, 4, 5};
        std::vector<uint8_t> entry = encodeSharedEntry(payload), back;
        check(decodeSharedEntry(entry, back) && back == payload, "an entry decodes to its payload");
        entry.back() ^= 0x40;
        check(!decodeSharedEntry(entry, back), "a damaged entry fails its hash");
        entry.pop_back();
        check(!decodeSharedEntry(entry, back), "a cut entry fails its size");
    }

    // Off: nothing set, no shared cache.
    check(!sharedTextureCacheFromEnvironment(), "no SHOCKWAVE_SHARED_CACHE: no shared cache");
    check(!sharedTextureCacheFor("", false), "no preference and no variable: no shared cache");
    setEnv("SHOCKWAVE_SHARED_CACHE", shared.string().c_str());
    {
        const auto fromEnv = sharedTextureCacheFromEnvironment();
        check(fromEnv && fromEnv->folder() == shared && !fromEnv->writes(), "the variable names it, read only");
        const auto preferred = sharedTextureCacheFor((root / "elsewhere").string(), true);
        check(
            preferred && preferred->folder() == root / "elsewhere" && preferred->writes(),
            "the editor's preference wins over the variable");
    }
    setEnv("SHOCKWAVE_SHARED_CACHE", nullptr);

    EngineConfig config;
    config.window = {"shared cache test", 64, 64, false};
    config.window.hidden = true;
    config.renderer = "null";
    Engine engine(config);
    {
        Assets assets;
        AssetFolder folder(engine.renderer(), assets, engine.jobs());
        check(!folder.sharedCache(), "an asset folder has no shared cache unless given one");
    }

    // The build machine: compresses, stores locally and to the shared cache.
    const Load first = load(engine, content, root / "local1", std::make_shared<SharedTextureCache>(shared, true));
    check(first.fromCache == 0 && first.encodes >= 1, "a cold start compresses");
    const auto entries = filesIn(shared, ".swtex");
    check(entries.size() == 1, "two identical files share one shared entry (" + std::to_string(entries.size()) + ")");
    const auto local1 = filesIn(root / "local1", ".ktx2");
    check(local1.size() == 2, "each file has its local copy (" + std::to_string(local1.size()) + ")");

    // A team member: cold local cache, warm shared one, read only.
    const Load second = load(engine, content, root / "local2", std::make_shared<SharedTextureCache>(shared, false));
    check(
        second.encodes == 0, "a warm shared cache loads without compressing (" + std::to_string(second.encodes) + ")");
    check(second.fromCache == 2, "both textures come compressed straight away");
    check(
        filesIn(root / "local2", ".ktx2") == local1,
        "the local copies from the shared cache are byte-identical to those compressed without it");
    check(filesIn(shared, ".swtex") == entries, "a read-only process adds nothing");

    // Without the shared cache, a cold start compresses again (off changes nothing else).
    const Load alone = load(engine, content, root / "local3", nullptr);
    check(alone.encodes >= 1 && alone.fromCache == 0, "with no shared cache a cold start compresses");
    check(filesIn(root / "local3", ".ktx2") == local1, "and makes the same bytes");

    // A damaged entry is ignored and rebuilt.
    {
        const fs::path entry = shared / entries.begin()->first;
        std::vector<uint8_t> damaged = entries.begin()->second;
        damaged[damaged.size() / 2] ^= 0xff;
        std::ofstream(entry, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(damaged.data()), std::streamsize(damaged.size()));
        const Load rebuilt = load(engine, content, root / "local4", std::make_shared<SharedTextureCache>(shared, true));
        check(rebuilt.encodes >= 1 && rebuilt.fromCache == 0, "a damaged shared entry isn't used");
        check(filesIn(shared, ".swtex") == entries, "it's rebuilt by a process that writes");
        check(filesIn(root / "local4", ".ktx2") == local1, "and the pictures are the same");
    }

    // Unreachable: asked once, then skipped.
    {
        SharedTextureCache::setReachTimeout(0.5);
        const SharedTextureCache gone(root / "no-such-share", false);
        const auto start = std::chrono::steady_clock::now();
        check(!gone.reachable(), "a missing folder isn't reachable");
        const double firstSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        check(firstSeconds < 1.5, "the first ask waits at most the timeout");
        const auto again = std::chrono::steady_clock::now();
        std::vector<uint8_t> ignored;
        check(!gone.reachable() && !gone.read(key, ignored), "later asks get the kept answer");
        const double laterSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - again).count();
        check(laterSeconds < 0.05, "without asking the folder again");
        const Load skipped =
            load(engine, content, root / "local5", std::make_shared<SharedTextureCache>(root / "no-such-share", false));
        check(skipped.encodes >= 1, "loading still works, compressing locally");
    }

    // Size and trimming, least recently used first.
    {
        const fs::path local = root / "local1";
        const CacheFolderInfo info = cacheFolderInfo(local, ".ktx2");
        check(info.entries == 2 && info.bytes > 0, "--cache-info counts the local entries");
        auto it = local1.begin();
        const fs::path older = local / it->first, newer = local / std::next(it)->first;
        fs::last_write_time(older, fs::file_time_type::clock::now() - std::chrono::hours(2));
        fs::last_write_time(newer, fs::file_time_type::clock::now());
        const uintmax_t keep = info.bytes - 1;   // one has to go
        check(trimCacheFolder(local, keep) == 1, "trimming removes just enough");
        check(!fs::exists(older) && fs::exists(newer), "the least recently used goes first");
        check(trimCacheFolder(local, 0) == 1 && cacheFolderInfo(local, ".ktx2").entries == 0, "0 empties it");
    }

    fs::remove_all(root);
    if (failures)
        std::fprintf(stderr, "%d failure(s)\n", failures);
    else
        std::puts("shared texture cache: ok");
    return failures ? 1 : 0;
}
