# Surfaces and impacts

A bullet hitting metal sparks and rings, wood splinters, glass cracks. One table per project,
`Config/Surfaces.swsurfaces`, says what each surface does when hit: the mark it leaves (a
[decal](Decals.md)), a particle [effect](Effects.md) and a sound. Its format and problem
codes are in [SurfaceSchema.md](SurfaceSchema.md). A row can name an
[effect bundle](EffectBundles.md) (`bundle Effects/impact_metal.swfx`) instead: it plays in
place of the row's decal, effect and sound, with a flash, shake and noise if it has them.

**Off switch.** A project without `Config/Surfaces.swsurfaces` has no impacts: `spawnImpact`
returns at once. Delete or rename the file to turn them off. A table with problems is also
left out (the player and the editor log them; `player --check` fails on them).

## What a hit is made of

`surfaceAt(world, assets, entity)` (Engine/Surfaces.h) names the surface of what a ray hit:

1. a `PhysicsSurface { surface }` component on the entity, or its nearest parent that has one
   (so a whole character can be `flesh`);
2. else the `surface` of the `.swmaterial` on its `MeshRenderer`, or of its `ModelRenderer`'s
   first material override (a material without one keeps its parent's);
3. else `default`.

In the editor, the Material window's **Surface** combo lists the table's surfaces; colliders
take a `PhysicsSurface` component in the Inspector.

## Making the impact

```cpp
#include <Engine/Surfaces.h>
#include <GameFramework/Surfaces.h>

if (auto hit = game.physics().raycast(origin, direction, range, shooter))
    spawnImpact(game, hit->point, hit->normal,
                surfaceAt(game.world, game.engine ? &game.engine->assets() : nullptr, hit->entity),
                {.receiver = hit->entity, .gore = showBlood});
```

`spawnImpact` makes the decal (stuck to the receiver, gone after the row's `life`), plays
the effect with its up along the normal and plays the sound at the point. It returns the
decal entity, or null when the row has none. It's presentation: call it once per shot where
that shot is shown. On a listen host and its clients that's where the game already shows a
shot once (Arena's `ArenaPresentation::shot`, fed through `PresentationDedup`).

`ImpactOptions::gore = false` leaves out the `flesh` surface's effect and sound; the engine
doesn't decide, the game passes its own setting. `scale` grows the mark and the effect.

A surface the table doesn't have uses `default`, with one warning per name. A decal
material that isn't loaded leaves no mark (with one warning), rather than drawing a square.

In a circuit: `Surface.Impact` (point, normal, receiver, surface, scale). Without a surface it
uses the receiver's own, which `Surface.Of` also gives. `Physics.Raycast` has the point,
normal and entity.

## Asset loading and cooking

The table is an asset like any other: `--asset-dependencies` and `--cook` follow it to its
decals, effects and sounds, and the cook keeps it as a root ("settings the game reads at
start"). With `asset_loading levels` the player holds a lease on its files for the whole run.

## Tools

```sh
build/bin/player --project <file.swproject> --surfaces [--json out]   # the table and which materials use each surface
build/bin/player --surface-schema docs/SurfaceSchema.md               # the reference
build/bin/player --project <file.swproject> --check                   # parses it, finds missing files and unknown surfaces
```

`Games/Sample/Tools/MakeImpacts.py <game>...` writes a starter set into a game: the table,
four decals, five one-shot effects and five sounds, all generated and CC0. Arena and Reactor
Run (ShippingDemo) use it.

## Tests

`surfaces` (unit): the parser's problems by line, the lookup order, one decal per impact
with the row's size and life, none for a row without a decal, the default fallback and its
single warning, nothing without a table, and missing files.
