// Arena's Replays page and replay bar (RP2, Source/ArenaReplayMenu.cpp) through the real
// RmlUi documents (Content/UI/Arena/menu.rml and hud.rml): the page lists game.replays and
// plays the row clicked; the bar's buttons pause, change speed, jump and leave through
// game.network().replay() on a real replay; without game.replays the page says so.
#include "ArenaReplayMenu.h"

#include <Multiplayer/NetworkWorld.h>
#include <Multiplayer/Replay.h>
#include <Multiplayer/Replication.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace shockwave;
using namespace shockwave::net;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const std::string& message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        ++failures;
    }
}

const ReplicationRegistry& registry() {
    static const ReplicationRegistry frozen = [] {
        ReplicationRegistry r;
        registerEngineReplication(r);
        std::vector<std::string> problems;
        r.freeze(problems);
        return r;
    }();
    return frozen;
}

struct FakeLibrary final : ReplayLibrary {
    std::vector<ReplayListing> listings;
    std::vector<fs::path> played;
    int leaves = 0;
    std::vector<ReplayListing> list() override { return listings; }
    bool play(const fs::path& file, std::string&) override {
        played.push_back(file);
        return true;
    }
    void leave() override { ++leaves; }
};

// 20 s with nothing in it but two kills, at 5 s and 12 s.
fs::path writeReplay(const fs::path& folder) {
    const fs::path file = folder / "match.swreplay";
    ReplayHeader h;
    h.tickRate = 60;
    h.schemaDigest = registry().schemaDigest();
    h.level = "Scenes/arena-mp.swscene";
    ReplayWriter writer;
    std::string error;
    check(writer.open(file, h, error), "the test replay opens: " + error);
    for (uint32_t tick = 0; tick <= 1200; ++tick) {
        writer.tick(tick, {});
        if (tick == 300 || tick == 720) writer.marker({tick, ReplayMarkerType::Kill, 1, 2});
    }
    writer.close();
    return file;
}

struct Screen {
    GameUI ui{nullptr};
    World world;
    Entity menuDoc, hudDoc;
    JobSystem jobs{1};
    SubsystemCollection subsystems;
    UIWorld* controls = nullptr;
    NetworkWorld* network = nullptr;
    GameContext game;
    arena::ReplayMenu menu;
    Screen(const fs::path& project, const NetworkStart& start, ReplayLibrary* library)
        : game{world, jobs, nullptr, subsystems, nullptr, StartReason::Fresh, 0, {}, {}, nullptr} {
        ui.setContentFolder(project / "Content");
        menuDoc = world.create();
        world.add<Name>(menuDoc, {"Arena Menu"});
        world.add<UIDocument>(menuDoc, {"UI/Arena/menu.rml", true, 10, true, {}});
        hudDoc = world.create();
        world.add<Name>(hudDoc, {"Arena HUD"});
        world.add<UIDocument>(hudDoc, {"UI/Arena/hud.rml", true, 5, false, {}});
        controls = &subsystems.add<UIWorld>(world, &ui);
        network = &subsystems.add<NetworkWorld>(start, nullptr, &world);
        if (network->online()) check(bool(network->begin()), "the replay session begins");
        game.replays = library;
        menu.bind(game);
        draw();
        for (Entity doc : {menuDoc, hudDoc})
            for (const auto& problem : ui.problems(doc)) {
                std::fprintf(stderr, "%s\n", problem.message.c_str());
                ++failures;
            }
    }
    void draw() {
        menu.refresh(game);
        ui.update(world, 0);
        ui.layout();
    }
    void tick(uint32_t t) {
        network->drain(t);
        draw();
    }
    bool shown(Entity doc, const char* id) { return ui.elementVisible(doc, id); }
    bool click(const char* document, const char* id) {
        const bool clicked = controls->click(document, id);
        draw();
        return clicked;
    }
    std::string text(const char* document, const char* id) { return controls->text(document, id); }
};

}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const fs::path project = argv[1];
    const fs::path folder =
        fs::temp_directory_path() /
        ("arena-replay-menu-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(folder);
    try {
        const fs::path file = writeReplay(folder);
        // ---- The page, offline ----
        FakeLibrary library;
        library.listings = {
            {file, "friday", "Scenes/arena-mp.swscene", 95.0f, 1700000000, true, ""},
            {folder / "old.swreplay", "old", "Scenes/arena-mp.swscene", 30.0f, 1600000000, false,
             "recorded with another version of the game"}};
        {
            Screen s(project, {}, &library);
            check(!s.shown(s.menuDoc, "replays-panel"), "the page starts hidden");
            check(s.click("Arena Menu", "replays"), "REPLAYS opens the page");
            check(s.menu.visible() && s.shown(s.menuDoc, "replays-panel"), "the page shows");
            check(!s.shown(s.menuDoc, "menu-panel"), "in place of the menu");
            check(s.shown(s.menuDoc, "replay-1") && s.shown(s.menuDoc, "replay-2"), "a row per replay");
            check(!s.shown(s.menuDoc, "replay-3"), "and no more");
            const std::string row = s.text("Arena Menu", "replay-1");
            check(
                row.find("FRIDAY") != std::string::npos && row.find("ARENA-MP") != std::string::npos &&
                    row.find("1:35") != std::string::npos,
                "a row names the replay, its level and its length: " + row);
            check(s.text("Arena Menu", "replay-2").find("CAN'T PLAY") != std::string::npos, "and why one can't play");
            check(s.click("Arena Menu", "replay-2") && library.played.empty(), "an unplayable one doesn't start");
            check(
                s.click("Arena Menu", "replay-1") && library.played.size() == 1 && library.played[0] == file,
                "a row plays its file through game.replays");
            check(!s.shown(s.hudDoc, "replay-bar"), "offline the HUD has no replay bar");
            check(
                s.click("Arena Menu", "replays-back") && !s.menu.visible() && s.shown(s.menuDoc, "menu-panel"),
                "BACK returns to the menu");
        }
        {
            Screen none(project, {}, nullptr);
            none.click("Arena Menu", "replays");
            check(
                none.text("Arena Menu", "replays-status").find("AREN'T AVAILABLE") != std::string::npos,
                "without game.replays the page says so");
        }
        // ---- The bar, playing a replay ----
        NetworkStart start;
        start.role = NetworkRole::Replay;
        start.replay = file;
        start.registry = &registry();
        Screen s(project, start, &library);
        s.tick(0);
        ReplayControl* r = s.network->replay();
        check(r != nullptr, "the replay plays");
        if (r) {
            check(s.shown(s.hudDoc, "replay-bar"), "the HUD shows the replay bar");
            check(!s.shown(s.hudDoc, "health") && !s.shown(s.hudDoc, "crosshair"), "in place of the player's HUD");
            check(s.text("Arena HUD", "replay-toggle") == "PAUSE", "playing: PAUSE");
            check(s.shown(s.hudDoc, "replay-speed") && s.text("Arena HUD", "replay-speed") == "1x", "speed 1x");
            for (uint32_t t = 1; t <= 60; ++t) s.tick(t);
            check(std::abs(r->time() - 1.0f) < 1e-3f, "a second plays");
            check(s.click("Arena HUD", "replay-toggle") && r->paused(), "PAUSE pauses");
            check(s.text("Arena HUD", "replay-toggle") == "PLAY", "and says PLAY");
            for (uint32_t t = 61; t <= 120; ++t) s.tick(t);
            check(std::abs(r->time() - 1.0f) < 1e-3f, "paused: time stands");
            check(s.click("Arena HUD", "replay-toggle") && !r->paused(), "PLAY plays");
            check(s.click("Arena HUD", "replay-speed") && r->speed() == 2.0f, "speed cycles to 2x");
            check(s.text("Arena HUD", "replay-speed") == "2x", "and says so");
            check(s.click("Arena HUD", "replay-forward10") && std::abs(r->time() - 11.0f) < 1e-3f, "+10 S");
            check(s.click("Arena HUD", "replay-back10") && std::abs(r->time() - 1.0f) < 1e-3f, "-10 S");
            check(
                s.click("Arena HUD", "replay-next-mark") && std::abs(r->time() - 3.0f) < 1e-3f,
                "KILL > goes to 2 s before the first kill");
            check(s.click("Arena HUD", "replay-next-mark") && std::abs(r->time() - 10.0f) < 1e-3f, "and the next");
            check(s.click("Arena HUD", "replay-prev-mark") && std::abs(r->time() - 3.0f) < 1e-3f, "< KILL goes back");
            check(
                s.shown(s.hudDoc, "replay-bar") &&
                    s.text("Arena HUD", "replay-bar").find("FREE CAMERA") != std::string::npos,
                "nobody to follow: free camera");
            check(s.click("Arena HUD", "replay-next-player") && r->followed() == 0, "PLAYER > with nobody stays free");
            check(s.click("Arena HUD", "replay-leave") && library.leaves == 1, "LEAVE calls game.replays");
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        ++failures;
    }
    std::error_code ec;
    fs::remove_all(folder, ec);
    if (failures) return 1;
    std::printf("arena_replay_menu: all checks passed\n");
    return 0;
}
