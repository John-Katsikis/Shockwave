#pragma once

// The application's saved replays (RP2, docs/Replays.md#watching-a-replay), for a game's menus:
// game.replays lists the files in Saved/Replays and plays one. The player provides one;
// the editor plays replays from Window > Network > Replays instead, and tools, tests and
// Play-in-editor leave it null, so a game's Replays page greys out.
// Playing replaces the session, so call it from menu handlers, never mid-tick: the
// application switches after the frame.

#include <Network/Messages.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace shockwave {

struct ReplayListing {
    std::filesystem::path file;
    std::string name;   // the file's stem
    std::string level;
    float seconds = 0;
    uint64_t startUnixSeconds = 0;
    bool playable = false;   // this build's schema, and a level the project has
    std::string problem;   // why not, for the menu
};

class ReplayLibrary {
public:
    virtual ~ReplayLibrary() = default;
    virtual std::vector<ReplayListing> list() = 0;   // newest first
    // Plays the file from its start, after this frame. False with why when it can't.
    virtual bool play(const std::filesystem::path& file, std::string& error) = 0;
    // Back to where the player was before the replay (the game's offline scene).
    virtual void leave() = 0;
};

// The .swreplay files in folder, newest first, each with its header's level and length.
// With schema, one recorded with another schema isn't playable; with projectRoot, neither
// is one whose level isn't in the project.
std::vector<ReplayListing> listReplayFolder(
    const std::filesystem::path& folder, const net::Digest* schema = nullptr,
    const std::filesystem::path& projectRoot = {});

}   // namespace shockwave
