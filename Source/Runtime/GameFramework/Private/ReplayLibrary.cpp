// listReplayFolder (RP2, GameFramework/ReplayLibrary.h).
#include <GameFramework/ReplayLibrary.h>

#include <Core/SafePath.h>
#include <Multiplayer/Replay.h>

#include <algorithm>

namespace shockwave {

std::vector<ReplayListing> listReplayFolder(
    const std::filesystem::path& folder, const net::Digest* schema, const std::filesystem::path& projectRoot) {
    std::vector<ReplayListing> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(folder, ec)) return out;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".swreplay") continue;
        ReplayListing listing;
        listing.file = entry.path();
        listing.name = entry.path().stem().string();
        net::ReplayReader reader;
        std::string error;
        const net::ReplayError opened = reader.open(entry.path(), error, schema);
        listing.level = reader.header().level;
        listing.startUnixSeconds = reader.header().startUnixSeconds;
        if (opened == net::ReplayError::None) {
            listing.seconds = reader.duration();
            listing.playable = true;
            std::string why;
            if (!projectRoot.empty() && (listing.level.empty() || !checkRelativePath(listing.level, why) ||
                                         !std::filesystem::exists(projectRoot / listing.level))) {
                listing.playable = false;
                listing.problem = "its level isn't in this game";
            }
        } else {
            listing.problem = opened == net::ReplayError::SchemaMismatch ? "recorded with another version of the game"
                              : opened == net::ReplayError::NewerVersion ? "made by a newer version"
                                                                         : "can't be read";
        }
        out.push_back(std::move(listing));
    }
    std::sort(out.begin(), out.end(), [](const ReplayListing& a, const ReplayListing& b) {
        return a.startUnixSeconds != b.startUnixSeconds ? a.startUnixSeconds > b.startUnixSeconds : a.name < b.name;
    });
    return out;
}

}   // namespace shockwave
