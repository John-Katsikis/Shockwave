# Destruction

A crate, a window, a barrel or a thin wall breaks into pieces when it's damaged (DS2).
Gameplay sees one fact: it was there, now it isn't (`Destructible.broken`). The pieces are
cosmetic: they fly off as presentation bodies ([Physics.md](Physics.md#cosmetic-physics-debris-and-ragdolls))
and never affect gameplay.

## Authoring

The fractured version is a model whose nodes are the pieces: made in Blender (its Cell
Fracture add-on does this) and exported as one `.glb`, or for a simple convex shape with
`player --fracture` (below). The engine cuts no geometry at run time.

```text
entity "Crate"
  Transform
    position 0 0.5 0
  MeshRenderer
    mesh "cube"
  Collider
  NavModifier
    mode Ignore
  Destructible
    health 50
    pieces "Models/crate-pieces.glb"
    impulse 3
    piece_lifetime 10
    max_pieces 24
    effect "Effects/impact_wood.efkefc"
    sound "Audio/Impacts/wood.wav"
end
```

| Field | Default | Meaning |
|---|---|---|
| `health` | 50 | Damage it takes before breaking |
| `pieces` | none | The fractured model; each node with meshes is one piece (a piece with an inside material is one node with two meshes) |
| `impulse` | 3 | Metres per second the pieces get, away from the hit |
| `piece_lifetime` | 10 | Seconds the pieces stay |
| `max_pieces` | 24 | The largest pieces (by bounding box) are kept, 1 to 128 |
| `surface` | empty | With no effect and sound: this surface's impact ([Surfaces.md](Surfaces.md)) at the break |
| `effect`, `sound` | empty | Played once at its centre when it breaks |
| `broken` | false | Saved and replicated; a broken prop stays hidden |
| `enabled` | true | false: damage does nothing |

The Inspector shows the piece count and what `--check` would say, and during Play has a
**Break (preview)** button.

## Damage

```cpp
#include <GameFramework/Destructibles.h>

if (const auto hit = game.physics().raycast(origin, direction, range, shooter))
    damageDestructible(game, hit->entity, damage, hit->point, direction);   // true: it broke
```

Damage is the game's call. It counts only where the game has authority (offline and on the
host); a client's call does nothing. At 0 health the prop breaks: `broken` is set, its
colliders turn off (rays pass through at once), it and its children hide, and the host
sends `engine.destructible_broken` (hit point, direction, and where the prop stood).
`breakDestructible` breaks one whatever its health.

Every machine shows the break from that event, the tick it arrives: the `max_pieces`
largest meshes of `pieces` become entities that follow cosmetic box bodies thrown from the
hit, and the effect and sound play. The pieces' spin is seeded by the event, so every peer
throws them the same way to start with.

In a circuit: `Destructible.Damage` (amount, point, direction) and `Destructible.Break`, both
with `broke`. Left at 0 0 0, the point is the prop's own place. Only a circuit that runs on
the host (`execution Authority`, or the game circuit) may use them.

## Damage stages

A prop can show up to three damage stages before it breaks: cracked glass, a dented barrel.

```
Destructible health 50 stage1_below 40 stage1_model Models/barrel-cracked.glb stage2_below 20 stage2_model Models/barrel-dented.glb
```

When damage takes `health` below a stage's threshold, the prop's `ModelRenderer` shows that
stage's model. A stage needs both a threshold above 0 and a model; thresholds go down from
stage 1 to stage 3. The stage only goes up, and `stage` (0 intact to 3) is saved and
replicated with `broken`, so every machine shows the same model, late joiners included.
`--check` reports a stage with no model (`DestructibleStageModel`), thresholds out of order
(`DestructibleStageOrder`), and stages on a prop without a `ModelRenderer`.
`player --destructibles` lists how many stages each prop has.

## Multiplayer: which props replicate

- **Props that matter to gameplay** (cover, doors) get a `NetworkObject` with profile
  `engine.destructible.v1` (`broken` and the damage `stage`; mode `Static` is fine). Clients that join
  later, or missed the event, learn it's broken from snapshots and hide it, with no pieces.
- **Decorative props** have no `NetworkObject`, so they cost no slots. The event finds them
  by where they stood (within 5 cm), so they break on every machine that saw it happen. A
  client that joins afterwards still sees them standing. That's the v1 trade: many cheap
  props, at the cost of late joiners seeing a few that are broken elsewhere.

The profile and the event are part of every registry, so adding them changed every game's
schema digest.

## Saves and levels

`broken` and `stage` are saved. A loaded game shows broken props hidden and no pieces. Pieces aren't
gameplay and never come back from a save.

## Navigation

The navigation mesh can't change at run time. `--check` therefore requires every
Destructible with a static collider to have `NavModifier` mode `Ignore`, so agents never plan
a path that depends on it standing. Agents may try to walk through an unbroken one and be
stopped by physics: keep destructibles small, or out of main routes, until navigation can
change at run time.

## Off switches

- `enabled false` on a prop: it takes no damage.
- No stage thresholds (the default): the prop shows one model until it breaks.
- `cosmetic_bodies 0` in the project: props still break for gameplay, with no pieces.

## Tools

```sh
build/bin/player --project <file.swproject> --destructibles [--scene file] [--json out]
build/bin/player --project <file.swproject> --check
```

`--destructibles` lists each prop with its piece count and whether it replicates. `--check`
reports, per prop:

| Code | Severity | When |
|---|---|---|
| `DestructibleNoPieces` | warning | `pieces` is empty or has one piece: nothing to break into |
| `DestructibleMaxPieces` | error | `max_pieces` outside 1 to 128 |
| `DestructibleNoCollider` | error | no Collider |
| `DestructibleNavigation` | error | a static collider without `NavModifier` mode Ignore |

## The fracture tool

For a simple convex shape (a crate, a pane, a pillar) the engine can make the pieces itself:

```sh
build/bin/player --fracture Models/crate.glb --pieces 12 --seed 4 --output Models/crate-pieces.glb [--json -]
```

It takes a model with one closed convex mesh and refuses anything else, naming the face
that failed (every vertex must be on or behind every face's plane, within 1 mm). It picks
`--pieces` seed points in the bounding box with a seeded generator (`--seed`, default 1),
drops those outside the shape, and cuts the shape into one convex cell per point. Cells
under 1 cm³ are dropped. Each piece is a node with two meshes: the outside keeps the
model's normals and UVs; the cut faces use the second material, `inside`, with flat
normals and UVs at 1 unit per metre. The same model and seed give the same file, byte for
byte. Concave shapes stay with the artist (Blender's Cell Fracture).

The `.glb` is written by a small writer of its own (Assimp's exporter stays off in this
build). In the editor, a Destructible on an entity with a ModelRenderer has **Fracture its
model**: it writes `<model>-pieces.glb` beside the model in Content and sets `pieces`.

## Tests

`destructibles` (integration): damage below health, the break (collider off, a ray passes,
pieces that move), cosmetic_bodies 0, a save after the break that loads with no pieces, the
check rules, and two peers over a loopback hub (the client shows the host's break, a
client's damage does nothing, and a late client sees a network prop gone), and damage
stages (DS3: the host's damage moves a barrel through two stages and each peer shows the
stage's model, then it breaks; the stage check rules).

`fracture` (unit): a unit cube into 8 pieces whose volumes sum to 1 and are each closed and
convex, 96 more cuts of a cube and an octahedron, byte-identical output for the same seed,
an L-shape and an open box refused with a message, and the `.glb` loading back with a node
per piece.
