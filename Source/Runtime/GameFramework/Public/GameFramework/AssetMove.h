#pragma once

// Rename and move assets with every reference fixed (TW3, docs/TeamWorkflow.md#moving-assets).
//
//   AssetMovePlan plan = planAssetMove(project, "textures/bricks.png", "textures/walls/bricks.png");
//   if (!hasErrors(plan.problems)) applyAssetMove(project, plan, error);
//
// References are found through the asset graph (Assets/AssetGraph.h): each provider reads
// its own format and says which file and line names which asset. On those lines only the
// tokens that resolve to a moving file are rewritten, in the form they were written in (a
// Content name, a path relative to the file, a project path), so a path in a comment or
// inside a longer path is never touched. A moving file's own relative references (an RML
// document's stylesheet) are rewritten too. Text model files the graph can't read for
// references (.gltf, .mtl) are scanned for relative names; the project file's game_circuit
// and theme are handled explicitly. Nothing calls git: run `git add -A` afterwards.

#include <Projects/Diagnostic.h>

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace shockwave {

class AssetFolder;
struct Project;

struct AssetMoveEdit {
    std::filesystem::path file;   // on disk
    int line = 0;   // 1-based
    std::string before, after;   // the whole line
};

struct AssetMovePlan {
    // Content names ("textures/bricks.png"), each file that moves; a folder moves every
    // file under it, and an asset's .swimport goes with it.
    std::vector<std::pair<std::string, std::string>> moves;
    std::vector<AssetMoveEdit> edits;
    std::vector<Diagnostic> problems;   // any error: applyAssetMove refuses
    size_t files() const;   // files the edits touch
};

// from and to are paths inside Content, forward slashes. A folder moves as a whole. Refused
// (an error in problems): the source is missing, the target exists, a path leaves Content,
// or a reference can't be found on the line its file gives. folder: what the editor or
// player imported (a model's textures), or null.
AssetMovePlan planAssetMove(
    const Project& project, const std::string& from, const std::string& to, const AssetFolder* folder = nullptr);

// Applies the edits, then moves the files. All or nothing: on any failure every file is put
// back as it was, and error says what failed.
bool applyAssetMove(const Project& project, const AssetMovePlan& plan, Diagnostic& error);

// The plan as text for people: "12 references in 4 files", then each edit and move.
std::string assetMovePlanText(const Project& project, const AssetMovePlan& plan);
std::string assetMovePlanJson(const Project& project, const AssetMovePlan& plan, bool applied);

}   // namespace shockwave
