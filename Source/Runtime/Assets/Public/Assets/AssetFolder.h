#pragma once

#include <Assets/Assets.h>
#include <Assets/ImportSettings.h>
#include <Assets/Material.h>
#include <Assets/MeshOptimise.h>
#include <Assets/SharedTextureCache.h>
#include <Core/Jobs.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

class JobSystem;
class Renderer;
class TextureCompressor;

// Git LFS pointer files (TW4, docs/TeamWorkflow.md#large-files-and-locking): a clone made
// without Git LFS has a small text file where each texture or model should be. Under 1 KiB
// and starting with "version https://git-lfs.github.com/spec/v1".
bool isLfsPointer(const std::filesystem::path& file);
// "<file> is a Git LFS pointer, not the real file. Install Git LFS and run git lfs pull."
std::string lfsPointerMessage(const std::string& shown);
// Every pointer file under folder, sorted.
std::vector<std::filesystem::path> findLfsPointers(const std::filesystem::path& folder);

// Keeps a folder of source files (Content/ in a project) imported into Assets. Each file
// is named by its path inside the folder with forward slashes ("textures/bricks.png"),
// which is how scene files refer to it. Saving a file in any program re-imports it, and
// everything using it updates on the next frame.
//
// Imports images, .ktx2 files and Assimp models with per-part materials and node
// transforms. Imports decode in parallel on the job system. Meshes are optimised and given
// levels of detail, and textures compressed, as docs/Optimisation.md describes.
//
// Material files (.swmaterial, A02) are resolved after every refresh that changed anything,
// so a material follows its parents, models and textures as they're saved. One that stops
// parsing keeps its last good version (and says why); one whose parent, model or texture
// has gone is drawn magenta until it's back.
//
// On demand (setOnDemand, S04 docs/AssetResidency.md), open() only lists the files, and
// nothing is imported until load() asks for it; unload() gives it back, and its GPU memory
// is freed once no frame in flight reads it. Saving a loaded file still re-imports it.
//
// Main thread only.
class AssetFolder {
public:
    enum class Kind { Texture, Model, Audio, Material, Other, Terrain, Foliage };
    // A texture file decoded another way for a material slot: as linear data (a normal map
    // or mask kept as a plain image), or with mipmaps that keep a masked material's alpha
    // coverage. The file's own texture stays as it is for everything else.
    struct TextureVariant {
        std::string key;   // "linear", or "coverage 0.5"
        bool srgb = true;
        float coverageCutoff = -1.0f;
        TextureHandle texture;
        std::filesystem::file_time_type modified{};   // the version of the file it was made from
        uintmax_t bytes = 0;
        uint64_t gpuBytes = 0;
    };
    struct Dependency {
        std::filesystem::path path;
        bool exists = false;
        uintmax_t bytes = 0;
        std::filesystem::file_time_type modified{};
    };

    struct File {
        std::string name;   // path inside the folder, forward slashes
        std::filesystem::path path;   // on disk
        Kind kind = Kind::Other;
        uintmax_t bytes = 0;
        std::filesystem::file_time_type modified{};
        bool imported = false;
        std::string error;   // why the last import failed, if it did
        TextureHandle texture;   // Kind::Texture, once imported
        uint32_t width = 0, height = 0;
        ModelHandle model;
        // Kind::Material: the last version that parsed, and the resolved material's handle.
        std::shared_ptr<const MaterialFile> materialFile;
        bool materialParseFailed = false;
        MaterialHandle material;
        // Kind::Texture: how the file's own texture is decoded, and its other decodings.
        bool srgb = true;
        bool ownLevels = false;   // a .ktx2 with its own mipmaps (or an HDR image): no variants of those
        std::vector<TextureVariant> variants;
        std::vector<Dependency> dependencies;
        std::vector<std::string> warnings;

        // ---- Optimisation (docs/Optimisation.md) ----
        ImportSettings settings;   // the folder's defaults with the .swimport file's overrides
        uint32_t textures = 0;   // on the GPU: 1 for a texture, a model's colour textures
        uint32_t compressedTextures = 0;   // of those, how many are compressed (BC7)
        uint32_t compressing = 0;   // still waiting for the background compressor
        uint64_t gpuBytes = 0;   // GPU memory those textures take, mipmaps included
        uint64_t uncompressedBytes = 0;   // what they would take as RGBA8
        uint64_t compressedFileBytes = 0;   // their .ktx2 files (in the cache, or the asset itself)
        MeshOptimiseReport meshes;   // models: reordering and levels of detail
    };

    struct Change {
        enum class What { Added, Reloaded, Failed, Removed, Compressed };
        What what;
        std::string name;
        std::string error;
    };

    AssetFolder(Renderer& renderer, Assets& assets, JobSystem& jobs);
    AssetFolder(Assets& assets, JobSystem& jobs);   // audio-only tools, no GPU publication
    ~AssetFolder();
    AssetFolder(const AssetFolder&) = delete;
    AssetFolder& operator=(const AssetFolder&) = delete;

    // Switches to a folder and imports everything in it. A missing folder is fine: it
    // just has no files until it's created.
    std::vector<Change> open(std::filesystem::path root);
    // Imports new and changed files and notices removed ones.
    std::vector<Change> refresh(bool force = false);
    // refresh(), at most every interval seconds; pass the frame time.
    std::vector<Change> poll(double frameDt, double interval = 0.5);

    const std::filesystem::path& root() const { return m_root; }
    const std::vector<File>& files() const { return m_files; }   // sorted by name
    const File* find(std::string_view name) const;

    // ---- Optimisation (docs/Optimisation.md) ----
    // Import settings for every asset; a .swimport file beside one overrides them. A change
    // re-imports everything at the next refresh. Set before open() to import once.
    void setImportDefaults(const ImportSettings& defaults);
    const ImportSettings& importDefaults() const { return m_defaults; }
    // Where compressed textures are kept between runs (a project's Saved/Cache/Textures).
    // Without one, textures are compressed again every run.
    void setCacheFolder(std::filesystem::path folder) { m_cacheFolder = std::move(folder); }
    const std::filesystem::path& cacheFolder() const { return m_cacheFolder; }
    // A second, read-through cache a team shares (TW6, Assets/SharedTextureCache.h): looked
    // in after the local one, its hits copied into it. Null (the default): not used.
    void setSharedCache(std::shared_ptr<const SharedTextureCache> cache) { m_sharedCache = std::move(cache); }
    const std::shared_ptr<const SharedTextureCache>& sharedCache() const { return m_sharedCache; }
    // Off: textures not in the cache stay uncompressed instead of being compressed in the
    // background. For short-lived tools (player --check) that would quit before it's done.
    void setBackgroundCompression(bool on) { m_backgroundCompression = on; }
    // Textures waiting for the background compressor. Each is drawn uncompressed until
    // it's done; refresh() swaps it in and reports What::Compressed.
    size_t compressing() const;
    // Compresses everything still waiting now, on every thread, and swaps it in. For tools
    // (player --optimise) and tests; the editor and games let it happen in the background.
    std::vector<Change> finishCompressing();

    // ---- Loading on demand (S04, docs/AssetResidency.md) ----
    // Off (the default): open() imports everything, as it always has. On: open() lists the
    // files and imports none of them; load() and unload() decide. Set before open().
    void setOnDemand(bool on) { m_onDemand = on; }
    bool onDemand() const { return m_onDemand; }
    struct LoadOptions {
        // Asked before each batch is read and again before it's published: true drops what
        // was read, unloads what this call published, and stops. Never after publication.
        std::function<bool()> cancelled;
        // About how much decoded data is held at once: files are read in batches whose
        // decoded size (counted as 4 times their file's) stays under it, one file at least.
        uint64_t stagingBytes = 256ull * 1024 * 1024;
    };
    struct LoadResult {
        size_t loaded = 0;   // imported by this call
        size_t resident = 0;   // already in, or nothing to import (a scene, a .rml file)
        std::vector<Change> failed;   // couldn't be read or uploaded: nothing of it stays
        bool cancelled = false;
        size_t batches = 0;
        uint64_t peakStagedBytes = 0;   // the most decoded data one batch held
        bool ok() const { return failed.empty() && !cancelled; }
    };
    // Imports the named files (names inside the folder, as files() lists them) and their
    // materials' textures' decodings. Reading and decoding run on the job system; uploading
    // and publishing on this thread, between frames. Loaded files are hot-reloaded when saved.
    LoadResult load(const std::vector<std::string>& names, const LoadOptions& options);
    LoadResult load(const std::vector<std::string>& names) { return load(names, LoadOptions{}); }
    // Unregisters the named files and destroys their GPU resources, which the renderer frees
    // once the frames in flight are done (Renderer::pendingFrees). A material still in that
    // reads an unloaded texture falls back to magenta rather than read freed memory.
    // Returns how many were unloaded.
    size_t unload(const std::vector<std::string>& names);
    bool loaded(std::string_view name) const;

    // ---- Material graphs (W4, docs/MaterialGraph.md) ----
    // Where compiled graphs are kept: empty (the default) is Saved/Cache/Shaders beside the
    // folder (the project's, for its Content). Set before open().
    void setShaderCacheFolder(std::filesystem::path folder) { m_shaderCache = std::move(folder); }
    std::filesystem::path shaderCacheFolder() const;
    // Off (a packaged game): graphs are only read from that folder, never compiled.
    void setCompileShaders(bool on) { m_compileShaders = on; }
    struct GraphStats {
        size_t loaded = 0;   // graph shaders alive now
        size_t compiled = 0;   // compiled since open(), not read from the cache
        size_t fromCache = 0;   // read from the cache since open()
        double milliseconds = 0;   // spent compiling and reading them since open()
        std::vector<std::string> errors;   // "<graph>: <problem>", the last resolve's
    };
    const GraphStats& graphStats() const { return m_graphStats; }
    // Tests: called with "upload" and a file's name on the thread that uploads it, just
    // before; returning true makes that upload fail. Empty: none.
    void setFaultHook(std::function<bool(std::string_view stage, std::string_view name)> hook) {
        m_fault = std::move(hook);
    }

private:
    struct AudioImport;
    std::vector<std::shared_ptr<AudioImport>> m_audioImports;
    JobCounter m_audioJobs;
    bool m_initialImport = false;
    Renderer* m_renderer = nullptr;
    Assets& m_assets;
    JobSystem& m_jobs;
    std::filesystem::path m_root;
    std::vector<File> m_files;
    double m_pollTimer = 0.0;
    // Optimisation
    File* findFile(std::string_view name);
    void publishCompressed(std::vector<Change>& changes);
    void resolveMaterials(std::vector<Change>& changes);
    ImportSettings m_defaults;
    bool m_reimportAll = false;
    bool m_backgroundCompression = true;
    std::filesystem::path m_cacheFolder;
    std::shared_ptr<const SharedTextureCache> m_sharedCache;
    std::unique_ptr<TextureCompressor> m_compressor;
    // On demand
    struct Batch {
        const std::set<std::string, std::less<>>* names = nullptr;
        const std::function<bool()>* cancelled = nullptr;
        bool wasCancelled = false;
        uint64_t stagedBytes = 0;
    };
    bool selected(const File& f, const File* old) const;
    void unloadFile(File& f);
    bool m_onDemand = false;
    Batch* m_batch = nullptr;   // during load(): the batch refresh() imports
    std::function<bool(std::string_view, std::string_view)> m_fault;
    // Material graphs
    struct GraphShader {
        SurfaceShaderHandle shader;
        std::shared_ptr<int> users;   // a copy in each material that draws with it
    };
    std::map<uint64_t, GraphShader> m_graphShaders;   // by the compiled shader's hash
    void releaseGraphShaders(bool all);   // those no material holds any more
    std::filesystem::path m_shaderCache;
    bool m_compileShaders = true;
    GraphStats m_graphStats;
};

}   // namespace shockwave
