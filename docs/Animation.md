# Animation

Shockwave plays the skeletal animation that comes inside your model files: a character's
walk, run and idle, a creature's attack, a door's swing. You add an Animator to the
model in your scene, pick a clip, and it plays. Game code switches clips with a smooth
cross-fade, and can find joints to hold things in a hand.

Clips are sampled and blended by [ozz-animation](https://github.com/guillaumeblanc/ozz-animation)
on every CPU core, and skinned meshes are bent on the GPU, so a crowd costs little.

## Try it

The sample project has three foxes, each playing a different clip of the same model:

```sh
./build/bin/editor Games/Sample/Scenes/animation.swscene
```

Select a fox and look at its Animator in the Inspector. Pick another clip, drag Scrub to
pose it, or press Play to watch them run. View > Preview animations plays them without
starting the game.

## Animate a model

1. Put a model with animation in your project's `Content/` folder. glTF and GLB work best;
   FBX, Collada and .blend files (through Blender) work too. See [Assets](Assets.md).
2. Drag it from the Content panel into the viewport. A model with clips gets an Animator
   right away, playing its first clip.
3. In the Inspector, use Pick clip to choose a clip, and Scrub to see any moment of it.

A model that is already in the scene without an Animator shows "Add Animator" under its
ModelRenderer when it has clips.

The same thing in a scene file:

```text
entity "Fox"
  Transform
    scale 0.012 0.012 0.012
  ModelRenderer
    model models/Fox.glb
  Animator
    clip Walk
end
```

To see a model's clips and how long they are:

```sh
./build/bin/player --animations                  # every animated model in Content
./build/bin/player --animations models/Fox.glb   # just this one
```

```text
models/Fox.glb: 27 nodes, 1 skinned mesh (up to 24 joints each), 3 clips
  clip "Survey" 3.417 s, 20 animated nodes
  clip "Walk" 0.708 s, 20 animated nodes
  clip "Run" 1.158 s, 20 animated nodes
```

## Animator fields

The Animator plays clips of the model in the same entity's ModelRenderer.

| Field | Default | What it does |
|---|---|---|
| `clip` | empty | The clip's name, exactly as in the model. Empty plays the first clip. |
| `playing` | on | Off holds the current pose. |
| `loop` | on | Starts again at the end. Off stops on the last frame. |
| `speed` | 1 | 2 plays twice as fast, 0.5 half as fast, a negative speed plays backwards. |
| `time` | 0 | Seconds into the clip to start from. The editor shows this pose while you edit. |
| `blend_time` | 0.2 | Seconds to cross-fade from the old clip when `clip` changes. 0 switches at once. |

Changing `clip` while the game runs, from code or the Inspector, cross-fades to the new
clip from its start. Changing `time` jumps there.

## Control animation from game code

Game code reaches animation through `game.animation()`:

```cpp
#include <Shockwave/Game.h>

void frame(shockwave::GameContext& game, double) override {
    auto hero = game.find("Hero");
    const bool moving = game.input().isActionDown("move");
    game.animation().play(hero, moving ? "Run" : "Idle");   // cross-fades over blend_time

    if (game.input().wasActionPressed("jump")) game.animation().play(hero, "Jump", 0.1f);
}
```

| Call | What it does |
|---|---|
| `play(entity, "Run")` | Cross-fades to the clip over the Animator's `blend_time` and plays it from the start. Already playing it: nothing changes. |
| `play(entity, "Jump", 0.1f)` | The same, over 0.1 seconds. |
| `stop(entity)` | Holds the current pose. |
| `finished(entity)` | True when a clip that doesn't loop has reached its end. |
| `clip(entity)`, `time(entity)`, `duration(entity)` | The clip playing, how far into it, and its length in seconds. |
| `clips(entity)` | The names of every clip the model has. |
| `jointTransform(entity, "hand_r", m)` | Where a joint is in the world this frame, as a matrix. False if there's no such joint. |

Every call returns false, or does nothing, for an entity without an Animator or a clip
name the model doesn't have. You can also change the Animator's fields directly, for
example `hero.get<shockwave::Animator>()->speed = 1.5f;`.

To hold a sword in a hand, copy the joint's matrix to the sword each frame:

```cpp
glm::mat4 hand;
if (game.animation().jointTransform(hero, "hand_r", hand))
    *sword.get<shockwave::Transform>() = shockwave::Transform::fromMatrix(hand);
```

Joint names are the node names in the model file. Turn on View > Skeletons in the editor
to see the joints of the selected model.

## Animation graphs

One clip at a time is fine for a crate that spins or a fox that walks. A character that
idles, walks, runs and jumps needs an animation graph: a `.swanim` file in Content that
lists parameters, states and the transitions between them. Game code sets the
parameters; the graph picks and blends the clips.

Give the entity with the ModelRenderer an **AnimationGraph** component and pick the file.
An Animator isn't needed (if there is one, the graph replaces its clip while
AnimationGraph's `enabled` is on).

| Field | Meaning |
|---|---|
| `graph` | Content path of the `.swanim`. Empty: the Animator plays as before. |
| `enabled` | Off: the Animator plays as before. |
| `apply_root_motion` | With a `root_motion` line in the graph, the game tick moves the entity by the root's movement. |

`Games/Sample/Scenes/animation_graph.swscene` drives the fox from a `speed` parameter.
Select the fox, turn on Preview in the Inspector's AnimationGraph section and drag
`speed`: the current state is lit, and the fox walks, runs and stops with cross-fades.

### The .swanim format

It's strict and line-based, like the other Shockwave formats: an unknown word is an
error with the file and line. `#` starts a comment.

```text
swanim 1
model models/Soldier.glb          # checked against the entity's ModelRenderer

param speed float 0               # float, bool or trigger, then the default
param grounded bool true
param jump trigger                # true for one evaluation, then cleared

state Idle clip "Idle" loop
state Move blend speed            # a 1D blend on the float parameter speed
  point 0 "Idle"
  point 1.6 "Walk"
  point 5.5 "Run"
state Jump clip "Jump" once
state Fall clip "Fall" loop

start Idle

transition Idle Move when speed > 0.1 blend 0.2
transition Move Idle when speed < 0.1 blend 0.25
transition any Jump when jump blend 0.08
transition Jump Fall at_end blend 0.15
transition Fall Idle when grounded blend 0.12
```

- `param <name> float <default>`, `param <name> bool true|false` or `param <name> trigger`.
  At most 32.
- `state <Name> clip "<clip>" loop|once [speed <number>]`.
- `state <Name> blend <float param>`, followed by two to eight indented
  `point <value> "<clip>"` lines with values strictly increasing.
- `start <State>`: exactly one.
- `transition <From|any> <To> when <condition> blend <seconds>`, or
  `transition <From> <To> at_end blend <seconds>` (a `once` clip reached its end).
- A condition is `<bool or trigger>`, `not <bool>`, or `<float> <op> <number>` with `>`,
  `<`, `>=` or `<=`. Join up to four with `and`. There's no `or`: write two transitions.
- Transitions are tried in file order and the first that holds wins. `any` transitions
  are tried before the current state's own. A transition to the current state is ignored.
- At most 64 states and 256 transitions per layer. The file is read again when it changes.

### Layers, masks and additive clips

A layer plays its own states on top of the base, for part of the body or all of it:
legs run on the base while the upper body aims and fires on a layer. Lines before the
first `layer` line are the base layer; a layer's own `state`, `start` and `transition`
lines go indented under it (and a blend state's `point` lines under that state).

```text
param upper_weight float 1
param fire trigger
param aim_pitch float 0          # degrees, set by the game each frame

mask UpperBody from "spine_01"        # that joint and everything below it, weight 1
mask UpperBody also "clavicle_l" 0.5   # one more joint alone, with its own weight

layer Upper mask UpperBody weight upper_weight     # a float param 0..1, or a number
  state Relaxed clip "RifleIdle" loop
  state Firing clip "RifleFire" once
  start Relaxed
  transition Relaxed Firing when fire blend 0.05
  transition Firing Relaxed at_end blend 0.1

layer Aim additive weight 1
  state Pitch blend aim_pitch
    point -60 "AimDown"
    point 0 "AimCenter"
    point 60 "AimUp"
  start Pitch
```

- `mask <Name> from "<joint>" [weight]` gives the joint and everything below it the
  weight (1 if left out). `mask <Name> also "<joint>" <weight>` gives one joint alone a
  weight. Later lines replace earlier ones. At most 16 masks of 64 lines each.
- `layer <Name> [mask <Mask>] [additive] [weight <float param|number>]`. Without a mask
  the layer covers the whole body; without a weight it's 1. At most four layers.
- An **override** layer replaces the pose below it: each joint becomes
  `below × (1 − weight × mask) + layer × (weight × mask)`. Layers apply in file order.
- An **additive** layer adds its clips' movement on top. Each clip is turned into its
  difference from a reference pose: its own first frame, or with
  `state ... reference "<clip>"` at the end of the state line, that clip's first frame.
  An aim offset is a blend state on an additive layer, as above.
- A layer at weight 0 isn't sampled at all; its states still follow their transitions.
- Masks and layers must be declared before they're used. The Sample fox's graph has a
  `Look` layer on the head: drag `head_look` to try it.
- `Games/Sample/Scenes/character.swscene` is the full example on a human: a CC0
  mannequin (Quaternius' Universal Animation Library) jogs on its base layer while an
  `Upper` layer masked from `spine_01` fires a pistol and an additive `Aim` layer leans
  with `aim_pitch` (`Content/Animation/mannequin.swanim`). Its clips were cut from the
  library's 43 with `Games/Sample/Tools/TrimGlbClips.py`, which also stores channels that
  never change as one key.

### Events and root motion

```text
event "Run" 0.21 footstep_left        # clip name, seconds into the clip, event name
event "Run" 0.62 footstep_right
event "RifleFire" 0.03 muzzle_flash

root_motion "root"       # the joint whose movement drives the entity
```

- An event fires when its clip's time passes it going forward, including across a loop
  (events at 0.9 s and 0.1 s in a 1 s clip both fire when time goes from 0.85 to 0.15).
  In a blend state only the clip with the larger weight fires. Clips in any layer fire,
  except layers at weight 0. Nothing fires while the editor shows a still pose. At most
  256 events.
- `game.animation().events(e)` lists the events of the last update in order; read them
  in GameMode::frame (one frame late, which is fine for a footstep sound). Circuits get
  **Animation.OnEvent** (outputs `entity`, `name`): an entity circuit hears its own
  entity's events, the game circuit every entity's. They set parameters with
  **Animation.SetFloat**, **SetBool** and **Trigger**, and read them with **GetParam** and
  **State**.
- With `root_motion`, the base layer's clips drive the entity instead of moving the mesh
  away from it: the joint's horizontal movement and turn about +Y are taken out of the
  pose (its height stays) and added up. They're read from the model's keys, so ten loops
  of a 2 m walk add up to 20 m to well under a millimetre.
- `game.animation().consumeRootMotion(e, translation, yaw)` hands over the movement since
  the last call, in world space. Or tick AnimationGraph's **apply_root_motion** and the
  game tick does it before navigation and physics: a CharacterController gets it as its
  desired velocity (horizontal part), anything else has its Transform moved. Both turn
  the entity by the yaw.
- Animation runs per rendered frame and the game per fixed tick: motion piles up each
  frame and is spent each tick, so nothing is lost or counted twice.
- `apply_root_motion` on an entity with a NetworkObject is an error in `player --check`:
  predicted movement must come from input commands only.
- No `event` lines and no `root_motion` line: none of this runs.

### How a graph plays

- When a transition fires, the pose of that moment is frozen and faded out over the
  transition's `blend` seconds while the new state plays. Every trigger is cleared.
- A blend state picks the two points around its parameter and blends their clips. The
  clips advance by one shared phase, so a walk and a run of different lengths stay in
  step. That only looks right if both clips start on the same foot.
- A `once` clip holds its last frame until a transition leaves it.
- In the editor without Preview, a graph shows its start state at time 0.
- The Inspector lists each layer with its current state and a weight slider. The slider
  isn't saved; for a layer weighted by a parameter it overrides the parameter until the
  graph is played again.

### From game code

```cpp
game.animation().setFloat(hero, "speed", glm::length(velocity));
game.animation().setBool(hero, "grounded", grounded);
if (jumped) game.animation().trigger(hero, "jump");
if (game.animation().state(hero) == "Fall") ...
for (const AnimationEvent& event : game.animation().events(hero))
    if (event.name == "footstep_left") playFootstep(hero);
```

Set parameters on the main thread (GameMode::frame or fixedUpdate); the next update uses
them. Each call returns false when the entity has no playing graph or the graph has no
such parameter of that type.

### Characters in network games

Poses never go over the network. Each machine works out a character's graph parameters
from what it already has, so animation costs no bandwidth:

```cpp
#include <GameFramework/CharacterAnimation.h>

CharacterAnimationInput in;
in.velocity = (feet - lastFeet) / frameDt;   // from where the body is drawn
in.yaw = fighter.yaw;  in.pitch = fighter.pitch;   // the replicated aim
in.firing = shotShownThisFrame;
in.alive = fighter.health > 0;
driveCharacterGraph(game.animation(), pawn, in);
```

`driveCharacterGraph` sets whichever of these the graph declares: `speed` (horizontal,
m/s), `move_x` and `move_z` (velocity in the character's own space: right and forward),
`aim_pitch` (degrees), `grounded`, `alive`, and the triggers `fire` and `reload`. Yaw 0
faces −Z.

Arena does this for every fighter, each frame, from the drawn position, the replicated
aim and the shots it shows. Each fighter prefab (`Net Player` and both bots) has a `Body`
part: the CC0 mannequin with `Content/Animation/fighter.swanim` (idle, jog, sprint, jump
and death on the legs; pistol hold, fire and reload on an `Upper` layer; an additive aim
lean), turned to the fighter's aim and tinted in its team's colour through
`Materials/fighter-body.swmaterial`. While a fighter has an animated body its cube parts
are hidden. The local player's own body is hidden (first person). Lag compensation still
uses capsules. Switching the Body's AnimationGraph off, or deleting the Body part,
returns a fighter to the cube look. The `network_arena` test walks a client's fighter and
checks its Body on the host goes to Move and back to Idle within 0.5 s, with the same
packets and bytes as a run with every graph off.

## Inverse kinematics

Three components bend the animated pose after the clips and layers are blended, each on
its own so each can be switched off. Joint names are the model's node names.

| Component | Fields | What it does |
|---|---|---|
| **FootIK** | `left_foot`, `left_knee`, `left_hip`, `right_foot`, `right_knee`, `right_hip`, `pelvis`, `ray_up` (0.5 m), `ray_down` (0.6 m), `max_pelvis_drop` (0.35 m), `smoothing` (12 per second), `enabled` | Keeps the feet on stairs and slopes. |
| **HandIK** | `hand`, `elbow`, `shoulder`, `target` (an entity), `weight`, `enabled` | Puts a hand on the target entity, such as the off hand on a rifle's grip. |
| **LookAt** | `head`, `target` (world point), `weight`, `max_angle` (70°), `enabled` | Turns the head toward a point. |

- FootIK casts a ray down from above each foot into the game's physics. Each foot keeps
  its animated height above the character's floor (the model's y = 0) and moves up or
  down with the ground under it, so a foot over a step 18 cm up is raised 18 cm, planted
  or mid-stride. The pelvis drops for the lower foot (up to `max_pelvis_drop`), then each
  leg bends to its target. A planted foot (within 3 cm of its rest height) stands on
  the ground under it at once; a lifted foot eases toward it at `smoothing`, so crossing
  a step's edge mid-stride doesn't pop. Both are worked out in world space, so a
  character rising up stairs doesn't leave its planted foot behind. The
  `animation_stairs` test walks the Sample's mannequin up
  `Tests/fixtures/animation/stairs.swscene` and holds every planted foot within 3 cm of
  its step. A character whose CharacterController isn't grounded
  fades FootIK out over 0.15 s. It needs Play: the editor's preview has no physics, so
  the feet stay as animated.
- HandIK and FootIK keep each knee or elbow bending the way it already bends.
- LookAt assumes the model faces +Z with +Y up, as glTF models do. It turns the head
  fully up to 70% of `max_angle`, fades out toward `max_angle`, and stops beyond it.
- In the editor, the Inspector shows each component's problems. **Show IK targets** (also
  in the viewport's View menu) draws where the selected models reached for.
- `player --check` reports joint names the model lacks and a HandIK without a target.
  `player --animations --scene <file.swscene>` lists a scene's IK components and their
  problems.

### Your own pose stages

The IK is one *pose stage*: a step that changes a character's pose after the clips and
layers are blended and before the pose is final. A game can add its own, such as a
learned (neural) pose model or a different solver, and turn the built-in IK off to use
its own instead:

```cpp
auto& animation = game.animation();   // in GameMode::beginPlay
animation.setPoseStageEnabled("ik", false);   // the built-in FootIK/HandIK/LookAt, off
animation.addPoseStage("neural", [&](AnimationPoseContext& pose) {
    if (!pose.world.has<MyBrain>(pose.entity)) return false;   // not ours: left exactly
    // pose.locals: each joint relative to its parent (translation, rotation, scale), by
    // model node index. pose.modelSpace: each joint in model space, read-only.
    pose.locals[spine].rotation = predict(pose);
    return true;   // the locals changed
});
```

- Stages run lowest `order` first (the third argument, 0 by default; `"ik"` is at 0 and
  `"ragdoll"` at 100), then in the order they were added. Give a stage order 10 to run
  after the IK and before a ragdoll takes over.
- A stage runs on job workers, for many characters at once: it must be safe to call from
  several threads, and may read the World but not change it.
- `pose.dt` is the frame time (0 in the editor's still view) and `pose.raycast` the Play
  session's rays (null outside Play).
- `removePoseStage` and `setPoseStageEnabled` take a stage away or switch it off;
  `poseStages()` lists them in the order they run. The built-in IK can be switched off but
  not removed. Change stages from the main thread, outside `update`.
- Poses never go over the network: every peer runs the same stages on its own copy.
- With no stages of your own, nothing changes and nothing extra is spent.

## Ragdolls

A **Ragdoll** component lets a character go limp and fall as physics bodies, for a death
or a big hit. It names a `.swragdoll` file in Content:

```text
swragdoll 1
model models/Soldier.glb
body pelvis capsule 0.12 0.10 mass 12
body spine_02 capsule 0.14 0.12 mass 16 parent pelvis swing 25 twist 20
body head sphere 0.11 mass 5 parent spine_02 swing 40 twist 30
body thigh_l capsule 0.07 0.20 mass 8 parent pelvis swing 60 twist 20
body calf_l capsule 0.06 0.19 mass 4 parent thigh_l hinge 0 130
```

- One `body` line per joint (the model's node name): a shape (`capsule radius
  half_height`, `sphere radius` or `box hx hy hz`, metres) and a `mass` in kg (1 by
  default). A capsule lies along the bone, from the joint to its first child.
- `parent` names a body on an earlier line. The joint between them is a cone (`swing`,
  degrees, and `twist` about the bone, 0..180) or a knee or elbow (`hinge min max`,
  degrees). A body with a parent and neither is a cone with the defaults.
- Joints without a body (fingers, say) keep their last animated pose under their parent.
- The entity needs an Animator or an enabled AnimationGraph: the ragdoll takes over from
  the animation, so `player --check` reports a Ragdoll without one.

| Field | Default | What it does |
|---|---|---|
| `ragdoll` | | The `.swragdoll` file. |
| `active` | off | On: the bodies take over the listed joints. Off: the animation comes back. |
| `enabled` | on | Off: the component does nothing, active or not. |

When `active` turns on, the bodies start where the joints are, moving as the animation
was (so a running character keeps running forward as it falls). The animation holds
where it was and the IK stops. Turning `active` off removes the bodies and the animation
carries on from the held pose.

From game code, `game.animation()` gives:

```cpp
animation.addRagdollImpulse(e, "head", {0, 0, 40});   // a shot's hit on a running ragdoll
for (const RagdollBodyHandle& body : animation.ragdollBodies(e)) { /* joint, body id */ }
```

- Ragdolls are **cosmetic**. They run on the cosmetic physics (see
  [Physics](Physics.md#cosmetic-physics-debris-and-ragdolls)), never move the entity or
  its collider, and never go over the network: each machine runs its own, and two
  machines may see a body land differently. Gameplay must not read where a ragdoll is.
- The bodies fall against the level's static colliders, not against moving gameplay
  bodies or each other's characters.
- Up to 16 ragdolls run at once; the oldest one stops (holding its pose) for a new one.
  The project's `cosmetic_bodies` budget (256 by default, 0 turns cosmetic physics off)
  caps the bodies: with no room, the character just holds its pose.
- The ragdoll is a pose stage called `"ragdoll"`. `setPoseStageEnabled("ragdoll", false)`
  keeps the bodies running but stops them posing the character, so your own stage can
  read `ragdollBodies` and pose it, a learned controller's for example.
- The animation module never calls a physics engine itself: it asks a `RagdollPhysics`
  (`Animation/Ragdoll.h`). The Play session gives it one backed by the cosmetic physics;
  `animation.setRagdollPhysics(&mine)` swaps in your own, such as a simulator for
  training a controller.
- The editor's Inspector shows the file's problems and, during Play, how many bodies the
  ragdoll runs with. `player --check` reports a missing file, a line that doesn't parse,
  a `model` that isn't the entity's, and joints the model lacks. `player --animations
  --scene <file.swscene>` lists each Ragdoll too.

## Check animations for mistakes

`player --check` checks every Animator in every scene:

```sh
./build/bin/player --check
```

It reports, with the scene and entity:

- an Animator without a ModelRenderer on the same entity;
- a model with no clips;
- a clip name the model doesn't have, listing the ones it does;
- a negative `time` or `blend_time`;
- a model too big to animate (more than 1024 nodes).

A `time` past the end of the clip is printed as a warning and doesn't fail the check. The
Inspector shows the same problems under the Animator.

For every AnimationGraph, and every `.swanim` in Content by itself, it also reports:

- a missing file, or one that doesn't parse (with the line);
- a graph whose `model` isn't the entity's ModelRenderer model;
- a clip name the model doesn't have, listing the ones it does;
- a mask joint the model doesn't have, listing some it does;
- an additive state whose `reference` clip the model doesn't have;
- an event on a clip the model doesn't have, or past the clip's end (a warning);
- a `root_motion` joint the model doesn't have;
- `apply_root_motion` with a NetworkObject (an error), or without a `root_motion` line (a
  warning);
- a layer with no states (a parse error, with the line);
- a state no transition reaches, or a `once` state no transition leaves (warnings).

To see one graph's parameters, states, transitions, masks (with how many joints each
covers), layers, events and root motion joint, and its problems:

```sh
./build/bin/player --project Games/Sample/Sample.swproject --animations --graph Content/Animation/fox.swanim [--json out.json]
```

## See it from the command line

Render a scene in its starting poses, the way an AI tool or CI would check it. Each
Animator shows its `time`:

```sh
./build/bin/player --scene Games/Sample/Scenes/animation.swscene --screenshot foxes.png --frames 1
```

With more frames the clips play on before the picture is taken. `--benchmark` reports
what animation costs:

```text
  pass skinning                 0.360 ms
animation cpu: 0.023 ms last frame (3 animators, 81 joints; GPU: the skinning pass)
```

The editor's Stats window shows the same numbers under Animation.

## Performance

- Each Animator is sampled and blended on the job system, so all CPU cores share the
  work. On a 2-worker test machine, 200 foxes took about 0.6 ms a frame.
- Skinned meshes are bent by one GPU compute pass at the start of the frame. The scene
  and every shadow map then draw the bent vertices, so a character is skinned once
  however many shadows it casts.
- Animation advances with the real frame time, not the fixed game tick, so it stays
  smooth at any frame rate you choose.
- ozz-animation stores clips compactly and caches where it is in each clip, so playing
  forward is cheap.

## Limits

- Up to 4 joints per vertex. Assimp keeps the 4 strongest when a model has more.
- Up to 1024 nodes per model, and 65535 joints per skinned mesh.
- Morph targets (blend shapes, often used for faces) aren't played yet. The model loads
  and `player --check` warns at import.
- Root motion needs an animation graph with a `root_motion` line. A plain Animator's clip
  that walks forward moves the mesh, not the entity.
- An Animator plays one clip at a time, with a cross-fade between two when it changes;
  each layer of an animation graph blends up to two clips in a state, plus the pose it's
  fading out of.
- LookAt turns the head alone, not the spine. IK has no per-bone joint limits beyond
  keeping a knee or elbow bending its own way.
- Picking in the editor and the outline use the model's rest pose, not the current one.
- A ragdoll doesn't blend back into the animation; turning `active` off snaps back.
  Ragdolls don't collide with dynamic gameplay bodies or other ragdolls.

## How it works

For people curious about the internals:

- **Import** (Assets module, `Model.cpp`): Assimp reads the skin weights, each joint's
  inverse bind matrix and the clips. `ModelData` keeps them as plain data, with no
  ozz-animation types, so other animation runtimes could use the same data.
- **Rig** (Animation module, `Rig.cpp`): when a model first plays, its nodes become an
  ozz skeleton, joint i being model node i, and each clip becomes an ozz animation. The
  rig is shared by every entity using that model and rebuilt when the model reloads.
- **Playing** (`AnimationWorld.cpp`): once per frame, each Animator's clip is sampled,
  cross-faded with the previous clip if one is fading out, and turned into a matrix per
  node, then the pose stages run (the IK, then any a game added). The result goes in a
  `ModelPose` component (Engine/Pose.h), which is never saved.
- **Drawing** (`renderWorld` in `Systems.cpp`): a skinned mesh is drawn with
  `Renderer::drawSkinnedMesh` and one matrix per joint. Other meshes in an animated model
  follow their node's animated matrix.
- **Skinning** (Vulkan renderer, `RendererSkinning.cpp`, `skinning.comp`): each skinned
  draw gets a slice of a per-frame vertex buffer. A compute pass writes the posed
  vertices there, and the draw points at them. A renderer plugin that doesn't skin can
  treat `drawSkinnedMesh` as a plain draw.
- **Editor and Play**: the editor keeps an AnimationWorld for edit mode (still, or
  playing with Preview animations). Each Play session has its own, and Stop puts every
  Animator back as it was.
