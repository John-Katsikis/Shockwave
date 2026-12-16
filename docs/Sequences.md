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

The lines `camera`, `letterbox`, `audio` and `subtitle` are read already and are described
by the later parts of the Cinematics work (cameras, sound and subtitles).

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
| `SequenceMissingComponent` | warning: the bound entity hasn't the track's component (game code may add it) |

To list the sequences in Content with their duration, bindings, tracks, keys and problems:

```sh
build/bin/player --project Games/Sample/Sample.swproject --sequences [file...] [--json out]
```

It exits with 1 when a file has an error.
