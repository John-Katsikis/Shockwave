# A guard with a mind: patrol, notice, chase, search

You'll make a guard who walks a round, spots an intruder, runs after them, loses them and goes looking.
It takes a behaviour tree of about fifteen lines, and a small circuit that turns what the guard
thinks into something you can see.

![The guard spots the intruder](images/guard.jpg)

**You need** the [Outpost project](README.md#set-up-outpost). It takes about 40 minutes.

## 1. Four parts

| Part | Question it answers | Here |
|---|---|---|
| Senses | What do I notice? | `AISenses` |
| Memory | What do I know? | `AIMemory`, filled in for you |
| Brain | What do I do about it? | `AIBrain` with a tree |
| Body | How do I get there, and how does it look? | `NavAgent`, an animation graph |

They only talk through those components, so you can swap any of them. A different brain needs no new
eyes.

## 2. The place

A courtyard with a wall down the middle to hide behind, three posts to walk between, a guard and an
intruder. The intruder is moved by a short sequence, so it does the same thing every time you try a
change:

<!-- tutorial: file Scenes/guard.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.42 0.5 0.65 1
    ground_color 0.2 0.18 0.16 1
    ambient_intensity 0.55
    shadow_distance 50
end

entity "Sun"
  Transform
    rotation -50 -30 0
  Light
    type Directional
    color 1 0.9 0.78 1
    intensity 2.2
end

entity "Camera"
  Transform
    position 0 13 15
    rotation -44 0 0
  Camera
    fov 55
    primary 1
end

entity "Ground"
  Transform
    position 0 -0.5 0
    scale 26 1 20
  MeshRenderer
    mesh cube
    texture white
    tint 0.17 0.17 0.16 1
    roughness 0.95
  Collider
    shape Box
end

entity "Wall"
  Transform
    position 1 1.25 -1
    scale 9 2.5 0.5
  MeshRenderer
    mesh cube
    texture white
    tint 0.36 0.32 0.27 1
    roughness 0.9
  Collider
    shape Box
end

entity "Post A"
  Transform
    position -9 0 5
end

entity "Post B"
  Transform
    position 9 0 5
end

entity "Post C"
  Transform
    position 9 0 -6
end

entity "Navigation"
  NavMeshSettings
    geometry "Static colliders"
end

entity "Guard"
  Transform
    position -9 0 4
    rotation 0 -90 0
  NavAgent
    speed 1.6
  AISenses
    team 1
    sight_range 14
    sight_angle 110
    notice_time 0.8
    forget_time 6
  AIBrain
    tree "AI/guard.swbt"
  AIPatrol
    points "Post A, Post B, Post C"
    wait 1.5
  Circuit
    circuit "Circuits/GuardLook.swcircuit"
end

entity "Guard body"
  Parent
    entity "Guard"
  Transform
    rotation 0 180 0
  ModelRenderer
    model models/Mannequin.glb
  AnimationGraph
    graph "Animation/guard.swanim"
end

entity "Guard lamp"
  Parent
    entity "Guard"
  Transform
    position 0 2.4 0
  Light
    type Point
    color 0.5 0.8 1 1
    intensity 3
    range 6
end

entity "Intruder"
  Transform
    position 8 0 -8
  AIPerceivable
    team 0
end

entity "Intruder shape"
  Parent
    entity "Intruder"
  Transform
    position 0 0.85 0
    scale 0.6 1.7 0.6
  MeshRenderer
    mesh sphere
    texture white
    tint 0.7 0.12 0.08 1
end

entity "Sneak"
  SequencePlayer
    sequence "Sequences/sneak.swsequence"
    play_on_start 1
    lock_input 0
end
```

- **Teams** decide who minds whom. The guard is team 1 and ignores its own. The intruder is team 0.
- The **guard looks along its -Z**, as cameras do, and the mannequin was modelled facing +Z. So the body
  is a child, turned round.
- **Navigation** finds where one can walk by looking at the level's colliders. Nothing needs marking.

The intruder's route, out from behind the wall, across the yard, and away again:

<!-- tutorial: file Content/Sequences/sneak.swsequence -->
```text
swsequence 1
duration 24

bind who entity "Intruder"

track who Transform.position
  key 0 8 0 -8
  key 4 -7 0 -7
  key 7 -7.5 0 -1
  key 9 -5 0 1
  key 12 4 0 2
  key 15 8 0 -2
  key 16 7 0 -5
  key 18.5 -7 0 -6
  key 20 -8 0 -8
```

## 3. The tree

<!-- tutorial: file Content/AI/guard.swbt -->
```text
swbt 1

root selector
  sequence "caught up"
    condition target_within 1.6
    condition target_visible
    action stop
    action face_target
    cooldown 2
      action emit caught
  sequence "chase"
    condition alerted
    condition target_visible
    action move_to target
  sequence "search"
    condition suspicious
    action move_to last_known
    action look_around 3
  action patrol
```

Read it as a list of wishes, best first. A *selector* tries its children from the top, and does the first
one that works. A *sequence* does its children in order, and stops at the first that doesn't.

So: if they're within reach, stop and face them. If not, but I see them, run there. If I don't, but
I suspect something, go to where I last knew them to be and look around. Otherwise, walk my round.

The rule that makes it feel alive: **a selector checks its better wishes again every tick.** The guard
doesn't finish the patrol before giving chase. You never write "interrupt".

<!-- tutorial: run expect "patrol" -->
```sh
build/bin/player "$GAME" --ai-tree "$GAME/Content/AI/guard.swbt"
```

## 4. A body

An *animation graph* picks and blends clips from numbers. This one stands, walks or runs from `speed`:

<!-- tutorial: file Content/Animation/guard.swanim -->
```text
swanim 1
model models/Mannequin.glb

param speed float 0   # metres per second

state Stand clip "Idle_Loop" loop
state Move blend speed
  point 1.4 "Walk_Loop"
  point 3.5 "Jog_Fwd_Loop"

start Stand

transition Stand Move when speed > 0.2 blend 0.2
transition Move Stand when speed <= 0.2 blend 0.25
```

Something has to give it that number, and turn the lamp red. That's glue, and glue is what circuits are
good at:

<!-- tutorial: file Content/Circuits/GuardLook.swcircuit -->
```text
shockwave_circuit 1
# Shows what the guard is up to: legs that match its speed, a lamp in its mood's colour, and
# a faster walk while it's alarmed.

var last Vec3 0 0 0

node tick Event.FixedTick

node legs Animation.SetFloat
  exec tick.then
  in target = "Guard body"
  in param = "speed"
  in value = speed.result

node remember Set.last
  exec legs.then
  in value = here.position

node here Component.Transform.Get

node moved Vector.Distance
  in a = here.position
  in b = last

node speed Math.Divide
  in a = moved.result
  in b = tick.dt

node alerted AI.OnAlerted

node red Component.Light.Set
  exec alerted.then
  in target = "Guard lamp"
  in color = 1 0.12 0.05 1
  in intensity = 14

node run Component.NavAgent.Set
  exec red.then
  in speed = 3.4

node forgot AI.OnForgot

node blue Component.Light.Set
  exec forgot.then
  in target = "Guard lamp"
  in color = 0.5 0.8 1 1
  in intensity = 3

node walk Component.NavAgent.Set
  exec blue.then
  in speed = 1.6
```

The white wires start at events. Every tick it measures how far the guard moved and hands the speed to
the graph. When the guard is *alerted*, the lamp goes red and the feet go faster. When it has *forgotten*,
both calm down.

The brain never mentions lamps, and the circuit never decides anything. Keep it that way, and each stays
small.

## 5. Watch it think

You need the mannequin from the [cutscene tutorial](05-cutscene.md), if you haven't got it:

<!-- tutorial: run expect "0 problems" -->
```sh
mkdir -p "$GAME/Content/models"
cp Games/Sample/Content/models/Mannequin.glb "$GAME/Content/models/"
build/bin/player "$GAME" --bake-navmesh "$GAME/Scenes/guard.swscene"
build/bin/player "$GAME" --check "$GAME/Scenes/guard.swscene"
```

`--ai-report` plays the scene without a window and says what every agent knew at the end:

<!-- tutorial: run expect "alerted, target Intruder" -->
```sh
build/bin/player "$GAME" --ai-report --scene "$GAME/Scenes/guard.swscene" --frames 1000
```

There are 60 ticks to a second, so that's after about 17 seconds. Try 600 as well: the guard hasn't noticed a
thing yet. Then watch it for
real, with the AI view that draws sight cones and what each agent has in mind:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/guard.swscene" --view ai
```

In the editor it's **View > AI**, and **Window > AI** shows the tree with the running branch lit. That
window is where you find out why a guard does something silly.

> **Try it**
> - Set `sight_angle` to 60 and sneak by. Then `notice_time` to 0.2, and don't.
> - Let the guard hear: any effect bundle with a `noise` line reaches it, wall or no wall.
> - Add a second guard and give both an `AISquad` with the same `id`. When one sees, both know.
> - Give it cover: `player --bake-cover`, then `find_cover` in the tree
>   ([AI.md](../AI.md#cover-and-positions)).

## 6. Or bring your own brain

The tree is one kind of brain. `AIBrain.brain` can name another, registered from your game's C++, and it
gets the same senses, memory and body. That's the door for a learned one:
[Plug in your own AI](../AI.md#plug-in-your-own-ai).

## What you know now

- Senses, memory, brain, body: four parts with components between them.
- A tree is a list of wishes, checked from the top every tick.
- Circuits turn decisions into looks.
- `--ai-report`, `--view ai` and the AI window tell you why.

More: [AI.md](../AI.md), [Navigation.md](../Navigation.md), [Animation.md](../Animation.md) and
[Circuits.md](../Circuits.md).
