# Breaking things: a turret, some crates, a steel plate

You'll build a shooting range where wood splinters, steel sparks, and crates burst into pieces that tumble
away. A turret does the shooting, so you can sit back and tune how it feels.

![Crates breaking under fire](images/break.jpg)

**You need** the [Outpost project](README.md#set-up-outpost). It takes about 30 minutes.

## 1. Pieces

A thing that breaks needs a model of its pieces. For a simple convex shape, a crate, a pane or a pillar,
the engine cuts one for you:

<!-- tutorial: run expect "14 pieces" -->
```sh
mkdir -p "$GAME/Content/models" "$GAME/Content/Prefabs"
cp docs/Tutorials/files/crate.glb "$GAME/Content/models/"
build/bin/player --fracture "$GAME/Content/models/crate.glb" --pieces 14 --seed 3 \
    --output "$GAME/Content/models/crate-pieces.glb"
```

Another `--seed` cuts it differently. In the editor it's the **Fracture its model** button on a
`Destructible`. For anything with a hollow in it, make the pieces in Blender (its Cell Fracture add-on)
and export them as one `.glb`.

## 2. A crate you can use everywhere

Make it once, as a prefab:

<!-- tutorial: file Content/Prefabs/BreakableCrate.swprefab -->
```text
shockwave_prefab 1

entity "Breakable crate"
  Transform
  ModelRenderer
    model models/crate.glb
  RigidBody
    mass 20
  Collider
    shape Box
  PhysicsSurface
    surface "wood"
  Destructible
    health 60
    pieces models/crate-pieces.glb
    impulse 4
    piece_lifetime 8
end
```

`health` is how much it takes. `impulse` is how fast the pieces fly, in metres a second. They're only for
the eye: they fall and pile up, but they can't block a door or hurt anyone.

## 3. What a hit looks and sounds like

One table for the whole project says what each surface does when it's hit. Your project already has a
library of effects, so it's three lines:

<!-- tutorial: file Config/Surfaces.swsurfaces -->
```text
swsurfaces 1
surface default bundle Effects/Library/impact_concrete.swfx
surface wood bundle Effects/Library/impact_wood.swfx
surface metal bundle Effects/Library/impact_metal.swfx
```

A *bundle* is everything that belongs to one moment: particles, a flash, a sound, a mark on the wall, a
shake, even a noise that enemies hear. Open `impact_metal.swfx` in a text editor. It's short.

## 4. The turret's mind

<!-- tutorial: file Content/Circuits/Turret.swcircuit -->
```text
shockwave_circuit 1
# Sweeps from side to side and fires along its own forward (-Z) a few times a second.

var time Float 0
var wait Float 0
var broken Int 0

node tick Event.FixedTick

node clock Set.time
  exec tick.then
  in value = later.result

node later Math.Add
  in a = time
  in b = tick.dt

# Sweep: 16 degrees to each side, once in about 7 seconds.
node aim Component.Transform.Set.rotation
  exec clock.then
  in rotation = facing.result

node facing Rotation.AroundY
  in degrees = angle.result

node angle Math.Multiply
  in a = swing.result
  in b = 16

node swing Math.Sin
  in degrees = turn.result

node turn Math.Multiply
  in a = time
  in b = 50

# Fire when enough time has gone by.
node count Set.wait
  exec aim.then
  in value = waited.result

node waited Math.Add
  in a = wait
  in b = tick.dt

node ready Flow.Branch
  exec count.then
  in condition = enough.result

node enough Math.Greater
  in a = wait
  in b = 0.25

node reset Set.wait
  exec ready.true
  in value = 0

node flash Effect.PlayBundle
  exec reset.then
  in bundle = "Effects/Library/muzzle_rifle.swfx"
  in position = here.position
  in normal = forward.result
  in source = self

node here Component.Transform.Get

node forward Rotation.RotateVector
  in rotation = here.rotation
  in vector = 0 0 -1

# What did it hit?
node ray Physics.Raycast
  in origin = here.position
  in direction = forward.result
  in distance = 60

node hit Flow.Branch
  exec flash.then
  in condition = ray.hit

node mark Surface.Impact
  exec hit.true
  in point = ray.point
  in normal = ray.normal
  in receiver = ray.entity

node push Physics.AddImpulse
  exec mark.then
  in target = ray.entity
  in impulse = shove.result

node shove Vector.Scale
  in vector = forward.result
  in scale = 25

node hurt Destructible.Damage
  exec push.then
  in target = ray.entity
  in amount = 25
  in point = ray.point
  in direction = forward.result

node gone Flow.Branch
  exec hurt.then
  in condition = hurt.broke

node tally Set.broken
  exec gone.true
  in value = more.result

node more Math.AddInt
  in a = broken
  in b = 1

node say Debug.Print
  exec tally.then
  in text = line.result

node line Text.Append
  in a = "crates broken: "
  in b = number.result

node number Text.FromInt
  in value = broken
```

It's one line of white wire: *tick, sweep, wait, flash, look, mark, push, hurt, count.* The other nodes work
out values for it when they're asked. Open it in **Window > Circuits** and press **Arrange** to see that shape.

## 5. The range

<!-- tutorial: file Scenes/range.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.36 0.42 0.52 1
    ground_color 0.2 0.18 0.16 1
    ambient_intensity 0.5
    shadow_distance 40
end

entity "Sun"
  Transform
    rotation -38 40 0
  Light
    type Directional
    color 1 0.88 0.7 1
    intensity 2.4
end

entity "Camera"
  Transform
    position 3.4 2 -0.6
    rotation -9 41 0
  Camera
    fov 60
    primary 1
end

entity "Ground"
  Transform
    position 0 -0.5 0
    scale 30 1 30
  MeshRenderer
    mesh cube
    texture white
    tint 0.16 0.15 0.14 1
    roughness 0.95
  Collider
    shape Box
end

entity "Steel plate"
  Transform
    position 0 1.5 -8
    scale 14 3 0.3
  MeshRenderer
    mesh cube
    texture white
    tint 0.3 0.32 0.35 1
    roughness 0.45
    metallic 0.7
  Collider
    shape Box
  PhysicsSurface
    surface "metal"
end

entity "Turret"
  Transform
    position 0 1 4
  Circuit
    circuit "Circuits/Turret.swcircuit"
end

entity "Turret body"
  Parent
    entity "Turret"
  Transform
    position 0 -0.1 0.7
    scale 0.35 0.35 1.2
  MeshRenderer
    mesh cube
    texture white
    tint 0.1 0.11 0.12 1
end

entity "Crate 1"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position -2.2 0.5 -5
end

entity "Crate 2"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position -1.1 0.5 -5
end

entity "Crate 3"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position 0 0.5 -5
end

entity "Crate 4"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position 1.1 0.5 -5
end

entity "Crate 5"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position -1.65 1.5 -5
end

entity "Crate 6"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position -0.55 1.5 -5
end

entity "Crate 7"
  Prefab
    path "Prefabs/BreakableCrate.swprefab"
  Transform
    position 0.55 1.5 -5
end
```

Each crate only says where it stands. Change the prefab's `health` and all seven change.

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player "$GAME" --destructibles --scene "$GAME/Scenes/range.swscene"
build/bin/player "$GAME" --check "$GAME/Scenes/range.swscene"
```

<!-- tutorial: run expect "crates broken: 3" -->
```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/range.swscene" --renderer null --fixed-step --frames 600
```

That last one played ten seconds with no picture, and the log counts what broke. It's how you'd test a
range like this without watching it. But do watch it:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/range.swscene"
```

## 6. How it feels

This is the part that takes taste, so change one thing at a time while it runs. Bundles and the surface
table reload as you save them.

| To make it feel | Try |
|---|---|
| Heavier | fewer, larger pieces; lower `impulse`; add `shake trauma 0.2 radius 10` to a bundle |
| More violent | higher `impulse`, `explosion_large` where the crate stood |
| Cheaper on the eye and the GPU | shorter `piece_lifetime`, lower `max_pieces` |

> **Try it**
> - `Destructible` can show damage before it breaks: `stage1_below 40` and a `stage1_model`.
> - Make the turret listen instead: replace `tick` with `Event.ActionPressed`, bind `fire` in
>   **Window > Input**, and shoot it yourself.
> - Put the [guard](06-guard.md) nearby. The muzzle flash's bundle makes a noise, and it comes to look.

## 7. The switches

`cosmetic_bodies 0` in the project turns all the flying pieces off, and things still break.
`effect_lights 0` turns off the flashes. `Destructible.enabled` protects one prop. A project without a
`Surfaces.swsurfaces` has no impacts at all.

Playing online? Damage only counts on the host, everyone sees the break, and props that matter to the game
(cover, doors) get a `NetworkObject`. [Destruction.md](../Destruction.md#multiplayer-which-props-replicate)
explains which.

## What you know now

- A breakable thing is a model, its pieces and some health.
- One table maps surfaces to bundles, so every wooden thing answers like wood.
- A ray gives the point, the normal and what was hit, and three nodes do the rest.

More: [Destruction.md](../Destruction.md), [Surfaces.md](../Surfaces.md),
[EffectBundles.md](../EffectBundles.md) and [EffectLibrary.md](../EffectLibrary.md).
