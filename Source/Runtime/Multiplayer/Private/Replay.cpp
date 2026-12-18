#include <Multiplayer/Replay.h>

#include <Core/Log.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

namespace shockwave::net {

namespace {

constexpr uint8_t kReplayMagic[4] = {'S', 'W', 'R', 'P'};
constexpr uint8_t kReplayFooterMagic[4] = {'S', 'W', 'R', 'I'};
constexpr size_t kBlockBytes = 64 * 1024;
constexpr uint32_t kRecordHeaderBytes = 9;   // u8 kind, u32 tick, u32 length
constexpr uint32_t kMaxRecordBytes = 64u << 20;   // nothing the writer makes comes near this

void put8(std::vector<uint8_t>& out, uint8_t v) { out.push_back(v); }
void put16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t(v));
    out.push_back(uint8_t(v >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
void put64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) out.push_back(uint8_t(v >> (8 * i)));
}
void putBytes(std::vector<uint8_t>& out, std::span<const uint8_t> bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}
void putString(std::vector<uint8_t>& out, const std::string& s) {
    const size_t n = std::min<size_t>(s.size(), 0xFFFF);
    put16(out, uint16_t(n));
    out.insert(out.end(), s.begin(), s.begin() + std::ptrdiff_t(n));
}

// Bounds-checked reads from a span.
struct Cursor {
    std::span<const uint8_t> data;
    size_t at = 0;
    bool ok = true;
    bool need(size_t n) {
        if (!ok || data.size() - at < n || at > data.size()) ok = false;
        return ok;
    }
    uint8_t u8() { return need(1) ? data[at++] : 0; }
    uint16_t u16() {
        if (!need(2)) return 0;
        const uint16_t v = uint16_t(data[at] | data[at + 1] << 8);
        at += 2;
        return v;
    }
    uint32_t u32() {
        if (!need(4)) return 0;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= uint32_t(data[at + size_t(i)]) << (8 * i);
        at += 4;
        return v;
    }
    uint64_t u64() {
        if (!need(8)) return 0;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(data[at + size_t(i)]) << (8 * i);
        at += 8;
        return v;
    }
    std::string str() {
        const uint16_t n = u16();
        if (!need(n)) return {};
        std::string s(reinterpret_cast<const char*>(data.data() + at), n);
        at += n;
        return s;
    }
    bool bytes(std::vector<uint8_t>& out, size_t n) {
        if (!need(n)) return false;
        out.assign(data.begin() + std::ptrdiff_t(at), data.begin() + std::ptrdiff_t(at + n));
        at += n;
        return true;
    }
};

void putObject(std::vector<uint8_t>& out, const ReplayObject& o) {
    put64(out, o.id);
    put32(out, o.incarnation);
    put16(out, o.owner);
    put16(out, o.prefabId);
    putString(out, o.key);
    put16(out, o.profileId);
    put16(out, uint16_t(o.state.size()));
    putBytes(out, o.state);
}

std::vector<uint8_t> headerBytes(const ReplayHeader& h) {
    std::vector<uint8_t> out(kReplayMagic, kReplayMagic + 4);
    put32(out, h.version);
    put32(out, h.tickRate);
    put16(out, h.maxPlayers);
    putBytes(out, h.schemaDigest);
    putString(out, h.project);
    putString(out, h.level);
    putString(out, h.buildVersion);
    put64(out, h.startUnixSeconds);
    put32(out, h.keyframeInterval);
    return out;
}

std::string digestHex(const Digest& d) {
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) {
        s += hex[b >> 4];
        s += hex[b & 15];
    }
    return s;
}

}   // namespace

const char* replayErrorName(ReplayError error) {
    switch (error) {
    case ReplayError::None: return "None";
    case ReplayError::NotAReplay: return "NotAReplay";
    case ReplayError::NewerVersion: return "NewerVersion";
    case ReplayError::SchemaMismatch: return "SchemaMismatch";
    case ReplayError::Truncated: return "Truncated";
    case ReplayError::TooLarge: return "TooLarge";
    case ReplayError::Io: return "Io";
    }
    return "?";
}

bool parseReplayObject(std::span<const uint8_t> bytes, size_t& at, ReplayObject& out) {
    Cursor c{bytes, at};
    out.id = c.u64();
    out.incarnation = c.u32();
    out.owner = c.u16();
    out.prefabId = c.u16();
    out.key = c.str();
    out.profileId = c.u16();
    const uint16_t n = c.u16();
    c.bytes(out.state, n);
    if (!c.ok) return false;
    at = c.at;
    return true;
}

bool parseReplayEvent(std::span<const uint8_t> body, ReplayEvent& out) {
    Cursor c{body};
    out.eventId = c.u16();
    out.sequence = c.u64();
    out.subject = c.u64();
    const uint16_t n = c.u16();
    c.bytes(out.payload, n);
    return c.ok && c.at == body.size();
}

bool parseReplayMarker(std::span<const uint8_t> body, uint32_t tick, ReplayMarker& out) {
    Cursor c{body};
    out.tick = tick;
    out.type = ReplayMarkerType(c.u8());
    out.subject = c.u64();
    out.other = c.u64();
    return c.ok && c.at == body.size();
}

// ---- Writer ---------------------------------------------------------------------------------

// The file and the blocks waiting for it, shared with the writing thread.
struct ReplayWriter::Shared {
    std::mutex mutex;
    std::condition_variable wake, drained;
    std::deque<std::vector<uint8_t>> blocks;
    bool done = false, failed = false, busy = false;
    std::FILE* file = nullptr;
    std::thread thread;

    void run() {
        for (;;) {
            std::vector<uint8_t> block;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [&] { return done || !blocks.empty(); });
                if (blocks.empty()) return;
                block = std::move(blocks.front());
                blocks.pop_front();
                busy = true;
            }
            const bool ok = !block.empty() && std::fwrite(block.data(), 1, block.size(), file) == block.size();
            std::lock_guard lock(mutex);
            failed = failed || (!ok && !block.empty());
            busy = false;
            drained.notify_all();
        }
    }
};

ReplayWriter::ReplayWriter() = default;
ReplayWriter::~ReplayWriter() { close(); }

bool ReplayWriter::open(const std::filesystem::path& file, const ReplayHeader& header, std::string& error) {
    close();
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::FILE* f = std::fopen(file.string().c_str(), "wb");
    if (!f) {
        error = "can't create " + file.string();
        return false;
    }
    m_shared = std::make_shared<Shared>();
    m_shared->file = f;
    m_shared->thread = std::thread([shared = m_shared] { shared->run(); });
    m_file = file;
    m_header = header;
    if (m_header.keyframeInterval == 0) m_header.keyframeInterval = std::max<uint32_t>(1, 2 * m_header.tickRate);
    m_open = true;
    m_stopped = ReplayError::None;
    m_haveTick = false;
    m_index.clear();
    m_last.clear();
    m_buffer = headerBytes(m_header);
    m_bytes = m_buffer.size();
    return true;
}

void ReplayWriter::record(ReplayRecordKind kind, uint32_t tick, std::span<const uint8_t> body) {
    if (!m_open) return;
    if (m_bytes + kRecordHeaderBytes + body.size() + 64 > kReplayMaxBytes) {
        stop(ReplayError::TooLarge, "it reached 2 GiB");
        return;
    }
    if (kind == ReplayRecordKind::Keyframe) m_index.emplace_back(tick, m_bytes);
    put8(m_buffer, uint8_t(kind));
    put32(m_buffer, tick);
    put32(m_buffer, uint32_t(body.size()));
    putBytes(m_buffer, body);
    m_bytes += kRecordHeaderBytes + body.size();
    if (m_buffer.size() >= kBlockBytes) flush(false);
}

void ReplayWriter::flush(bool all) {
    if (!m_shared || m_buffer.empty() || (!all && m_buffer.size() < kBlockBytes)) return;
    {
        std::lock_guard lock(m_shared->mutex);
        if (m_shared->failed) {
            m_buffer.clear();
            return;
        }
        m_shared->blocks.push_back(std::move(m_buffer));
    }
    m_buffer = {};
    m_buffer.reserve(kBlockBytes + 4096);
    m_shared->wake.notify_one();
}

void ReplayWriter::stop(ReplayError why, const char* what) {
    SW_LOG(LogNetwork, Warning, "Replay {}: recording stopped, {}", m_file.string(), what);
    m_stopped = why;
    close();
    m_stopped = why;
}

void ReplayWriter::tick(uint32_t tick, std::span<const ReplayObject> objects) {
    if (!m_open) return;
    if (!m_haveTick) {
        m_firstTick = tick;
        m_haveTick = true;
    } else if (uint64_t(tick - m_firstTick) > uint64_t(kReplayMaxSeconds) * std::max<uint32_t>(1, m_header.tickRate)) {
        stop(ReplayError::TooLarge, "it reached 4 hours");
        return;
    }
    const bool keyframe = m_index.empty() || tick - m_lastKeyframe >= m_header.keyframeInterval;
    m_body.clear();
    if (keyframe) {
        put16(m_body, uint16_t(objects.size()));
        for (const ReplayObject& o : objects) putObject(m_body, o);
        m_lastKeyframe = tick;
        m_last.clear();
        for (const ReplayObject& o : objects) m_last[o.id] = o;
        record(ReplayRecordKind::Keyframe, tick, m_body);
        return;
    }
    uint16_t changed = 0;
    put16(m_body, 0);
    for (const ReplayObject& o : objects) {
        auto it = m_last.find(o.id);
        if (it != m_last.end() && it->second.state == o.state && it->second.incarnation == o.incarnation) continue;
        put64(m_body, o.id);
        put32(m_body, o.incarnation);
        put16(m_body, o.profileId);
        put16(m_body, uint16_t(o.state.size()));
        putBytes(m_body, o.state);
        m_last[o.id] = o;
        ++changed;
    }
    if (!changed) return;   // nothing moved: the tick needs no record
    m_body[0] = uint8_t(changed);
    m_body[1] = uint8_t(changed >> 8);
    record(ReplayRecordKind::Delta, tick, m_body);
}

void ReplayWriter::spawn(uint32_t tick, const ReplayObject& object) {
    if (!m_open) return;
    m_body.clear();
    putObject(m_body, object);
    m_last[object.id] = object;
    record(ReplayRecordKind::Spawn, tick, m_body);
}

void ReplayWriter::despawn(uint32_t tick, uint64_t id) {
    if (!m_open) return;
    m_body.clear();
    put64(m_body, id);
    m_last.erase(id);
    record(ReplayRecordKind::Despawn, tick, m_body);
}

void ReplayWriter::ownership(uint32_t tick, uint64_t id, uint32_t incarnation, uint16_t owner) {
    if (!m_open) return;
    m_body.clear();
    put64(m_body, id);
    put32(m_body, incarnation);
    put16(m_body, owner);
    if (auto it = m_last.find(id); it != m_last.end()) {
        it->second.incarnation = incarnation;
        it->second.owner = owner;
    }
    record(ReplayRecordKind::Ownership, tick, m_body);
}

void ReplayWriter::event(uint32_t tick, const ReplayEvent& e) {
    if (!m_open) return;
    m_body.clear();
    put16(m_body, e.eventId);
    put64(m_body, e.sequence);
    put64(m_body, e.subject);
    put16(m_body, uint16_t(e.payload.size()));
    putBytes(m_body, e.payload);
    record(ReplayRecordKind::GameEvent, tick, m_body);
}

void ReplayWriter::marker(const ReplayMarker& marker) {
    if (!m_open) return;
    m_body.clear();
    put8(m_body, uint8_t(marker.type));
    put64(m_body, marker.subject);
    put64(m_body, marker.other);
    record(ReplayRecordKind::Marker, marker.tick, m_body);
}

void ReplayWriter::close() {
    if (!m_open) return;
    m_open = false;
    const uint64_t footerOffset = m_bytes;
    m_buffer.insert(m_buffer.end(), kReplayFooterMagic, kReplayFooterMagic + 4);
    put32(m_buffer, uint32_t(m_index.size()));
    for (const auto& [tick, offset] : m_index) {
        put32(m_buffer, tick);
        put64(m_buffer, offset);
    }
    put64(m_buffer, footerOffset);
    m_bytes += 8 + 12 * m_index.size() + 8;
    flush(true);
    bool failed = false;
    {
        std::unique_lock lock(m_shared->mutex);
        m_shared->done = true;
        m_shared->wake.notify_one();
    }
    m_shared->thread.join();
    failed = m_shared->failed;
    if (std::fclose(m_shared->file) != 0) failed = true;
    m_shared.reset();
    m_last.clear();
    if (failed) {
        m_stopped = ReplayError::Io;
        SW_LOG(LogNetwork, Error, "Replay {}: writing failed", m_file.string());
    }
}

// ---- Reader ---------------------------------------------------------------------------------

bool ReplayReader::read(uint64_t offset, void* to, size_t bytes) {
    if (!m_fileHandle || offset > m_size || m_size - offset < bytes) return false;
#ifdef _WIN32
    if (_fseeki64(m_fileHandle.get(), int64_t(offset), SEEK_SET) != 0) return false;
#else
    if (fseeko(m_fileHandle.get(), off_t(offset), SEEK_SET) != 0) return false;
#endif
    return std::fread(to, 1, bytes, m_fileHandle.get()) == bytes;
}

ReplayError ReplayReader::open(const std::filesystem::path& file, std::string& error, const Digest* expectedDigest) {
    *this = ReplayReader{};
    auto fail = [&](ReplayError e, std::string why) {
        m_error = e;
        error = std::move(why);
        return e;
    };
    std::FILE* f = std::fopen(file.string().c_str(), "rb");
    if (!f) return fail(ReplayError::Io, "can't open " + file.string());
    m_fileHandle.reset(f, [](std::FILE* p) { std::fclose(p); });
    std::error_code ec;
    m_size = std::filesystem::file_size(file, ec);
    if (ec) return fail(ReplayError::Io, "can't read " + file.string());
    // The header and its three strings (each at most 64 KiB).
    std::vector<uint8_t> head(size_t(std::min<uint64_t>(m_size, 4 * 65536 + 128)));
    if (!read(0, head.data(), head.size())) return fail(ReplayError::Io, "can't read " + file.string());
    if (head.size() < 4 || std::memcmp(head.data(), kReplayMagic, 4) != 0)
        return fail(ReplayError::NotAReplay, file.string() + " isn't a replay (no SWRP)");
    Cursor c{head, 4};
    m_header.version = c.u32();
    if (c.ok && m_header.version > kReplayVersion)
        return fail(
            ReplayError::NewerVersion, "replay version " + std::to_string(m_header.version) +
                                           " is newer than this "
                                           "build reads (" +
                                           std::to_string(kReplayVersion) + ")");
    m_header.tickRate = c.u32();
    m_header.maxPlayers = c.u16();
    if (c.need(32)) {
        std::memcpy(m_header.schemaDigest.data(), head.data() + c.at, 32);
        c.at += 32;
    }
    m_header.project = c.str();
    m_header.level = c.str();
    m_header.buildVersion = c.str();
    m_header.startUnixSeconds = c.u64();
    m_header.keyframeInterval = c.u32();
    if (!c.ok || m_header.version == 0 || m_header.tickRate == 0)
        return fail(ReplayError::Truncated, file.string() + ": the header is cut short");
    if (expectedDigest && *expectedDigest != m_header.schemaDigest)
        return fail(
            ReplayError::SchemaMismatch, "the replay was recorded with schema " + digestHex(m_header.schemaDigest) +
                                             ", this build has " + digestHex(*expectedDigest));
    m_recordsStart = c.at;
    m_recordsEnd = m_size;
    // The footer, when it's there and makes sense.
    uint8_t tail[8];
    if (m_size >= m_recordsStart + 16 && read(m_size - 8, tail, 8)) {
        uint64_t footer = 0;
        for (int i = 0; i < 8; ++i) footer |= uint64_t(tail[i]) << (8 * i);
        uint8_t magic[8];
        if (footer >= m_recordsStart && footer + 16 <= m_size && read(footer, magic, 8) &&
            std::memcmp(magic, kReplayFooterMagic, 4) == 0) {
            const uint32_t count = uint32_t(magic[4] | magic[5] << 8 | magic[6] << 16 | uint32_t(magic[7]) << 24);
            if (footer + 8 + uint64_t(count) * 12 + 8 == m_size) {
                std::vector<uint8_t> entries(size_t(count) * 12);
                if (read(footer + 8, entries.data(), entries.size())) {
                    Cursor e{entries};
                    for (uint32_t i = 0; i < count; ++i) {
                        const uint32_t tick = e.u32();
                        m_index.emplace_back(tick, e.u64());
                    }
                    m_footer = e.ok;
                    if (m_footer)
                        m_recordsEnd = footer;
                    else
                        m_index.clear();
                }
            }
        }
    }
    // Scan for the first and last ticks (and keyframes, without a footer).
    uint64_t at = m_recordsStart;
    ReplayRecord r;
    bool first = true;
    uint64_t next = 0;
    while (at < m_recordsEnd && readAt(at, r, next)) {
        if (first) m_firstTick = r.tick;
        first = false;
        m_lastTick = std::max(m_lastTick, r.tick);
        if (!m_footer && r.kind == ReplayRecordKind::Keyframe) m_index.emplace_back(r.tick, at);
        at = next;
    }
    m_error = ReplayError::None;   // a cut-off tail is reported when next() reaches it
    m_cursor = m_recordsStart;
    return ReplayError::None;
}

bool ReplayReader::readAt(uint64_t offset, ReplayRecord& out, uint64_t& next) {
    uint8_t head[kRecordHeaderBytes];
    if (offset + kRecordHeaderBytes > m_recordsEnd || !read(offset, head, kRecordHeaderBytes)) return false;
    const uint8_t kind = head[0];
    const uint32_t tick = uint32_t(head[1] | head[2] << 8 | head[3] << 16 | uint32_t(head[4]) << 24);
    const uint32_t length = uint32_t(head[5] | head[6] << 8 | head[7] << 16 | uint32_t(head[8]) << 24);
    if (kind < 1 || kind > 7 || length > kMaxRecordBytes || offset + kRecordHeaderBytes + length > m_recordsEnd)
        return false;
    out.kind = ReplayRecordKind(kind);
    out.tick = tick;
    out.offset = offset;
    out.bytes.resize(length);
    if (length && !read(offset + kRecordHeaderBytes, out.bytes.data(), length)) return false;
    next = offset + kRecordHeaderBytes + length;
    return true;
}

bool ReplayReader::next(ReplayRecord& out) {
    if (m_error != ReplayError::None || !m_fileHandle) return false;
    if (m_cursor >= m_recordsEnd) return false;
    uint64_t next = 0;
    if (!readAt(m_cursor, out, next)) {
        m_error = ReplayError::Truncated;
        return false;
    }
    m_cursor = next;
    return true;
}

bool ReplayReader::seek(uint32_t tick) {
    if (m_index.empty()) return false;
    auto it = std::upper_bound(
        m_index.begin(), m_index.end(), tick, [](uint32_t t, const auto& entry) { return t < entry.first; });
    m_cursor = it == m_index.begin() ? m_index.front().second : std::prev(it)->second;
    m_error = ReplayError::None;
    return true;
}

float ReplayReader::duration() const {
    return float(m_lastTick - m_firstTick) / float(std::max<uint32_t>(1, m_header.tickRate));
}

// ---- State ----------------------------------------------------------------------------------

bool ReplayState::apply(const ReplayRecord& record) {
    tick = record.tick;
    Cursor c{record.bytes};
    switch (record.kind) {
    case ReplayRecordKind::Keyframe: {
        const uint16_t n = c.u16();
        std::map<uint64_t, ReplayObject> all;
        size_t at = c.at;
        for (uint16_t i = 0; i < n; ++i) {
            ReplayObject o;
            if (!parseReplayObject(record.bytes, at, o)) return false;
            all[o.id] = std::move(o);
        }
        objects = std::move(all);
        return c.ok && at == record.bytes.size();
    }
    case ReplayRecordKind::Delta: {
        const uint16_t n = c.u16();
        for (uint16_t i = 0; i < n && c.ok; ++i) {
            const uint64_t id = c.u64();
            const uint32_t incarnation = c.u32();
            const uint16_t profile = c.u16();
            const uint16_t bytes = c.u16();
            std::vector<uint8_t> state;
            if (!c.bytes(state, bytes)) return false;
            ReplayObject& o = objects[id];
            o.id = id;
            o.incarnation = incarnation;
            o.profileId = profile;
            o.state = std::move(state);
        }
        return c.ok && c.at == record.bytes.size();
    }
    case ReplayRecordKind::Spawn: {
        ReplayObject o;
        size_t at = 0;
        if (!parseReplayObject(record.bytes, at, o) || at != record.bytes.size()) return false;
        objects[o.id] = std::move(o);
        return true;
    }
    case ReplayRecordKind::Despawn: {
        const uint64_t id = c.u64();
        objects.erase(id);
        return c.ok && c.at == record.bytes.size();
    }
    case ReplayRecordKind::Ownership: {
        const uint64_t id = c.u64();
        const uint32_t incarnation = c.u32();
        const uint16_t owner = c.u16();
        if (auto it = objects.find(id); it != objects.end()) {
            it->second.incarnation = incarnation;
            it->second.owner = owner;
        }
        return c.ok && c.at == record.bytes.size();
    }
    case ReplayRecordKind::GameEvent: {
        ReplayEvent e;
        if (!parseReplayEvent(record.bytes, e)) return false;
        events.push_back(std::move(e));
        return true;
    }
    case ReplayRecordKind::Marker: {
        ReplayMarker m;
        if (!parseReplayMarker(record.bytes, record.tick, m)) return false;
        markers.push_back(m);
        return true;
    }
    }
    return false;
}

}   // namespace shockwave::net
