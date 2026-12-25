# Procedural generation 2: a wood with a road through it

This time the ground has hills, and the rules work together: a road levels the land under it,
trees keep back from the road, grass grows only where grass is painted, and bushes gather round
the trees. Reshape the land and it all grows back to fit.

![A wood on hills, with a road through it](images/pcg-wood.jpg)

**You need** the [Outpost project](README.md#set-up-outpost) and the ideas from
[part 1](01-pcg-scatter.md). It takes about 40 minutes.

## 1. Land

A terrain is a grid of heights, with up to four materials painted over it. In the editor,
**Window > Terrain** makes one and has the brushes: Raise, Lower, Smooth, Flatten and Paint. Do try
them. So that your picture matches this page, though, start from the hills in the engine's folder:

<!-- tutorial: run expect "129" -->
```sh
mkdir -p "$GAME/Content/terrain" "$GAME/Content/materials" "$GAME/Content/models" "$GAME/Content/foliage"
build/bin/player --terrain-import docs/Tutorials/files/hills.png \
    --output "$GAME/Content/terrain/hills.swterrain" --spacing 1 --height-range 0 20
cp docs/Tutorials/files/hills.weights.png "$GAME/Content/terrain/"
cp docs/Tutorials/files/grass.glb "$GAME/Content/models/"
build/bin/player --terrain-info "$GAME/Content/terrain/hills.swterrain"
```

That's 129 by 129 heights, a metre apart, from 0 to 20 m. Now two materials to paint it with:

<!-- tutorial: file Content/materials/grass.swmaterial -->
```text
swmaterial 1
base_color 0.07 0.11 0.03 1
roughness 0.95
```

<!-- tutorial: file Content/materials/dirt.swmaterial -->
```text
swmaterial 1
base_color 0.2 0.14 0.08 1
roughness 0.95
```

And the terrain's own file, which says which layer is which. Layer 0 is grass and layer 1 is dirt.
Remember those numbers: a rule will ask for them.

<!-- tutorial: file Content/terrain/hills.swterrain -->
```text
swterrain 2
samples 129
spacing 1
height_range 0 20
heights "terrain/hills.r16"
layer 0 "materials/grass.swmaterial" 4
layer 1 "materials/dirt.swmaterial" 4
weights "terrain/hills.weights.png"
```

## 2. Somewhere for the grass to live

Thousands of tufts of grass would be far too many entities. *Foliage* is made for this: one file
with every tuft in it, drawn in a few large batches. You name the kinds of plant, and leave the
planting to the graph:

<!-- tutorial: file Content/foliage/meadow.swfoliage -->
```text
swfoliage 1
instances "foliage/meadow.instances"
type "models/grass.glb"
  distance 90
  fade 30
  shadows false
  wind 0.15
```

<!-- tutorial: run -->
```sh
touch "$GAME/Content/foliage/meadow.instances"
```

`distance` is how far away it's still drawn, `fade` thins it out before that, and `wind` is how much
it sways. (**Window > Foliage** makes these two files, and paints by hand if you want a tuft in one
exact spot.)

## 3. The scene

Save this as `Scenes/wood.swscene`:

<!-- tutorial: file Scenes/wood.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.5 0.6 0.75 1
    ground_color 0.2 0.18 0.14 1
    ambient_intensity 0.55
    shadow_distance 90
end

entity "Sun"
  Transform
    rotation -35 50 0
  Light
    type Directional
    color 1 0.88 0.7 1
    intensity 3
end

entity "Camera"
  Transform
    position 7 19 58
    rotation -19 4 0
  Camera
    fov 55
    primary 1
end

entity "Hills"
  Transform
    position -64 0 -64
  Terrain
    asset "terrain/hills.swterrain"
  RigidBody
    motion Static
  Collider
    shape Terrain
end

entity "Meadow"
  Transform
  Foliage
    asset "foliage/meadow.swfoliage"
end

entity "Road"
  Transform
  Spline
    points "6 5 -63; -6 7 -30; 8 9 0; -4 6.5 32; 4 6 63"
    width 5
end

entity "Wood"
  Transform
    position 0 10 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7a03"
  PcgVolume
    graph "Procedural/Wood.swpcg"
    half_extents 62 12 62
    seed 3
end
```

The terrain's corner sits at its entity's position, so `-64 0 -64` puts its middle at the origin.
Look at the Road's points: they have heights too. Those are the heights the road wants.

## 4. A graph to use twice

Trees and bushes need the same steps: spread, drop to the ground, stay off steep parts, stay off the
road. Write that once, as a graph with *inputs* and an *output*:

<!-- tutorial: file Content/Procedural/Planting.swpcg -->
```text
shockwave_pcg 1
# Places to plant something on a terrain: spread out, not too steep, and off the road.
# Not for a volume of its own: use it as a node.

param spacing Float 4   # metres between plants, at least
param steepest Float 28   # degrees
param clearance Float 5   # metres from the middle of the road

input area Points   # what to fill
input road Spline   # what to stay off
output points Points = clear.points

node spread Sample.Poisson
  in points = area
  in spacing = spacing

node ground Transform.ProjectToTerrain
  in points = spread.points
  in align = true

node gentle Filter.Slope
  in points = ground.points
  in max_degrees = steepest

node clear Filter.NearSpline
  in points = gentle.points
  in spline = road
  in min = clearance
```

An `input` is a pin that has to be connected, a `param` is a pin with a default, and an `output` is
what comes out. `Transform.ProjectToTerrain` does what `ProjectToGround` did, but reads the heights
directly. It's much faster, and it sees only terrain, never the roof of a shed.

## 5. The wood

<!-- tutorial: file Content/Procedural/Wood.swpcg -->
```text
shockwave_pcg 1
# A wood on terrain, with a road through it.

param tree_spacing Float 5 range 2 15   # metres between trees, at least
param verge Float 5 range 2 15   # metres from the middle of the road to the first tree
param tree Asset "Procedural/Library/Placeholders/Tree.swprefab"
param bush Asset "Procedural/Library/Placeholders/Bush.swprefab"

node area Source.Volume

node road Source.Spline
  in entity = "Road"

node level Terrain.FlattenAlong
  in spline = road.spline
  in falloff = 7

# Trees, standing straight whatever the slope.
node trees Graph "Procedural/Planting.swpcg"
  in area = area.points
  in road = road.spline
  in spacing = tree_spacing
  in clearance = verge

node upright Transform.AlignTo
  in points = trees.points

node tree_sizes Transform.Randomise
  in points = upright.points
  in yaw = 0 360
  in scale = 0.8 1.6

node plant_trees Output.Prefab
  in points = tree_sizes.points
  in prefab = tree

# Bushes: not against a trunk, and not far from one.
node bushes Graph "Procedural/Planting.swpcg"
  in area = area.points
  in road = road.spline
  in spacing = 3
  in clearance = 4

node by_trees Filter.DistanceTo
  in points = bushes.points
  in others = trees.points
  in min = 1.5
  in max = 3

node bush_sizes Transform.Randomise
  in points = by_trees.points
  in yaw = 0 360
  in scale = 0.6 1.2

node plant_bushes Output.Prefab
  in points = bush_sizes.points
  in prefab = bush

# Grass, wherever layer 0 is painted.
node grid Source.Terrain
  in spacing = 0.8

node painted Attribute.TerrainLayer
  in points = grid.points
  in layer = 0
  in name = "grass"

node green Filter.Attribute
  in points = painted.points
  in name = "grass"
  in above = 0.6

node loose Transform.Randomise
  in points = green.points
  in offset = -0.35 0 -0.35 0.35 0 0.35
  in yaw = 0 360
  in scale = 0.7 1.4

node settle Transform.ProjectToTerrain
  in points = loose.points

node sow Output.Foliage
  in points = settle.points
  in foliage = "foliage/meadow.swfoliage"
  in type = "grass"
```

It's the longest graph so far, and it's three short ones side by side. The new ideas:

- **Planting is used twice**, as `trees` and as `bushes`, with different numbers. The two don't
  land on the same spots, because chance depends on the node.
- **`by_trees` reads another branch.** Bushes keep 1.5 to 3 m from the nearest tree, so they
  gather at the wood's feet. Rules about each other are what make it look grown.
- **`grid` starts in tidy rows** and `loose` nudges each tuft up to 35 cm, then `settle` puts it back
  on the ground, since its new spot has another height. For a fine, even cover that's cheaper than
  Poisson.
- **`level` makes no points at all.** It's a request to reshape the ground, and it's special: read on.

## 6. Cut the road, then grow

Generating never touches your terrain, because you may have sculpted it by hand. So there are two
buttons on the volume: **Apply to terrain** levels the ground along the road, and **Generate** grows
the wood. From the command line it's one:

<!-- tutorial: run expect "levelled terrain/hills.swterrain" -->
```sh
build/bin/player "$GAME" --pcg-bake --apply-terrain --scene "$GAME/Scenes/wood.swscene"
```

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player "$GAME" --foliage-info "$GAME/Content/foliage/meadow.swfoliage"
build/bin/player "$GAME" --check "$GAME/Scenes/wood.swscene"
```

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/wood.swscene" --screenshot wood.png --size 1280x720
```

Trees and bushes are entities you can select, move and delete. The grass is in a file of the volume's
own, beside `meadow.instances`, so what you paint by hand is never touched.

> **Apply to terrain** works from the ground as it is now, so pressing it again steepens the road's
> edges a little more. When you move the road, undo first (it's one step), then apply again.

## 7. Work like this every day

This is the loop worth getting used to, in the editor:

1. Open **Window > Procedural graphs** on `Wood` with **Wood** selected. Boxes in the viewport show
   what would be placed.
2. Drag one of the Road's points. The wood parts for it as you drag.
3. Sculpt a hill. **Window > Terrain** says **Regenerate (1 volume)**: press it.
4. Look at **Time** in the graph window. The slowest node is at the top.

The volume is 124 m wide, more than its `cell_size` of 64, so it's made in cells: squares worked on
side by side. After a small change only the cells it touches run again. You don't set anything up,
but it's why a big wood doesn't take longer and longer to edit.

> **Try it**
> - **A glade.** Add a sphere called `Glade`, a `Source.Entities` node with that tag, and a
>   `Filter.DistanceTo` with `min = 12` between `trees` and `upright`.
> - **Older trees deep in the wood.** `Attribute.SplineDistance` writes how far a point is from the
>   road. `Attribute.Remap` it to 0 to 1, `Attribute.ToDensity`, then `Filter.Density` for fewer
>   trees by the road and more behind.
> - **Kerb stones.** `Sample.AlongSpline` with `offset = 3`, once more with `-3`, `Set.Merge`,
>   `ProjectToTerrain`, and a prefab.

## What you know now

- Terrain nodes read heights and paint directly: fast, and they follow your brush.
- Grass by the thousand goes to `Output.Foliage`. Things a player bumps into are prefabs.
- A graph with inputs and an output is a node in others. Change it once, and every user follows.
- Branches can read each other. That's where it stops looking random and starts looking grown.
- The ground changes only when you say so.

Next: [a yard that's different every time](03-pcg-at-play.md). More about splines, terrain and
large volumes is in [Procedural.md](../Procedural.md), [Terrain.md](../Terrain.md) and
[Foliage.md](../Foliage.md).
