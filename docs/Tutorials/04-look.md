# The look of a place: a lake at dusk

You'll take the wood from the [second PCG tutorial](02-pcg-world.md) and turn it from a sunny model
into an evening somewhere: a lake in the hollow, mist over the water, warm low light, and a stone that
glows with a material you wire up yourself.

![The lake at dusk](images/look-lake.jpg)

**You need** Outpost with the wood from [PCG 2](02-pcg-world.md) in it. It takes about 30 minutes.

## 1. Water

Water is a material. Any flat mesh with it becomes a lake: it shows how deep it is, ripples, reflects
the sky and foams along the shore.

<!-- tutorial: file Content/materials/lake.swmaterial -->
```text
swmaterial 1
family water
water_shallow_color 0.08 0.22 0.18
water_deep_color 0.01 0.04 0.06
water_depth_fade 3
water_clarity 4
texture water_normal "textures/ripples.png"
water_ripple_scale 4
water_ripple_speed 0.2
water_foam_distance 0.25
```

`depth_fade` is how many metres of water it takes to go from the shallow colour to the deep one, and
`clarity` is how far you see through it. `water_normal` is a picture of small waves, which slides over the surface
twice in different directions. Put a plane with this material over the hollow (in the editor:
**Create > Water plane**, then its material):

<!-- tutorial: run -->
```sh
mkdir -p "$GAME/Content/textures"
cp docs/Tutorials/files/ripples.png "$GAME/Content/textures/"
cat >> "$GAME/Scenes/wood.swscene" <<'END'

entity "Lake"
  Transform
    position -34 3.4 22
    scale 48 1 48
  MeshRenderer
    mesh floor
    material "materials/lake.swmaterial"
end

entity "Lake camera"
  Transform
    position -14 13 42
    rotation -20 47 0
  Camera
    fov 60
    primary 0
end
END
```

The plane is a square, and that's fine: the hills hide its corners.

## 2. Tell the wood about it

Some trees are standing in the lake now. You could delete them, but then you'd delete them again after
every **Generate**. Give the planting graph one more rule instead: nothing below the shore.

<!-- tutorial: run expect "wrote Scenes/wood.swscene" -->
```sh
sed -i.bak 's/= clear.points/= dry.points/' "$GAME/Content/Procedural/Planting.swpcg"
rm "$GAME/Content/Procedural/Planting.swpcg.bak"
cat >> "$GAME/Content/Procedural/Planting.swpcg" <<'END'

node dry Filter.Height
  in points = clear.points
  in min = 4
END
build/bin/player "$GAME" --pcg-bake --scene "$GAME/Scenes/wood.swscene"
```

One edit, and trees and bushes both obey, because they both use `Planting`.

## 3. Evening

The sun first. Low and orange, with a sky that has gone quiet. In the editor, turn the Sun and pick
its colour by eye. As text, these are the values here:

<!-- tutorial: run -->
```sh
python3 - "$GAME/Scenes/wood.swscene" <<'END'
import sys
path = sys.argv[1]
text = open(path).read()
for old, new in (("rotation -35 50 0", "rotation -11 -128 0"), ("color 1 0.88 0.7 1", "color 1 0.55 0.28 1"),
                 ("sky_color 0.5 0.6 0.75 1", "sky_color 0.36 0.33 0.42 1"),
                 ("ambient_intensity 0.55", "ambient_intensity 0.4")):
    assert text.count(old) == 1, old
    text = text.replace(old, new)
open(path, "w", newline="\n").write(text)
END
```

Then the air. A *postprocess profile* holds everything about the picture that isn't an object: how
bright it's exposed, its fog, its colours, what's in focus.

<!-- tutorial: file Content/postprocess/dusk.swpostprocess -->
```text
swpostprocess 1
exposure 0.5
bloom_intensity 0.08
fog_density 0.03
fog_base_height 3.5
fog_height_falloff 0.35
fog_color 0.3 0.26 0.32
fog_anisotropy 0.6
```

- `fog_height_falloff` makes the mist lie on the water: at the lake's height it's thickest, and a few
  metres up it's nearly gone.
- `fog_anisotropy` above 0 makes it glow when you look towards the sun.

A profile does nothing until a volume uses it. An *unbounded* one is the whole level's look:

<!-- tutorial: run expect "0 problems" -->
```sh
cat >> "$GAME/Scenes/wood.swscene" <<'END'

entity "Dusk"
  PostProcessVolume
    profile "postprocess/dusk.swpostprocess"
    unbounded 1
end
END
build/bin/player --postprocess-info "$GAME/Content/postprocess/dusk.swpostprocess"
build/bin/player "$GAME" --check "$GAME/Scenes/wood.swscene"
```

A bounded one, a box with a `blend_distance`, changes the look as the camera walks in: a blue cave, a
hot workshop. Higher `priority` wins where they overlap.

> **Leave the profile open in a text editor while the game runs.** Save, and half a second later you
> see it. Nothing teaches fog faster.

## 4. A stone that glows

Materials have numbers and textures. A *material graph* works them out instead, for every pixel, and
can use the time. This one makes light drift up through a stone:

<!-- tutorial: file Content/materials/rune.swmatgraph -->
```text
swmatgraph 1
node at world_position
node axes split x=at
node clock time
node drift multiply a=clock b=0.35
node rising subtract a=axes.g b=drift
node spot combine r=axes.r g=rising
node fine multiply a=spot.rg b=2.6
node cloud noise uv=fine
node veins power a=cloud b=5
node glow param glow 0.5 3.2 4.5
node light multiply a=glow b=veins
output emissive light
```

Follow it from the end: what comes out is a colour, `glow`, times how bright the `veins` are here. The
veins are noise with its dark parts pushed down, by raising it to a power. The noise is read at a spot
that slides with the clock, and that's what makes it move.

`glow` is a `param`, so each material that uses the graph can pick its own colour:

<!-- tutorial: file Content/materials/rune.swmaterial -->
```text
swmaterial 1
graph "materials/rune.swmatgraph"
graph_param glow 0.5 3.2 4.5
base_color 0.05 0.055 0.06 1
roughness 0.6
```

Check it, and stand two in the shallows:

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player --material-graph "$GAME/Content/materials/rune.swmatgraph"
cat >> "$GAME/Scenes/wood.swscene" <<'END'

entity "Rune stone"
  Transform
    position -24 4.6 24
    rotation 0 20 6
    scale 1 4 0.7
  MeshRenderer
    mesh cube
    material "materials/rune.swmaterial"
end

entity "Rune stone 2"
  Transform
    position -26.5 3.8 27.5
    rotation 4 50 -8
    scale 0.8 3.4 0.6
  MeshRenderer
    mesh cube
    material "materials/rune.swmaterial"
end

entity "Rune light"
  Transform
    position -23.8 6 27
  Light
    type Point
    color 0.3 0.8 1 1
    intensity 6
    range 12
end
END
build/bin/player "$GAME" --check "$GAME/Scenes/wood.swscene"
```

A glowing surface lights the eye but not its surroundings, so a real light stands beside it. Look from
the shore:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/wood.swscene" --camera "Lake camera" --screenshot lake.png
```

In the editor, double-click `rune.swmatgraph`: it's the same graph as nodes, with a preview sphere.
Wire `veins` into `roughness` and see what happens.

## 5. What it costs, and turning it off

Every one of these is a graphics setting a player can lower or switch off: `fog_quality`,
`water_quality`, `material_graphs`, `foliage_density`, and so on, in **Window > Graphics** or for one
run:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/wood.swscene" --graphics-set fog_quality=off
build/bin/player "$GAME" --scene "$GAME/Scenes/wood.swscene" --benchmark 5
```

`--benchmark` prints how long each part of the frame takes on your GPU, so you see what your mist is
worth.

> **Try it**
> - Depth of field: add `dof_focus_distance 14`, `dof_focus_range 4` and `dof_blur 8` to the profile.
> - Copy `dusk` to `night`: `exposure -1`, bluer fog, and a dim blue sun for a moon.
> - `fire_large` by the shore: a `ParticleEffect` entity with
>   `Effects/Library/fire_large.efkefc`. The mist catches its light if you put a point light in it.

## What you know now

- Water, glass, skin and hair are material families; the rest you can wire up in a graph.
- Fix the rule, not the result: one filter in the planting graph beats deleting trees.
- Exposure, fog and focus live in profiles, and volumes say where they apply.

More: [Water.md](../Water.md), [PostProcess.md](../PostProcess.md),
[MaterialGraph.md](../MaterialGraph.md) and [Graphics.md](../Graphics.md).
