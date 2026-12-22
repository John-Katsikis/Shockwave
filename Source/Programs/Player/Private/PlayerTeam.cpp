// Team workflow tools (TW1 to TW7, docs/TeamWorkflow.md): --move-asset, --diff-scene,
// --merge-scene.

#include "Player.h"

#include <Engine/SceneMerge.h>
#include <GameFramework/AssetMove.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

namespace player {

int Player::moveAsset() {
    const shockwave::AssetMovePlan plan =
        shockwave::planAssetMove(m_project, m_tool.moveFrom, m_tool.moveTo, m_assets.get());
    const bool refused = shockwave::hasErrors(plan.problems);
    bool applied = false;
    shockwave::Diagnostic failure;
    if (!refused && !m_tool.dryRun) {
        applied = shockwave::applyAssetMove(m_project, plan, failure);
        if (!applied) std::fprintf(stderr, "Player: --move-asset: %s\n", failure.message.c_str());
    }
    if (!m_tool.benchmarkJson.empty()) {
        const std::string text = shockwave::assetMovePlanJson(m_project, plan, applied);
        if (m_tool.benchmarkJson == "-")
            std::fputs(text.c_str(), stdout);
        else {
            std::ofstream out(m_tool.benchmarkJson, std::ios::binary);
            out << text;
        }
    } else {
        std::fputs(shockwave::assetMovePlanText(m_project, plan).c_str(), stdout);
        std::printf(
            "%s\n", refused         ? "move refused: nothing changed"
                    : m_tool.dryRun ? "dry run: nothing changed"
                    : applied       ? "moved"
                                    : "move failed: every file was put back");
    }
    return !refused && (m_tool.dryRun || applied) ? 0 : 1;
}

namespace {

bool readSceneText(const fs::path& file, shockwave::SceneText& scene) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "Player: can't read %s\n", file.string().c_str());
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), {});
    std::string error;
    if (!shockwave::parseSceneText(text, file.string(), scene, error)) {
        std::fprintf(stderr, "Player: %s\n", error.c_str());
        return false;
    }
    return true;
}

bool writeText(const fs::path& file, const std::string& text) {
    if (file == "-") {
        std::fputs(text.c_str(), stdout);
        return true;
    }
    const fs::path temp = fs::path(file.string() + ".tmp");
    {
        std::ofstream out(temp, std::ios::binary);
        out << text;
        if (!out) {
            std::fprintf(stderr, "Player: can't write %s\n", file.string().c_str());
            return false;
        }
    }
    std::error_code ec;
    fs::rename(temp, file, ec);
    if (ec) {
        std::fprintf(stderr, "Player: can't write %s: %s\n", file.string().c_str(), ec.message().c_str());
        return false;
    }
    return true;
}

}   // namespace

int diffScene(const fs::path& before, const fs::path& after, const fs::path& json) {
    shockwave::SceneText a, b;
    if (!readSceneText(before, a) || !readSceneText(after, b)) return 2;
    const shockwave::SceneDiff diff = shockwave::diffScenes(a, b);
    if (!json.empty()) {
        if (!writeText(json, shockwave::sceneDiffJson(before.generic_string(), after.generic_string(), diff))) return 2;
    }
    if (json != "-") std::fputs(shockwave::sceneDiffText(after.filename().string(), diff).c_str(), stdout);
    return diff.equal() ? 0 : 1;
}

int mergeScene(const fs::path& base, const fs::path& ours, const fs::path& theirs, const fs::path& out) {
    shockwave::SceneText b, o, t;
    if (!readSceneText(base, b) || !readSceneText(ours, o) || !readSceneText(theirs, t)) return 2;
    const shockwave::SceneMergeResult result = shockwave::mergeScenes(b, o, t);
    if (!writeText(out, shockwave::writeSceneText(result.merged))) return 2;
    const fs::path conflicts = fs::path(out.string() + ".conflicts.txt");
    std::error_code ec;
    if (result.conflicts.empty()) {
        fs::remove(conflicts, ec);   // an older merge's
        std::printf("merged %s: %zu entities, no conflicts\n", out.string().c_str(), result.merged.entities.size());
        return 0;
    }
    if (!writeText(conflicts, shockwave::sceneConflictsText(ours.filename().string(), result.conflicts))) return 2;
    std::printf(
        "merged %s with %zu conflict%s (ours' value kept at each); see %s\n", out.string().c_str(),
        result.conflicts.size(), result.conflicts.size() == 1 ? "" : "s", conflicts.string().c_str());
    for (const shockwave::SceneMergeConflict& c : result.conflicts)
        std::printf(
            "conflict: %s %s: base %s, ours %s, theirs %s\n", c.entity.c_str(), c.field.c_str(), c.base.c_str(),
            c.ours.c_str(), c.theirs.c_str());
    return 1;
}

}   // namespace player
