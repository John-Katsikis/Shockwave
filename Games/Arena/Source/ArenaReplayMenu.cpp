#include "ArenaReplayMenu.h"

#include "ArenaGame.h"
#include "ArenaSimulation.h"

#include <cctype>
#include <cstdio>
#include <ctime>
#include <string>

namespace arena {
using namespace shockwave;
namespace {

std::string upper(std::string text) {
    for (char& c : text) c = char(std::toupper(static_cast<unsigned char>(c)));
    return text;
}

std::string clock(float seconds) {
    const int s = std::max(0, int(seconds));
    char text[16];
    std::snprintf(text, sizeof(text), "%d:%02d", s / 60, s % 60);
    return text;
}

std::string date(uint64_t unixSeconds) {
    if (!unixSeconds) return "";
    const std::time_t t = std::time_t(unixSeconds);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%d %b %H:%M", &tm);
    return text;
}

}   // namespace

constexpr float ReplayMenu::kSpeeds[];

void ReplayMenu::bind(GameContext& game) {
    auto& ui = game.ui();
    ui.on("arena_replays", [this, &game](const UIEvent&) { open(game); });
    ui.on("arena_replays_back", [this, &game](const UIEvent&) { close(game); });
    for (int i = 0; i != kRows; ++i) {
        ui.on("arena_replay_play_" + std::to_string(i + 1), [this, &game, i](const UIEvent&) {
            if (!game.replays || size_t(i) >= m_list.size()) return;
            const ReplayListing& listing = m_list[size_t(i)];
            if (!listing.playable) {
                m_status = "THAT REPLAY CAN'T PLAY: " + upper(listing.problem);
                return;
            }
            std::string error;
            m_status = game.replays->play(listing.file, error) ? "STARTING " + upper(listing.name)
                                                               : "THAT REPLAY CAN'T PLAY: " + upper(error);
        });
    }
    // The bar, while a replay plays.
    ui.on("arena_replay_toggle", [&game](const UIEvent&) {
        if (net::ReplayControl* r = game.network().replay()) {
            if (r->finished()) r->seek(0);
            r->setPaused(!r->paused() && !r->finished());
        }
    });
    ui.on("arena_replay_speed", [&game](const UIEvent&) {
        net::ReplayControl* r = game.network().replay();
        if (!r) return;
        size_t next = 0;
        for (size_t i = 0; i != std::size(kSpeeds); ++i)
            if (kSpeeds[i] <= r->speed() + 1e-3f) next = (i + 1) % std::size(kSpeeds);
        r->setSpeed(kSpeeds[next]);
    });
    ui.on("arena_replay_back10", [&game](const UIEvent&) {
        if (net::ReplayControl* r = game.network().replay()) r->seek(std::max(0.0f, r->time() - 10.0f));
    });
    ui.on("arena_replay_forward10", [&game](const UIEvent&) {
        if (net::ReplayControl* r = game.network().replay()) r->seek(std::min(r->duration(), r->time() + 10.0f));
    });
    ui.on("arena_replay_prev_mark", [this, &game](const UIEvent&) { jumpToMarker(game, -1); });
    ui.on("arena_replay_next_mark", [this, &game](const UIEvent&) { jumpToMarker(game, 1); });
    ui.on("arena_replay_prev_player", [this, &game](const UIEvent&) { follow(game, -1); });
    ui.on("arena_replay_next_player", [this, &game](const UIEvent&) { follow(game, 1); });
    ui.on("arena_replay_leave", [&game](const UIEvent&) {
        if (game.replays) game.replays->leave();
    });
    refresh(game);
}

void ReplayMenu::open(GameContext& game) {
    m_visible = true;
    m_status.clear();
    m_list = game.replays ? game.replays->list() : std::vector<ReplayListing>{};
    game.ui().setClass("Arena Menu", "menu-panel", "hidden", true);
    game.ui().setClass("Arena Menu", "match-panel", "hidden", true);
    game.ui().setClass("Arena Menu", "online-panel", "hidden", true);
    game.ui().setClass("Arena Menu", "replays-panel", "hidden", false);
    refresh(game);
    game.ui().focus("Arena Menu", m_list.empty() ? "replays-back" : "replay-1");
}

void ReplayMenu::close(GameContext& game) {
    if (!m_visible) return;
    m_visible = false;
    game.ui().setClass("Arena Menu", "replays-panel", "hidden", true);
    game.ui().setClass("Arena Menu", "menu-panel", "hidden", false);
    game.ui().setClass("Arena Menu", "match-panel", "hidden", false);
    game.ui().setClass("Arena Menu", "online-panel", "hidden", false);
    game.ui().focus("Arena Menu", "replays");
}

std::vector<uint64_t> ReplayMenu::followable(GameContext& game) {
    std::vector<std::pair<uint32_t, uint64_t>> found;   // (order, network ID)
    game.world.each<const ArenaFighter, const net::NetworkIdentity>(
        [&](Entity, const ArenaFighter& f, const net::NetworkIdentity& id) {
            if (!ArenaSim::isPawn(f)) return;
            found.emplace_back(id.ownerSlot ? id.ownerSlot : 1000 + uint32_t(id.id), id.id);
        });
    std::sort(found.begin(), found.end());
    std::vector<uint64_t> out;
    for (const auto& [order, id] : found) out.push_back(id);
    return out;
}

void ReplayMenu::follow(GameContext& game, int step) {
    net::ReplayControl* r = game.network().replay();
    if (!r) return;
    const std::vector<uint64_t> ids = followable(game);
    // Free camera, then every pawn in turn.
    const int count = int(ids.size()) + 1;
    int at = 0;
    for (size_t i = 0; i != ids.size(); ++i)
        if (ids[i] == r->followed()) at = int(i) + 1;
    at = ((at + step) % count + count) % count;
    r->follow(at == 0 ? 0 : ids[size_t(at - 1)]);
}

void ReplayMenu::jumpToMarker(GameContext& game, int step) {
    net::ReplayControl* r = game.network().replay();
    if (!r) return;
    const float now = r->time();
    float best = step < 0 ? 0.0f : r->duration();
    for (const net::ReplayMarker& m : r->markers()) {
        // A little before the moment, so it's seen happen.
        const float t = std::max(0.0f, r->markerTime(m) - 2.0f);
        if (step > 0 && t > now + 0.5f) best = std::min(best, t);
        if (step < 0 && t < now - 0.5f) best = std::max(best, t);
    }
    r->seek(best);
}

void ReplayMenu::refresh(GameContext& game) {
    auto& ui = game.ui();
    // The page.
    ui.set("arena_replays_available", game.replays != nullptr);
    const int rows = int(std::min<size_t>(m_list.size(), kRows));
    ui.set("arena_replay_count", rows);
    for (int i = 0; i != kRows; ++i) {
        std::string row;
        if (i < rows) {
            const ReplayListing& l = m_list[size_t(i)];
            row = upper(l.name) + "  " + upper(std::filesystem::path(l.level).stem().string()) + "  " +
                  clock(l.seconds) + "  " + upper(date(l.startUnixSeconds)) +
                  (l.playable ? std::string() : "  CAN'T PLAY: " + upper(l.problem));
        }
        ui.set("arena_replay_row_" + std::to_string(i + 1), row);
    }
    std::string status = m_status;
    if (status.empty())
        status = !game.replays    ? "REPLAYS AREN'T AVAILABLE HERE"
                 : m_list.empty() ? "NO REPLAYS YET: HOST A MATCH WITH REPLAY RECORDING ON"
                                  : "PICK A REPLAY TO WATCH";
    ui.set("arena_replays_status", status);
    // The bar.
    const net::ReplayControl* r = game.network().replay();
    ui.set("arena_replay", r != nullptr);
    if (!r) {   // style values stay valid while the bar is hidden
        ui.set("arena_replay_progress", "0%");
        ui.set("arena_replay_marks", 0);
        for (int i = 0; i != kMarks; ++i) ui.set("arena_replay_mark_" + std::to_string(i + 1), "0%");
        return;
    }
    const float duration = std::max(r->duration(), 1e-3f);
    ui.set("arena_replay_time", clock(r->time()) + " / " + clock(r->duration()));
    ui.set("arena_replay_progress", std::to_string(std::clamp(r->time() / duration, 0.0f, 1.0f) * 100.0f) + "%");
    ui.set("arena_replay_play", r->paused() || r->finished() ? "PLAY" : "PAUSE");
    char speed[16];
    std::snprintf(speed, sizeof(speed), "%gx", double(r->speed()));
    ui.set("arena_replay_speed_text", speed);
    const auto markers = r->markers();
    const int marks = int(std::min<size_t>(markers.size(), kMarks));
    ui.set("arena_replay_marks", marks);
    for (int i = 0; i != kMarks; ++i)
        ui.set(
            "arena_replay_mark_" + std::to_string(i + 1),
            i < marks
                ? std::to_string(std::clamp(r->markerTime(markers[size_t(i)]) / duration, 0.0f, 1.0f) * 100.0f) + "%"
                : std::string("0%"));
    std::string followed = "FREE CAMERA";
    if (const uint64_t id = r->followed()) {
        const Entity e = game.network().entity(id);
        const auto* f = game.world.alive(e) ? game.world.get<ArenaFighter>(e) : nullptr;
        const auto* identity = game.network().identity(e);
        followed = !f                                ? std::string("FOLLOWING")
                   : identity && identity->ownerSlot ? "PLAYER " + std::to_string(identity->ownerSlot)
                                                     : std::string("BOT");
        if (f) followed += f->team == 0 ? " / BLUE" : " / ORANGE";
    }
    ui.set("arena_replay_following", followed);
}

}   // namespace arena
