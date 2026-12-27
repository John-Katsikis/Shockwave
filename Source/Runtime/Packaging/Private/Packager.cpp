// packageProject: build, check, copy, verify and archive a game folder for players.
#include "BinaryInfo.h"
#include "PackageIcons.h"

#include <Assets/Image.h>
#include <Core/Diagnostics.h>
#include <Core/Plugin.h>
#include <Core/Process.h>
#include <Core/SafePath.h>
#include <Packaging/Cook.h>
#include <Packaging/Package.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#if defined(__linux__)
#include <link.h>
#elif defined(__APPLE__)
#include <Availability.h>
#endif

namespace shockwave {

namespace fs = std::filesystem;

namespace {

constexpr const char* kMarker = "shockwave-package.txt";   // in Binaries/, names the project
// A tool the packager runs (the player's checks, cook and texture compression, strip, tar)
// is stopped after this long; the build itself has no limit.
constexpr double kToolTimeout = 3600;
constexpr const char* kStagingMarker = "shockwave-staging.txt";   // in <package>.partial/ while it's made
constexpr const char* kSymbolsMarker = "shockwave-symbols.txt";   // in <package>-symbols/
constexpr const char* kIconFile = "icon.png";   // in Binaries/: the game's icon, for its window

// Where everything goes inside a package, so other platforms can change it in one place.
struct Layout {
    const char* binaries = "Binaries";
    const char* game = "Game";
    const char* cppRuntime = "Binaries/cpp-runtime";
#if defined(_WIN32)
    const char* executableSuffix = ".exe";
#else
    const char* executableSuffix = "";
#endif
    // Libraries next to the player that ship with it (engine modules, SDL).
    static bool library(const fs::path& file) {
        const std::string name = file.filename().string();
#if defined(_WIN32)
        return file.extension() == ".dll";
#elif defined(__APPLE__)
        return file.extension() == ".dylib";
#else
        return name.find(".so") != std::string::npos &&
               (file.extension() == ".so" || name.find(".so.") != std::string::npos);
#endif
    }
};
const Layout kLayout;
// A release package's cook, in Game/: what it ships and the IDs to check it by.
constexpr const char* kCookFile = "Cook.swcook";

// On Windows a folder can't be renamed or removed while anything holds a file inside it
// open, and right after the packaged game's own checks something often does for a moment:
// the exiting process's image, or the virus scanner reading the new program. Try again for
// a few seconds before giving up. Elsewhere the first answer is final.
template <typename Op>
void retryWhileBusy(Op op, std::error_code& ec) {
    op(ec);
#ifdef _WIN32
    for (int wait = 50; ec && ec == std::errc::permission_denied && wait <= 3200; wait *= 2) {
        std::this_thread::sleep_for(std::chrono::milliseconds(wait));
        ec.clear();
        op(ec);
    }
#endif
}

// Libraries every Linux system has, so a package may need them without shipping them.
bool systemLibrary(const std::string& name) {
    static const std::set<std::string> known = {
        "libc.so.6",      "libm.so.6",     "libdl.so.2",           "libpthread.so.0",       "librt.so.1",
        "libstdc++.so.6", "libgcc_s.so.1", "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1", "libvulkan.so.1"};
    return known.count(name) > 0;
}

// '*' is any run of characters other than '/', '?' any one character.
bool globMatch(std::string_view pattern, std::string_view text) {
    size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == '?' ? text[t] != '/' : pattern[p] == text[t])) {
            ++p, ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string_view::npos && text[mark] != '/') {
            p = star + 1;
            t = ++mark;
        } else
            return false;
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

// One file or folder of the project, as the copy walks it.
bool excludedEntry(const PackageSettings& settings, const std::string& rel, const std::string& name) {
    // steam_appid.txt makes Steam treat the folder as a development launch, and packet
    // captures hold players' traffic: neither ships, even when the project has them. What
    // large procedural volumes' cells made (.pcgcache) only saves baking time.
    static const char* always[] = {
        ".*",    "Saved",           "Source",     "Tools",     "CMakeLists.txt", "Config/Package.swpackage",
        "*.tmp", "steam_appid.txt", "*.swnetcap", "*.pcgcache"};
    auto matches = [&](const std::string& pattern) {
        return pattern.find('/') != std::string::npos ? globMatch(pattern, rel) : globMatch(pattern, name);
    };
    for (const char* pattern : always)
        if (matches(pattern)) return true;
    for (const std::string& pattern : settings.exclude)
        if (matches(pattern)) return true;
    return false;
}

}   // namespace

bool packageExcludes(const PackageSettings& settings, std::string_view relativePath) {
    // As the copy walks: a folder left out leaves out everything in it.
    const std::string path(relativePath);
    for (size_t end = path.find('/');; end = path.find('/', end + 1)) {
        const std::string rel = path.substr(0, end);
        const size_t slash = rel.rfind('/');
        if (excludedEntry(settings, rel, slash == std::string::npos ? rel : rel.substr(slash + 1))) return true;
        if (end == std::string::npos) return false;
    }
}

namespace {

class Packager {
public:
    Packager(const Project& project, const PackageSettings& settings, const PackageOptions& options)
        : m_project(project), m_settings(settings), m_options(options) {}

    PackageResult run() {
        const auto start = std::chrono::steady_clock::now();
        try {
            package();
            m_result.ok = true;
        } catch (const Failure& failure) {
            m_result.error = failure.message;
            std::error_code ec;
            // Only folders this run made are removed (each holds kStagingMarker).
            removeStaging(m_staging);
            removeStaging(m_symbolsStaging);
            log(LogLevel::Error, failure.message);
        }
        m_result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        return m_result;
    }

private:
    struct Failure {
        std::string message;
    };
    struct CopyItem {
        fs::path from, to;
        uintmax_t bytes = 0;
        bool link = false;
    };

    [[noreturn]] void fail(std::string message) { throw Failure{std::move(message)}; }

    // A staging folder is made fresh by the packager and marked, and only a marked one is
    // ever deleted: a folder that happens to have the same name stays, and packaging stops.
    void makeStaging(const fs::path& folder) {
        std::error_code ec;
        if (fs::is_symlink(folder, ec)) fail(folder.string() + " is a link; the packager won't write through it");
        if (fs::exists(folder, ec)) {
            if (!fs::is_regular_file(folder / kStagingMarker, ec))
                fail(folder.string() + " exists and wasn't made by the packager, so it won't be deleted. Move it away");
            fs::remove_all(folder, ec);   // an interrupted run's
            if (ec) fail("Can't remove the unfinished " + folder.string() + ": " + ec.message());
        }
        fs::create_directory(folder, ec);
        if (ec) fail("Can't create " + folder.string() + ": " + ec.message());
        writeFile(folder / kStagingMarker, "Being written by Shockwave's packager; safe to delete.\n");
    }
    static void removeStaging(const fs::path& folder) {
        std::error_code ec;
        if (!folder.empty() && !fs::is_symlink(folder, ec) && fs::is_regular_file(folder / kStagingMarker, ec))
            fs::remove_all(folder, ec);
    }
    void log(LogLevel level, std::string_view text) {
        if (level == LogLevel::Warning) m_result.warnings.emplace_back(text);
        if (m_options.log) m_options.log(level, text);
    }
    void progress(PackageStep step, float fraction) {
        if (m_options.progress) m_options.progress(step, fraction);
    }
    void checkCancel() {
        if (m_options.cancel && m_options.cancel->load()) fail("Packaging was cancelled");
    }
    // Runs a program with these arguments (never through a shell, so no project name is
    // ever parsed as a command), each output line to `line`; returns its exit code, or -1
    // when it didn't start or was ended (the log says why). Cancelling packaging ends it
    // and whatever it started.
    int
    run(fs::path program, std::vector<std::string> arguments, const std::function<void(std::string_view)>& line,
        double timeoutSeconds, bool headless = false) {
        ProcessOptions options;
        options.executable = std::move(program);
        options.arguments = std::move(arguments);
        options.onLine = line;
        options.timeoutSeconds = timeoutSeconds;
        options.cancel = m_options.cancel;
        // Tools run without a window or sound device, so packaging works on a headless
        // machine (CI, an AI agent) too, and find the engine's libraries their own way.
        if (headless) {
            options.environment.put("SDL_VIDEO_DRIVER", "offscreen");
            options.environment.put("SDL_AUDIO_DRIVER", "dummy");
#if !defined(_WIN32)
            options.environment.remove("LD_LIBRARY_PATH");
#endif
        }
        const ProcessResult result = runProcess(options);
        if (!result.started) {
            log(LogLevel::Error, "Couldn't run " + describeProcess(options) + ": " + result.error);
            return -1;
        }
        if (result.cancelled) checkCancel();
        if (result.timedOut) {
            log(LogLevel::Error, describeProcess(options) + " took longer than " + std::to_string(int(timeoutSeconds)) +
                                     " s and was stopped");
            return -1;
        }
        return result.exitCode;
    }
    int run(fs::path program, std::vector<std::string> arguments, LogLevel level, double timeoutSeconds) {
        return run(
            std::move(program), std::move(arguments), [&](std::string_view line) { log(level, line); }, timeoutSeconds);
    }
    static std::string arg(const fs::path& path) {
        const std::u8string text = path.u8string();
        return std::string(text.begin(), text.end());
    }

    void package() {
        m_engine = m_options.engineFolder.empty() ? executableDir() : m_options.engineFolder;
        m_player = m_engine / (std::string("player") + kLayout.executableSuffix);
        if (packagedProject()) fail("This is a packaged game. Package from the engine's build instead");
#if SHOCKWAVE_HAS_FBXSDK
        // Its licence is the developer's: a game must never carry it (docs/Assets.md).
        fail("This engine is built with the Autodesk FBX SDK (-DSHOCKWAVE_FBXSDK=ON), which a game must never ship. "
             "Package from a build without it (another build folder, configured without SHOCKWAVE_FBXSDK)");
#endif
        if (const auto problems = validatePackageSettings(m_project, m_settings); !problems.empty())
            fail(problems.front());
        checkSteam();
        m_result.release = m_options.release;
        if (m_options.release && !engineBuildOptimised())
            fail(
                std::string("A release package needs an optimised engine, and this one is ") +
                (std::string(SHOCKWAVE_BUILD_CONFIG).empty() ? "built without a configuration"
                                                             : std::string("a ") + SHOCKWAVE_BUILD_CONFIG + " build") +
                ". Build Release (cmake -B build -DCMAKE_BUILD_TYPE=Release) and package from that");
        if (m_options.release && m_options.steam.development) fail("A release package can't be a development package");
        // Debug, or no configuration chosen at all (CMake then builds without optimisation):
        // either runs many times slower than players should ever see.
        if (!engineBuildOptimised())
            log(LogLevel::Warning,
                std::string("This engine is ") +
                    (std::string(SHOCKWAVE_BUILD_CONFIG).empty()
                         ? "built without a configuration, so without optimisation"
                         : std::string("a ") + SHOCKWAVE_BUILD_CONFIG + " build") +
                    ": the packaged game will run many times slower than it should. Package from a Release build "
                    "(cmake -B build -DCMAKE_BUILD_TYPE=Release), or use --release, which refuses this");

        const fs::path output = m_settings.outputFolder(m_project);
        const std::string folderName = packageFolderName(m_project, m_settings);
        m_final = output / folderName;
        m_staging = output / (folderName + ".partial");
        m_executable = m_settings.executableName(m_project) + kLayout.executableSuffix;
        m_root = m_staging;
#if defined(__APPLE__)
        if (m_settings.macApp) {
            m_app = appBundleName();
            m_root = m_staging / m_app / "Contents" / "Resources";
        }
#endif
        loadIcon();
        std::error_code ec;
        if (fs::exists(m_final, ec) && packageContentFolder(m_final).empty())
            fail(m_final.string() + " already exists and isn't a Shockwave package, so it won't be replaced");
        fs::create_directories(output, ec);
        if (ec) fail("Can't create " + output.string() + ": " + ec.message());
        makeStaging(m_staging);

        log(LogLevel::Info,
            "Packaging " + m_settings.displayName(m_project) + " " + m_settings.version + " for " + packagePlatform());
        build();
        check();
        if (m_options.release) cook();
        compressTextures();
        copy();
        verify();
        finish();
    }

    // ---- Steam --------------------------------------------------------------------------
    // A Steam game needs its own AppID; 480 (Spacewar, Valve's shared test app) only
    // goes into a development package. An engine built without the SDK still packages
    // the game, which then plays offline only.
    void checkSteam() {
        std::error_code ec;
        m_steamEngine = fs::exists(m_engine / steamRuntimeLibrary(), ec);
        const PackageSteam& steam = m_options.steam;
        if (!steam.uses) return;
        if (steam.appId == 0)
            fail("The game plays over Steam but has no steam_app_id; set it in Config/Network.swnetwork");
        if (steam.appId == 480 && !steam.development)
            fail("steam_app_id is 480, Valve's shared test app (Spacewar). Set your game's own AppID in "
                 "Config/Network.swnetwork, or make a development package to test with it (player --package "
                 "--dev-package, or Development package in the editor)");
        if (steam.appId == 480)
            log(LogLevel::Warning,
                "Development package with AppID 480: for testing only; don't upload it to Steam or give it to "
                "players");
        if (!m_steamEngine)
            log(LogLevel::Warning,
                "This engine was built without the Steamworks SDK, so the package plays offline only. Package from "
                "a build configured with -DSHOCKWAVE_STEAMWORKS=ON for online play");
    }

    // ---- Build --------------------------------------------------------------------------
    void build() {
        progress(PackageStep::Build, 0.0f);
        std::error_code ec;
        const fs::path folder = m_options.buildFolder ? *m_options.buildFolder : fs::path(SHOCKWAVE_BUILD_DIR);
        if (!m_settings.build) {
            log(LogLevel::Info, "Not building first (build false): packaging the engine as it is");
        } else if (folder.empty() || !fs::exists(folder / "CMakeCache.txt", ec)) {
            log(LogLevel::Info, "No build folder to build in: packaging the engine as it is");
        } else if (!fs::equivalent(folder / "bin", m_engine, ec)) {
            log(LogLevel::Info, "The engine isn't from " + folder.string() + ": packaging it as it is");
        } else {
            // The player depends on every plugin and game module, so this builds all of
            // what ships.
            log(LogLevel::Info, "Building the player and game code in " + folder.string());
            const int code = run("cmake", {"--build", arg(folder), "--target", "player"}, LogLevel::Info, 0);
            if (code != 0) fail("The build failed (exit code " + std::to_string(code) + "); the errors are above");
        }
        checkCancel();
        progress(PackageStep::Build, 1.0f);
    }

    // ---- Check --------------------------------------------------------------------------
    // The same checks as `player --check`, so a broken scene never ships.
    void check() {
        progress(PackageStep::Check, 0.0f);
        std::error_code ec;
        if (!fs::exists(m_player, ec))
            fail("There's no player at " + m_player.string() + " to package. Build it first");
        log(LogLevel::Info, "Checking the project");
        std::vector<std::string> lines;
        const int code = run(
            m_player, {"--check", arg(m_project.file)}, [&](std::string_view line) { lines.emplace_back(line); },
            kToolTimeout, true);
        for (const std::string& line : lines) {
            const bool fine = line.rfind("ok ", 0) == 0 || line.rfind("0 problems", 0) == 0;
            log(fine || code == 0 ? LogLevel::Info : LogLevel::Error, line);
        }
        if (code != 0) fail("The project has problems (listed above); fix them, then package again");
        checkCancel();
        progress(PackageStep::Check, 1.0f);
    }

    // A release: what the game needs, worked out from every level and the release policy
    // checked (player --cook --release, docs/Cooking.md). Only those files ship.
    void cook() {
        log(LogLevel::Info, "Cooking for release");
        std::vector<std::string> lines;
        const int code = run(
            m_player, {"--cook", "--release", arg(m_project.file)},
            [&](std::string_view line) { lines.emplace_back(line); }, kToolTimeout, true);
        for (const std::string& line : lines) log(code == 0 ? LogLevel::Info : LogLevel::Error, line);
        if (code != 0) fail("The release cook failed (listed above); fix it, then package again");
        m_result.cook = cookManifestPath(m_project.root, packagePlatform());
        std::string error;
        if (!loadCookManifest(m_result.cook, m_cook, error)) fail("Can't read the cook: " + error);
        checkCancel();
    }

    // Every texture compressed into the project's cache now (docs/Optimisation.md), so the
    // game ships with them and players' machines never compress anything.
    void compressTextures() {
        if (m_project.textureCompression == "off") return;
        log(LogLevel::Info, "Compressing textures");
        const int code = run(
            m_player, {"--optimise", arg(m_project.file)}, [&](std::string_view line) { log(LogLevel::Info, line); },
            kToolTimeout, true);
        // Not fatal: players' machines compress what's missing on first run.
        if (code != 0) log(LogLevel::Warning, "Some textures couldn't be compressed; players' machines will do those");
        checkCancel();
    }

    // ---- Copy ---------------------------------------------------------------------------
    void copy() {
        progress(PackageStep::Copy, 0.0f);
        std::vector<CopyItem> items;
        const fs::path binaries = m_root / kLayout.binaries;
        gatherEngine(items, binaries);
        gatherGame(items, m_root / kLayout.game);
        if (m_settings.cppRuntime) gatherCppRuntime(items, m_root / kLayout.cppRuntime);

        checkNames(items);
        uintmax_t total = 0;
        std::set<fs::path> folders;
        for (const CopyItem& item : items) {
            total += item.bytes;
            folders.insert(item.to.parent_path());
        }
        std::error_code ec;
        for (const fs::path& folder : folders) {
            fs::create_directories(folder, ec);
            if (ec) fail("Can't create " + folder.string() + ": " + ec.message());
        }
        log(LogLevel::Info,
            "Copying " + std::to_string(items.size()) + " files (" + std::to_string(total / (1024 * 1024)) + " MB)");

        // Disk-bound, so a few threads of its own: the engine's job workers stay free for
        // frames while the editor packages in the background.
        std::atomic<size_t> next{0};
        std::atomic<uintmax_t> done{0};
        std::mutex errorMutex;
        std::string error;
        const unsigned threads = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
        auto worker = [&] {
            for (size_t i; (i = next.fetch_add(1)) < items.size();) {
                if (m_options.cancel && m_options.cancel->load()) return;
                const CopyItem& item = items[i];
                std::error_code copyError;
                if (item.link)
                    fs::copy_symlink(item.from, item.to, copyError);
                else
                    fs::copy_file(item.from, item.to, fs::copy_options::overwrite_existing, copyError);
                if (copyError) {
                    std::lock_guard lock(errorMutex);
                    if (error.empty()) error = "Can't copy " + item.from.string() + ": " + copyError.message();
                    next = items.size();
                    return;
                }
                done += item.bytes;
            }
        };
        std::vector<std::thread> pool;
        for (unsigned i = 1; i < threads; ++i) pool.emplace_back(worker);
        // This thread copies too, and reports progress between files.
        std::thread reporter;
        std::atomic<bool> copying{true};
        if (m_options.progress) {
            reporter = std::thread([&] {
                while (copying) {
                    progress(PackageStep::Copy, total ? float(double(done) / double(total)) : 1.0f);
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            });
        }
        worker();
        for (std::thread& thread : pool) thread.join();
        copying = false;
        if (reporter.joinable()) reporter.join();
        if (!error.empty()) fail(error);
        checkCancel();

        if (m_settings.strip) strip(binaries);

        // The program players start, and what it needs to know.
        fs::permissions(
            binaries / m_executable,
            fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec | fs::perms::others_read |
                fs::perms::others_exec,
            ec);
        writeIcons(binaries);
        writeMarker();
        writeLauncher();
        writeReadme();
        writeAppBundle();
        for (const auto& [path, text] : m_extraFiles) writeFile(path, text);
        m_result.files = items.size() + 3 + m_extraFiles.size();
        progress(PackageStep::Copy, 1.0f);
    }

    // Drops the symbol tables players don't need (they make up most of a Release build's
    // size); the symbols plugins are loaded by stay.
    void strip(const fs::path& binaries) {
#if defined(__linux__)
        std::vector<std::string> files;
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(binaries, ec)) {
            if (!entry.is_regular_file(ec) || entry.is_symlink(ec)) continue;
            if (entry.path().parent_path().filename() == "cpp-runtime") continue;   // the system's, already stripped
            if (packaging::readBinaryInfo(entry.path()).binary) files.push_back(arg(entry.path()));
        }
        if (files.empty()) return;
        if (m_settings.keepSymbols) keepSymbols(binaries);
        log(LogLevel::Info, "Stripping symbols");
        std::vector<std::string> lines;
        files.insert(files.begin(), "--strip-unneeded");
        const int code =
            run("strip", std::move(files), [&](std::string_view line) { lines.emplace_back(line); }, kToolTimeout);
        if (code != 0)
            log(LogLevel::Warning,
                "Couldn't strip symbols (is binutils installed?), so the package is bigger than it needs to be" +
                    (lines.empty() ? std::string() : ": " + lines.front()));
#else
        (void)binaries;
#endif
    }

    // Copies each binary, before it's stripped, to <package>-symbols.partial/<build ID>/<file>;
    // finishSymbols() puts the folder in place beside the package once the package is.
    void keepSymbols(const fs::path& binaries) {
        std::error_code ec;
        m_symbolsStaging = m_final.string() + "-symbols.partial";
        makeStaging(m_symbolsStaging);
        size_t kept = 0;
        for (const auto& entry : fs::recursive_directory_iterator(binaries, ec)) {
            if (!entry.is_regular_file(ec) || entry.is_symlink(ec)) continue;
            if (entry.path().parent_path().filename() == "cpp-runtime") continue;
            const std::string id = diagnostics::elfBuildId(entry.path());
            if (id.empty()) continue;
            const fs::path to = m_symbolsStaging / id / entry.path().filename();
            fs::create_directories(to.parent_path(), ec);
            fs::copy_file(entry.path(), to, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                log(LogLevel::Warning,
                    "Couldn't keep the symbols of " + entry.path().filename().string() + ": " + ec.message());
                continue;
            }
            ++kept;
        }
        writeFile(
            m_symbolsStaging / kSymbolsMarker,
            "Symbols for " + m_final.filename().string() +
                ", kept by Shockwave's packager. Not for players: keep this folder with the build, and name a\n"
                "crash report's frames with\n  player --symbolize <report> --symbols " +
                m_final.filename().string() + "-symbols\n");
        log(LogLevel::Info, "Kept the symbols of " + std::to_string(kept) + " binaries beside the package");
    }

    void finishSymbols() {
        if (m_symbolsStaging.empty()) return;
        std::error_code ec;
        const fs::path final = m_final.string() + "-symbols";
        // Only a folder this packager made is ever replaced.
        if (fs::exists(final, ec) && !fs::exists(final / kSymbolsMarker, ec)) {
            log(LogLevel::Warning, final.string() + " exists and wasn't made by the packager; the symbols stay in " +
                                       m_symbolsStaging.string());
            return;
        }
        fs::remove_all(final, ec);
        fs::remove(m_symbolsStaging / kStagingMarker, ec);
        fs::rename(m_symbolsStaging, final, ec);
        if (ec) {
            log(LogLevel::Warning, "Couldn't move the symbols into place: " + ec.message());
            return;
        }
        m_symbolsStaging.clear();
        m_result.symbols = final;
    }

    // Two files whose names differ only by case would overwrite each other where players
    // unpack the game on Windows or macOS.
    void checkNames(const std::vector<CopyItem>& items) {
        std::map<std::string, std::string> seen;
        for (const CopyItem& item : items) {
            const std::u8string text = item.to.lexically_relative(m_staging).generic_u8string();
            const std::string rel(text.begin(), text.end());
            const auto [at, added] = seen.emplace(pathCaseKey(rel), rel);
            if (!added && at->second != rel)
                fail(
                    "The package would hold both " + at->second + " and " + rel +
                    ", which are the same file on Windows and macOS. Rename one");
        }
    }

    void add(std::vector<CopyItem>& items, const fs::path& from, const fs::path& to) {
        std::error_code ec;
        CopyItem item{from, to, 0, fs::is_symlink(from, ec)};
        if (!item.link) item.bytes = fs::file_size(from, ec);
        items.push_back(std::move(item));
    }

    void addFolder(std::vector<CopyItem>& items, const fs::path& from, const fs::path& to) {
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(from, ec)) {
            if (entry.is_regular_file(ec) || entry.is_symlink(ec))
                add(items, entry.path(), to / entry.path().lexically_relative(from));
        }
    }

    // The player (renamed for the game), the engine libraries next to it, the renderer
    // plugins, this project's game module, and the shaders and fonts they load.
    void gatherEngine(std::vector<CopyItem>& items, const fs::path& to) {
        std::error_code ec;
        add(items, m_player, to / m_executable);
        for (const auto& entry : fs::directory_iterator(m_engine, ec)) {
            if ((entry.is_regular_file(ec) || entry.is_symlink(ec)) && Layout::library(entry.path()))
                add(items, entry.path(), to / entry.path().filename());
        }
        for (const char* folder : {"plugins", "shaders", "fonts"}) {
            if (fs::is_directory(m_engine / folder, ec)) addFolder(items, m_engine / folder, to / folder);
        }
        // Third-party licenses go where players see them.
        if (fs::is_directory(m_engine / "licenses", ec))
            addFolder(items, m_engine / "licenses", m_root / "Licenses");
#if defined(__APPLE__)
        gatherMoltenVK(items, to);
#endif
        if (pluginsReloadable()) {
            const fs::path module = pluginPath("game", m_project.gameModule);
            if (!fs::exists(module, ec))
                fail(
                    "The game module " + module.filename().string() +
                    " isn't built. Build it with: cmake --build build --target game_" + m_project.gameModule);
            add(items, module, to / "modules" / module.filename());
        }
    }

#if defined(__APPLE__)
    // Macs have no Vulkan driver of their own. MoltenVK runs Vulkan on Metal; the game
    // loads it from next to itself (Platform's Window), so players need nothing installed.
    void gatherMoltenVK(std::vector<CopyItem>& items, const fs::path& to) {
        std::vector<fs::path> candidates;
        if (const char* sdk = std::getenv("VULKAN_SDK"); sdk && *sdk)
            candidates.push_back(fs::path(sdk) / "lib" / "libMoltenVK.dylib");
        candidates.emplace_back("/usr/local/lib/libMoltenVK.dylib");
        candidates.emplace_back("/opt/homebrew/lib/libMoltenVK.dylib");
        std::error_code ec;
        for (const fs::path& path : candidates) {
            if (!fs::is_regular_file(path, ec)) continue;
            add(items, fs::canonical(path, ec), to / "libMoltenVK.dylib");
            m_extraFiles.emplace_back(
                m_root / "Licenses" / "MoltenVK-LICENSE.txt",
                "MoltenVK (libMoltenVK.dylib) is licensed under the Apache License, Version 2.0:\n"
                "https://www.apache.org/licenses/LICENSE-2.0\n"
                "Source: https://github.com/KhronosGroup/MoltenVK\n");
            return;
        }
        log(LogLevel::Warning,
            "MoltenVK wasn't found (install the Vulkan SDK), so players will need it installed to run the game");
    }
#endif

    bool excluded(const std::string& rel, const std::string& name) const {
        return excludedEntry(m_settings, rel, name);
    }

    // The project folder minus what only its developers need: Source/, Saved/, tools,
    // hidden files and anything matching an exclude pattern.
    void gatherGame(std::vector<CopyItem>& items, const fs::path& to) {
        std::error_code ec;
        const fs::path output = m_settings.outputFolder(m_project);
        size_t content = 0;
        for (auto it = fs::recursive_directory_iterator(m_project.root, ec); !ec && it != fs::end(it);
             it.increment(ec)) {
            const fs::path rel = it->path().lexically_relative(m_project.root);
            const std::string relText = rel.generic_string();
            if (excluded(relText, it->path().filename().string()) || it->path() == output) {
                if (it->is_directory(ec)) it.disable_recursion_pending();
                continue;
            }
            if (it->is_symlink(ec)) {
                // Followed deliberately: a link to a file inside the project ships as that
                // file; one that leads out of the project (or nowhere) stops packaging,
                // rather than shipping something from elsewhere on this machine.
                const fs::path target = fs::weakly_canonical(it->path(), ec);
                const fs::path root = fs::weakly_canonical(m_project.root, ec);
                const fs::path inside = target.lexically_relative(root);
                if (fs::is_directory(target, ec)) {
                    log(LogLevel::Warning, relText + " is a link to a folder; it isn't packaged");
                    continue;
                }
                if (inside.empty() || *inside.begin() == ".." || !fs::is_regular_file(target, ec))
                    fail(
                        relText + " is a link to " + fs::read_symlink(it->path(), ec).string() +
                        ", outside the project or missing; the package won't ship it. Copy the file in instead");
                if (m_options.release && !m_cook.asset(relText)) {
                    ++m_result.leftOut;
                    continue;
                }
                items.push_back({target, to / rel, fs::file_size(target, ec), false});
                ++content;
                continue;
            }
            if (it->is_regular_file(ec)) {
                if (m_options.release && !m_cook.asset(relText)) {
                    ++m_result.leftOut;   // nothing the game needs
                    continue;
                }
                add(items, it->path(), to / rel);
                ++content;
            }
        }
        if (ec) fail("Can't read the project folder " + m_project.root.string() + ": " + ec.message());
        if (m_options.release) {
            for (const CookAsset& asset : m_cook.assets) {
                if (asset.kind == "builtin") continue;
                ++m_result.cookedAssets;
                if (!fs::is_regular_file(
                        m_project.root / fs::path(std::u8string(asset.id.begin(), asset.id.end())), ec))
                    fail(asset.id + " is in the cook but not in the project; cook again");
            }
            add(items, m_result.cook, to / kCookFile);
            log(LogLevel::Info, "From the cook: " + std::to_string(m_result.cookedAssets) + " files the game needs; " +
                                    std::to_string(m_result.leftOut) + " other project files left out");
        }
        content += gatherTextureCache(items, to);
        content += gatherShaderCache(items, to);
        log(LogLevel::Info, "Game files: " + std::to_string(content));
    }

    // Material graphs' compiled shaders from Saved/Cache/Shaders (W4, docs/MaterialGraph.md):
    // a packaged game never compiles them. A release package ships the ones its cook names
    // (each graph requires its own, so a missing one has already stopped packaging above);
    // otherwise every one there.
    size_t gatherShaderCache(std::vector<CopyItem>& items, const fs::path& to) {
        const fs::path cache = m_project.statePath() / "Cache" / "Shaders";
        const std::string prefix = "Saved/Cache/Shaders/";
        size_t count = 0;
        std::error_code ec;
        if (m_options.release) {
            for (const CookAsset& asset : m_cook.assets) {
                if (asset.id.rfind(prefix, 0) != 0) continue;
                add(items, m_project.root / fs::path(std::u8string(asset.id.begin(), asset.id.end())),
                    to / fs::path(std::u8string(asset.id.begin(), asset.id.end())));
                ++count;
            }
            return count;
        }
        for (const auto& entry : fs::directory_iterator(cache, ec)) {
            if (entry.path().extension() != ".spv" || !entry.is_regular_file(ec)) continue;
            add(items, entry.path(), to / entry.path().lexically_relative(m_project.root));
            ++count;
        }
        return count;
    }

    // The compressed textures from Saved/Cache/Textures (compressTextures). Cache files are
    // named <asset>-<key>.ktx2; older keys of an asset are left behind, so only the newest
    // file of each asset ships.
    size_t gatherTextureCache(std::vector<CopyItem>& items, const fs::path& to) {
        if (m_project.textureCompression == "off") return 0;
        const fs::path cache = m_project.statePath() / "Cache" / "Textures";
        std::map<std::string, std::pair<fs::path, fs::file_time_type>> newest;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(cache, ec)) {
            const std::string name = entry.path().filename().string();
            const size_t dash = name.rfind('-');
            if (entry.path().extension() != ".ktx2" || dash == std::string::npos || !entry.is_regular_file(ec))
                continue;
            const auto written = entry.last_write_time(ec);
            auto& [file, time] = newest[name.substr(0, dash)];
            if (file.empty() || written > time) file = entry.path(), time = written;
        }
        for (const auto& [asset, file] : newest)
            add(items, file.first, to / file.first.lexically_relative(m_project.root));
        return newest.size();
    }

    // This machine's libstdc++ and libgcc, which the launcher uses only where the
    // system's own are too old for the game.
    void gatherCppRuntime(std::vector<CopyItem>& items, const fs::path& to) {
#if defined(__linux__)
        std::vector<fs::path> loaded;
        dl_iterate_phdr(
            [](dl_phdr_info* info, size_t, void* data) {
                if (info->dlpi_name && *info->dlpi_name)
                    static_cast<std::vector<fs::path>*>(data)->emplace_back(info->dlpi_name);
                return 0;
            },
            &loaded);
        for (const char* name : {"libstdc++.so.6", "libgcc_s.so.1"}) {
            for (const fs::path& path : loaded) {
                if (path.filename() != name) continue;
                std::error_code ec;
                const fs::path real = fs::canonical(path, ec);
                if (!ec) add(items, real, to / name);
                break;
            }
        }
#else
        (void)items, (void)to;
#endif
    }

    std::string quoted(const std::string& text) const {
        std::ostringstream out;
        out << std::quoted(text);
        return out.str();
    }

    void writeFile(const fs::path& path, const std::string& text) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!(out << text) || !out.flush()) fail("Can't write " + path.string());
    }

    // Binaries/shockwave-package.txt: tells the player which project to run, and tells
    // people and tools what this package is.
    void writeMarker() {
        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm utc{};
#if defined(_WIN32)
        gmtime_s(&utc, &now);
#else
        gmtime_r(&now, &utc);
#endif
        std::ostringstream text;
        text << "# Written by Shockwave's packager. The player in this folder runs this project.\n"
             << "shockwave_package_info 1\n"
             << "project " << quoted("../" + std::string(kLayout.game) + "/" + m_project.file.filename().string())
             << "\n"
             << "name " << quoted(m_settings.displayName(m_project)) << "\n"
             << "executable " << quoted(m_settings.executableName(m_project)) << "\n"
             << "version " << quoted(m_settings.version) << "\n"
             << "platform " << quoted(packagePlatform()) << "\n"
             << "engine " << quoted(SHOCKWAVE_VERSION) << "\n"
             << "build_type " << quoted(SHOCKWAVE_BUILD_CONFIG) << "\n"
             << "created " << quoted((std::ostringstream() << std::put_time(&utc, "%Y-%m-%dT%H:%M:%SZ")).str()) << "\n";
        // A release names its cook, so the folder and its archive say which content they hold.
        if (m_options.release)
            text << "release true\n"
                 << "content_id " << hex64(m_cook.contentId) << "\n"
                 << "build_id " << hex64(m_cook.buildId) << "\n";
        if (!m_result.minimumGlibc.empty()) text << "minimum_glibc " << quoted(m_result.minimumGlibc) << "\n";
        if (!m_result.minimumCppRuntime.empty())
            text << "minimum_cpp_runtime " << quoted("GLIBCXX_" + m_result.minimumCppRuntime) << "\n";
        text << "identifier " << quoted(m_settings.identifierName(m_project)) << "\n";
        if (m_icon.width) text << "icon " << quoted(kIconFile) << "\n";
        if (!m_app.empty()) text << "app " << quoted(m_app) << "\n";
        writeFile(m_root / kLayout.binaries / kMarker, text.str());
    }

    void writeLauncher() {
#if defined(_WIN32)
        // Players start Binaries/<game>.exe directly for now.
        m_result.launcher = m_final / kLayout.binaries / m_executable;
#else
        const fs::path path = m_staging / m_executable;
        std::ostringstream script;
        script << "#!/bin/sh\n"
               << "# Starts " << m_settings.displayName(m_project) << ". Options go to the game; try --help.\n"
#if defined(__APPLE__)
               << "# Double-click " << (m_app.empty() ? m_executable : m_app) << " instead to play from Finder.\n"
               << "here=$(cd \"$(dirname \"$0\")\" && pwd -P)\n"
               << "exec \"$here/" << contentPrefix() << kLayout.binaries << "/" << m_executable << "\" \"$@\"\n";
#else
               << "here=$(dirname \"$(readlink -f \"$0\")\")\n"
               << "bin=\"$here/" << kLayout.binaries << "\"\n"
               << "# The C++ runtime in " << kLayout.cppRuntime << " is used only when this system's own\n"
               << "# is too old for the game.\n"
               << "need=@CPP_RUNTIME@\n"
               << "if [ -n \"$need\" ] && [ -f \"$here/" << kLayout.cppRuntime << "/libstdc++.so.6\" ]; then\n"
               << "    system=$( (ldconfig -p || /sbin/ldconfig -p) 2>/dev/null | grep -m1 'libstdc++\\.so\\.6 .*"
#if defined(__aarch64__)
               << "AArch64"
#else
               << "x86-64"
#endif
               << "' | sed 's/.*=> //')\n"
               << "    if [ -z \"$system\" ] || ! grep -q \"$need\" \"$system\" 2>/dev/null; then\n"
               << "        export LD_LIBRARY_PATH=\"$here/" << kLayout.cppRuntime
               << "${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\"\n"
               << "    fi\n"
               << "fi\n"
               << menuEntryScript()
               << "exec \"$bin/" << m_executable << "\" \"$@\"\n";
#endif
        m_launcherText = script.str();
        writeFile(path, m_launcherText);
        std::error_code ec;
        fs::permissions(
            path, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
        m_result.launcher = m_final / m_executable;
#endif
    }

    // ---- Platform files -------------------------------------------------------------------
    // macOS: <name>.app holds everything (Contents/Resources has Binaries/, Game/ and Licenses/),
    // so players can drag it to Applications. Its name is what Finder shows.
    std::string appBundleName() const {
        std::string name;
        for (const char c : m_settings.displayName(m_project))
            if (c != '/' && c != ':' && c != '\\' && c != '$' && c != '`' && c != '\'') name += c;
        while (!name.empty() && (name.front() == '.' || name.front() == ' ')) name.erase(0, 1);
        return (name.empty() ? m_settings.executableName(m_project) : name) + ".app";
    }
    // Where Binaries/ is, seen from the top of the package: "" or "<name>.app/Contents/Resources/".
    std::string contentPrefix() const { return m_app.empty() ? std::string() : m_app + "/Contents/Resources/"; }

    void loadIcon() {
        const fs::path path = m_settings.iconPath(m_project);
        if (path.empty()) return;
        std::string error;
        if (!loadImage(path, m_icon, error)) fail("Can't read the icon " + path.string() + ": " + error);
    }

    // The window's icon (every platform), and Windows' icon inside the program itself.
    void writeIcons(const fs::path& binaries) {
        if (!m_icon.width) return;
        const Image window = packaging::resizeIcon(m_icon, std::min<uint32_t>(m_icon.width, 256));
        const std::vector<uint8_t> png = encodePngRgba8(window.width, window.height, window.rgba);
        writeFile(binaries / kIconFile, std::string(png.begin(), png.end()));
#if defined(_WIN32)
        std::string error;
        if (packaging::embedWindowsIcon(binaries / m_executable, m_icon, error))
            log(LogLevel::Info, "Icon: in " + m_executable);
        else
            log(LogLevel::Warning, "Couldn't put the icon in " + m_executable + ": " + error);
#endif
    }

    static std::string xml(const std::string& text) {
        std::string out;
        for (const char c : text) {
            if (c == '&') out += "&amp;";
            else if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else out += c;
        }
        return out;
    }

    void writeAppBundle() {
        if (m_app.empty()) return;
#if defined(__APPLE__)
        const fs::path contents = m_staging / m_app / "Contents";
        std::error_code ec;
        fs::create_directories(contents / "MacOS", ec);
        if (ec) fail("Can't create " + (contents / "MacOS").string() + ": " + ec.message());
        // The bundle's program starts the player in Resources/Binaries, where its libraries,
        // plugins and game are. (A link can't be a signed bundle's program, and the player
        // finds everything next to its real self.) exec keeps the process, so it stays the app.
        const fs::path program = contents / "MacOS" / m_executable;
        writeFile(
            program, "#!/bin/sh\nexec \"$(dirname \"$0\")/../Resources/" + std::string(kLayout.binaries) + "/" +
                         m_executable + "\" \"$@\"\n");
        fs::permissions(
            program, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add,
            ec);
        const std::string iconName = m_settings.executableName(m_project) + ".icns";
        if (m_icon.width) {
            std::ifstream in(m_settings.iconPath(m_project), std::ios::binary);
            const std::vector<uint8_t> source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            const std::vector<uint8_t> icns = packaging::makeIcns(m_icon, source);
            writeFile(contents / "Resources" / iconName, std::string(icns.begin(), icns.end()));
        }
        constexpr int macos = __MAC_OS_X_VERSION_MIN_REQUIRED;
        std::ostringstream plist;
        plist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
              << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
                 "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
              << "<plist version=\"1.0\">\n<dict>\n";
        auto entry = [&](const char* key, const std::string& value) {
            plist << "    <key>" << key << "</key>\n    <string>" << xml(value) << "</string>\n";
        };
        entry("CFBundleDevelopmentRegion", "en");
        entry("CFBundleDisplayName", m_settings.displayName(m_project));
        entry("CFBundleName", m_settings.displayName(m_project));
        entry("CFBundleExecutable", m_executable);
        entry("CFBundleIdentifier", m_settings.identifierName(m_project));
        entry("CFBundleInfoDictionaryVersion", "6.0");
        entry("CFBundlePackageType", "APPL");
        entry("CFBundleShortVersionString", m_settings.version);
        entry("CFBundleVersion", m_settings.version);
        if (m_icon.width) entry("CFBundleIconFile", iconName);
        entry("LSApplicationCategoryType", "public.app-category.games");
        entry(
            "LSMinimumSystemVersion",
            std::to_string(macos / 10000) + "." + std::to_string(macos / 100 % 100));
        plist << "    <key>NSHighResolutionCapable</key>\n    <true/>\n"
              << "    <key>NSSupportsAutomaticGraphicsSwitching</key>\n    <true/>\n"
              << "</dict>\n</plist>\n";
        writeFile(contents / "Info.plist", plist.str());
        writeFile(contents / "PkgInfo", "APPL????");
        log(LogLevel::Info, "App: " + m_app);
#endif
    }

    // An ad-hoc signature seals the bundle, so macOS on Apple silicon runs it once the player
    // confirms (an Apple developer ID, which this needs no account for, is the studio's own step).
    void signAppBundle() {
#if defined(__APPLE__)
        if (m_app.empty()) return;
        std::vector<std::string> lines;
        const auto collect = [&](std::string_view line) { lines.emplace_back(line); };
        const fs::path app = m_staging / m_app;
        int code = run("codesign", {"--force", "--sign", "-", "--timestamp=none", arg(app)}, collect, kToolTimeout);
        if (code == 0)
            code = run("codesign", {"--verify", "--strict", arg(app)}, collect, kToolTimeout);
        if (code != 0)
            log(LogLevel::Warning,
                "Couldn't sign " + m_app + " (is Xcode's command line tools installed?); macOS may say it's damaged" +
                    (lines.empty() ? std::string() : ": " + lines.back()));
#endif
    }

#if defined(__linux__)
    // The launcher's --install-menu-entry and --remove-menu-entry: a .desktop file and the icon
    // in the user's own folders (no root), pointing at wherever the game is now.
    std::string menuEntryScript() const {
        if (!m_settings.menuEntry) return {};
        const std::string id = m_settings.identifierName(m_project);
        std::string name;
        for (const char c : m_settings.displayName(m_project))
            if (c != '\n' && c != '\r') name += c;
        std::ostringstream s;
        s << "data=\"${XDG_DATA_HOME:-$HOME/.local/share}\"\n"
          << "entry=\"$data/applications/" << id << ".desktop\"\n"
          << "icon=\"$data/icons/hicolor/256x256/apps/" << id << ".png\"\n"
          << "case \"$1\" in\n"
          << "--install-menu-entry)\n"
          << "    mkdir -p \"$data/applications\" || exit 1\n";
        if (m_icon.width)
            s << "    mkdir -p \"$(dirname \"$icon\")\" && cp \"$bin/" << kIconFile << "\" \"$icon\" || exit 1\n";
        s << "    {\n"
          << "        echo '[Desktop Entry]'\n"
          << "        echo 'Type=Application'\n"
          << "        printf 'Name=%s\\n' '" << shellQuoteBody(name) << "'\n"
          << "        echo 'Categories=Game;'\n"
          << "        printf 'Exec=\"%s\"\\n' \"$here/" << m_executable << "\"\n"
          << "        printf 'Path=%s\\n' \"$here\"\n"
          << (m_icon.width ? "        echo 'Icon=" + id + "'\n" : std::string())
          << "        echo 'StartupWMClass=" << id << "'\n"
          << "        echo 'Terminal=false'\n"
          << "    } > \"$entry\" || exit 1\n"
          << "    command -v update-desktop-database > /dev/null && update-desktop-database \"$data/applications\" "
             "2> /dev/null\n"
          << "    echo \"Added to the application menu: $entry\"\n"
          << "    exit 0 ;;\n"
          << "--remove-menu-entry)\n"
          << "    rm -f \"$entry\" \"$icon\"\n"
          << "    echo \"Removed from the application menu\"\n"
          << "    exit 0 ;;\n"
          << "esac\n";
        return s.str();
    }
    // Text for inside '...' in a shell script.
    static std::string shellQuoteBody(const std::string& text) {
        std::string out;
        for (const char c : text) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return out;
    }
#endif

    std::string requirements() const {
        std::ostringstream text;
#if defined(__linux__)
        text << "- 64-bit Linux";
        if (!m_result.minimumGlibc.empty()) text << " with glibc " << m_result.minimumGlibc << " or newer";
        text << ". Any distribution works.\n";
#endif
#if defined(__APPLE__)
        // The macOS the build targets: the building Mac's own unless CMAKE_OSX_DEPLOYMENT_TARGET says older.
        constexpr int macos = __MAC_OS_X_VERSION_MIN_REQUIRED;
        text << "- macOS " << macos / 10000 << "." << macos / 100 % 100
             << " or newer. Graphics run on Metal through MoltenVK, which ships with the game.\n";
#else
        text << "- A graphics driver with Vulkan 1.3: Mesa 23 or newer for AMD and Intel, or NVIDIA's\n"
             << "  driver 525 or newer.\n";
#endif
        return text.str();
    }

    void writeReadme() {
        std::ostringstream text;
        text << m_settings.displayName(m_project) << " " << m_settings.version << "\n\n";
#if defined(_WIN32)
        text << "To play, double-click " << m_executable << " in the " << kLayout.binaries << " folder.\n\n";
#elif defined(__APPLE__)
        if (!m_app.empty())
            text << "To play, double-click " << m_app << ". Drag it to Applications to install it.\n"
                 << "The first time, macOS may ask you to confirm: Control-click it and choose Open.\n"
                 << "From a terminal: ./" << m_executable << " in this folder.\n\n";
        else
            text << "To play, run " << m_executable << " in this folder: double-click it, or type\n"
                 << "./" << m_executable << " in a terminal opened here.\n\n";
#else
        text << "To play, run " << m_executable << " in this folder: double-click it, or type\n"
             << "./" << m_executable << " in a terminal opened here.\n\n";
        if (m_settings.menuEntry)
            text << "To add it to your desktop's application menu, run ./" << m_executable
                 << " --install-menu-entry\n(and ./" << m_executable << " --remove-menu-entry to take it out).\n\n";
#endif
        text
             << "What it needs:\n"
             << "@REQUIREMENTS@\n"
             << "\n"
             << "Options go after the program name, like ./" << m_executable << " --fps 144:\n"
             << "  --fps N           cap the frame rate (0 for no cap)\n"
             << "  --vsync on|off    sync frames to the screen\n"
             << "  --size WxH        window size, like 1920x1080\n"
             << "  --help            every option\n\n"
             << steamReadme() << "Made with the Shockwave engine.\n";
        m_readmeText = text.str();
        writeFile(m_staging / "README.txt", m_readmeText);
    }

    std::string steamReadme() const {
        if (!m_options.steam.uses) return {};
        if (!m_steamEngine) return "This build plays offline only.\n\n";
        return std::string("Online play needs Steam running and signed in; without it the game plays offline.\n") +
               "The Steam runtime (" + steamRuntimeLibrary() +
               ") is Valve Corporation's, redistributed under the Steamworks SDK Access Agreement.\n\n";
    }

    // A library search path in this machine's engine build or source folder.
    bool insideBuild(const std::string& path) const {
        const fs::path candidate = fs::path(path).lexically_normal();
        auto under = [&](const fs::path& root) {
            if (root.empty()) return false;
            const fs::path normal = fs::path(root).lexically_normal();
            const auto rel = candidate.lexically_relative(normal);
            return !rel.empty() && *rel.begin() != "..";
        };
        return under(m_engine.parent_path()) || under(fs::path(SHOCKWAVE_BUILD_DIR));
    }

    // ---- Verify -------------------------------------------------------------------------
    // The package must stand on its own: every library it links against is inside it or
    // on every system, it never looks for them in this machine's build folder, and its
    // own player passes --check.
    void verify() {
        progress(PackageStep::Verify, 0.0f);
        const fs::path binaries = m_root / kLayout.binaries;
        std::set<std::string> shipped;
        std::vector<fs::path> files;
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(binaries, ec)) {
            if (entry.is_regular_file(ec) || entry.is_symlink(ec)) shipped.insert(entry.path().filename().string());
            if (entry.is_regular_file(ec) && !entry.is_symlink(ec)) files.push_back(entry.path());
        }
        const fs::path cppRuntime = m_root / kLayout.cppRuntime;
        std::set<std::string> missing;
        for (const fs::path& file : files) {
            const packaging::BinaryInfo info = packaging::readBinaryInfo(file);
            const std::string shown = file.lexically_relative(m_staging).generic_string();
            // A file built for another architecture would fail on players' machines, not here.
            if (info.elf && packaging::hostElfMachine() != 0 &&
                (info.elfClass != 2 || info.byteOrder != 1 || info.machine != packaging::hostElfMachine()))
                fail(
                    shown + " is built for " + (info.elfClass == 1 ? std::string("32-bit ") : std::string()) +
                    packaging::elfMachineName(info.machine) + ", not " +
                    packaging::elfMachineName(packaging::hostElfMachine()) + " like the rest of the package");
            if (!info.binary) continue;
            for (const std::string& path : info.searchPaths) {
                if (path.rfind("$ORIGIN", 0) == 0) continue;
                // This machine's build or source folder: the package would quietly load
                // libraries from here, and break everywhere else.
                if (insideBuild(path))
                    fail(
                        shown + " looks for libraries in " + path +
                        ", this machine's build folder; players won't have it. Build without that RUNPATH");
                log(LogLevel::Warning, shown + " also looks for libraries in " + path +
                                           ", which players won't have (harmless "
                                           "as long as everything it needs is in the package)");
            }
            for (const std::string& library : info.needed) {
                if (!shipped.count(library) && !systemLibrary(library) && missing.insert(library).second)
                    log(LogLevel::Warning,
                        shown + " needs " + library + ", which isn't in the package; players need it installed");
            }
            if (packaging::compareVersions(info.glibc, m_result.minimumGlibc) > 0) m_result.minimumGlibc = info.glibc;
            const bool runtimeItself = file.parent_path() == cppRuntime;
            if (!runtimeItself && packaging::compareVersions(info.glibcxx, m_result.minimumCppRuntime) > 0)
                m_result.minimumCppRuntime = info.glibcxx;
        }
        // Steam: the runtime the player links ships next to it; nothing that would make it a
        // development launch, or anyone's captured traffic, ships at all.
        if (m_steamEngine && !shipped.count(steamRuntimeLibrary()))
            fail(std::string("The package is missing the Steam runtime ") + steamRuntimeLibrary());
        for (const auto& entry : fs::recursive_directory_iterator(m_staging, ec)) {
            const std::string name = entry.path().filename().string();
            if (name == "steam_appid.txt" || entry.path().extension() == ".swnetcap")
                fail(
                    "The package would ship " + entry.path().lexically_relative(m_staging).generic_string() +
                    ", which never goes to players");
        }
        if (m_steamEngine) log(LogLevel::Info, std::string("Steam runtime: ") + steamRuntimeLibrary());
        if (m_options.release) verifyCook();
        progress(PackageStep::Verify, 0.3f);

        // What the oldest system it runs on needs, now that it's known.
        std::string requirementsText = requirements();
        if (!m_result.minimumCppRuntime.empty()) {
            const std::string gcc = packaging::gccForGlibcxx(m_result.minimumCppRuntime);
            const bool shipsRuntime = fs::exists(cppRuntime / "libstdc++.so.6", ec);
            log(LogLevel::Info, "Players need glibc " + m_result.minimumGlibc + " or newer" +
                                    (shipsRuntime ? std::string(" (the C++ runtime ships with the game)")
                                                  : ", and the C++ runtime from GCC " + (gcc.empty() ? "?" : gcc) +
                                                        " or newer (GLIBCXX_" + m_result.minimumCppRuntime + ")"));
            if (!shipsRuntime)
                requirementsText +=
                    "- The C++ runtime (libstdc++) from GCC " + (gcc.empty() ? "?" : gcc) + " or newer.\n";
        }
        replace(m_staging / "README.txt", m_readmeText, "@REQUIREMENTS@\n", requirementsText);
        if (!m_launcherText.empty())
            replace(
                m_staging / m_executable, m_launcherText, "@CPP_RUNTIME@",
                m_result.minimumCppRuntime.empty() ? std::string("\"\"") : "GLIBCXX_" + m_result.minimumCppRuntime);
        writeMarker();
        checkCancel();

        // Run it: the packaged player finds its project and code from inside the folder.
        log(LogLevel::Info, "Running the packaged game's own checks");
        std::vector<std::string> lines;
        const int code = run(
            binaries / m_executable, {"--check"}, [&](std::string_view line) { lines.emplace_back(line); },
            kToolTimeout, true);
        if (code != 0) {
            for (const std::string& line : lines) log(LogLevel::Error, line);
            fail("The packaged game didn't pass its own checks (exit code " + std::to_string(code) + ")");
        }
        checkCancel();
        signAppBundle();
        progress(PackageStep::Verify, 1.0f);
    }

    // A release ships what its cook lists, byte for byte, and nothing else from the project
    // (besides the cook itself and the compressed textures made from those files).
    void verifyCook() {
        const fs::path game = m_root / kLayout.game;
        const std::vector<std::string> problems = verifyCookedFiles(m_cook, game);
        for (const std::string& problem : problems) log(LogLevel::Error, problem);
        if (!problems.empty()) fail("The package doesn't match its cook (listed above)");
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(game, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const std::u8string rel = entry.path().lexically_relative(game).generic_u8string();
            const std::string id(rel.begin(), rel.end());
            if (id == kCookFile || id.rfind("Saved/Cache/Textures/", 0) == 0 || m_cook.asset(id)) continue;
            fail("The package would ship " + id + ", which isn't in its cook");
        }
        log(LogLevel::Info, "ok every game file matches the cook (content " + hex64(m_cook.contentId) + ")");
    }

    void replace(const fs::path& path, std::string& text, const std::string& from, const std::string& to) {
        const size_t at = text.find(from);
        if (at == std::string::npos) return;
        text.replace(at, from.size(), to);
        std::error_code ec;
        const auto perms = fs::status(path, ec).permissions();
        writeFile(path, text);
        fs::permissions(path, perms, ec);
    }

    // ---- Archive ------------------------------------------------------------------------
    void finish() {
        progress(PackageStep::Archive, 0.0f);
        std::error_code ec;
        // Only now does the new package replace the old one.
        retryWhileBusy([&](std::error_code& e) { fs::remove_all(m_final, e); }, ec);
        if (ec) fail("Can't remove the previous package " + m_final.string() + ": " + ec.message());
        fs::remove(m_staging / kStagingMarker, ec);
        retryWhileBusy([&](std::error_code& e) { fs::rename(m_staging, m_final, e); }, ec);
        if (ec) fail("Can't move the package into place: " + ec.message());
        m_staging.clear();
        m_result.folder = m_final;
        if (!m_app.empty()) m_result.app = m_final / m_app;
        finishSymbols();
        for (const auto& entry : fs::recursive_directory_iterator(m_final, ec))
            if (entry.is_regular_file(ec) && !entry.is_symlink(ec)) m_result.bytes += entry.file_size(ec);

        const bool zip = packageArchiveFormat(m_settings.archiveFormat) == PackageArchiveFormat::Zip;
        const fs::path archive = m_final.string() + (zip ? ".zip" : ".tar.gz");
        // Either kind left from an earlier build would be stale.
        for (const char* suffix : {".zip", ".tar.gz"})
            if (!m_settings.archive || fs::path(m_final.string() + suffix) != archive)
                fs::remove(m_final.string() + suffix, ec);
        if (m_settings.archive) {
            const fs::path partial = m_final.string() + ".partial" + (zip ? ".zip" : ".tar.gz");
            fs::remove(partial, ec);
            log(LogLevel::Info, "Archiving to " + archive.filename().string());
            const fs::path parent = m_final.parent_path();
            const std::string folder = arg(m_final.filename());
            int code = 0;
            std::string tool;
            if (!zip) {
                tool = "tar";
                code = run("tar", {"-czf", arg(partial), "-C", arg(parent), folder}, LogLevel::Warning, kToolTimeout);
            } else {
#if defined(_WIN32)
                // Windows' own tar (bsdtar, in System32 since Windows 10) writes zips: -a picks the
                // format from the name. Named in full: Git's GNU tar, often first on PATH, can't.
                tool = "tar";
                fs::path tar = "tar";
                if (const char* system = std::getenv("SystemRoot"); system && *system) {
                    std::error_code found;
                    if (fs::is_regular_file(fs::path(system) / "System32" / "tar.exe", found))
                        tar = fs::path(system) / "System32" / "tar.exe";
                }
                code = run(tar, {"-a", "-cf", arg(partial), "-C", arg(parent), folder}, LogLevel::Warning,
                           kToolTimeout);
#elif defined(__APPLE__)
                // ditto keeps the .app's link and signature, as Finder's Compress does.
                tool = "ditto";
                code = run("ditto", {"-c", "-k", "--sequesterRsrc", "--keepParent", arg(m_final), arg(partial)},
                           LogLevel::Warning, kToolTimeout);
#else
                tool = "zip";
                ProcessOptions zipOptions;
                zipOptions.executable = "zip";
                zipOptions.arguments = {"-r", "-y", "-q", arg(partial), folder};
                zipOptions.workingDirectory = parent;
                zipOptions.timeoutSeconds = kToolTimeout;
                zipOptions.cancel = m_options.cancel;
                zipOptions.onLine = [&](std::string_view line) { log(LogLevel::Warning, line); };
                const ProcessResult result = runProcess(zipOptions);
                if (!result.started)
                    fail("archive_format zip needs the zip program (install it, or use tar.gz); the folder is ready");
                code = result.exitCode;
#endif
            }
            if (code != 0) {
                fs::remove(partial, ec);
                fail("Making the archive failed (" + tool + " exit code " + std::to_string(code) +
                     "); the folder is ready");
            }
            fs::rename(partial, archive, ec);
            if (ec) fail("Can't move the archive into place: " + ec.message());
            m_result.archive = archive;
        }
        progress(PackageStep::Archive, 1.0f);
        std::ostringstream summary;
        summary << "Packaged " << m_final.string() << " (" << std::fixed << std::setprecision(1)
                << double(m_result.bytes) / (1024.0 * 1024.0) << " MB)";
        log(LogLevel::Info, summary.str());
        progress(PackageStep::Done, 1.0f);
    }

    const Project& m_project;
    const PackageSettings& m_settings;
    const PackageOptions& m_options;
    PackageResult m_result;
    fs::path m_engine, m_player, m_final, m_staging;
    fs::path m_root;   // where Binaries/ and Game/ go in m_staging (inside the .app on macOS)
    std::string m_app;   // macOS: "<name>.app", or "" for a plain folder
    Image m_icon;   // the settings' icon, or empty
    fs::path m_symbolsStaging;   // keepSymbols(), until finishSymbols()
    std::string m_executable, m_launcherText, m_readmeText;
    std::vector<std::pair<fs::path, std::string>> m_extraFiles;   // written with the copy
    bool m_steamEngine = false;   // the engine was built with Steamworks
    CookManifest m_cook;   // a release package's cook
};

}   // namespace

PackageResult packageProject(const Project& project, const PackageSettings& settings, const PackageOptions& options) {
    return Packager(project, settings, options).run();
}

const char* steamRuntimeLibrary() {
#if defined(_WIN32)
    return "steam_api64.dll";
#elif defined(__APPLE__)
    return "libsteam_api.dylib";
#else
    return "libsteam_api.so";
#endif
}

std::optional<fs::path> packagedProject() {
    static const std::optional<fs::path> found = []() -> std::optional<fs::path> {
        const fs::path marker = executableDir() / kMarker;
        std::ifstream in(marker);
        if (!in) return std::nullopt;
        for (std::string line; std::getline(in, line);) {
            std::istringstream row(line);
            std::string key, value;
            if (row >> key && key == "project" && row >> std::quoted(value) && !value.empty())
                return (executableDir() / value).lexically_normal();
        }
        return std::nullopt;
    }();
    return found;
}

fs::path packageContentFolder(const fs::path& package) {
    std::error_code ec;
    if (fs::is_regular_file(package / kLayout.binaries / kMarker, ec)) return package;
    for (const auto& entry : fs::directory_iterator(package, ec)) {
        if (entry.path().extension() != ".app") continue;
        const fs::path resources = entry.path() / "Contents" / "Resources";
        if (fs::is_regular_file(resources / kLayout.binaries / kMarker, ec)) return resources;
    }
    return {};
}

bool readPackageInfo(const fs::path& package, PackageInfo& out, std::string& error) {
    const fs::path content = packageContentFolder(package);
    const fs::path marker = (content.empty() ? package : content) / kLayout.binaries / kMarker;
    std::ifstream in(marker, std::ios::binary);
    if (!in) {
        error = "no " + std::string(kLayout.binaries) + "/" + kMarker + ": not a Shockwave package";
        return false;
    }
    PackageInfo info;
    bool header = false;
    int number = 0;
    for (std::string line; std::getline(in, line);) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line);
        std::string key;
        row >> key;
        if (!header) {
            std::string version;
            if (key != "shockwave_package_info" || !(row >> version) || version != "1") {
                error = std::string(kMarker) + ": expected shockwave_package_info 1 as the first line";
                return false;
            }
            header = true;
            continue;
        }
        std::string value;
        row >> std::ws;
        if (row.peek() == '"')
            row >> std::quoted(value);
        else
            row >> value;
        if (row.fail()) {
            error = std::string(kMarker) + ":" + std::to_string(number) + ": " + key + " has no value";
            return false;
        }
        if (key == "project")
            info.project = value;
        else if (key == "name")
            info.name = value;
        else if (key == "executable")
            info.executable = value;
        else if (key == "version")
            info.version = value;
        else if (key == "platform")
            info.platform = value;
        else if (key == "engine")
            info.engine = value;
        else if (key == "build_type")
            info.buildType = value;
        else if (key == "created")
            info.created = value;
        else if (key == "release")
            info.release = value == "true";
        else if (key == "content_id")
            info.contentId = value;
        else if (key == "build_id")
            info.buildId = value;
        else if (key == "minimum_glibc")
            info.minimumGlibc = value;
        else if (key == "minimum_cpp_runtime")
            info.minimumCppRuntime = value;
        else if (key == "identifier")
            info.identifier = value;
        else if (key == "icon")
            info.icon = value;
        else if (key == "app")
            info.app = value;
    }
    if (!header || info.project.empty() || info.platform.empty()) {
        error = std::string(kMarker) + " doesn't name the package's project and platform";
        return false;
    }
    out = std::move(info);
    error.clear();
    return true;
}

fs::path packageEntryPoint(const fs::path& package, const PackageInfo& info) {
    // Only a plain file name: a marker can't point the verifier at anything else.
    if (info.executable.empty() || info.executable.find_first_of("/\\:") != std::string::npos ||
        info.executable == "." || info.executable == "..")
        return {};
    if (info.platform.rfind("windows-", 0) == 0) return package / kLayout.binaries / (info.executable + ".exe");
    return package / info.executable;
}

}   // namespace shockwave
