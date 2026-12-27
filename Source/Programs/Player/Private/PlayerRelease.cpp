// The release contract (docs/Release.md): --release-info, --release-schema and the
// contract's part of --check. None of them needs the game module, a window or a GPU.
#include "Player.h"

#include <Engine/GraphicsSettings.h>
#include <Engine/ReleaseTier.h>
#include <Multiplayer/NetworkSettings.h>
#include <Network/Sha256.h>
#include <Packaging/Cook.h>
#include <Packaging/Package.h>
#include <Projects/Project.h>
#include <Projects/ReleaseSettings.h>

#include <cstdio>
#include <fstream>
#include <sstream>

namespace player {

namespace net = shockwave::net;

std::string profileDigest(const fs::path& preferencesFile) {
    std::string bytes;
    bool any = false;
    for (const fs::path& file : {preferencesFile, preferencesFile.parent_path() / "Controls.swinput"}) {
        std::ifstream in(file, std::ios::binary);
        bytes += file.filename().string() + '\0';
        if (!in) continue;
        any = true;
        std::ostringstream text;
        text << in.rdbuf();
        bytes += text.str() + '\0';
    }
    return any ? shockwave::net::toHex(shockwave::net::sha256(bytes)) : std::string();
}

std::string currentBuildId(const shockwave::Project& project) {
    // A package carries its cook beside the game; a project has its latest cook in Saved/.
    std::error_code ec;
    fs::path manifest = project.root / "Cook.swcook";
    if (!fs::is_regular_file(manifest, ec)) {
        const std::vector<std::string> targets = shockwave::cookTargets();
        if (targets.empty()) return {};
        manifest = shockwave::cookManifestPath(project.root, targets.front());
    }
    shockwave::CookManifest cook;
    std::string error;
    if (!fs::is_regular_file(manifest, ec) || !shockwave::loadCookManifest(manifest, cook, error)) return {};
    return shockwave::hex64(cook.buildId);
}

shockwave::ReleaseInputs
releaseInputs(const shockwave::Project& project, const std::map<std::string, shockwave::LevelSceneFacts>* levelFacts) {
    shockwave::ReleaseInputs inputs;
    inputs.projectTickRate = project.tickRate;
    inputs.buildConfig = shockwave::engineBuildConfig();

    // The version packages get: Config/Package.swpackage's, or its default without one. A
    // package file that doesn't read is --check's to report; its version isn't compared.
    shockwave::PackageSettings package;
    std::string error;
    inputs.packageFile = project.relative(shockwave::packageSettingsPath(project));
    if (shockwave::loadPackageSettings(project, package, error)) inputs.packageVersion = package.version;
    // A packaged game: its package settings stay behind, so the version is the one it was
    // packaged as (Binaries/shockwave-package.txt), not the settings' default.
    if (const fs::path packaged = packagedProjectFile(); !packaged.empty()) {
        shockwave::PackageInfo info;
        if (shockwave::readPackageInfo(packaged.parent_path().parent_path(), info, error)) {
            inputs.packageVersion = info.version;
            inputs.packageFile = "Binaries/shockwave-package.txt";
        }
    }

    const fs::path network = net::networkSettingsPath(project);
    inputs.networkFile = project.relative(network);
    std::error_code ec;
    inputs.networkPresent = fs::exists(network, ec);
    if (inputs.networkPresent) {
        net::NetworkSettingsFile file;
        if (!net::readNetworkSettings(network, file, error)) {
            inputs.networkError = inputs.networkFile + " doesn't read (" + error + ")";
        } else {
            inputs.networkEnabled = file.settings.enabled;
            inputs.networkSteam = file.settings.transport == net::NetTransportKind::Steam;
            inputs.networkMaxPlayers = file.settings.maxPlayers;
            inputs.steamAppId = file.settings.steamAppId;
        }
    }

    shockwave::GraphicsSettings graphics;
    if (shockwave::projectGraphicsSettings(project, graphics, error))
        inputs.graphicsMemoryBudgetMb = graphics.memoryBudgetMb;
    shockwave::levelReleaseInputs(project, inputs, levelFacts);

    // Performance records (S10): Release/Performance/*.swperf, judged against this build.
    shockwave::PerformanceRecords records = shockwave::readPerformanceRecords(project);
    inputs.performanceChecked = true;
    inputs.performanceRecords = std::move(records.records);
    inputs.performanceFiles = std::move(records.files);
    inputs.performanceProblems = std::move(records.problems);
    inputs.currentBuildId = currentBuildId(project);
    // Install records (S13): Release/Installs/*.swinstall, the evidence for the platform gates.
    shockwave::InstallRecords installs = shockwave::readInstallRecords(project);
    inputs.installChecked = true;
    inputs.installRecords = std::move(installs.records);
    inputs.installFiles = std::move(installs.files);
    inputs.installProblems = std::move(installs.problems);
    // Release rehearsals (S15): Release/Rehearsals/*.swrehearsal, the release_rehearsal gate.
    shockwave::RehearsalRecords rehearsals = shockwave::readRehearsalRecords(project);
    inputs.rehearsalChecked = true;
    inputs.rehearsalRecords = std::move(rehearsals.records);
    inputs.rehearsalFiles = std::move(rehearsals.files);
    inputs.rehearsalProblems = std::move(rehearsals.problems);
    // The graphics release tier (S10): Config/ReleaseTier.swtier against the presets.
    shockwave::releaseTierInputs(project, inputs);

    // Where this game writes once installed (S01): the installed layout for its application
    // ID on this machine, kept out of the game's own folder (the project, from source).
    inputs.userPathsChecked = true;
    shockwave::UserPathsRequest request;
    request.applicationId = shockwave::projectApplicationId(project);
    request.installRoot = packagedProjectFile().empty() ? project.root : shockwave::installedGameRoot(project.root);
    shockwave::UserPaths paths;
    if (shockwave::UserPaths::resolve(request, paths, error)) {
        inputs.userPathsApplicationId = paths.applicationId();
        inputs.userPathsRoot = paths.root().string();
    } else {
        inputs.userPathsApplicationId = request.applicationId;
        inputs.userPathsProblem = error;
    }
    // Crash recovery (S12): crash capture, kept symbols and unresolved crash reports.
    shockwave::crashReleaseInputs(project, inputs);
    return inputs;
}

int releaseInfo(
    const shockwave::Project& project, const fs::path& json,
    const std::map<std::string, shockwave::LevelSceneFacts>* levelFacts) {
    const shockwave::ReleaseReport report = shockwave::releaseReport(project, releaseInputs(project, levelFacts));
    if (json.empty()) {
        std::fputs(shockwave::releaseReportText(report).c_str(), stdout);
    } else {
        const std::string text = shockwave::releaseReportJson(report, project.name);
        if (json == "-") {
            std::fputs(text.c_str(), stdout);
        } else {
            std::ofstream out(json, std::ios::binary);
            out << text;
            out.close();
            if (!out) {
                std::fprintf(stderr, "Player: can't write %s\n", json.string().c_str());
                return 1;
            }
            std::printf("Wrote %s\n", json.string().c_str());
        }
    }
    // A contract with errors fails; one that's valid but not qualified yet doesn't, since
    // the gates already say what's missing.
    return shockwave::hasErrors(report.diagnostics) ? 1 : 0;
}

int releaseTierInfo(const shockwave::Project& project, const fs::path& json) {
    const shockwave::ReleaseTierReport report = shockwave::releaseTierReport(project);
    if (json.empty()) {
        std::fputs(shockwave::releaseTierReportText(report).c_str(), stdout);
    } else {
        std::ofstream out(json, std::ios::binary);
        out << shockwave::releaseTierReportJson(report);
        out.close();
        if (!out) {
            std::fprintf(stderr, "Player: can't write %s\n", json.string().c_str());
            return 1;
        }
    }
    return shockwave::hasErrors(report.diagnostics) ? 1 : 0;
}

int releaseSchema(const fs::path& file) {
    const std::string schema = shockwave::releaseSchema();
    if (file == "-") {
        std::fputs(schema.c_str(), stdout);
        return 0;
    }
    std::ofstream out(file, std::ios::binary);
    out << schema;
    out.close();
    if (!out) {
        std::fprintf(stderr, "Player: can't write %s\n", file.string().c_str());
        return 1;
    }
    return 0;
}

void checkRelease(
    const shockwave::Project& project, std::vector<std::string>& problems,
    const std::map<std::string, shockwave::LevelSceneFacts>* levelFacts) {
    const shockwave::ReleaseReport report = shockwave::releaseReport(project, releaseInputs(project, levelFacts));
    if (!report.present) {
        // A development project: no contract, but a tier it wrote down must still hold.
        const shockwave::ReleaseTierReport tier = shockwave::releaseTierReport(project);
        for (const shockwave::Diagnostic& diagnostic : tier.diagnostics)
            if (diagnostic.error()) problems.push_back(diagnostic.text());
        if (tier.present && !shockwave::hasErrors(tier.diagnostics)) std::printf("ok %s\n", tier.file.c_str());
        return;
    }
    const size_t before = problems.size();
    for (const shockwave::Diagnostic& diagnostic : report.diagnostics) {
        if (diagnostic.error())
            problems.push_back(diagnostic.text());
        else
            std::printf("warning %s\n", diagnostic.text().c_str());
    }
    if (problems.size() == before) std::printf("ok %s\n", report.file.c_str());
}

}   // namespace player
