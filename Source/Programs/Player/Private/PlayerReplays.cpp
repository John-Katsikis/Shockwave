// Match replays (RP1, docs/Replays.md): --replay-info, and where --record-replay and
// replay_recording always write.

#include "Player.h"

#include <Engine/Engine.h>
#include <GameFramework/GameNetwork.h>
#include <Multiplayer/NetworkSchema.h>
#include <Multiplayer/NetworkValidation.h>
#include <Multiplayer/Replay.h>
#include <Network/Sha256.h>
#include <Core/Log.h>
#include <Core/SafePath.h>
#include <Projects/Diagnostic.h>

#include <array>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <utility>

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

fs::path Player::replayScene() const {
    net::ReplayReader reader;
    std::string error;
    if (const net::ReplayError opened = reader.open(m_tool.playReplay, error); opened != net::ReplayError::None)
        throw std::runtime_error("--play-replay: " + error);
    const std::string& level = reader.header().level;
    std::string why;
    if (level.empty() || !shockwave::checkRelativePath(level, why))
        throw std::runtime_error("--play-replay: the replay names no level this project can open");
    const fs::path scene = m_project.root / level;
    if (!fs::exists(scene))
        throw std::runtime_error("--play-replay: the replay's level " + level + " isn't in this project");
    return scene;
}

const net::ReplicationRegistry* Player::replayRegistry() {
    if (!m_replayRegistry) {
        auto registry = std::make_unique<net::ReplicationRegistry>();
        std::vector<std::string> problems;
        if (!shockwave::buildReplicationRegistry(&m_module, *registry, problems)) {
            SW_LOG(shockwave::LogNetwork, Warning, "Replays: the game's network types: {}", problems.front());
            return nullptr;
        }
        m_replayRegistry = std::move(registry);
    }
    return m_replayRegistry.get();
}

std::vector<shockwave::ReplayListing> Player::Replays::list() {
    const net::ReplicationRegistry* registry = m_player.replayRegistry();
    const net::Digest digest = registry ? registry->schemaDigest() : net::Digest{};
    return shockwave::listReplayFolder(
        replaysFolder(m_player.m_project, m_player.m_tool.userPaths ? &*m_player.m_tool.userPaths : nullptr),
        registry ? &digest : nullptr, m_player.m_project.root);
}

bool Player::Replays::play(const fs::path& file, std::string& error) {
    const net::ReplicationRegistry* registry = m_player.replayRegistry();
    if (!registry) {
        error = "this game has no network types";
        return false;
    }
    net::ReplayReader reader;
    const net::Digest digest = registry->schemaDigest();
    if (reader.open(file, error, &digest) != net::ReplayError::None) return false;
    m_player.m_pendingReplay = file;
    return true;
}

void Player::Replays::leave() { m_player.m_leaveReplay = true; }

// After the frame: a replay asked for from a menu starts, or ends back in the offline scene.
void Player::updateReplays() {
    if (!m_pendingReplay.empty()) {
        m_tool.playReplay = std::exchange(m_pendingReplay, {});
        try {
            const fs::path scene = replayScene();
            startReplay();
            const net::NetworkStart start = *m_levelNetworkStart;
            if (m_offlineScene.empty()) m_offlineScene = m_project.startupScene;
            playScene(scene, &start);
        } catch (const std::exception& e) {
            SW_LOG(shockwave::LogNetwork, Warning, "The replay can't play: {}", e.what());
            m_tool.playReplay.clear();
        }
    }
    if (m_leaveReplay) {
        m_leaveReplay = false;
        if (session() && session()->network()->role() == net::NetworkRole::Replay)
            playScene(m_offlineScene.empty() ? m_project.startupScene : m_offlineScene, nullptr);
        m_tool.playReplay.clear();
    }
}

void Player::startReplay() {
    // The game's registry, prefabs and settings, as a client of this project would have
    // them; the replay's own digest must match the registry (else SchemaMismatch).
    if (!replayRegistry()) throw std::runtime_error("--play-replay: the game's network types don't build");
    net::NetworkProject network;
    std::vector<net::NetProblem> problems;
    net::loadNetworkProject(m_project, network, problems);
    net::NetworkStart start;
    start.role = net::NetworkRole::Replay;
    start.replay = m_tool.playReplay;
    start.settings = network.settings.settings;
    start.registry = m_replayRegistry.get();
    if (network.manifest)
        for (const net::ManifestPrefab& p : network.manifest->prefabs)
            start.prefabs.push_back({p.id, p.path, p.profile});
    m_levelNetworkStart = start;
    m_levelServices = nullptr;
}

void Player::afterReplayStart() {
    shockwave::PlaySession* playing = session();
    net::NetworkWorld* network = playing ? playing->network() : nullptr;
    if (!network || network->state() == net::NetworkState::Failed || !network->replay())
        throw std::runtime_error(
            "--play-replay: " + (network && !network->failureText().empty() ? network->failureText()
                                                                            : std::string("the replay didn't start")));
    net::ReplayControl& replay = *network->replay();
    if (m_tool.replayAt > 0) replay.seek(m_tool.replayAt);
    if (m_tool.replayFollow > 0) {
        // The slot's own object: the one it owns with a per-player profile, else any it owns.
        uint64_t found = 0;
        bool perPlayer = false;
        m_world.each<const shockwave::net::NetworkIdentity>(
            [&](shockwave::Entity e, const shockwave::net::NetworkIdentity& id) {
                if (id.ownerSlot != uint16_t(m_tool.replayFollow)) return;
                const auto* object = m_world.get<shockwave::net::NetworkObject>(e);
                const auto* profile = object && m_replayRegistry ? m_replayRegistry->profile(object->profile) : nullptr;
                const bool mine = profile && profile->perPlayer;
                if (!found || (mine && !perPlayer)) {
                    found = id.id;
                    perPlayer = mine;
                }
            });
        if (!found)
            SW_LOG(
                shockwave::LogNetwork, Warning, "--follow {}: that slot owns nothing at {:.1f} s; free camera",
                m_tool.replayFollow, replay.time());
        replay.follow(found);
    }
    // A screenshot shows the moment --at names, the same every run.
    if (!m_tool.screenshot.empty()) replay.setPaused(true);
    std::printf(
        "replay: %s, %.1f s of %s, at %.1f s%s\n", m_tool.playReplay.string().c_str(), replay.duration(),
        replay.header().level.c_str(), replay.time(), replay.paused() ? " (paused)" : "");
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
