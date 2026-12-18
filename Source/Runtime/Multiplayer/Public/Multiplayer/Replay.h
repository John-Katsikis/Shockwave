#pragma once

// Match replays (RP1, docs/Replays.md): what the host showed, tick by tick, in a
// .swreplay file under Saved/Replays. A replay records every network object's encoded
// state (the same bytes a Snapshot carries, so game profile fields such as health and ammo
// are in it), the lifecycle changes (spawns, despawns, owners), the game events and
// markers. It never records inputs: re-simulating needs bit-exact physics and game code
// across builds and machines, which nothing promises.
//
// Binary, little-endian:
//
//   header  "SWRP" u32 version=1, u32 tickRate, u16 maxPlayers, 32-byte schemaDigest,
//           string project, string level, string buildVersion, u64 startUnixSeconds,
//           u32 keyframeInterval
//   records u8 kind, u32 tick, u32 byteLength, bytes; until the footer or end of file
//   footer  "SWRI" u32 keyframeCount, (u32 tick, u64 fileOffset) per keyframe,
//           u64 footerOffset (the file's last 8 bytes)
//
// Strings are a u16 length and UTF-8. A file without a footer (the game stopped hard) is
// still read by scanning from the start. The record kinds are ReplayRecordKind below.
//
// Threading: a writer belongs to one thread (the host's main thread); its file writes go
// to a thread of its own in 64 KiB blocks, so a tick never waits on the disk.

#include <Network/Messages.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace shockwave::net {

inline constexpr uint32_t kReplayVersion = 1;
inline constexpr uint64_t kReplayMaxBytes = 2ull << 30;   // 2 GiB: the writer stops there
inline constexpr uint32_t kReplayMaxSeconds = 4 * 60 * 60;   // and after 4 hours

enum class ReplayRecordKind : uint8_t {
    Keyframe = 1,   // u16 count, then every object (ReplayObject, full)
    Delta = 2,   // u16 count, then (u64 id, u32 incarnation, u16 profile, u16 n, n bytes) per changed object
    Spawn = 3,   // one ReplayObject, full: a new object or a new incarnation (respawn)
    Despawn = 4,   // u64 id
    GameEvent = 5,   // u16 eventId, u64 sequence, u64 subject, u16 n, n payload bytes as on the wire
    Marker = 6,   // u8 type, u64 subject, u64 other
    Ownership = 7,   // u64 id, u32 incarnation, u16 owner slot
};

enum class ReplayMarkerType : uint8_t { Kill = 1, RoundStart = 2, RoundEnd = 3 };

enum class ReplayError : uint8_t { None, NotAReplay, NewerVersion, SchemaMismatch, Truncated, TooLarge, Io };
const char* replayErrorName(ReplayError error);   // "NotAReplay", ...

struct ReplayHeader {
    uint32_t version = kReplayVersion;
    uint32_t tickRate = 60;
    uint16_t maxPlayers = 0;
    Digest schemaDigest{};   // the replication registry's: a replay only plays with the same one
    std::string project, level, buildVersion;
    uint64_t startUnixSeconds = 0;
    uint32_t keyframeInterval = 120;   // ticks; 0 is taken as 2 * tickRate
};

// One network object as a keyframe or spawn holds it.
struct ReplayObject {
    uint64_t id = 0;
    uint32_t incarnation = 0;
    uint16_t owner = 0;
    uint16_t prefabId = 0;   // 0: authored, bound by key
    std::string key;
    uint16_t profileId = 0;
    std::vector<uint8_t> state;   // encoded with its profile
    friend bool operator==(const ReplayObject&, const ReplayObject&) = default;
};

struct ReplayMarker {
    uint32_t tick = 0;
    ReplayMarkerType type = ReplayMarkerType::Kill;
    uint64_t subject = 0, other = 0;
};

struct ReplayEvent {
    uint16_t eventId = 0;
    uint64_t sequence = 0, subject = 0;
    std::vector<uint8_t> payload;
};

struct ReplayRecord {
    ReplayRecordKind kind = ReplayRecordKind::Delta;
    uint32_t tick = 0;
    uint64_t offset = 0;   // where it starts in the file
    std::vector<uint8_t> bytes;   // the body
};

class ReplayWriter {
public:
    ReplayWriter();
    ~ReplayWriter();   // closes
    ReplayWriter(const ReplayWriter&) = delete;
    ReplayWriter& operator=(const ReplayWriter&) = delete;

    // Creates the file (and its folder). False with error on failure.
    bool open(const std::filesystem::path& file, const ReplayHeader& header, std::string& error);
    bool isOpen() const { return m_open; }
    // This tick's objects, every one (the writer stores only what changed, and a keyframe
    // every keyframeInterval ticks). Ticks must increase.
    void tick(uint32_t tick, std::span<const ReplayObject> objects);
    void spawn(uint32_t tick, const ReplayObject& object);
    void despawn(uint32_t tick, uint64_t id);
    void ownership(uint32_t tick, uint64_t id, uint32_t incarnation, uint16_t owner);
    void event(uint32_t tick, const ReplayEvent& event);
    void marker(const ReplayMarker& marker);
    // Writes the footer and closes. Safe to call twice.
    void close();
    // Why it stopped by itself (TooLarge: 2 GiB or 4 hours; Io), or None.
    ReplayError stopped() const { return m_stopped; }
    uint64_t bytes() const { return m_bytes; }   // written so far, header included
    uint32_t keyframes() const { return uint32_t(m_index.size()); }
    const std::filesystem::path& file() const { return m_file; }

private:
    void record(ReplayRecordKind kind, uint32_t tick, std::span<const uint8_t> body);
    void flush(bool all);
    void stop(ReplayError why, const char* what);

    struct Shared;
    std::shared_ptr<Shared> m_shared;
    std::filesystem::path m_file;
    ReplayHeader m_header;
    bool m_open = false;
    ReplayError m_stopped = ReplayError::None;
    uint64_t m_bytes = 0;
    uint32_t m_firstTick = 0, m_lastKeyframe = 0;
    bool m_haveTick = false;
    std::vector<uint8_t> m_buffer, m_body;
    std::vector<std::pair<uint32_t, uint64_t>> m_index;   // keyframes: tick, offset
    std::map<uint64_t, ReplayObject> m_last;   // what the last tick stored
};

class ReplayReader {
public:
    // Reads the header and the keyframe index (from the footer, or by scanning). With an
    // expected digest, a different one is SchemaMismatch (error names both).
    ReplayError open(const std::filesystem::path& file, std::string& error, const Digest* expectedDigest = nullptr);
    const ReplayHeader& header() const { return m_header; }
    // The next record; false at the end (error() None) or on a broken record (Truncated).
    bool next(ReplayRecord& out);
    ReplayError error() const { return m_error; }
    // Positions at the last keyframe at or before tick (the first one if none is); false
    // when the file has no keyframe.
    bool seek(uint32_t tick);
    uint32_t firstTick() const { return m_firstTick; }
    uint32_t lastTick() const { return m_lastTick; }
    float duration() const;   // seconds from the first tick to the last
    const std::vector<std::pair<uint32_t, uint64_t>>& keyframes() const { return m_index; }
    bool hasFooter() const { return m_footer; }
    uint64_t fileBytes() const { return m_size; }

private:
    bool readAt(uint64_t offset, ReplayRecord& out, uint64_t& next);
    bool read(uint64_t offset, void* to, size_t bytes);

    std::shared_ptr<std::FILE> m_fileHandle;
    ReplayHeader m_header;
    uint64_t m_size = 0, m_recordsStart = 0, m_recordsEnd = 0, m_cursor = 0;
    uint32_t m_firstTick = 0, m_lastTick = 0;
    bool m_footer = false;
    ReplayError m_error = ReplayError::None;
    std::vector<std::pair<uint32_t, uint64_t>> m_index;
};

// Every object's state as the records so far leave it: what a keyframe or a full read from
// the start rebuilds, for tools, tests and playback.
struct ReplayState {
    uint32_t tick = 0;
    std::map<uint64_t, ReplayObject> objects;
    std::vector<ReplayEvent> events;   // GameEvent records applied, in order
    std::vector<ReplayMarker> markers;
    // Applies one record. False for a body that doesn't parse.
    bool apply(const ReplayRecord& record);
};

// Record bodies (exposed for tests and the playback path).
bool parseReplayObject(std::span<const uint8_t> bytes, size_t& at, ReplayObject& out);
bool parseReplayEvent(std::span<const uint8_t> body, ReplayEvent& out);
bool parseReplayMarker(std::span<const uint8_t> body, uint32_t tick, ReplayMarker& out);

}   // namespace shockwave::net
