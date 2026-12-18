#pragma once

#include <Shockwave/Game.h>

#include <vector>

namespace arena {
// Replays (RP2, docs/Replays.md#watching): the menu's Replays page lists game.replays's
// files and plays one; while one plays, the HUD's replay bar has play/pause, speed, a
// position bar with marker ticks, jumps of 10 s and between markers, the next and previous
// player to follow, and Leave. Every button calls game.replays or game.network().replay();
// nothing here reads files itself. Without game.replays the page says so.
class ReplayMenu {
public:
    static constexpr int kRows = 6;   // replays listed
    static constexpr int kMarks = 12;   // marker ticks on the bar
    static constexpr float kSpeeds[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};

    void bind(shockwave::GameContext& game);
    // Every frame: the page's rows and the bar's values.
    void refresh(shockwave::GameContext& game);
    void close(shockwave::GameContext& game);
    bool visible() const { return m_visible; }
    // The pawns a replay can follow, by slot (bots after players).
    static std::vector<uint64_t> followable(shockwave::GameContext& game);

private:
    void open(shockwave::GameContext& game);
    void follow(shockwave::GameContext& game, int step);
    void jumpToMarker(shockwave::GameContext& game, int step);
    std::vector<shockwave::ReplayListing> m_list;
    std::string m_status;
    bool m_visible = false;
};
}   // namespace arena
