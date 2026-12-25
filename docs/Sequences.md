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
| `audio <time> "<clip>" [category <c>] [volume <v>] [on <alias>] [subtitle <key> for <s>]` | plays a sound. See [Sound and subtitles](#sound-and-subtitles). |
| `subtitle <time> <key> for <seconds>` | text with no sound |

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

## Sound and subtitles

```
audio 1.2 "Audio/VO/intro_01.ogg" category voice on hero subtitle seq.intro.line1 for 3.5
audio 0 "Audio/Music/sting.ogg" category music volume 0.8
subtitle 8.0 seq.intro.line2 for 2.5        # text with no sound
```

A sound starts on the tick its time is reached, through `game.audio()`: `on <alias>` plays
it at that entity and follows it (`playOn`), otherwise it isn't positioned. `category`
(effects, music, voice or ui; effects by default) picks the player's volume it follows;
`volume` is 0 to 4. `stop` and `skip` stop the sounds a sequence started; at its natural end
they play out.

`subtitle` keys are localisation keys (`Content/Localization/<locale>.swstrings`, read with
`game.text`). `game.sequences().subtitle()` is the line that should be on screen now, the
one that started last, or empty when there's none or the player turned **Subtitles** off.
The level's data model has it as `{{sequence_subtitle}}` for the HUD:

```html
<p id="subtitle" data-if="sequence_subtitle != ''">{{sequence_subtitle}}</p>
```

After a save is loaded into the middle of a sequence, sound that started before the save
isn't started again; the sounds after it play as usual.

## Skipping and input

While a sequence with `lock_input` plays, the Menu input layer is up, so
`game.input().gameplayFocused()` is false and gameplay code should ignore its actions
(the Sample's pulse does). The shell's pause still works.

Holding the action `sequence_skip` for 0.6 s skips every playing sequence that is
`skippable`, as `skip` does. By default it's Space, Enter and the pad's East button; a
project that binds `sequence_skip` in `Config/Input.swinput` replaces those. (Not Escape:
that's the shell's pause.) `game.sequences().skipProgress()` (0 to 1) and the data model's
`{{sequence_skip}}` are how far the hold has got, for a hold ring.

## Flow tests

Three steps for sequences, by the SequencePlayer entity's name ([FlowTest.md](FlowTest.md)):

| Step | What it does |
|---|---|
| `{"wait_sequence": "Intro"}` | waits until it has finished (`"state": "playing"` waits until it plays) |
| `{"skip_sequence": "Intro"}` | skips it; fails when it isn't playing or isn't skippable |
| `{"assert_sequence_time": "Intro", "at_least": 2.0, "at_most": 3.0}` | how far in it is, in seconds |

## Rendering a sequence

```sh
build/bin/player --project Games/Sample/Sample.swproject --scene Games/Sample/Scenes/sequence.swscene \
    --render-sequence "Door sequence" --out frames --fps 30 --size 1920x1080
```

Plays the SequencePlayer named from the start in a hidden window and writes
`frame_000000.png`, `frame_000001.png` and so on, one every 1/fps seconds of game time,
until the sequence has ended. Each frame advances exactly tick rate / fps fixed ticks (the
tick rate must be a whole multiple of `--fps`; 30 by default), and the game is paused while
a picture is saved, so two renders give the same pictures. Frame *i* shows tick 1 + *i* ×
(tick rate / fps). Use it for trailers, or to check any moment of a sequence. It needs a
GPU renderer.

`--render-draft` draws only the frames it saves, which is several times faster (about seven on a
machine without a graphics card). Every picture then stands alone: effects that build up over
frames have nothing to build on, so TAA does nothing (use `--anti-aliasing fxaa`), reflections and
fog are noisier, and auto exposure jumps instead of adapting. Leave it off for the real render.

[Games/Trailer](../Games/Trailer/README.md) makes the engine's own trailer this way: eighteen
sequences, and a script that renders and edits them.

## Playing

A `SequencePlayer` component plays one sequence:

| Field | Meaning |
|---|---|
| `sequence` | its Content path |
| `play_on_start` | starts when Play starts |
| `loop` | starts again at the end |
| `skippable` | the player may skip it by holding the skip action |
| `lock_input` | gameplay input stops while it plays |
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
SequencePlayer, an **Edit in Sequencer** button and, during Play, **Play sequence**,
**Stop** and **Skip** buttons.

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

## The Sequencer panel

**Window > Sequencer** edits a sequence without typing it. Type a Content path and press
**Open** (or **New** for a file that isn't there yet), or press **Edit in Sequencer** under
a SequencePlayer.

- **The timeline.** On the left, each binding and below it its tracks; then the Camera,
  Letterbox, Audio, Subtitles and Events rows. On the right, a time ruler, keys as
  diamonds, camera shots, letterbox fades, sounds and subtitles as blocks, events as
  markers, and the red playhead. The wheel scrolls in time, Ctrl+wheel zooms.
- **Scrubbing.** Click or drag on the timeline (or tick **Preview**, or press **Play**) to
  see the sequence at the playhead in the viewport: every track's value, spawned prefabs,
  and with **Look through** the sequence's camera (blends included) and letterbox. No
  events fire and no sound plays. The panel previews on the scene itself and keeps the
  scene as authored aside: it's put back when the preview ends and before saving the
  scene, Play, undo, redo or opening another scene, and a preview is never an undo step.
  Scene edits made while previewing are thrown away with it, except gizmo moves that
  **Auto-key** records.
- **Bindings and tracks.** Select an entity and press **Bind selected** (or **B**) to bind it (it's found by its
  Name, so names must be unique). Right-click a binding: **Add track** lists the entity's
  components and their keyable fields; a new track starts with a key at the playhead
  holding the field's value now.
- **Keys.** **K** keys the selected track at the playhead with the field's value now
  (with a binding's entity selected and no track, every track of it). Drag keys in time
  (snapped to 1/30 s while **Snap** is on), **Delete** removes the selected one,
  right-click picks its interpolation, double-click edits its value with the Inspector's
  own widget for that field. A track's last key takes the track with it.
- **Auto-key.** While previewing, moving a bound entity with the gizmo keys its position
  and rotation (and scale, when it has a scale track) at the playhead.
- **Cameras, sound and events.** Right-click the Camera row to cut or blend to a bound
  camera (or back to none), the Letterbox row for bars in or out, the Audio row for a
  clip, the Subtitles and Events rows for a key or name. Double-click a block or marker
  to edit it, drag it in time, **Delete** removes it.
- **Undo and save.** With the panel focused, Ctrl+Z and Ctrl+Y undo and redo its own
  edits (100 steps; sequences are small), and Ctrl+S saves the file (written with
  `sequenceText`, the same layout as by hand). The file is read back before it's written,
  so a save never leaves a file that doesn't parse.

The panel's sums (keys added, moved and deleted, snapping, the ruler, the preview) are in
`Sequencer/SequenceEdit.h`, free of ImGui, and tested by the `sequence` test.
`editor <project> --sequencer <file> --sequencer-test` scrubs, binds, keys, undoes, redoes,
saves and checks the scene is as before with the panel's own code (`sequencer_editor`,
which needs a GPU). The panel's drawing and mouse handling are only smoke-tested that way.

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
