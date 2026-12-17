#pragma once

// Shooter combat (AI4, docs/AI.md#combat): difficulty levels from Config/AI.swai, and the
// file's reference (player --ai-schema). The aim model, attack tokens and squads live in
// AIWorld; the components (AIAim, AIFire, AISquad) in AIComponents.h.
//
//     swai 1
//     difficulty easy   reaction 0.7  spread 1.6 tokens 1 notice 1.4
//     difficulty normal reaction 0.35 spread 1.0 tokens 2 notice 1.0
//
// reaction is the seconds of sight before the first shot (in place of AIAim.reactionTime);
// spread and notice multiply AIAim's spreads and AISenses.noticeTime; tokens is how many
// agents may shoot at one target at once (in place of ai_attack_tokens). The plan's example
// numbers read that way: normal's 0.35 s is AIAim's default.

#include <Projects/Diagnostic.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace shockwave {

struct AIDifficulty {
    std::string name;
    float reaction = -1.0f;   // seconds; -1: each agent's AIAim.reactionTime
    float spread = 1.0f;
    int tokens = 2;
    float notice = 1.0f;
};

// Config/AI.swai under the project root.
std::filesystem::path aiDifficultyPath(const std::filesystem::path& projectRoot);
// Strict: a problem stops nothing else from being checked, but any problem fails. `file`
// is the name shown in problems.
bool parseAIDifficulties(
    std::string_view text, const std::string& file, std::vector<AIDifficulty>& out, std::vector<Diagnostic>& problems);
// Reads the project's Config/AI.swai. True with nothing when there's no file.
bool loadAIDifficulties(
    const std::filesystem::path& projectRoot, std::vector<AIDifficulty>& out, std::vector<Diagnostic>& problems);

// The reference for .swai files and the behaviour tree leaves registered now, as Markdown.
std::string aiSchemaText();

}   // namespace shockwave
