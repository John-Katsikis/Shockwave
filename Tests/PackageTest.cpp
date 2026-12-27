// Package settings (Config/Package.swpackage): defaults, round trip, errors, validation.
// A cancelled package and one with no engine to ship; the cook report the editor shows.
// The whole packaging run is checked through the real CLI in PackageCheck.cmake and
// PackageReleaseCheck.cmake.
#include <Core/SafePath.h>
#include <Packaging/Cook.h>
#include <Packaging/Package.h>
#include <Projects/Project.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace shockwave;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}
void write(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path) << text;
}
bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
}   // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "shockwave_package_test";
    fs::remove_all(root);
    write(root / "Scenes" / "main.swscene", "shockwave_scene 2\n");
    write(
        root / "Game.swproject",
        "shockwave_project 1\nname \"My Game!\"\ngame_module \"sample\"\nstartup_scene \"Scenes/main.swscene\"\n");
    Project project;
    std::string error;
    check(loadProject(root / "Game.swproject", project, error), "test project loads");

    // No file: defaults, named after the project.
    PackageSettings settings;
    settings.version = "changed";
    check(loadPackageSettings(project, settings, error) && error.empty(), "a missing file is fine");
    check(settings == PackageSettings{}, "a missing file gives the defaults");
    check(settings.displayName(project) == "My Game!", "name defaults to the project's");
    check(settings.executableName(project) == "MyGame", "executable drops spaces and punctuation");
    check(settings.outputFolder(project) == project.root / "Saved" / "Packages", "output defaults to Saved/Packages");
    check(validatePackageSettings(project, settings).empty(), "defaults are valid");
    check(packageFolderName(project, settings) == std::string("MyGame-1.0.0-") + packagePlatform(), "folder name");

    // Round trip through the file.
    settings.name = "Space Ace";
    settings.executable = "space-ace";
    settings.version = "2.1.0-beta";
    settings.output = "../Builds";
    settings.exclude = {"*.blend", "Content/Raw"};
    settings.build = false;
    settings.archive = false;
    settings.strip = false;
    settings.keepSymbols = false;
    settings.cppRuntime = false;
    settings.icon = "Config/icon.png";
    settings.identifier = "com.studio.space-ace";
    settings.archiveFormat = PackageArchiveFormat::TarGz;
    settings.macApp = false;
    settings.menuEntry = false;
    check(savePackageSettings(project, settings, error), "settings save");
    PackageSettings loaded;
    check(loadPackageSettings(project, loaded, error), "settings load back");
    check(loaded == settings, "every setting survives a round trip");
    check(loaded.outputFolder(project) == (root / ".." / "Builds").lexically_normal(), "output is project relative");
    check(loaded.identifierName(project) == "com.studio.space-ace", "the identifier is kept");
    check(loaded.iconPath(project) == root / "Config" / "icon.png", "the icon is project relative");
    loaded.icon.clear();
    check(validatePackageSettings(project, loaded).empty(), "an output folder outside the project is fine");
    check(PackageSettings{}.identifierName(project) == "shockwave.mygame", "the identifier defaults from the program");
    {
        PackageArchiveFormat format = PackageArchiveFormat::Auto;
        check(parsePackageArchiveFormat("zip", format) && format == PackageArchiveFormat::Zip, "zip parses");
        check(!parsePackageArchiveFormat("rar", format), "unknown archive formats don't");
#if defined(__linux__)
        check(packageArchiveFormat(PackageArchiveFormat::Auto) == PackageArchiveFormat::TarGz, "auto is tar.gz here");
#else
        check(packageArchiveFormat(PackageArchiveFormat::Auto) == PackageArchiveFormat::Zip, "auto is zip here");
#endif
    }

    // The icon: a square PNG, big enough, in the project.
    {
        auto png = [](uint32_t w, uint32_t h) {
            std::string bytes = "\x89PNG\r\n\x1a\n";
            bytes += std::string("\0\0\0\x0dIHDR", 8);
            for (const uint32_t v : {w, h})
                for (int shift = 24; shift >= 0; shift -= 8) bytes += char(uint8_t(v >> shift));
            return bytes + std::string(5, '\0');
        };
        PackageSettings iconic;
        auto problem = [&](const char* expected, const char* message) {
            const auto found = validatePackageSettings(project, iconic);
            check(found.size() == 1 && contains(found.front(), expected), message);
            if (found.size() != 1 || !contains(found.front(), expected))
                for (const auto& line : found) std::fprintf(stderr, "  got: %s\n", line.c_str());
        };
        iconic.icon = "Config/none.png";
        problem("doesn't exist", "a missing icon is reported");
        write(root / "Config" / "wide.png", png(512, 256));
        iconic.icon = "Config/wide.png";
        problem("must be square", "a wide icon is reported");
        write(root / "Config" / "tiny.png", png(64, 64));
        iconic.icon = "Config/tiny.png";
        problem("use 256 to 4096", "a small icon is reported");
        write(root / "Config" / "icon.jpg", png(512, 512));
        iconic.icon = "Config/icon.jpg";
        problem("must be a .png", "a JPEG name is reported");
        write(root / "Config" / "fake.png", "not a picture");
        iconic.icon = "Config/fake.png";
        problem("isn't a PNG", "a file that isn't a PNG is reported");
        iconic.icon = "../outside.png";
        problem("outside the project", "an icon outside the project is reported");
        write(root / "Config" / "good.png", png(1024, 1024));
        iconic.icon = "Config/good.png";
        check(validatePackageSettings(project, iconic).empty(), "a 1024 pixel square PNG is fine");
        iconic.icon.clear();
        iconic.identifier = "space ace";
        problem("must be reverse-DNS", "an identifier with a space is reported");
        iconic.identifier = "noDots";
        problem("must be reverse-DNS", "an identifier without dots is reported");
    }

    // Broken files say where, and leave the settings alone.
    const fs::path file = packageSettingsPath(project);
    auto fails = [&](const std::string& text, const char* expected, const char* message) {
        write(file, text);
        PackageSettings kept = loaded;
        const bool ok = loadPackageSettings(project, kept, error);
        check(!ok && contains(error, expected) && kept == loaded, message);
        if (ok || !contains(error, expected)) std::fprintf(stderr, "  got: %s\n", error.c_str());
    };
    fails("version \"1\"\n", "expected shockwave_package 1 first", "the header comes first");
    fails("shockwave_package 2\n", "unsupported", "unknown versions are refused");
    fails("shockwave_package 1\nicno \"a.png\"\n", ":2: unknown key 'icno'", "unknown keys are errors");
    fails("shockwave_package 1\narchive_format rar\n", "archive_format must be auto, tar.gz or zip", "archive formats");
    fails("shockwave_package 1\nmac_app maybe\n", "mac_app must be true or false", "mac_app is a boolean");
    fails("shockwave_package 1\nversion \"1\"\nversion \"2\"\n", ":3: duplicate key", "duplicate keys are errors");
    fails("shockwave_package 1\nbuild yes\n", "build must be true or false", "booleans are true or false");
    write(file, "shockwave_package 1\nexclude \"*.psd\"\nexclude *.blend \"Raw Files\"  # comment\n");
    check(loadPackageSettings(project, loaded, error) && loaded.exclude.size() == 3, "exclude can repeat");

    // Validation catches what would make a broken package.
    PackageSettings bad;
    bad.executable = "../game";
    bad.version = "1 0";
    bad.output = "Content/Builds";
    const auto problems = validatePackageSettings(project, bad);
    check(problems.size() == 3, "bad executable, version and output are reported");
    bad = {};
    bad.output = "Saved/Elsewhere";
    check(validatePackageSettings(project, bad).empty(), "any folder in Saved/ is fine");

    // Not a packaged game: nothing marks this test's folder as one.
    check(!packagedProject(), "a normal build has no packaged project");

    // Cancelled (from the editor's Cancel): it stops, and the last package stays as it was.
    {
        PackageSettings settings;
        settings.output = root / "Saved" / "Out";
        settings.build = false;
        const fs::path previous = settings.output / packageFolderName(project, settings);
        write(previous / "Binaries" / "shockwave-package.txt", "shockwave_package_info 1\n");
        write(previous / "Game" / "kept.txt", "the last good package\n");
        std::atomic<bool> cancel{true};
        PackageOptions options;
        options.engineFolder = root / "Engine";
        options.buildFolder = fs::path();
        options.cancel = &cancel;
        const PackageResult result = packageProject(project, settings, options);
        if (!contains(result.error, "cancelled")) std::fprintf(stderr, "  got: %s\n", result.error.c_str());
        check(!result.ok && contains(result.error, "cancelled"), "a cancelled package says so");
        check(fs::exists(previous / "Game" / "kept.txt"), "a cancelled package keeps the last one");
        check(!fs::exists(previous.string() + ".partial"), "a cancelled package leaves nothing half made");

        // No engine build to ship: it says where it looked, and what to do.
        fs::create_directories(root / "Engine");
        PackageOptions none;
        none.engineFolder = root / "Engine";
        none.buildFolder = fs::path();
        const PackageResult missing = packageProject(project, settings, none);
        check(
            !missing.ok && contains(missing.error, "There's no player at") && contains(missing.error, "Build it first"),
            "no engine build: the package says so");
        check(fs::exists(previous / "Game" / "kept.txt"), "a failed package keeps the last one");
    }

    // The cook report (the editor's Package window): nothing cooked, then two levels.
    {
        CookReport report = cookReport(root, packagePlatform(), true);
        check(!report.cooked && report.error.empty(), "no cook yet is not an error");
        write(root / "Content" / "a.png", "aaaa");
        write(root / "Content" / "b.png", "bb");
        CookManifest m;
        m.application = "My Game!";
        m.target = packagePlatform();
        m.entryLevel = "one";
        m.levels = {{"one", "Scenes/one.swscene", 1}, {"two", "Scenes/two.swscene", 2}};
        m.assets = {
            {"Content/a.png", "texture", 4, 0, 0, {"one", "two"}},
            {"Content/b.png", "texture", 2, 0, 0, {"two"}},
            {"builtin:cube", "builtin", 0, 0, 0, {"one"}}};
        m.computeIds();
        check(saveCookManifest(cookManifestPath(root, packagePlatform()), m, error), "a cook saves");
        report = cookReport(root, packagePlatform(), false);
        check(
            report.cooked && report.levels.size() == 2 && report.files == 2 && report.bytes == 6,
            "the report counts the cook's files and bytes");
        check(
            report.levels[0].assets == 2 && report.levels[0].shared == 1 && report.levels[0].bytes == 4,
            "level one: a.png (shared) and the built-in cube");
        check(
            report.levels[1].assets == 2 && report.levels[1].shared == 1 && report.levels[1].bytes == 6,
            "level two: a.png (shared) and b.png");
        check(!report.verified, "verify only when asked");
        // Hashes of 0 never match real bytes: verify lists both files as changed.
        report = cookReport(root, packagePlatform(), true);
        check(report.verified && report.changed.size() == 2, "verify names files changed since the cook");
        write(cookManifestPath(root, packagePlatform()), "swcook 1\nnot a manifest\n");
        report = cookReport(root, packagePlatform(), false);
        check(!report.cooked && !report.error.empty(), "a damaged cook is reported, not trusted");
    }

    // Paths from a cook (S12): each asset ID stays inside the game folder on every platform,
    // and none differs from another only by case.
    {
        std::string why;
        for (const char* good : {"Content/a.png", "Config/Input.swinput", "Content/Ünï code/x y.png", "a"})
            check(checkRelativePath(good, why), "a plain relative path is fine");
        for (const char* bad :
             {"", "/etc/passwd", "../outside.png", "Content/../../x", "Content/./a", "a//b", "a/", "C:/Windows/x",
              "Content\\a.png", "Content/con.txt", "Content/LPT1", "Content/a.", "Content/a ", "Content/new\nline"})
            check(!checkRelativePath(bad, why) && !why.empty(), "an escaping or unportable path is refused");
        check(pathCaseKey("Content/A.PNG") == pathCaseKey("content/a.png"), "case keys ignore ASCII case");

        auto parses = [&](const std::vector<std::string>& ids, std::string& message) {
            CookManifest m;
            m.target = packagePlatform();
            m.levels = {{"one", "Scenes/one.swscene", 1}};
            for (const std::string& id : ids) m.assets.push_back({id, "texture", 1, 0, 0, {"one"}});
            m.computeIds();
            CookManifest out;
            return parseCookManifest(cookManifestText(m), out, message);
        };
        std::string message;
        check(parses({"Content/a.png", "Content/b.png"}, message), "a plain cook parses");
        check(
            !parses({"Content/../../secret.txt"}, message) && contains(message, "leaves its folder"),
            "a cook can't name a file outside the game");
        check(
            !parses({"/home/someone/.ssh/id_rsa"}, message) && contains(message, "absolute"),
            "a cook can't name an absolute path");
        check(
            !parses({"Content/Rock.png", "Content/rock.png"}, message) && contains(message, "only by case"),
            "a cook can't hold two files that collide where case is ignored");
    }

    // A staging folder the packager didn't make is never deleted.
    {
        PackageSettings settings;
        settings.output = root / "Saved" / "Out";
        settings.build = false;
        const fs::path partial = settings.output / (packageFolderName(project, settings) + ".partial");
        write(partial / "someone's notes.txt", "not the packager's\n");
        PackageOptions options;
        options.engineFolder = root / "Engine";
        options.buildFolder = fs::path();
        const PackageResult result = packageProject(project, settings, options);
        if (!contains(result.error, "wasn't made by the packager"))
            std::fprintf(stderr, "  got: %s\n", result.error.c_str());
        check(
            !result.ok && contains(result.error, "wasn't made by the packager"), "an unmarked staging folder stops it");
        check(fs::exists(partial / "someone's notes.txt"), "an unmarked staging folder is left alone");
        // One the packager made (an interrupted run's) is replaced.
        fs::remove_all(partial);
        write(partial / "shockwave-staging.txt", "Being written by Shockwave's packager; safe to delete.\n");
        write(partial / "half.txt", "from an interrupted run\n");
        const PackageResult again = packageProject(project, settings, options);
        check(!again.ok && contains(again.error, "There's no player at"), "a marked staging folder is taken over");
        check(!fs::exists(partial), "and cleaned up when packaging fails");
    }

    fs::remove_all(root);
    if (failures == 0) std::puts("package tests passed");
    return failures == 0 ? 0 : 1;
}
