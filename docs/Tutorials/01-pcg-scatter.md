# Procedural generation 1: a field of rocks

You'll fill a field with rocks that lie on the ground, gather in clumps, stay off a steep bank
and keep clear of a tower and a path. You won't place one of them by hand, and when you move the
tower they'll make room for it.

![The finished field, with rocks in clumps and a fence along the path](images/pcg-field.jpg)

**You need** the [Outpost project](README.md#set-up-outpost). It takes about 30 minutes.

## The idea

You write down *rules* and the engine does the placing. Three words come up all the time:

- A **graph** holds the rules. It's a list of steps, called nodes, in a `.swpcg` file.
- A **volume** is a box in a scene that says "use this graph, here".
- **Points** are what flows through the graph. A point is a place where something might go: it
  has a position, a turn, a size and any numbers you attach to it.

Nearly every graph has the same shape: make too many points, throw most of them away, vary the
ones that are left, and put something at each. Keep that in mind and the rest is detail.

## 1. A place to work in

A flat field, a bank along one side, a tower and a path. Save this as `Scenes/field.swscene`:

<!-- tutorial: file Scenes/field.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.5 0.6 0.75 1
    ground_color 0.22 0.19 0.15 1
    ambient_intensity 0.5
    shadow_distance 70
end

entity "Sun"
  Transform
    rotation -42 35 0
  Light
    type Directional
    color 1 0.92 0.8 1
    intensity 2.4
end

entity "Camera"
  Transform
    position 0 15 25
    rotation -34 0 0
  Camera
    fov 55
    primary 1
end

entity "Field"
  Transform
    position 0 -0.5 0
    scale 40 1 40
  MeshRenderer
    mesh cube
    texture white
    tint 0.13 0.17 0.07 1
    roughness 0.95
  Collider
    shape Box
end

entity "Bank"
  Transform
    position -15 1.6 0
    rotation 0 0 -40
    scale 12 1 40
  MeshRenderer
    mesh cube
    texture white
    tint 0.2 0.15 0.09 1
    roughness 0.95
  Collider
    shape Box
end

entity "Tower"
  Transform
    position 5 3 -5
    scale 3 6 3
  MeshRenderer
    mesh cube
    texture white
    tint 0.4 0.36 0.3 1
    roughness 0.8
  Collider
    shape Box
end

entity "Path"
  Transform
  Spline
    points "14 0 18; 7 0 8; -3 0 2; -4 0 -8; 3 0 -18"
    width 3
end

entity "Rocks"
  Transform
    position 0 2 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7a01"
  PcgVolume
    graph "Procedural/Field.swpcg"
    half_extents 18 4 18
    seed 1
end
```

What's new here is the last two entities:

- **Path** has a `Spline`, a curve through five points. Nothing draws it in the game. It's a
  guide for graphs to follow.
- **Rocks** has a `PcgVolume`. Its box reaches `half_extents` metres each way from the middle,
  so it's 36 by 8 by 36 m. The `PersistentIdentity` is how the volume knows which things it made.

**In the editor** you'd use **+ Add > Spline** and **+ Add > Procedural volume**, which give
them what they need.

## 2. The smallest graph that does something

Save this as `Content/Procedural/Field.swpcg`:

<!-- tutorial: file Content/Procedural/Field.swpcg -->
```text
shockwave_pcg 1

node area Source.Volume

node scatter Sample.Poisson
  in points = area.points
  in spacing = 2

node place Output.Prefab
  in points = scatter.points
  in prefab = "Procedural/Library/Placeholders/Rock.swprefab"
```

Read it from the top:

1. `area` is one point as big as the volume.
2. `scatter` fills that with points, none closer than 2 m to another. That's what *Poisson*
   means here: random, without piles or bald spots.
3. `place` puts a rock at each. The placeholder rock came with your project.

`in points = area.points` is a wire: this node's `points` come from `area`'s `points`.

Now run it:

<!-- tutorial: run expect "scatter +Sample.Poisson +[0-9]+ points" -->
```sh
build/bin/player "$GAME" --pcg-bake --scene "$GAME/Scenes/field.swscene"
```

You get each node with its points and its time. In the editor, select **Rocks** and press
**Generate** in the Inspector instead. Take a look:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/field.swscene" --screenshot field.png --size 960x540
```

![Rocks hanging in the air](images/pcg-step2.jpg)

The rocks float! That's right, so far: the points are at the volume's middle height, and nobody
told them about the ground.

> **Generate as often as you like.** The volume replaces what it made last time and nothing else.
> The rocks are ordinary entities, saved in the scene, so the game doesn't run the graph when it
> starts.

## 3. Down to the ground, and off the bank

Two nodes go between `scatter` and `place`:

<!-- tutorial: file Content/Procedural/Field.swpcg -->
```text
shockwave_pcg 1

node area Source.Volume

node scatter Sample.Poisson
  in points = area.points
  in spacing = 2

node ground Transform.ProjectToGround
  in points = scatter.points
  in align = true

node flat Filter.Slope
  in points = ground.points
  in max_degrees = 25

node place Output.Prefab
  in points = flat.points
  in prefab = "Procedural/Library/Placeholders/Rock.swprefab"
```

- `ground` drops every point onto the first collider below it. `align` also tilts the point to
  match what it landed on.
- `flat` reads that tilt and keeps only points on ground that leans 25 degrees or less. The bank
  leans 40, so its rocks go.

That's why `align` matters even though rocks could stand upright: without it every point is
level, and a slope filter has nothing to filter.

<!-- tutorial: run expect "flat +Filter.Slope" -->
```sh
build/bin/player "$GAME" --pcg-bake --scene "$GAME/Scenes/field.swscene"
```

Compare the points of `ground` and `flat` in the output. The difference is what stood on the bank.

> **Try it in the graph window.** Open **Window > Procedural graphs**, pick `Field`, and click
> `ground`, then `flat`. The viewport shows the points of the node you clicked, so you can see
> the bank empty. Now drag `max_degrees` up to 50 and watch them come back. This is how you find
> out why something isn't where you expect it: click along the wires until the points go missing.

## 4. Clumps

Real rocks aren't spread evenly. You want places with many and places with none, and that's what
noise is for: a smooth, random landscape of numbers from 0 to 1.

Add these after `flat`:

```text
node patches Attribute.Noise
  in points = flat.points
  in name = "patch"
  in frequency = 0.09

node clumps Filter.Attribute
  in points = patches.points
  in name = "patch"
  in above = 0.5
```

`patches` reads the noise where each point is and writes it on the point, as a number called
`patch`. `clumps` keeps the points where it's 0.5 or more. That pair, *write a number, then use
it*, is how most interesting rules are made. The name is yours to choose.

`frequency` is how many bumps there are to the metre: 0.09 is one about every 11 m.

## 5. Room for the tower and the path

Two more, after `clumps`:

```text
node towers Source.Entities
  in tag = "Tower"

node away Filter.DistanceTo
  in points = clumps.points
  in others = towers.points
  in min = 4
  in flat = true

node path Source.Spline
  in entity = "Path"

node off_path Filter.NearSpline
  in points = away.points
  in spline = path.spline
  in min = 2
```

- `towers` is a point for every entity whose name starts with `Tower`, and `away` keeps points at
  least 4 m from the nearest. `flat = true` measures across the ground. Without it the height of
  the tower's middle would count too.
- `path` picks up the curve by its entity's name, and `off_path` keeps points at least 2 m from
  it. The path is 3 m wide, so that leaves half a metre of verge.

Add another entity called `Tower 2` and it gets its space too, with no change to the graph.

## 6. No two alike

Last, turn and scale the rocks, and mix in some smaller stones. This is the finished graph, with
its most useful numbers moved to the top:

<!-- tutorial: file Content/Procedural/Field.swpcg -->
```text
shockwave_pcg 1
# Rocks in clumps on gentle ground, clear of towers and of the path.

param spacing Float 1.6 range 0.8 6   # metres between rocks, at least
param bare Float 0.5 range 0 1   # how much of the field is left empty
param tower_room Float 4 range 0 12   # metres kept free round a tower
param rock Asset "Procedural/Library/Placeholders/Rock.swprefab"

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

node patches Attribute.Noise
  in points = flat.points
  in name = "patch"
  in frequency = 0.09

node clumps Filter.Attribute
  in points = patches.points
  in name = "patch"
  in above = bare

node towers Source.Entities
  in tag = "Tower"

node away Filter.DistanceTo
  in points = clumps.points
  in others = towers.points
  in min = tower_room
  in flat = true

node path Source.Spline
  in entity = "Path"

node off_path Filter.NearSpline
  in points = away.points
  in spline = path.spline
  in min = 2

node vary Transform.Randomise
  in points = off_path.points
  in yaw = 0 360
  in scale = 0.5 1.5

node place Output.Prefab
  in points = vary.points
  in prefab = rock
  in weight = 2
  in prefab_2 = "Procedural/Library/Placeholders/Pebble.swprefab"
  in weight_2 = 3
```

- `vary` takes two values for `yaw` and `scale`: from and to. Each point gets its own.
- `place` picks between two prefabs. The weights are 2 and 3, so about two in five are rocks.
- A `param` is a number with a name. `in spacing = spacing` uses it. `range` gives it a slider.

<!-- tutorial: run expect "vary +Transform.Randomise" -->
```sh
build/bin/player "$GAME" --pcg-bake --scene "$GAME/Scenes/field.swscene"
build/bin/player "$GAME" --check "$GAME/Scenes/field.swscene"
```

That's the picture at the top of the page, all but the fence.

## 7. One graph, many places

Params are for the volumes. Select **Rocks** in the editor and they're in the Inspector, under the
graph: drag `bare` to 0.2, press **Generate**, and this field fills up while the graph stays as it
was. The volume keeps only what it changed:

```text
    params "bare=0.2"
```

And `seed` is the volume's own: another number, another arrangement by the same rules. So one good
graph dresses a whole level, a volume at a time.

> **Try it**
> - Move the tower and press **Generate**. The rocks close in where it was and open up where it is.
> - Change the volume's `seed` until you like what you see. That's not cheating. It's the job.
> - Point `rock` at a prefab of your own. Its origin should be on the ground.
> - Select **Path**, press **Points** and drag one. With the graph window open the rocks follow.

## 8. A fence, for free

You don't have to write every graph. New projects have a small library in
`Content/Procedural/Library`, and `Fence` puts sections along any spline. Add this to the end of
the scene (in the editor: drag `Fence` from Content into the viewport and set `path` to `Path`):

<!-- tutorial: run expect "Fence: [0-9]+ spawns" -->
```sh
cat >> "$GAME/Scenes/field.swscene" <<'END'

entity "Fence"
  Transform
    position 0 2 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7a02"
  PcgVolume
    graph "Procedural/Library/Fence.swpcg"
    half_extents 18 4 18
    params "path=\"Path\""
end
END
build/bin/player "$GAME" --pcg-bake --scene "$GAME/Scenes/field.swscene" --volume Fence
```

The path has become a fence line, and the rocks were already keeping clear of it. Now open `Fence.swpcg` and see that you can read all of it: a
spline, posts along it, the ground, a prefab.

## What you know now

- Make points, throw some away, vary the rest, place something.
- `Source` nodes read the scene, so your rules can depend on what's really there.
- Write a number on the points, then filter by it.
- Click a node to see its points. Look for the wire where they go missing.
- Params make one graph useful in many places.

**When it doesn't work**

| You see | Usually |
|---|---|
| Nothing at all | the volume isn't over the ground, or a filter threw everything away: click along the wires |
| Things in the air | no `Transform.ProjectToGround` |
| `ProjectToGround` has 0 points | the ground has no `Collider` |
| "out of date" in the Inspector | the graph or the volume changed since you generated: press **Generate** |
| Everything reshuffled after an edit | you put a new node above others; add new ones at the end of the file |

Next: [a wood with a road through it](02-pcg-world.md). Every node is listed in
[PcgNodes.md](../PcgNodes.md), and [Procedural.md](../Procedural.md) is the full guide.
