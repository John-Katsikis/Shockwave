// Team workflow tools (TW1 to TW7, docs/TeamWorkflow.md): --move-asset.

#include "Player.h"

#include <GameFramework/AssetMove.h>

#include <cstdio>
#include <fstream>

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

}   // namespace player
