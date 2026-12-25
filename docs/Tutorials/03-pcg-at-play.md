# Procedural generation 3: a yard that's different every time

So far everything was generated in the editor and saved. Now a storage yard fills itself when the
level starts, from a seed: one number, one yard, the same for everybody who has that number. The
crates are stacked by a node you write yourself, in about thirty lines of C++.

![Two yards from the same graph with different seeds](images/pcg-yard.jpg)

**You need** the [Outpost project](README.md#set-up-outpost) and the ideas from
[part 1](01-pcg-scatter.md). It takes about 30 minutes.

## 1. Baked or at play?

| | Baked (parts 1 and 2) | At play |
|---|---|---|
| Runs | in the editor, once | when the level starts, behind the loading screen |
| Result | saved in the scene; you can touch it up | made again each time from the seed |
| Costs the player | nothing | a little loading time |
| Good for | the world you designed | dressing that should differ between runs |

Bake unless you want it to differ. And let at-play volumes *dress* a level, not lay it out: nothing
checks that a player can still get through, so the rules have to keep the way clear.

## 2. The yard

Save this as `Scenes/yard.swscene`. The new line is `mode at_play`:

<!-- tutorial: file Scenes/yard.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.5 0.6 0.75 1
    ground_color 0.2 0.18 0.15 1
    ambient_intensity 0.5
    shadow_distance 50
end

entity "Sun"
  Transform
    rotation -45 -35 0
  Light
    type Directional
    color 1 0.92 0.8 1
    intensity 2.6
end

entity "Camera"
  Transform
    position 0 12 15
    rotation -42 0 0
  Camera
    fov 55
    primary 1
end

entity "Floor"
  Transform
    position 0 -0.25 0
    scale 24 0.5 18
  MeshRenderer
    mesh cube
    texture white
    tint 0.16 0.17 0.18 1
    roughness 0.9
  Collider
    shape Box
end

entity "Wall back"
  Transform
    position 0 1 -9
    scale 24 2 0.4
  MeshRenderer
    mesh cube
    texture white
    tint 0.36 0.33 0.29 1
  Collider
    shape Box
end

entity "Wall left"
  Transform
    position -12 1 0
    scale 0.4 2 18
  MeshRenderer
    mesh cube
    texture white
    tint 0.36 0.33 0.29 1
  Collider
    shape Box
end

entity "Wall right"
  Transform
    position 12 1 0
    scale 0.4 2 18
  MeshRenderer
    mesh cube
    texture white
    tint 0.36 0.33 0.29 1
  Collider
    shape Box
end

entity "Way through"
  Transform
  Spline
    points "-11 0 6; -3 0 3; 3 0 -3; 11 0 -5"
    width 3
end

entity "Crates"
  Transform
    position 0 2 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7a04"
  PcgVolume
    graph "Procedural/Yard.swpcg"
    half_extents 11.5 2 8.5
    mode at_play
end
```

**Way through** is a promise to the player: whatever the seed, nothing stands on that line.

## 3. The rules

<!-- tutorial: file Content/Procedural/Yard.swpcg -->
```text
shockwave_pcg 1
# Crates and cartons about a yard, off the way through it.

node area Source.Volume

node spread Sample.Poisson
  in points = area.points
  in spacing = 1.5

node ground Transform.ProjectToGround
  in points = spread.points

node on_floor Filter.Tag
  in points = ground.points
  in tag = "Floor"

node way Source.Spline
  in entity = "Way through"

node clear Filter.NearSpline
  in points = on_floor.points
  in spline = way.spline
  in min = 2

node some Filter.Density
  in points = clear.points
  in keep = 0.6

node turned Transform.Randomise
  in points = some.points
  in yaw = -12 12

node space Transform.SetBounds
  in points = turned.points
  in min = -0.45 0.05 -0.45
  in max = 0.45 0.8 0.45

node walls Source.Entities
  in tag = "Wall"

node off_walls Set.Difference
  in points = space.points
  in remove = walls.points

node kinds Set.Split
  in points = off_walls.points
  in fraction = 0.65

node crates Output.Prefab
  in points = kinds.a
  in prefab = "Procedural/Library/Placeholders/Crate.swprefab"

node cartons Output.Prefab
  in points = kinds.b
  in prefab = "Procedural/Library/Placeholders/Carton.swprefab"
```

Four nodes you haven't met:

- **`on_floor`** keeps points that landed on something called `Floor...`, so nothing ends up on top of
  a wall.
- **`some`** tosses a coin for each point: 60% stay. That's where the gaps come from.
- **`space`** gives each point a box, the room a crate needs, and **`off_walls`** drops the points whose
  box touches a wall.
- **`kinds`** deals the points into two sets. It could have been one output with two prefabs, as in
  part 1, but soon you'll do something to the crates alone.

Try it without playing:

<!-- tutorial: run expect "off_walls +Set.Difference" -->
```sh
build/bin/player "$GAME" --pcg-bake --dry-run --scene "$GAME/Scenes/yard.swscene"
```

`--dry-run` runs the graphs and changes nothing. In the editor the graph window's preview does the
same, and pressing Play fills the yard.

## 4. A seed for the level

The level's seed lives in the level catalog, a file that lists the game's levels. Two levels can
share a scene, so here are two yards:

<!-- tutorial: file Config/Levels.swlevels -->
```text
shockwave_levels 1
entry "yard-a"

level "yard-a"
  scene "Scenes/yard.swscene"
  kind gameplay
  seed 1
end

level "yard-b"
  scene "Scenes/yard.swscene"
  kind gameplay
  seed 2
end
```

Tell the project about it. In the editor, **Project > Levels** does both steps:

<!-- tutorial: run expect "0 problems" -->
```sh
echo 'levels "Config/Levels.swlevels"' >> "$GAME/Outpost.swproject"
build/bin/player "$GAME" --check "$GAME/Scenes/yard.swscene"
```

Now play both:

```sh
build/bin/player "$GAME" --level yard-a
build/bin/player "$GAME" --level yard-b
```

Two yards, one scene, one graph. Play `yard-a` again and it's exactly as you left it the first time:
random to look at, never by surprise. That's what makes it safe online, too. The host and every
player work out the same yard from the same seed, and nothing has to be sent.

## 5. A node of your own

The yard is flat. Crates want to be stacked, and no built-in node does that, so write one. Replace
`Source/Game.cpp`:

<!-- tutorial: file Source/Game.cpp -->
```cpp
#include <Procedural/PcgNodes.h>
#include <Procedural/Random.h>
#include <Shockwave/Game.h>

#include <vector>

using namespace shockwave;

namespace {
class Game final : public GameMode {};

// Puts up to `most` copies of each point on top of it, each `height` metres above the last.
bool stack(PcgCall& call) {
    const PcgPointSet& in = call.points(0);
    const int most = call.integer(1);
    const float height = call.number(2), chance = call.number(3);
    std::vector<uint32_t> from;   // which point each result copies...
    std::vector<int> level;       // ...and how high up its stack it is
    for (size_t i = 0; i < in.size(); ++i) {
        Pcg32 random(call.choice(in.points[i]));
        int top = 0;
        while (top < most && random.unit() < chance) ++top;
        for (int n = 0; n <= top; ++n) {
            from.push_back(static_cast<uint32_t>(i));
            level.push_back(n);
        }
    }
    PcgPointSet& out = call.output();
    out = in.pick(from);
    for (size_t i = 0; i < out.size(); ++i) {
        if (level[i] == 0) continue;
        PcgPoint& copy = out.points[i];
        copy.position.y += height * static_cast<float>(level[i]);
        copy.seed = call.pointSeed(copy.position);
    }
    return true;
}
SW_PCG_NODE("Game", "Stack", stack, "Puts copies of each point on top of it.", pcgNeeds("points", PcgType::Points),
            pcgIn("most", PcgType::Int, "2"), pcgIn("height", PcgType::Float, "0.8"),
            pcgIn("chance", PcgType::Float, "0.4"), pcgOut("points"))
}   // namespace

SW_GAME("outpost", Game)
```

- `call.points(0)`, `integer(1)`, `number(2)`: the pins, in the order `SW_PCG_NODE` lists them.
- `Pcg32 random(call.choice(point))` is the important line. It draws from the point's own seed, so the
  same yard gets the same stacks on every machine. `rand()` would break that promise.
- `in.pick(from)` copies points with everything they carry, their attributes too. A point may be
  picked more than once, which is just what a stack needs.
- Each copy gets a seed of its own, from where it is, so later nodes treat it as its own point.

Use it in the graph: add the new node at the end of `Yard.swpcg`, and give `crates` its points
instead of `kinds.a`:

<!-- tutorial: run -->
```sh
sed -i.bak 's/in points = kinds.a/in points = stacks.points/' "$GAME/Content/Procedural/Yard.swpcg"
rm "$GAME/Content/Procedural/Yard.swpcg.bak"
cat >> "$GAME/Content/Procedural/Yard.swpcg" <<'END'

node stacks Game.Stack
  in points = kinds.a
  in most = 2
  in chance = 0.45
END
```

Where a node is in the file doesn't matter to the wires. At the end it leaves the other nodes' luck
alone, so the yard you know keeps its places and only grows upwards.

Build and look:

<!-- tutorial: run expect "stacks +Game.Stack" -->
```sh
cmake --build build --target game_outpost -j4
build/bin/player "$GAME" --pcg-bake --dry-run --scene "$GAME/Scenes/yard.swscene"
```

With the editor open you don't even close it: the module reloads by itself, and `Game.Stack` is in the
graph window's list with your description on it.

> **Try it**
> - Stacks that lean: turn each copy a few degrees more than the one below, with
>   `copy.rotation = copy.rotation * glm::angleAxis(angle, glm::vec3(0, 1, 0))`.
> - Taller stacks by the walls: `Attribute.Distance` writes how far each point is from the walls. Read
>   it in your node with `in.attribute("wall")`.

## 6. Before you ship it

- Look at ten seeds, not one. Change `seed`, play, repeat. It's the odd ones that need a rule.
- `player --level yard-a --load-report` shows what generating costs, as `phases_ms.generate`.
- What an at-play volume makes isn't in save games. It's made again on loading, so a crate the player
  pushed is back where it was. Bake things that must be remembered.
- For online games, its prefabs can't have a `NetworkObject`. `--check` tells you.
- To turn a volume off, untick its `enabled`.

## What you know now

- `mode at_play` and a level `seed`: the same number, the same place, for everyone.
- Rules keep promises: a way through, clear walls.
- A node is a function from points to points, and the point's seed is where its luck comes from.

That's all three. You can now read any graph in [PcgNodes.md](../PcgNodes.md)'s language, and the
[full guide](../Procedural.md) will feel familiar.
