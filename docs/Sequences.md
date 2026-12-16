# Sequences

A sequence is a cutscene written as a text file: it moves entities, changes any of their
component fields over time and fires named events that game code and circuits react to.
A `SequencePlayer` component plays one during Play. Sequences live in Content as
`.swsequence` files, run in the `Sequencer` module and advance on the fixed tick, so a run
is the same every time.

The Sample's `Scenes/sequence.swscene` is a small example: a fox walks up to a door, stops
while it swings open, then walks through (`Content/Sequences/door.swsequence`).

## A sequence file

```
swsequence 1
duration 8

bind fox entity "Fox"                        # an entity in the scene, by its Name
bind crate spawn "Prefabs/Crate stack.swprefab" at 2 0 1   # made for the sequence

track fox Transform.position
  key 0 -5 0 0
  key 3.5 0.6 0 0 smooth
track fox Animator.clip
  key 0 "Walk"
  key 3.5 "Survey"

event 3.5 door_open                          # game code and Circuits can react to it
event 8 finished
```

Lines, in any order after the first:

| Line | Meaning |
|---|---|
| `swsequence 1` | the first line: the format version |
| `duration <seconds>` | required, more than 0 and at most 3600 |
| `bind <alias> entity "<Name>"` | the scene's entity with that `Name` |
| `bind <alias> spawn "<prefab>" [at x y z]` | a prefab copy made when the sequence starts and destroyed when it ends. Without `at` it keeps the prefab's own Transform. |
| `track <alias> <Component>.<field>` | a field to key, followed by its key lines |
| `  key <time> <value> [step\|linear\|smooth]` | indented under its track. The value is written as a scene file writes the field (`4 0 0`, `"Walk"`, `1`; rotations in degrees). |
| `event <time> <name>` | fires once when the sequence reaches that time |

`#` starts a comment outside quotes. Times are seconds from 0, within the duration, and
key times must increase down a track. Aliases, event names and text keys are letters,
digits, `_` and `.`, at most 64 characters. Limits: 64 bindings, 256 tracks and 4096 keys.

| `camera <time> <alias\|none> [blend <seconds>]` | from that time the view is that camera: a cut, or a blend from the current view. `none` gives the view back to the game's own cameras. See [Cameras](#cameras). |
| `letterbox <time> <on\|off> [fade <seconds>]` | black bars that make the picture 2.39:1. See [Letterbox](#letterbox). |

The lines `audio` and `subtitle` are read already and are described by the next part of
the Cinematics work (sound and subtitles).

### How a value moves

The interpolation on a key says how the value moves from the previous key to it:

- `linear`: a straight line (the default for numbers, vectors, colours and rotations;
  rotations take the shortest way round);
- `smooth`: eases in and out (smoothstep, so a quarter of the way through the time is
  15.625% of the way through the value);
- `step`: holds the previous value until this key's time.

Every other field (whole numbers, true/false, choices, text, asset names) only steps:
`smooth` or `linear` on one is a `--check` error. Text and asset-name fields are written
only on the tick their key is passed, so game code may change them in between.

A field keeps its own value until its track's first key, and holds the last key's value
after it. `Entity` and material-override fields can't be keyed.

## Cameras

```
bind camA entity "Wide camera"
bind camB entity "Door camera"
camera 0 camA                # at 0 s the view is camA: a cut
camera 5 camB blend 1.5      # from 5 s, move from the current view to camB over 1.5 s
camera 11 none blend 1.0     # hand the view back to the game's own camera
```

Camera times must increase. The bound entity needs a `Camera` (`--check`: `SequenceNotCamera`).

- **A cut** makes the bound camera the only primary one. Rendering starts the new view
  afresh (`cutCamera`, and the camera's previous transform is reset), so nothing smears
  across the cut.
- **A blend** makes a camera of the sequence's own, `(sequence camera)`, primary. Each tick
  it moves from the view as it was when the blend started to the target camera (position
  and field of view mixed, rotation slerped, eased in and out). At the end the target
  camera takes over and the blend camera goes. A blend to `none` ends on the camera the
  game will use.
- **`none`** puts back the primary flags as they were before the sequence's first camera
  line. So do the end of the sequence, `stop` and `skip`.

Every camera whose flag a sequence changed carries a `SequenceCameraRestore` with the old
value, and the blend camera carries a `SequenceBlend` with where it started: both are saved,
so a save made mid-blend loads and carries on exactly. `game.sequences().viewCamera()` is the
camera a sequence is showing, or none.

### CameraTarget and CameraShake

Two components for cameras that work with or without a sequence (Engine/CameraRig.h). Both
run on the fixed tick as built-in systems.

| CameraTarget field | Meaning |
|---|---|
| `look_at` | turn to face this entity; none keeps the rotation |
| `follow` | stay `offset` (world space) from this entity; none keeps the position |
| `offset` | metres from `follow` |
| `damping` | how quickly it catches up, per second; 0 snaps |
| `enabled` | off leaves the camera alone |

The camera should have no parent: its Transform is set in world space.

| CameraShake field | Meaning |
|---|---|
| `trauma` | 0 to 1. Key it in a sequence, or set it from game code after an explosion. It falls by `decay` each second. |
| `decay` | trauma lost per second |
| `max_angle` | degrees of shake at trauma 1 |
| `max_offset` | metres of shake at trauma 1 |
| `frequency` | how fast it shakes, in Hz |

The amount is trauma squared, times the player's **camera shake** preference
(`camera_shake`, 0 turns all shake off). Shake moves only what is drawn, when the view
matrix is built: the Transform never moves, and a camera with no trauma gives exactly the
same view as one without the component. The noise is three fixed sine waves per axis, so
a run shakes the same every time.

Keying `trauma` with a held key rewrites it every tick, so it doesn't decay: key it with a
key back to 0 after the jolt, or set it from game code to let it decay.

## Letterbox

```
letterbox 0 on fade 0.5
letterbox 7.5 off fade 0.5
```

Two black bars, top and bottom, that make the picture 2.39:1 on any wider-than-tall screen
(none on a screen already that wide). `fade` slides them in or out over that many seconds.
They're a built-in UI document, `builtin:sequence/letterbox`, on an entity named
`(sequence letterbox)` that exists only while the bars show, drawn over the HUD.
`game.sequences().letterbox()` is how far in they are (0 to 1), for a game that draws its
own.

## Playing

A `SequencePlayer` component plays one sequence:

| Field | Meaning |
|---|---|
| `sequence` | its Content path |
| `play_on_start` | starts when Play starts |
| `loop` | starts again at the end |
| `skippable` | the player may skip it (the skip input arrives with the cinematics' input part) |
| `lock_input` | gameplay input stops while it plays (arrives with the same part) |
| `playing`, `tick` | where it is. Saved, so a save made mid-sequence resumes there. |

Game code uses `game.sequences()`:

```cpp
SequenceWorld& sequences = game.sequences();
sequences.play(player);            // from the start
sequences.stop(player);            // where it is; fields keep their values
sequences.skip(player);            // to the end, as if it had played: final values, every event
for (const SequenceWorld::Fired& e : sequences.events())   // this tick's events, in time order
    if (e.name == "door_open") openDoor();
```

Circuits hear events through `Sequence.OnEvent` (outputs `player` and `name`): the
SequencePlayer entity's own circuit hears its sequence's, the game circuit hears every
sequence's.

In the editor, select the entity: the Inspector shows the sequence's problems under its
SequencePlayer and, during Play, **Play sequence**, **Stop** and **Skip** buttons.

### When it runs

Each fixed tick, after the previous transforms are stored and before game code runs, every
playing sequence advances by one tick and writes its fields: rendering blends from last
tick's values to the new ones like any other movement, and game code sees this tick's
values and events. Time is `ticks × fixed step`, so a sequence plays identically on every
run and machine. Skipping runs the remaining ticks at once, so the world ends exactly as if
it had played out.

A binding whose entity isn't in the scene, or a bound entity without the track's component,
skips that track with one warning in the log each time the sequence starts; it never stops
the game.

### Saves

`playing` and `tick` are saved with the scene, and so are the entities a sequence spawned
(each carries a `SequenceSpawned` component naming its player and alias). After a load, a
sequence that was playing picks up at its saved tick and finds its spawned entities again
instead of making new ones. The test `sequence` checks that a run saved and loaded
mid-way ends in exactly the same world as one that wasn't.

### Online

Sequences are for offline play and the host. In a scene with network objects every machine
plays its sequences on its own; nothing is synchronised. `--check` warns about a
SequencePlayer in a scene with a `NetworkObject`.

### Off

A scene without a SequencePlayer costs one empty loop per tick: nothing else runs. Remove
the component, or untick `play_on_start`, to turn a sequence off.

## Checking

`player --check` reads every `.swsequence` in Content and checks every SequencePlayer
against its scene:

| Code | Problem |
|---|---|
| `SequenceMissing` | the file isn't there |
| `SequenceSyntax` | a line doesn't parse; keys out of order or past the duration |
| `SequenceBindingMissing` | no entity in the scene has the bound Name |
| `SequenceUnknownComponent` | a track names a component that isn't registered |
| `SequenceUnknownField` | ...or a field that component doesn't have |
| `SequenceFieldNotKeyable` | ...or an `Entity` or material-override field |
| `SequenceBadValue` | a key's value isn't a value for the field |
| `SequenceStepOnly` | `smooth` or `linear` on a field that only steps |
| `SequenceNotCamera` | a `camera` line names an entity without a `Camera` |
| `SequenceMissingComponent` | warning: the bound entity hasn't the track's component (game code may add it) |

To list the sequences in Content with their duration, bindings, tracks, keys and problems:

```sh
build/bin/player --project Games/Sample/Sample.swproject --sequences [file...] [--json out]
```

It exits with 1 when a file has an error.
