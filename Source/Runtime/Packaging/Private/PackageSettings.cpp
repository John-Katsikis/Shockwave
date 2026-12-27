// Config/Package.swpackage: reading, writing and validating package settings.
#include <Packaging/Package.h>

#include <Core/Diagnostics.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <system_error>

namespace shockwave {

namespace fs = std::filesystem;

namespace {

// Letters, digits, '_', '-' and '.', not starting with '.' or '-': safe as a file name on
// every platform and in a shell.
bool safeFileName(const std::string& name) {
    if (name.empty() || name.size() > 64 || name[0] == '.' || name[0] == '-') return false;
    for (const char c : name)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-' && c != '.') return false;
    return true;
}

// A PNG's size from its header, without decoding it (the editor checks settings every frame).
bool pngSize(const fs::path& path, uint32_t& width, uint32_t& height) {
    std::ifstream in(path, std::ios::binary);
    unsigned char head[24] = {};
    if (!in.read(reinterpret_cast<char*>(head), sizeof(head))) return false;
    static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (!std::equal(signature, signature + 8, head) || std::string(reinterpret_cast<char*>(head + 12), 4) != "IHDR")
        return false;
    auto big = [&](int at) {
        return uint32_t(head[at]) << 24 | uint32_t(head[at + 1]) << 16 | uint32_t(head[at + 2]) << 8 | head[at + 3];
    };
    width = big(16);
    height = big(20);
    return true;
}

bool inside(const fs::path& path, const fs::path& folder) {
    const fs::path rel = path.lexically_normal().lexically_relative(folder.lexically_normal());
    return !rel.empty() && *rel.begin() != "..";
}

}   // namespace

std::string PackageSettings::displayName(const Project& project) const { return name.empty() ? project.name : name; }

std::string PackageSettings::executableName(const Project& project) const {
    if (!executable.empty()) return executable;
    std::string result;
    for (const char c : displayName(project))
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') result += c;
    while (!result.empty() && result[0] == '-') result.erase(0, 1);
    return result.empty() ? std::string("Game") : result;
}

fs::path PackageSettings::outputFolder(const Project& project) const {
    if (output.empty()) return project.statePath() / "Packages";
    return output.is_absolute() ? output.lexically_normal() : (project.root / output).lexically_normal();
}

std::string PackageSettings::identifierName(const Project& project) const {
    if (!identifier.empty()) return identifier;
    std::string id = "shockwave.";
    for (const char c : executableName(project))
        id += std::isalnum(static_cast<unsigned char>(c)) ? char(std::tolower(static_cast<unsigned char>(c))) : '-';
    return id;
}

fs::path PackageSettings::iconPath(const Project& project) const {
    if (icon.empty()) return {};
    return icon.is_absolute() ? icon.lexically_normal() : (project.root / icon).lexically_normal();
}

const char* packageArchiveFormatName(PackageArchiveFormat format) {
    return format == PackageArchiveFormat::TarGz ? "tar.gz" : format == PackageArchiveFormat::Zip ? "zip" : "auto";
}

bool parsePackageArchiveFormat(std::string_view name, PackageArchiveFormat& format) {
    for (auto candidate : {PackageArchiveFormat::Auto, PackageArchiveFormat::TarGz, PackageArchiveFormat::Zip})
        if (name == packageArchiveFormatName(candidate)) {
            format = candidate;
            return true;
        }
    return false;
}

PackageArchiveFormat packageArchiveFormat(PackageArchiveFormat format) {
    if (format != PackageArchiveFormat::Auto) return format;
#if defined(_WIN32) || defined(__APPLE__)
    return PackageArchiveFormat::Zip;
#else
    return PackageArchiveFormat::TarGz;
#endif
}

fs::path packageSettingsPath(const Project& project) { return project.root / "Config" / "Package.swpackage"; }

bool loadPackageSettings(const Project& project, PackageSettings& settings, std::string& error) {
    error.clear();
    const fs::path path = packageSettingsPath(project);
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        settings = PackageSettings{};
        return true;
    }
    std::ifstream in(path);
    if (!in) {
        error = "can't open " + path.string();
        return false;
    }
    PackageSettings result;
    std::set<std::string> seen;
    bool versionSeen = false;
    std::string line;
    int number = 0;
    auto fail = [&](const std::string& message) {
        error = project.relative(path) + ":" + std::to_string(number) + ": " + message;
        return false;
    };
    while (std::getline(in, line)) {
        ++number;
        std::istringstream row(line);
        std::string key;
        if (!(row >> key) || key[0] == '#') continue;
        // exclude may repeat; every other key appears once.
        if (key != "exclude" && key != "include" && !seen.insert(key).second)
            return fail("duplicate key '" + key + "'");
        if (key == "shockwave_package") {
            int version = 0;
            if (!(row >> version) || version != 1) return fail("unsupported package settings version");
            versionSeen = true;
            continue;
        }
        if (!versionSeen) return fail("expected shockwave_package 1 first");
        if (key == "name" || key == "executable" || key == "version" || key == "output" || key == "icon" ||
            key == "identifier") {
            std::string value;
            if (!(row >> std::quoted(value)) || value.empty()) return fail("empty or invalid " + key);
            if (key == "name")
                result.name = value;
            else if (key == "executable")
                result.executable = value;
            else if (key == "version")
                result.version = value;
            else if (key == "icon")
                result.icon = value;
            else if (key == "identifier")
                result.identifier = value;
            else
                result.output = value;
        } else if (key == "archive_format") {
            std::string value;
            row >> value;
            if (!parsePackageArchiveFormat(value, result.archiveFormat))
                return fail("archive_format must be auto, tar.gz or zip");
        } else if (key == "exclude" || key == "include") {
            row >> std::ws;
            while (row.peek() != EOF && row.peek() != '#') {
                std::string pattern;
                if (!(row >> std::quoted(pattern)) || pattern.empty()) return fail(key + " takes file patterns");
                (key == "exclude" ? result.exclude : result.include).push_back(pattern);
                row >> std::ws;
            }
        } else if (
            key == "build" || key == "archive" || key == "strip" || key == "cpp_runtime" || key == "keep_symbols" ||
            key == "mac_app" || key == "menu_entry") {
            std::string value;
            row >> value;
            if (value != "true" && value != "false") return fail(key + " must be true or false");
            (key == "build"          ? result.build
             : key == "archive"      ? result.archive
             : key == "strip"        ? result.strip
             : key == "keep_symbols" ? result.keepSymbols
             : key == "mac_app"      ? result.macApp
             : key == "menu_entry"   ? result.menuEntry
                                     : result.cppRuntime) = value == "true";
        } else
            return fail("unknown key '" + key + "'");
        row >> std::ws;
        if (row.peek() != EOF && row.peek() != '#') return fail("unexpected trailing value");
    }
    if (in.bad()) return fail("error reading the file");
    if (!versionSeen) return fail("expected shockwave_package 1 first");
    settings = std::move(result);
    return true;
}

bool savePackageSettings(const Project& project, const PackageSettings& settings, std::string& error) {
    const fs::path path = packageSettingsPath(project);
    std::ostringstream out;
    out << "# How this project becomes a game folder for players: `player --package`, or Build >\n"
        << "# Package game in the editor. See docs/Packaging.md.\n"
        << "shockwave_package 1\n";
    if (!settings.name.empty()) out << "name " << std::quoted(settings.name) << "\n";
    if (!settings.executable.empty()) out << "executable " << std::quoted(settings.executable) << "\n";
    out << "version " << std::quoted(settings.version) << "\n";
    if (!settings.output.empty()) out << "output " << std::quoted(settings.output.generic_string()) << "\n";
    if (!settings.icon.empty()) out << "icon " << std::quoted(settings.icon.generic_string()) << "\n";
    if (!settings.identifier.empty()) out << "identifier " << std::quoted(settings.identifier) << "\n";
    if (!settings.exclude.empty()) {
        out << "exclude";
        for (const std::string& pattern : settings.exclude) out << " " << std::quoted(pattern);
        out << "\n";
    }
    if (!settings.include.empty()) {
        out << "include";
        for (const std::string& pattern : settings.include) out << " " << std::quoted(pattern);
        out << "\n";
    }
    out << "build " << (settings.build ? "true" : "false") << "\n"
        << "archive " << (settings.archive ? "true" : "false") << "\n"
        << "strip " << (settings.strip ? "true" : "false") << "\n"
        << "keep_symbols " << (settings.keepSymbols ? "true" : "false") << "\n"
        << "cpp_runtime " << (settings.cppRuntime ? "true" : "false") << "\n";
    if (settings.archiveFormat != PackageArchiveFormat::Auto)
        out << "archive_format " << packageArchiveFormatName(settings.archiveFormat) << "\n";
    if (!settings.macApp) out << "mac_app false\n";
    if (!settings.menuEntry) out << "menu_entry false\n";
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    const fs::path temp = path.string() + ".tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!(file << out.str()) || !file.flush()) {
            error = "can't write " + temp.string();
            return false;
        }
    }
    fs::rename(temp, path, ec);
    if (ec) {
        error = "can't replace " + path.string() + ": " + ec.message();
        fs::remove(temp, ec);
        return false;
    }
    return true;
}

std::vector<std::string> validatePackageSettings(const Project& project, const PackageSettings& settings) {
    std::vector<std::string> problems;
    const std::string file = project.relative(packageSettingsPath(project));
    for (const char c : settings.displayName(project)) {
        if (static_cast<unsigned char>(c) < 32 || c == '"') {
            problems.push_back(file + ": name can't hold quotes or control characters");
            break;
        }
    }
    if (!safeFileName(settings.executableName(project)))
        problems.push_back(
            file + ": executable \"" + settings.executableName(project) +
            "\" must be letters, digits, '_', '-' or '.', and not start with '.' or '-'");
    if (!safeFileName(settings.version))
        problems.push_back(
            file + ": version \"" + settings.version + "\" must be letters, digits, '_', '-' or '.', like 1.0.0");
    // A package inside the project would be copied into the next package.
    const fs::path output = settings.outputFolder(project);
    if (inside(output, project.root) && !inside(output, project.statePath()))
        problems.push_back(
            file + ": output " + project.relative(output) +
            " is inside the project; use a folder in Saved/ or outside the project");
    // The icon: a square PNG big enough for a desktop, inside the project.
    if (!settings.icon.empty()) {
        const fs::path icon = settings.iconPath(project);
        uint32_t width = 0, height = 0;
        std::error_code ec;
        if (!inside(icon, project.root))
            problems.push_back(file + ": icon " + settings.icon.generic_string() + " is outside the project");
        else if (!fs::is_regular_file(icon, ec))
            problems.push_back(file + ": icon " + settings.icon.generic_string() + " doesn't exist");
        else if (icon.extension() != ".png" && icon.extension() != ".PNG")
            problems.push_back(file + ": icon " + settings.icon.generic_string() + " must be a .png");
        else if (!pngSize(icon, width, height))
            problems.push_back(file + ": icon " + settings.icon.generic_string() + " isn't a PNG file");
        else if (width != height)
            problems.push_back(
                file + ": icon " + settings.icon.generic_string() + " is " + std::to_string(width) + "x" +
                std::to_string(height) + "; it must be square");
        else if (width < 256 || width > 4096)
            problems.push_back(
                file + ": icon " + settings.icon.generic_string() + " is " + std::to_string(width) +
                " pixels; use 256 to 4096 (1024 is sharpest everywhere)");
    }
    // Reverse-DNS: two or more parts of letters, digits and '-', joined by dots.
    if (!settings.identifier.empty()) {
        const std::string& id = settings.identifier;
        bool ok = id.size() <= 128 && id.find('.') != std::string::npos && id.front() != '.' && id.back() != '.' &&
                  id.find("..") == std::string::npos;
        for (const char c : id)
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') ok = false;
        if (!ok)
            problems.push_back(
                file + ": identifier \"" + id +
                "\" must be reverse-DNS: letters, digits and '-' in parts joined by dots, like com.studio.game");
    }
    for (const fs::path& folder : {project.assetFolder, project.sceneFolder}) {
        if (!inside(folder, project.root))
            problems.push_back(
                project.relative(project.file) + ": " + folder.string() +
                " is outside the project folder, so it can't be packaged with it");
    }
    return problems;
}

const char* packagePlatform() {
#if defined(_WIN32)
    return "windows-x86_64";
#elif defined(__APPLE__)
#if defined(__aarch64__)
    return "macos-arm64";
#else
    return "macos-x86_64";
#endif
#elif defined(__aarch64__)
    return "linux-arm64";
#else
    return "linux-x86_64";
#endif
}

const char* engineBuildConfig() { return SHOCKWAVE_BUILD_CONFIG; }
const char* engineVersion() { return SHOCKWAVE_VERSION; }

bool engineBuildOptimised() {
    const std::string config = SHOCKWAVE_BUILD_CONFIG;
    return config == "Release" || config == "RelWithDebInfo" || config == "MinSizeRel";
}

std::string packageFolderName(const Project& project, const PackageSettings& settings) {
    return settings.executableName(project) + "-" + settings.version + "-" + packagePlatform();
}

const char* packageStepName(PackageStep step) {
    switch (step) {
    case PackageStep::Build: return "Build";
    case PackageStep::Check: return "Check";
    case PackageStep::Copy: return "Copy";
    case PackageStep::Verify: return "Verify";
    case PackageStep::Archive: return "Archive";
    case PackageStep::Done: return "Done";
    }
    return "?";
}

void crashReleaseInputs(const Project& project, ReleaseInputs& inputs) {
    inputs.crashChecked = true;
    inputs.crashCaptureSupported = diagnostics::crashCaptureSupported();
    PackageSettings settings;
    std::string error;
    if (loadPackageSettings(project, settings, error))
        inputs.crashSymbolsKept = settings.keepSymbols || !settings.strip;
    inputs.unresolvedCrashes.clear();
    inputs.uncleanSession.clear();
    std::vector<fs::path> roots = {project.statePath()};
    if (!inputs.userPathsRoot.empty()) roots.emplace_back(inputs.userPathsRoot);
    std::error_code ec;
    for (size_t r = 0; r < roots.size(); ++r) {
        if (r > 0 && fs::equivalent(roots[r], roots[0], ec)) continue;
        for (const fs::path& report : diagnostics::crashReports(roots[r] / "Crashes")) {
            // Only the game's own: the editor keeps its reports beside its preferences.
            const std::string name = report.filename().string();
            if (name.rfind("player-", 0) != 0) continue;
            std::string signal;
            std::ifstream in(report, std::ios::binary);
            for (std::string line; std::getline(in, line) && signal.empty();)
                if (line.rfind("signal ", 0) == 0) signal = line.substr(7);
            inputs.unresolvedCrashes.push_back(name + (signal.empty() ? "" : " " + signal));
        }
        const diagnostics::PreviousSession session =
            diagnostics::inspectSession(roots[r] / "Logs", roots[r] / "Crashes", "player");
        if (session.found && !session.stillRunning && session.crashReport.empty() && inputs.uncleanSession.empty()) {
            std::string why;
            for (const auto& [key, value] : session.context)
                if (key == "renderer_state" && value == "device lost") why = ": its GPU device was lost";
            inputs.uncleanSession = "the last player run (started " + session.startedAt + ") didn't end cleanly" + why;
        }
    }
}

bool resolveCrashReport(const fs::path& report, std::string& error) {
    std::error_code ec;
    if (!fs::is_regular_file(report, ec)) {
        error = report.string() + " isn't a crash report here";
        return false;
    }
    const fs::path folder = report.parent_path() / "Resolved";
    fs::create_directories(folder, ec);
    // A Windows report has its minidump beside it, with the same name.
    fs::path dump = report;
    dump.replace_extension();   // .crash
    dump.replace_extension(".dmp");
    if (fs::is_regular_file(dump, ec)) fs::rename(dump, folder / dump.filename(), ec);
    fs::rename(report, folder / report.filename(), ec);
    if (ec) {
        error = "Can't move " + report.filename().string() + " into Resolved: " + ec.message();
        return false;
    }
    return true;
}

}   // namespace shockwave
