// Match replays (RP1, docs/Replays.md): --replay-info, and where --record-replay and
// replay_recording always write.

#include "Player.h"

#include <Multiplayer/Replay.h>
#include <Network/Sha256.h>
#include <Projects/Diagnostic.h>

#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

namespace player {

namespace net = shockwave::net;

namespace {

const char* kindName(net::ReplayRecordKind kind) {
    switch (kind) {
    case net::ReplayRecordKind::Keyframe: return "keyframe";
    case net::ReplayRecordKind::Delta: return "delta";
    case net::ReplayRecordKind::Spawn: return "spawn";
    case net::ReplayRecordKind::Despawn: return "despawn";
    case net::ReplayRecordKind::GameEvent: return "game_event";
    case net::ReplayRecordKind::Marker: return "marker";
    case net::ReplayRecordKind::Ownership: return "ownership";
    }
    return "unknown";
}

const char* markerName(net::ReplayMarkerType type) {
    switch (type) {
    case net::ReplayMarkerType::Kill: return "kill";
    case net::ReplayMarkerType::RoundStart: return "round_start";
    case net::ReplayMarkerType::RoundEnd: return "round_end";
    }
    return "unknown";
}

std::string utcText(uint64_t seconds) {
    const std::time_t t = std::time_t(seconds);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S UTC", &tm);
    return text;
}

bool writeJson(const fs::path& out, const std::string& text) {
    if (out == "-") {
        std::fputs(text.c_str(), stdout);
        return true;
    }
    std::ofstream file(out, std::ios::binary);
    file << text;
    file.close();
    if (!file) {
        std::fprintf(stderr, "Player: can't write %s\n", out.string().c_str());
        return false;
    }
    std::printf("Wrote %s\n", out.string().c_str());
    return true;
}

}   // namespace

fs::path replaysFolder(const shockwave::Project& project, const shockwave::UserPaths* paths) {
    // Beside the saves: Saved/Replays when the project runs from source, the profile's own
    // Replays folder for an installed game.
    if (paths) return paths->saves().parent_path() / "Replays";
    return project.root / "Saved" / "Replays";
}

int replayInfo(const fs::path& file, const fs::path& json) {
    net::ReplayReader reader;
    std::string error;
    if (const net::ReplayError opened = reader.open(file, error); opened != net::ReplayError::None) {
        std::fprintf(
            stderr, "Player: %s: %s (%s)\n", file.string().c_str(), error.c_str(), net::replayErrorName(opened));
        return 1;
    }
    const net::ReplayHeader& h = reader.header();
    std::array<uint64_t, 8> counts{}, bytes{};
    std::vector<net::ReplayMarker> markers;
    net::ReplayRecord record;
    while (reader.next(record)) {
        const size_t kind = size_t(record.kind) < counts.size() ? size_t(record.kind) : 0;
        ++counts[kind];
        bytes[kind] += record.bytes.size() + 9;   // the record's own header too
        net::ReplayMarker marker;
        if (record.kind == net::ReplayRecordKind::Marker && net::parseReplayMarker(record.bytes, record.tick, marker))
            markers.push_back(marker);
    }
    const bool truncated = reader.error() == net::ReplayError::Truncated;
    const float seconds = reader.duration();
    const double perSecond = seconds > 0 ? double(reader.fileBytes()) / seconds : 0.0;
    const std::string digest = net::toHex(h.schemaDigest);
    std::ostringstream out;
    if (json.empty()) {
        out << file.string() << "\n";
        out << "  project " << h.project << ", level " << h.level << ", build " << h.buildVersion << "\n";
        out << "  recorded " << utcText(h.startUnixSeconds) << ", " << h.tickRate << " ticks a second, up to "
            << h.maxPlayers << " players\n";
        out << "  ticks " << reader.firstTick() << " to " << reader.lastTick() << " (" << seconds << " s), "
            << reader.keyframes().size() << " keyframes every " << h.keyframeInterval << " ticks\n";
        out << "  schema " << digest << "\n";
        out << "  " << reader.fileBytes() << " bytes, " << uint64_t(perSecond) << " bytes a second"
            << (reader.hasFooter() ? "" : ", no index (the recording didn't close; read by scanning)")
            << (truncated ? ", ends in a broken record" : "") << "\n";
        out << "  records:";
        for (size_t k = 1; k < counts.size(); ++k)
            out << " " << kindName(net::ReplayRecordKind(k)) << " " << counts[k] << (k + 1 < counts.size() ? "," : "");
        out << "\n";
        out << "  markers: " << markers.size() << "\n";
        for (const net::ReplayMarker& m : markers)
            out << "    tick " << m.tick << " " << markerName(m.type) << " subject " << m.subject << " other "
                << m.other << "\n";
        std::fputs(out.str().c_str(), stdout);
        return truncated ? 1 : 0;
    }
    auto str = [](const std::string& s) { return shockwave::diagnosticJsonString(s); };
    out << "{\n  \"file\": " << str(file.string()) << ",\n  \"version\": " << h.version
        << ",\n  \"project\": " << str(h.project) << ",\n  \"level\": " << str(h.level)
        << ",\n  \"build\": " << str(h.buildVersion) << ",\n  \"start_unix_seconds\": " << h.startUnixSeconds
        << ",\n  \"tick_rate\": " << h.tickRate << ",\n  \"max_players\": " << h.maxPlayers
        << ",\n  \"schema_digest\": " << str(digest) << ",\n  \"keyframe_interval\": " << h.keyframeInterval
        << ",\n  \"first_tick\": " << reader.firstTick() << ",\n  \"last_tick\": " << reader.lastTick()
        << ",\n  \"duration_seconds\": " << seconds << ",\n  \"bytes\": " << reader.fileBytes()
        << ",\n  \"bytes_per_second\": " << uint64_t(perSecond)
        << ",\n  \"indexed\": " << (reader.hasFooter() ? "true" : "false")
        << ",\n  \"truncated\": " << (truncated ? "true" : "false")
        << ",\n  \"keyframes\": " << reader.keyframes().size() << ",\n  \"records\": {";
    for (size_t k = 1; k < counts.size(); ++k)
        out << (k > 1 ? ", " : "") << "\"" << kindName(net::ReplayRecordKind(k)) << "\": " << counts[k];
    out << "},\n  \"record_bytes\": {";
    for (size_t k = 1; k < bytes.size(); ++k)
        out << (k > 1 ? ", " : "") << "\"" << kindName(net::ReplayRecordKind(k)) << "\": " << bytes[k];
    out << "},\n  \"markers\": [";
    for (size_t i = 0; i < markers.size(); ++i)
        out << (i ? "," : "") << "\n    {\"tick\": " << markers[i].tick << ", \"type\": \""
            << markerName(markers[i].type) << "\", \"subject\": " << markers[i].subject
            << ", \"other\": " << markers[i].other << "}";
    out << (markers.empty() ? "]" : "\n  ]") << "\n}\n";
    if (!writeJson(json, out.str())) return 1;
    return truncated ? 1 : 0;
}

}   // namespace player
