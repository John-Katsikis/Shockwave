# Replays

A replay is a recording of a hosted match: what the host showed, tick by tick. It is a
`.swreplay` file in the player's `Saved/Replays/` folder (beside the saves; an installed
game keeps it in its profile's `Replays` folder). Replays are per user and never go into git.

Replays work for games that play through the network layer (Arena). A game that never
goes online records nothing.

## What a replay holds, and what it doesn't

A replay records what was shown, not what was pressed. For every network object it stores
the object's encoded state, the same bytes a host's Snapshot carries. It also stores spawns,
despawns, owner changes, game events (`sendEvent`) and markers (kills, rounds).

It never records inputs. Playing inputs back would mean simulating the match again, and that
needs physics and game code that give bit-identical results on every build and machine.
Neither Jolt nor game code promises that. Storing states costs file size instead, so the
writer stores only what changed since the last tick, plus a keyframe every
`keyframeInterval` ticks (default: two seconds) for seeking.

**Do game fields such as health and ammo travel separately?** No. The live replication
path sends each object's whole profile state in its Snapshot record (`NetObject::state`,
captured by the profile's `capture` function). That state includes a game profile's own
fields, such as `arena.player.v1`'s health and ammo. So a replay of those records has
everything a client needs to draw each object. (`NetEntityState` in `SnapshotDelta.h` is an
older slot-based layout that `NetworkWorld` doesn't use.)

## Recording

| How | What happens |
|---|---|
| `replay_recording off` (the default) | No replay writer is ever made. |
| `replay_recording manual` | Records only when asked: `player --record-replay <name>`, or the editor's **Record** button. |
| `replay_recording always` | Every hosted match records, as `<level>-<date>-<time>.swreplay`. |

`replay_recording` is a [project key](Projects.md). `--check` refuses any other value.

```sh
build/bin/player --project Games/Arena/Arena.swproject --record-replay friday-match
```

`--record-replay` hosts the match (it implies `--host`, and refuses a join) and records from
the first tick into `Saved/Replays/friday-match.swreplay`. A later map of a rotation records
into `friday-match-map2.swreplay` beside it.

In the editor, **Window > Network** shows **Record** while you host a match. While a
recording runs, it shows **Stop recording** and the file's size. With `replay_recording
off`, the buttons are hidden.

From code, a host calls `NetworkWorld::startRecording(file, info)`, `stopRecording()`,
`recording()` and `recordingBytes()`. To record from the first tick, set
`NetworkStart::record` instead. `addReplayMarker(type, subject, other)` marks a kill or a
round for the replay bar and kill cams. Closing the session closes the file.

A recording stops by itself, with a log line, at 2 GiB or after 4 hours. A recording that
can't start (a full disk, say) says so in the log, and the match plays on.

## Reading a replay

```sh
build/bin/player --replay-info Saved/Replays/friday-match.swreplay [--json out.json]
```

This prints the header (project, level, build, tick rate, schema digest), the length, the
records by kind, the bytes per second and the markers. It needs no project.

## The file

Binary and little-endian, because it is large and never edited by hand.

```
header  "SWRP" u32 version=1, u32 tickRate, u16 maxPlayers, 32-byte schemaDigest,
        string project, string level, string buildVersion, u64 startUnixSeconds,
        u32 keyframeInterval
records u8 kind, u32 tick, u32 byteLength, bytes
footer  "SWRI" u32 keyframeCount, (u32 tick, u64 fileOffset) per keyframe, u64 footerOffset
```

Strings are a u16 length followed by UTF-8 bytes. The schema digest is the replication
registry's digest: a replay plays only with the same one, and any other is refused with
`SchemaMismatch`, naming both digests.

| Kind | Body |
|---|---|
| 1 Keyframe | u16 count, then every object in full |
| 2 Delta | u16 count, then (u64 id, u32 incarnation, u16 profile, u16 n, n state bytes) for each object whose bytes changed |
| 3 Spawn | one object in full: a new object, or a new incarnation (respawn) |
| 4 Despawn | u64 id |
| 5 GameEvent | u16 eventId, u64 sequence, u64 subject, u16 n, n payload bytes as on the wire |
| 6 Marker | u8 type (1 kill, 2 round start, 3 round end), u64 subject, u64 other |
| 7 Ownership | u64 id, u32 incarnation, u16 owner slot |

An object in full is: u64 id, u32 incarnation, u16 owner, u16 prefab (0 for an authored
object), string key (empty for a spawned object), u16 profile, u16 n, and n state bytes.

The footer lets playback seek. A file without one, because the game stopped hard, still
reads: the reader scans it from the start. If the file ends partway through a record,
reading gives every complete record and then stops with `Truncated`.

The writer runs on the host's main thread. It hands 64 KiB blocks to a thread of its own,
so a tick never waits on the disk.

## Errors

| Code | Meaning |
|---|---|
| `NotAReplay` | The file doesn't start with `SWRP`. |
| `NewerVersion` | It was written by a newer build. |
| `SchemaMismatch` | It was recorded with a different replication registry. |
| `Truncated` | It ends partway through its header or a record. |
| `TooLarge` | The writer stopped at 2 GiB or 4 hours. |
| `Io` | The file couldn't be opened, read or written. |

## Tests

`replay_file` (unit, required) runs without a GPU:

- 600 ticks of 16 objects round-trip.
- Seeking to a tick gives the same state as reading from the start.
- A file cut at ten places gives its complete records, then `Truncated`.
- A wrong magic, a newer version and a different digest each give their own error.
- In a 10 s loopback match, the recording holds every tick's state exactly as the host's
  objects encode it, along with the spawn, despawn, game event and marker.
- A recording host sends the same messages and bytes as one that isn't recording.
