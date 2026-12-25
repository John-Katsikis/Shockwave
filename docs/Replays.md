# Replays

A replay is a recording of a hosted match: what the host showed, tick by tick. It is a
`.swreplay` file in the player's `Saved/Replays/` folder (beside the saves; an installed
game keeps it in its profile's `Replays` folder). Replays are per user and never go into git.

Replays work for games that play through the network layer (Arena). A game that never
goes online records nothing (for those, the developer tool [Input replays](InputReplays.md)
reproduces offline runs). Watching one is described in [Watching a replay](#watching-a-replay).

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

In a circuit: `Replay.AddMarker` (type kill, round_start or round_end; subject; other) marks
the moment for the replay bar. `recorded` is false when nothing is being recorded here.

## Reading a replay

```sh
build/bin/player --replay-info Saved/Replays/friday-match.swreplay [--json out.json]
```

This prints the header (project, level, build, tick rate, schema digest), the length, the
records by kind, the bytes per second and the markers. It needs no project.

## Watching a replay

```sh
build/bin/player --play-replay Saved/Replays/friday-match.swreplay [--at 95] [--follow 3]
```

The player opens the replay's level and plays it as a session of its own, with the role
`NetworkRole::Replay`. Nothing connects and no game code simulates the match: the session
applies the recorded states tick by tick, the way a client applies Snapshots, and draws them
with the same interpolation. Physics runs as on a client (bodies follow their states), AI
doesn't run, and `authority()` is false, so game rules leave the match alone.

- `--at <seconds>` starts there. `--follow <slot>` follows that player slot's own object
  (the one it owns with a per-player profile). `--screenshot` pauses at `--at`, so two runs
  take the same picture.
- `--play-replay` plays on its own: it refuses `--host`, `--join-lobby`, `--net-preview`,
  `--record-replay` and the tool modes.
- The replay's level must be in the project, and its schema digest must match this build's
  registry; otherwise playback fails with `SchemaMismatch`, which names both digests.

**Controls** are `game.network()->replay()` (`ReplayControl`): pause, speed (0.25x to 4x),
`seek(seconds)` forwards or back, the markers for a replay bar, and `follow(networkId)`. A
seek starts from the last keyframe before it, applies the records on the way with game
events suppressed (no kill feed or sounds replay twice), and restarts every object's
interpolation. Its result is the same as playing to that time.

**Cameras.** With nothing followed the camera is a free fly camera. Following an object, the
session asks the game first: `GameMode::replayView(game, networkId, transform, fov)` returns
true with a view (Arena gives the player's own first-person view); otherwise the camera sits
behind and above the object. A seek or a change of followed object cuts instead of blending.

**Menus.** A game's menu lists and plays replays through `game.replays`
(`GameFramework/ReplayLibrary.h`): `list()`, `play(file, error)` and `leave()`. The player
provides it; tools and tests leave it null. Arena has a Replays page in its menu, and a replay
bar in its HUD (play/pause, speed, back and forward 10 s, kill and round marks, the previous
and next player).

**In the editor**, Window > Network > Replays lists `Saved/Replays` with a Play button for
each replay of the open scene, and while one plays: pause, speed, a time slider and the
markers. Stop ends it.

**Limits.** An authored object (one placed in the level, not spawned) that was despawned before
the time you seek back to can't come back; it counts in the playback's bad records. A replay
plays on the build that recorded it, or one with the same registry.

## Kill cam

After dying, a player sees the last seconds from their killer's eyes. Every host and client
keeps, in memory, what it showed over the last `killcam_seconds` (project key, default 6,
0 to 15; `0` allocates nothing and turns kill cams off): once a tick at most, each network
object's shown pose and its encoded state, and when each game event arrived. That ring is
allocated once when the session begins (about 1 MB for 6 s at 60 Hz;
`stats().killCamRingBytes`).

```cpp
network.startKillCam(killerNetworkId, seconds);   // false when off, empty, or no killer now
network.stopKillCam();                            // on respawn, or a skip press
network.killCamActive();
```

A kill cam loads nothing and runs no second world. For its seconds, `present()` writes each
object's `PresentationTransform` from the ring at the kill cam's time, `seconds` behind,
while the live simulation goes on underneath untouched; the frame after it ends is live
again. The session's camera follows the killer through `GameMode::replayView` (as a replay
does), and `killCamState(id, value)` gives an object's profile fields as they were then, so
a game can aim the view the way the killer aimed. The window's game events come again
through `readKillCamEvent`, once per kill cam and separate from `readGameEvent`: replay their
effects and sounds, never their rules.

Arena starts a kill cam when its own player dies (`kPlayerDied`, or the host's own kill), for
the respawn delay, from the killer's first-person view; Fire skips it, and the respawn ends
it. Its shots play their tracers again. The host also adds a kill marker for every death, for
the replay bar.

**Limits.** Objects that no longer exist (the killer left, a grenade exploded) aren't shown:
only objects alive both then and now are. An object that didn't exist when the window began
is hidden (its `MeshRenderer` and `ModelRenderer`, with everything under it) for the kill
cam's duration. Events older than the last 128 are gone.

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

`replay_playback` (unit, required) records a 20 s loopback match with a real client, then
plays it back: every tick's Transforms equal the host's, presented poses stay within 0.25 m
of what the client drew, each game event arrives once, a seek to 15 s equals playing to
15 s, seeking back from 15 s to 5 s equals a seek straight to 5 s, a seek sends no events,
pause and 2x speed work, a follow change cuts, and a different schema or a missing file
fails with its error.

`kill_cam` (unit, required) plays a two-peer loopback match with a scripted kill, once with
the client's kill cam and once with the host's: the killer is presented within 5 cm of where
that machine showed it at the same point of the original time, the two events of the window
come again once each and in order, an object spawned inside the window is hidden and shows
again at the end, live Transforms are bit-identical to a run without a kill cam, and
presentation is live again one frame after the end. With `killcam_seconds 0` no ring is
allocated and `startKillCam` refuses.

`arena_replay_menu` (Arena) lists, plays and controls a replay through Arena's menu events
and checks the HUD's replay values.
