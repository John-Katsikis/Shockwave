# Procedural generation

Draw a box in a level, point it at a graph, and the graph fills it: rocks in clumps on gentle
ground but not by the road, crates in rows, trees that thin out uphill. Change the box or the
graph, press Generate, and the result is replaced. Nothing you placed by hand is ever touched.

- A **graph** is a `.swpcg` text file in Content. [PcgNodes.md](PcgNodes.md) lists its nodes.
- A **volume** is an entity with a `PcgVolume` component: the box and the graph that fills it.
- **Generating** runs the graph once and puts what it made in the scene as ordinary entities.
  They're saved with the scene, so Play has nothing to run and costs nothing extra. A volume can
  also be [made at play](#at-play) instead, from the level's seed.

New to it? [Three hands-on lessons](Tutorials/01-pcg-scatter.md) go from a field of rocks to a
yard that's different every time. This page is the reference.

Try `Games/Sample/Scenes/pcg.swscene`: rocks over a floor, kept 2 m clear of three pillars.

## Fill a volume in the editor

1. **+ Add > Procedural volume**, or add a `PcgVolume` component to any entity. Move and turn it
   like anything else; `half_extents` is its size. The selected volume's box is drawn in the
   viewport.
2. Pick a graph in the Inspector.
3. Press **Generate**. One undo step takes all of it back.

**Clear** removes what the volume made. **Open graph** opens it in the graph window. When the graph
changes, there or in a text editor, the Inspector says "out of date" until you generate again;
laying nodes out differently or changing comments doesn't count. Reshaping a spline it names does. You can also drag a graph from
Content into the viewport to make a volume there.
The graph's **params** are under it as sliders, boxes and pickers. A volume shows the graph's own
value until you change one; **Reset** goes back to it.
Generated entities are greyed in the Hierarchy, under their volume. **Hide generated** leaves them
out of the list.

| `PcgVolume` field | |
|---|---|
| `graph` | the `.swpcg`, inside Content |
| `half_extents` | metres from the middle to each side |
| `seed` | another number gives another arrangement |
| `params` | the graph's params where this volume differs: `spacing=2; keep_from="Tower"` |
| `enabled` | off: generating skips this volume and leaves what's there |
| `baked_hash` | written by generating; how "out of date" is known |
| `cell_size` | metres, 16 to 512: a volume wider than this is made [in cells](#large-volumes) |
| `mode` | `baked`, or `at_play`: [made when the level starts](#at-play) |

## The graph window

**Window > Procedural graphs**, or double-click a `.swpcg` in Content. The file stays the text
described below, so you can go back and forth.

- **Add a node** with a right click, or drop a wire on empty space to get one already connected.
  Delete removes what's selected; Ctrl+C, V and D copy, paste and duplicate; Ctrl+Z and Y undo and
  redo. Every edit is checked, and a problem shows on its node and in the list.
- **Preview.** With a volume in the scene that uses the graph (the selected one, or else the first),
  a box is drawn in the viewport wherever something would be placed, and follows as you edit.
  It runs in the background and changes nothing: only **Generate** does. After moving things in the
  scene, press **Refresh**. Untick **Preview in the viewport** to turn it off.
- **See what a node does.** Click it: its points are drawn as crosses, coloured by density or by an
  attribute you pick, with their count, each attribute's smallest, mean and largest value, and how
  long it took. A node that places things shows the points it was given. This is the quickest way to
  find where points go missing: click along the wires and watch the count.
- **Time** lists the nodes, slowest first.

Values can be changed on the node or in the side panel; assets, choices and "use this param" are in
the side panel. While a value is dragged the preview updates at most every 0.3 s, and a run that an
edit made out of date is stopped. In a volume with a great many results only some are drawn, and the
line at the bottom of the viewport says so.

## Write a graph

```
shockwave_pcg 1
# Rocks on gentle ground, kept clear of the pillars.

param spacing Float 2   # metres between rocks

node area Source.Volume

node scatter Sample.Poisson
  in points = area.points
  in spacing = spacing

node ground Transform.ProjectToGround
  in points = scatter.points
  in align = true

node flat Filter.Slope
  in points = ground.points
  in max_degrees = 25

node pillars Source.Entities
  in tag = "Pillar"

node clear Filter.DistanceTo
  in points = flat.points
  in others = pillars.points
  in min = 2
  in flat = true

node vary Transform.Randomise
  in points = clear.points
  in yaw = 0 360
  in scale = 0.7 1.4

node place Output.Prefab
  in points = vary.points
  in prefab = "Prefabs/Boulder.swprefab"
```

A graph works on whole sets of points. Most start with `Source.Volume` (one point as large as
the box), fill it with a `Sample` node, drop the points on the ground, filter and vary them, and
end in an `Output`.

- `node <name> <Type>` adds a node; `in <pin> = ...` gives an input a literal (`true`, `3`, `2.5`,
  `"text"`, `1 2 3`), a param, or another node's output (`scatter.points`). Range pins take two
  values, from and to (`0 360`).
- `param <name> <Type> <value>` is a setting a volume can change. Graphs can't. After a Float's or
  Int's value, `range 0 10` gives the Inspector a slider with those ends.
- `#` starts a comment, anywhere outside quotes. The editor keeps the ones at the top of the file
  and after params when it saves a graph, and drops the rest.
- An `editor ... end` block at the end holds node positions.

**Points carry** a position, rotation, scale, density, seed, bounds (a box for overlap tests) and up
to 16 named numbers, their attributes. A pin like `spacing` takes one value for the whole set. For a
value that differs per point, write an attribute and use it: `Attribute.Noise` then
`Filter.Attribute`, or `Attribute.ToDensity` then `Filter.Density`.

**Ground** is whatever has a collider. `Transform.ProjectToGround` looks from 50 m above each point,
so under a roof it finds the roof: give `from_above` a height below it.

**Limits**: 200 nodes in a graph, 2,000,000 points in a set. A node that fails stops the graph with
its line, and the scene stays as it was.

## Graphs in graphs

A graph can be a node in another one, to use the same steps in several places:

```
node trees Graph "Procedural/Library/Scatter.swpcg"
  in area = area.points
  in spacing = 4
```

In the graph window, right-click and look under **Graphs**. **Open graph** on such a node goes to its
file. The node's pins are what that file declares:

```
param spacing Float 2   # a param is a pin with a default
input area Points   # an input must be connected
output points Points = patches.points   # what comes out, from one of its nodes

node spread Sample.Poisson
  in points = area
  in spacing = spacing
```

Inputs are used by name, as params are. Add them in the side panel under **Inputs and outputs**, and
give a pin one from its **...** menu. A graph with inputs only runs as a node.

What runs is one flat graph: the inner nodes are `trees/spread`, `trees/ground` and so on in problems,
times and `--dump`. Two uses of one graph make different points, the same ones every run. Output
nodes inside place things as usual. Graphs can be nested 8 deep, to 1000 nodes in all, and a graph
that leads back to itself is an error naming both files. Saving an inner graph makes every volume
that uses it out of date.

## The starter library

New projects have these in `Content/Procedural/Library`. For an older project, copy `Procedural` from
the engine's `Templates/Procedural` into its Content. `--no-procedural-library`, or the box in the
project hub, leaves them out.

| Graph | Makes | Needs in the scene |
|---|---|---|
| `Forest` | trees in patches, bushes between them, grass | ground |
| `Rocks` | clumps of rocks, away from things named `Building...` | ground |
| `Clutter` | boxes about a room, clear of the walls | `Floor...` and `Wall...` entities |
| `Fence` | sections of fence along a spline | a `Spline` named `Fence` |
| `Road` | kerbs down both sides and grass that stays off it | a `Spline` named `Road` |
| `Debris` | broken pieces round things, fewer farther away | entities named `Ruin...` |
| `Scatter`, `OffRoad` | nodes for your graphs: points on the ground in patches, and points cleared from a road | |

The names are params. So are the models: they start as placeholders made of built-in meshes, in
`Placeholders`. Pick your own prefabs on the volume, or in the graph for every volume.

## Splines

A `Spline` is a smooth curve through points, for graphs to follow: a road, a fence, the edge of a
lake. **+ Add > Spline** makes one and turns on **Points**, beside Move, Rotate and Scale:

- drag a point to move it across; with **Shift**, up and down; with **Ctrl**, onto whatever is under
  the mouse;
- click the curve to add a point there, **Ctrl+click** the ground to add one at the end;
- **Delete** removes the picked point;
- **Closed** joins the last point to the first.

Each is one undo step. Move, Rotate or Scale goes back to handling the whole entity. An open graph
window's preview follows as you drag. Other splines are thin lines, which **View > Camera and light
icons** hides along with the icons; click one to select it.

| `Spline` field | |
|---|---|
| `points` | `x y z; x y z; ...`, from 2 to 256, in the entity's own space |
| `closed` | joins the last to the first; needs 3 points or more |
| `width` | metres across, drawn as two faint edges; 0 for none |

A graph finds one by its entity's name with `Source.Spline`. **A fence along a path**, a post every
2 m, facing along it:

```
node path Source.Spline
  in entity = "Path"
node posts Sample.AlongSpline
  in spline = path.spline
  in spacing = 2
  in fit = true
node place Output.Prefab
  in points = posts.points
  in prefab = "Prefabs/Post.swprefab"
```

`fit` changes the spacing just enough for the last post to stand at the end, and `offset` moves them
all to the right of the path (less than 0: the left).

**A road that clears the trees**: scatter them as usual, then keep those that are far enough from it.

```
node road Source.Spline
  in entity = "Road"
node clear Filter.NearSpline
  in points = trees.points
  in spline = road.spline
  in min = 1.5
```

`min` alone keeps everything farther away than that, so give it half the road's width. With neither
`min` nor `max` the node does the opposite: it keeps what's *on* the road, within half its width.

**Reeds round a lake**: close the spline round the shore, and use the distance to it. Inside a closed
spline it's less than 0, so this keeps a strip from 2 m into the water to 1 m out of it:

```
node lake Source.Spline
  in entity = "Lake"
node shore Attribute.SplineDistance
  in points = scattered.points
  in spline = lake.spline
  in name = "shore"
node reeds Filter.Attribute
  in points = shore.points
  in name = "shore"
  in above = -2
  in below = 1
```

`Sample.InsideSpline` fills a closed one with points, for the lilies.

## Terrain and foliage

On a [terrain](Terrain.md), three nodes read it directly, with no physics and so much faster than
`Transform.ProjectToGround`:

| Node | |
|---|---|
| `Source.Terrain` | rows of points on the ground, over the part of the volume that has terrain |
| `Transform.ProjectToTerrain` | puts points on the ground, however far above or below |
| `Attribute.TerrainLayer` | how much of a painted layer is at each point, 0 to 1 |

`Output.Foliage` plants [foliage](Foliage.md) instead of entities: what to use for grass by the
thousand. **Grass where the grass layer is painted**:

```
node ground Source.Terrain
  in spacing = 0.5
node painted Attribute.TerrainLayer
  in points = ground.points
  in layer = 1
  in name = "grass"
node there Filter.Attribute
  in points = painted.points
  in name = "grass"
  in above = 0.5
node vary Transform.Randomise
  in points = there.points
  in yaw = 0 360
node plant Output.Foliage
  in points = vary.points
  in foliage = "foliage/meadow.swfoliage"
  in type = "grass"   # models/grass.glb
```

The scene needs an entity with a `Foliage` showing that file, and the file a type with that model.
Foliage stands upright, so a point's lean is lost.

What a volume plants goes in a file of its own, `foliage/meadow.<volume id>.instances`, which the
`.swfoliage` names on a line marked `generated`. **Paint** and **Erase** never change it, and
generating never changes what you painted. **Clear**, or deleting the volume, takes the file and its
line away when you save. **Window > Foliage** lists what's generated and by which volume.

**When the ground changes.** Sculpting under a volume that reads it puts the volume out of date, and
so does painting under one with `Attribute.TerrainLayer`. **Window > Terrain** then has **Regenerate
(3 volumes)**. To have it done after every stroke, turn on **Regenerate procedural volumes after
sculpting** in File > Preferences (`pcg_regenerate_after_sculpt`, off by default). Undoing the stroke
makes the volumes right again by itself.

**Cutting a road.** `Terrain.FlattenAlong` levels the ground across a spline to the spline's height,
over its width, and eases back to the old ground over `falloff` metres. Generating never touches the
terrain: press **Apply to terrain** on the volume, then **Generate**. It's one undo step. Applying
again works from the ground as it is now, so the eased edge gets a little steeper each time.

| Command | |
|---|---|
| `player --pcg-bake --apply-terrain` | levels the ground first, as **Apply to terrain** does, and saves it |
| `player --foliage-info file.swfoliage` | also lists the generated files and how many are in each |
| `player --check` | warns about foliage of a volume that's in none of the scenes |
| `player --pcg-clean --scene file` | removes that foliage too, where the scene shows it |

## Large volumes

A volume more than `cell_size` metres on a side (64 unless you change it) is made in cells: squares
of its floor, worked on side by side on all of the machine's cores. There's nothing to set up, and it
looks as if it had been made in one piece. Points near an edge see those across it, so `Sample.Poisson`
keeps its spacing there, `Filter.SelfPrune` finds overlaps, and distances to other points are right.

**Generating again runs only the cells that would come out differently**: those where something moved
under the points, where the ground was sculpted, and their neighbours if that changed what they see at
the edge. The log says "ran 2 of 64 cells". The result is exactly what running all of them gives.
Another seed, size, graph or param runs every cell.

What the cells made is kept beside the scene in `<scene>.pcgcache`. It only saves time: delete it
whenever you like, and leave it out of version control (new projects' `.gitignore` does). Packages
don't take it.

- Another `cell_size` gives another arrangement, as another seed does. Larger cells run again less
  precisely; smaller ones have more edges to look across.
- Spacings and overlapping objects can be up to a quarter of a cell wide, and distances in
  `Filter.DistanceTo` up to a whole one. When one is too large the graph says to use a larger `cell_size`.
  `Attribute.Distance` counts points farther than a cell away as none.
- `Set.Count` needs every point at once, and so may a game's own nodes. A graph that uses one on a
  cell's points runs in one piece, and `--pcg-bake` says which node it was. A node of yours that treats
  [each point by itself](#your-own-nodes) can say so.
- At most 4096 cells.

## At play

With `mode` set to `at_play`, a volume is filled when the level starts instead of in the editor, so
that a level can have different crates, rocks and clutter each time you change its seed. It's for
dressing a level you laid out. It doesn't lay out levels: nothing checks that a player can still get
through, so keep doorways clear with `Filter.DistanceTo`.

- **The seed** is the level's, in the level catalog: tick **Seed** in **Project > Levels**, or write
  `seed 42` in its block ([Levels.md](Levels.md)). Each volume adds its own `seed`, so two of them
  differ. Without a level seed, the volume's own is all there is. The same seed gives the same level.
- **It happens behind the loading screen**, before the game's own start code, so physics, navigation
  and the game find everything there. The log says how long it took, as do `--load-report`
  (`phases_ms.generate`, part of `start`), the Start column of **Window > Resource residency** and
  `--perf-run`'s list of loads. Props with colliders change the ground agents walk on, so a level with
  a baked navigation mesh makes a new one as it starts.
- **Saves leave it out.** Loading one makes it again from the same seed, so nothing is there twice, and
  what a player moved or broke is back as it was. Things that have to be remembered should be baked.
- **Online**, the host and every player make the same from the same seed and content, and nothing is
  sent. So the prefabs can't have a `NetworkObject`: `--check` and the Inspector say so, and Play leaves
  such a volume empty with an error in the log. Everyone needs the same level catalog.
- `Output.Foliage` only works in baked volumes, and assets have to be named in the graph rather than in
  the volume's `params`, or packages would miss them.

The graph window's preview shows what the volume's own seed gives. `player --pcg-bake --dry-run` runs
these volumes too.

## Same seed, same result

Generating the same volume again gives the same scene file to the byte, identities included, so
baked scenes make small diffs. Across machines the results agree to within a tenth of a
millimetre. What a node comes up with depends on the volume's seed, the node's place among the
graph's nodes, and each point's position:

- renaming a node or changing its other settings doesn't reshuffle it;
- adding or removing a node *above* others in the file does reshuffle those, so add new ones at the
  end when you want to keep what you have (wires can point either way).

Graphs read the scene without anything volumes made, so a volume never builds on its own last
result, and the order volumes are generated in doesn't matter.

## From the command line

```sh
build/bin/player --pcg Procedural/Rocks.swpcg --dump     # the compiled steps
build/bin/player --pcg-bake --dry-run                    # run every volume, change nothing
build/bin/player --pcg-bake --scene Scenes/pcg.swscene --volume Rocks --json out.json
build/bin/player --pcg-clean --scene Scenes/pcg.swscene  # remove what deleted volumes left
build/bin/player --pcg-schema docs/PcgNodes.md           # after changing nodes
```

`--pcg-bake` prints each node's points and time, and how many cells of a large volume ran. `--check` compiles every graph, and checks each
volume: its graph is there, its params exist, it has a `PersistentIdentity` (the editor gives it
one). It warns when a volume is out of date (its graph, the files that names, or its own settings
changed, or a spline it names; moving other things in the scene isn't noticed) and when generated entities have lost their
volume. It also checks every `Spline`: its points read, and a closed one has three or more.

## Your own nodes

A C++ function in your game's module, with its pins in the order it counts them:

```cpp
#include <Procedural/PcgNodes.h>
using namespace shockwave;

static bool lift(PcgCall& call) {
    PcgPointSet& out = call.output();
    out = call.points(0);
    for (PcgPoint& point : out.points) point.position.y += call.number(1);
    return true;   // or: return call.fail("why")
}
SW_PCG_NODE("Game", "Lift", lift, "Raises every point.",
            pcgNeeds("points", PcgType::Points), pcgIn("by", PcgType::Float, "1"), pcgOut("points"))
```

It's `Game.Lift` in the graph window, with a colour and a field for every pin, and in
`player --pcg-schema`. With no pins listed, it takes points and gives points. It goes and comes back
with the module on hot reload. `Games/Sample/Source/SampleGame.cpp` has one. A node keeps no state and
reads only its inputs and the context: several can run at once, away from the main thread. Engine code
that builds a description itself uses `registerPcgNode`.

For chance use `Pcg32(call.choice(point))` (`Procedural/Random.h`), never `rand()` or the standard
library's distributions: those differ between machines.

Add `PcgCells::Each` to the list when what a node does to a point depends on nothing but that point and
the pins that aren't points. Then [large volumes](#large-volumes) that use it still run in cells.
Without it they run in one piece, which is always right and only slower.

## How it's built

`Source/Runtime/Procedural` depends only on Engine. `parsePcg` reads the file, `compilePcg` checks it
and orders the nodes, `executePcg` runs them and returns a list of spawns, and `bakePcgVolume` puts
that in the world. Physics reaches it as a ray callback that
`GameFramework/PcgBake.h` installs, from a physics world built for the occasion.
A volume in cells goes through `PcgCells.cpp`: each node runs for all the cells before the next node
starts, and nodes that keep points apart take the cells in four turns, so that no two that touch run
together. `generatePcgAtPlay` is what `PlaySession` calls for `at_play` volumes.
A graph used as a node is put in place of it when compiling, so nothing that runs knows about it.
Tests: `pcg`, `pcg_edit`, `pcg_library`, `pcg_cli`, `pcg_terrain_cli`,
`pcg_editor` and `graphics_pcg_terrain_render`; `hot_reload` for game nodes.
