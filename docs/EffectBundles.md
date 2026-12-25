# Effect bundles

An explosion is more than particles. It has a flash that lights the walls, a bang, a scorch
mark, a camera shake for whoever is close, and a noise that enemies hear. An effect bundle
is one small text file, `Content/**/<name>.swfx`, that says all of that. One call plays it:

```text
swfx 1
particles Effects/explosion_small.efkefc scale 1.0
light color 1.0 0.7 0.35 intensity 40 range 9 time 0.18 fade 0.12   # peak, then fades to 0
light_offset 0 0.4 0
sound Audio/Explosions/small_01.ogg volume 1.0 pitch_random 0.08
sound Audio/Explosions/small_02.ogg volume 1.0 pitch_random 0.08       # one is picked
decal Decals/scorch.swmaterial size 1.6 life 45                       # needs a surface normal
shake trauma 0.5 radius 12                                             # full within 1/3 of radius
noise radius 40                                                        # the AI hears it
```

Every line but `swfx 1` is optional. `particles` may appear up to four times and `sound`
up to eight times. Each play picks one sound. Every line, key, range and problem code is in
[EffectBundleSchema.md](EffectBundleSchema.md), which is generated from the same table the
parser reads.

## Playing one

```cpp
#include <GameFramework/EffectBundle.h>

shockwave::BundlePlay play;
play.position = hit.point;
play.normal = hit.normal;   // the decal faces out along it; particles and light point up it
play.seed = shotSeed;       // picks the sound and pitch: the same seed, the same choice
play.source = shooter;      // for the AI's noise
shockwave::playBundle(game, "Effects/explosion_small.swfx", play);
```

`playBundle` is presentation only, so nothing goes over the network. Call it from the events
every machine already receives (a shot, a hit, an explosion), on every machine. On a listen
host, decide once per shot with `PresentationDedup` (Multiplayer/PresentationDedup.h), as
tracers and impacts do. Like `spawnImpact`, it makes entities, so call it outside the
schedule (from a GameMode hook) or from an exclusive system.

Bundles are read once and kept. Saving a `.swfx` while the game runs takes effect on the
next play.

What each line does:

- **particles**: plays the effect at the position, turned so its up is along the normal,
  at `scale` times `BundlePlay::scale`.
- **light**: a short flash. This is a point light with no shadows (`Engine/LightFlash.h`).
  It is at full `intensity` at once, holds for `time` seconds, fades to nothing over `fade`
  seconds, and then removes itself. `light_offset` moves it from the position, turned with
  the normal.
- **sound**: one of the bundle's sounds at the position, its pitch varied by up to
  `pitch_random` either way.
- **decal**: a mark on the surface, as impacts leave (docs/Decals.md), `size` times
  `BundlePlay::scale`. If the material isn't loaded, there is no mark.
- **shake**: adds `trauma` to the primary camera's `CameraShake` (docs/Sequences.md, CN2).
  The full amount applies within a third of `radius`, falling to nothing at `radius`. A
  camera without a `CameraShake` is given one. The player's camera shake preference scales
  it as usual.
- **noise**: `game.ai().reportNoise` (docs/AI.md). Agents of other teams within range
  remember where it came from. `BundlePlay::team` is the source's team.

In a circuit: `Effect.PlayBundle` (bundle, position, normal, scale, source, receiver). The
source's team, from its AIPerceivable or AISenses, is the noise's.

## Switching it off

- **Flashes**: the project key `effect_lights` (docs/Projects.md) caps how many flashes are
  alive at once. The default is 8. When the cap is full, a new flash replaces the dimmest
  one. `effect_lights 0` turns flashes off, and the rest of each bundle still plays.
- **Any part**: leave its line out of the bundle.
- **Priority and distance**: `priority 0|1|2` (default 1), `max_distance <metres>` and
  `bounds <metres>` set the particles' place in the budget, how far away they still start,
  and their size for culling off screen (docs/Effects.md, "Budget, priority and culling").
  `BundlePlay::priority` overrides the bundle's for one play.
- **Half-resolution smoke**: `low_res 1` lets the particles' alpha-blended smoke draw at
  half resolution when the `particle_resolution` setting is `half` (docs/Effects.md,
  "Half-resolution smoke"). Default 0. For big clouds, not sparks.
- **Impact bundles**: remove the `bundle` key from a surface row to go back to its own
  decal, effect and sound.

Flashes are never saved: they are marked `NotSaved`, and `game.saves()` writes the world
without them.

## Impacts

A row in `Config/Surfaces.swsurfaces` (docs/Surfaces.md) may name a bundle instead of a
separate decal, effect and sound:

```text
surface metal bundle Effects/impact_metal.swfx
```

`spawnImpact` then plays the bundle at the hit, with the hit's normal and receiver. The
`flesh` surface's bundle is skipped with `gore = false`.

## Tools

```sh
build/bin/player --effect-info Content/Effects/explosion_small.swfx [--json out.json]
build/bin/player --effect-bundle-schema docs/EffectBundleSchema.md
build/bin/player --project Game.swproject --scene Scenes/test.swscene \
    --play-bundle Effects/explosion_small.swfx 0 1 0 --frames 2 --screenshot boom.png
build/bin/player --project Game.swproject --check
```

- `--effect-info` on a `.swfx` prints the bundle, its problems, and the `--effect-info`
  report of each effect inside it. It needs no project: Content is the nearest folder above
  the bundle that holds every file it names.
- `--play-bundle <file> x y z` plays the bundle once when Play starts, at that point. It
  takes the position as three values rather than the plan's `--at`, because `--at` already
  means seconds into a replay.
- `--check` reads every `.swfx` in Content, reports problems by line, and reports any file
  it names that isn't there.

In the editor, **Window > Effect bundles** lists every `.swfx` in Content with its problems.
During Play, its **Play** button plays the bundle in front of the camera. In the Content
browser, a bundle's menu opens it in your text editor.

Cooks and `--asset-dependencies` follow a bundle to the effects, sounds and decal it names.

## Tests

- `effect_bundles` (unit, required) covers:
  - the parser and its problems, by line;
  - one flash at its peak on the first frame, fading after `time`, and gone after
    `time + fade`;
  - the same seed picking the same sound;
  - `effect_lights` 2 with five plays leaving two lights, and 0 leaving none while every
    play still makes its mark;
  - a save taken mid-flash containing no flash;
  - camera shake by distance;
  - a surface row's bundle;
  - hot reload.
- `effect_library` checks the 21 bundles of the [effect library](EffectLibrary.md) and keeps
  each effect to its particle budget and length.
- `graphics_particles_render` (gpu) plays `Tests/fixtures/graphics/Content/effects/flash.swfx`
  beside a wall. The wall is brighter on frame 1 than with no bundle, and back to the same on
  frame 40.
