# Particle effects

Particle effects are fire, smoke, sparks, magic, explosions and lasers. You make them in
the free [Effekseer](https://effekseer.github.io/) editor, save them as `.efkefc` files
in your project's `Content` folder, and place them in a scene. They reload when you save,
in the editor and in the running game.

Effekseer runs the simulation on a worker thread. Shockwave turns its particles into
plain triangles and draws them into the 3D scene with its own renderer, after solid
objects and before tonemapping. Because of that, effects work with every renderer
plugin, and survive a renderer swap or reload.

New to Shockwave? [Tutorial: your first game in Shockwave](Tutorial.md) walks through a
whole project first.


To play particles together with a flash of light, a sound, a decal, a camera shake and an
AI noise in one call, wrap them in an [effect bundle](EffectBundles.md) (`.swfx`). Every new
project starts with 21 of them for shooters, the [effect library](EffectLibrary.md).

## Add an effect to a scene

1. In the editor, use Create > Particle effect. This adds an entity with a
   `ParticleEffect` component where the viewport is looking, playing the first `.efkefc`
   in `Content`.
2. The viewport plays it straight away, while you edit.
3. Pick another effect from the list in the Inspector, under the `ParticleEffect`
   component. Move, turn and scale the entity to place it.

A scene plays an effect through a `ParticleEffect` component on an entity with a
`Transform`. In a `.swscene` file it looks like this:

```text
entity "Laser"
  Transform
    position -5 1 -3
    rotation 0 90 0
  ParticleEffect
    effect "Effects/laser.efkefc"
    playing 1
    loop 1
    speed 1
    scale 0.12
    color 1 1 1 1
end
```

| Setting | Text name | What it does |
|---|---|---|
| Effect | `effect` | The `.efkefc` file, as a path inside `Content`. |
| Playing | `playing` | Runs the effect. Turning it off stops new particles; the live ones finish. |
| Loop | `loop` | Starts the effect again each time it ends. |
| Speed | `speed` | 1 is the speed it was made at, 2 is twice as fast, 0 freezes it. |
| Scale | `scale` | Makes the whole effect bigger or smaller, on top of the `Transform`'s scale. |
| Color | `color` | Multiplies every particle's color and alpha. White leaves it as made. |

The effect follows its entity as it moves. Particles already let go of stay where they
are, if the effect was made that way.

The sample project's `Scenes/effects.swscene` has two lasers, one tinted green and
slowed down. Its effect is `Games/Sample/Content/Effects/laser.efkefc`.

## Make an effect

1. Download the Effekseer editor from [effekseer.github.io](https://effekseer.github.io/).
   It runs on Linux, Windows and macOS, and is free. To use Shockwave's own additions,
   such as motion vector flipbooks, build the patched editor instead (see *The Effekseer
   editor* below).
2. Make your effect, or start from one of its samples.
3. Save it as an `.efkefc` file inside your project's `Content` folder, with its
   textures and models next to it or in a folder below it, such as `Content/Effects/`.

Effekseer works in its own units. If an effect looks far too big or too small, change its
`scale`. The sample's laser uses 0.12.

Older `.efkproj` files can't be played. Open them in the Effekseer editor and save them as
`.efkefc`.

## Play effects from game code

Game code reaches effects through `game.effects()`, during Play.

Play an effect once at a place in the world. It's gone when it ends:

```cpp
game.effects().play("Effects/explosion.efkefc", position);
```

`play` returns a handle, so you can move or stop the effect while it runs:

```cpp
auto beam = game.effects().play("Effects/laser.efkefc", muzzle, rotation);
game.effects().move(beam, muzzle, rotation);
game.effects().stop(beam);          // lets live particles finish
game.effects().stop(beam, true);    // removes them now
```

Play an effect at an entity's place with `playAt`. It doesn't follow the entity afterwards:

```cpp
game.effects().playAt("Effects/hit.efkefc", enemy);
```

Control an entity's `ParticleEffect` by the entity:

```cpp
auto ship = game.find("Ship");
game.effects().play(ship);          // starts its effect again from the first frame
game.effects().stop(ship);          // turns playing off; live particles finish
```

You can also change the component's settings directly, like any other component, for
example `ship.get<ParticleEffect>().speed = 2.0f`.

Effekseer effects can have triggers and dynamic inputs, which you set up in the
Effekseer editor. Game code sends them like this:

```cpp
game.effects().trigger(beam, 0);            // trigger 0 to 3
game.effects().setInput(beam, 0, 0.5f);     // input 0 to 3
game.effects().setSpeed(beam, 2.0f);
game.effects().setColor(beam, {1, 0.5f, 0.2f, 1});
```

To avoid a stall the first time an effect plays, load it in `beginPlay`:

```cpp
game.effects().preload("Effects/explosion.efkefc");
```

Calls with an unknown handle, or an entity without a running effect, do nothing and
return false. When Play stops, every effect game code started is removed.

Call `game.effects()` from the main thread: `beginPlay`, `frame`, `fixedUpdate` and
`endPlay`. Don't call it from systems, which run on worker threads.

In a circuit: `Effect.Play` gives a `handle` that `Effect.Stop` takes; `Effect.PlayOn` and
`Effect.StopOn` are for an entity's own ParticleEffect.

## Soft particles, heat haze and lighting

**Soft particles.** Where a particle meets a wall or the floor, it fades out over a short
distance instead of cutting a hard line through it, and it can fade out as it reaches the
camera too. This works for every blend mode: alpha, add, subtract and multiply. Effekseer's
own soft particle settings (*Depth* in a node's render settings) are used as made:

- the distance it fades over in front of geometry;
- the distance it fades over near the camera, and how far from the camera that starts.

A distance of 0 turns that fade off. A `ParticleEffect` can override the first distance
for the whole effect with `soft_distance` in metres: -1 (the default) keeps what the
effect says, 0 turns it off, and anything larger replaces it. The graphics setting
`soft_particles false` turns every fade off and draws the hard edges.

**Heat haze (distortion).** Parts made with Effekseer's distortion material bend the
scene behind them: heat above a fire, a shock wave ring. The texture's red and green
push the scene sideways along the particle's surface, scaled by the part's distortion
intensity, as in Effekseer. Things in front of the haze are never bent into it: a look-up
that would land on something nearer than the particle uses the scene straight behind
it instead. The haze is one layer, read from a copy of the scene taken just before
particles are drawn, so see-through particles drawn before it are covered by what it
shows, and two hazes don't bend each other. `particle_distortion false` skips those parts,
with no copy of the scene and no memory for it.

**Lighting.** Lit parts (Effekseer's *Lighting* material) are lit like the world around
them with `particle_lighting scene` (the default above Low): every directional light,
the point and spot lights that reach them through the light clusters
(docs/ClusteredLighting.md), and the ambient light, brighter from the sky above than the
ground below. They face the camera, so the side you see is the lit side.
`particle_lighting simple` lights them by the scene's first directional light and the
ambient light alone, as before.

**Shadows and normal maps.** Lit parts take the lights' shadows: smoke in a doorway
isn't lit by the sun outside, and a wall between a lamp and the smoke darkens it.
`particle_shadows` picks which: `all` (High and Ultra) every shadow-casting light, `sun`
(Medium) the directional lights alone, `off` (Low) none. Each pixel makes one shadow-map
look-up, 0.15 m toward the light so a big soft card doesn't shadow itself; the shadow
is as sharp as the shadow map, with no filtering. Particles don't cast shadows.

A lit part's *Normal Texture* bends its lighting across each particle, so a puff of
smoke looks round instead of flat: red is along the texture's u, green along v, and 0.5
is flat, as Blender and most smoke tools bake them. Save it as data, not colour.
Normal maps follow `particle_lighting` and cost one texture read a pixel. The graphics
report's `particles` block counts `shadowed_draws` and `normal_mapped_draws`.

**Smooth flipbooks (motion vectors).** A flipbook (a node's UV *Animation*) shows one
cell of its texture after another. Effekseer's *Lerp* interpolation cross-fades from one
cell to the next, which shows two faint copies of fast-moving smoke halfway between them.
Shockwave's copy of Effekseer adds a third choice, *Motion vectors* (see *Changes to
Effekseer* below). You give it a second texture laid out exactly like the flipbook, whose
red and green say where each pixel moves by the next cell, and a strength. Each frame is
then pushed along those vectors toward the next before they blend, so the smoke flows
instead of fading: a 16-frame explosion looks like it has many more frames.

- Red is movement along the texture's width (right), green along its height (down), 0.5
  (128) for none. Saved in a linear format (it's data, not colour), as Effekseer loads it
  as a normal image.
- Strength is how many cells a fully red or green pixel moves by the next frame. Tools
  such as Blender or EmberGen write the vectors scaled to a range; set the strength to
  that range divided by the cell size. A negative strength flips both directions.
- Leave a few clear pixels round each cell: a pixel pushed past its cell's edge reads the
  neighbouring cell.
- With no motion vector texture it cross-fades, and `--check` warns.
- In the patched Effekseer editor, pick *Motion Vectors* under *Flipbook Frame Blend* in
  *Basic Render Settings*; *Motion Vector Texture* and *Motion Vector Strength* appear
  below it, and the viewport plays the blend as the game does. The official editor can't
  open an effect saved with it.

`particle_motion_vectors false` cross-fades every flipbook (Low does). The graphics
report's `particles` block counts `motion_draws`.

**Texture detail (PT2).** Effekseer's *Advanced Render Settings* are drawn with its own maths,
so an effect looks the same here as in the Effekseer editor:

- *UV distortion*: a texture whose red and green (0.5 for none) move where the colour,
  alpha and normal textures are read, by up to the intensity, so they ripple and flow. The
  texture is read with its stored values, as the Effekseer editor reads it.
- *Blend texture*: a second texture laid over the colour by *Blend Type*: over it by its
  alpha, added, subtracted or multiplied, with its own alpha texture and UV distortion.
  Chosen with no texture, it's white, as in Effekseer.
- *Falloff* (model parts only, as in Effekseer): the colour moves from *Begin Color* where
  the surface faces the camera to *End Color* edge on, along *Pow*, and is added,
  subtracted or multiplied after lighting; alpha is multiplied by it. Rims that glow,
  shells that fade at their edges.

`particle_detail basic` draws without them, pixel for pixel as before (Low does). The
graphics report's `particles` block counts `uv_distortion_draws`, `blend_texture_draws`
and `falloff_draws`.

**Sorting.** Blended effects are drawn back to front, each by the middle of its own
particles. Its parts draw in the order the effect was made. A `ParticleEffect` with
`sorting parts` sorts each of its parts by its own particles instead, for an effect
spread out far enough that one part can be in front of a neighbouring effect and another
behind it. `sorting per_particle` sorts its parts too, and inside each see-through part
(sprites and models with alpha or multiply blending) draws the particles back to front,
for puffs that pass through each other. It costs a sort of each such part's particles a
frame (the Stats window's *Sorted* line and `player --benchmark`'s `sort_ms`);
`player --check` warns when an effect has nothing it would sort.

| Setting | Text name | What it does |
|---|---|---|
| Soft distance | `soft_distance` | Metres to fade over in front of geometry. -1 keeps the effect's own, 0 turns it off. |
| Sorting | `sorting` | `whole` (the default) sorts the effect as one; `parts` sorts each part by itself; `per_particle` also sorts the particles inside each see-through part. |

`player --effect-info` lists each part of an effect and how it's drawn: supported,
approximated or unsupported, with the graphics setting that turns it off. It needs no
project. `--json file` writes the same list as JSON.

```sh
build/bin/player --effect-info Content/Effects/fire.efkefc
```

```text
Content/Effects/fire.efkefc: loaded
  node 0      supported     sprite
  node 0      supported     soft particles: fades over 0.5 m to the scene behind it [soft_particles]
  node 1      supported     sprite (distortion): bends the scene behind it by up to 0.2 m along its surface; one layer: see-through particles drawn before it are covered by the scene it shows [particle_distortion]
  node 2      supported     sprite (lit): lit by every light with particle_lighting scene, by the sun and ambient light with simple [particle_lighting]
  node 2      supported     normal map: bends the lighting across each particle, so smoke looks round [particle_lighting]
  node 2      supported     shadows: darkened where the lights' shadows fall (sun, or every light) [particle_shadows]
```

It exits with 1 when the effect can't load or has a problem that isn't a warning.

## Changes to Effekseer

Shockwave builds Effekseer 1.7.3.0 with a few changes of its own, kept as patches in
`cmake/patches/effekseer` and applied when the build downloads it. Effects that don't use
a change load and play exactly as in the official Effekseer.

| Patch | What it adds |
|---|---|
| `0001-flipbook-motion-vectors.patch` | Flipbook interpolation *Motion vectors* (2), with a motion vector texture and strength. Only an effect that uses it stores the two extra values, so older effects keep their layout; an effect saved with it needs this patched Effekseer. |
| `0002-editor-build-fixes.patch` | Missing `<cstdint>` includes, so the editor's C++ parts build with GCC 13 and newer. Editor only. |
| `0003-flipbook-motion-vectors-editor.patch` | The editor side of 0001: the *Motion Vectors* choice, its texture and strength in *Basic Render Settings* (English, Japanese, Spanish), saving them, and Effekseer's own shaders, so the editor's viewport draws the blend. The shader source is the DirectX 11 HLSL; only the OpenGL shaders (which the Linux editor uses) are regenerated from it. Editor only. |
| `0004-aligned-allocator.patch` | Effekseer's aligned allocator gave 16-byte alignment to types declared `alignas(32)` (draw sets, instance chunks and groups). GCC 15 at `-O3` crashed on it; it now aligns to at least 32 bytes. |

To change a patch, edit a clean Effekseer 1.7.3.0 checkout, write it out with
`git diff > cmake/patches/effekseer/<name>.patch`, and configure again: the build resets
its copy of Effekseer and applies every patch, in name order. A patch that no longer
applies stops the configure with its name. Shockwave itself only compiles the files 0001
changes; the editor-only patches still have to apply, so they are checked on every
configure too.

### The Effekseer editor

The official editor doesn't know Shockwave's additions. To build one that does, on Linux:

```sh
cmake/BuildEffekseerEditor.sh
~/.local/share/shockwave/effekseer-editor/effekseer-editor
```

The script lists the packages it needs at its top (for Arch Linux: `git-lfs`, `cmake`,
`ninja`, `dotnet-sdk` and a few X11, OpenGL and GTK libraries). It downloads Effekseer
1.7.3.0 with its submodules, the editor's images and fonts from Git LFS, applies every
patch in `cmake/patches/effekseer`, and builds the C++ viewer and the C# editor. It takes
a few minutes and about 600 MB. Give it a folder to build somewhere else. Run it again
after a patch changes: it reuses the download and rebuilds what changed.

The editor targets .NET Core 3.1, which is no longer shipped; the `effekseer-editor`
launcher runs it on the newer .NET that's installed (`DOTNET_ROLL_FORWARD=Major`).

To regenerate the editor's OpenGL shaders after changing the HLSL in
`Dev/Cpp/EffekseerRendererDX11/EffekseerRenderer/Shader`, build `ShaderTranspiler` from
[LLGI](https://github.com/altseed/LLGI) (`tools/`), run the OpenGL part of
`Dev/Cpp/CreateShader.py` from `Dev/Cpp`, then `combine_shader.py` from
`Dev/Cpp/EffekseerRendererGL/EffekseerRenderer`. With unchanged HLSL, it reproduces
Effekseer's shipped shaders byte for byte.

## Check effects for mistakes

`player --check` loads every effect the way the game does and reports what's wrong:

```sh
build/bin/player --check
```

It checks each scene's `ParticleEffect`s, then every other `.efkefc` in `Content`,
because game code can play those too. You'll see lines like these:

```text
Scenes/main.swscene: entity 'Torch': ParticleEffect Effects/fire.efkefc: Missing texture Flame01.png (can't open file)
Scenes/main.swscene: entity 'Smoke': ParticleEffect has no effect file
warning Content/Effects/portal.efkefc: node 3: sprite with a custom .efkmat material: not drawn: custom materials need compiling for Shockwave, which isn't done yet
```

It reports these problems, which fail the check:

- a `ParticleEffect` with no effect file, a missing file, or an `.efkproj`;
- a file Effekseer can't read;
- missing textures and models;
- a `ParticleEffect` without a `Transform`, a `scale` of 0 or less, or a negative `speed`.

Warnings name the parts of an effect that Shockwave doesn't draw yet (see Limits below).
They don't fail the check, because the rest of the effect still plays.

In the editor, the same problems appear in the `ParticleEffect`'s Inspector, errors in
red and warnings in yellow. The Console shows them as `LogEffects` messages.

## See effects from the command line

Screenshots include effects, drawn exactly as players see them:

```sh
build/bin/player Games/Sample/Sample.swproject --scene Games/Sample/Scenes/effects.swscene --screenshot fx.png --frames 30
```

`player --benchmark` reports what effects cost: their GPU pass, named `particles`, and
their CPU time.

```sh
build/bin/player --scene Games/Sample/Scenes/effects.swscene --benchmark 5 --json out.json
```

You'll see lines like these, and `effects_update_ms`, `effects_build_ms` and a
`particles` object in the JSON:

```text
  pass particles                6.835 ms
effects cpu:  0.153 ms simulation (worker) + 0.089 ms build (2 effects, 219 particles, 6 draws, 868 vertices)
particles:    152 average, 301 peak (cap 20000)
  simulate    0.153 ms (worker; main thread waited 0.045 ms)
  build quads 0.089 ms (main thread)
  upload      0.010 ms (main thread, 0.03 MB a frame)
  gpu draw    4.892 ms (particles pass)
```

(That's the software driver, so the GPU times are far higher than on a real GPU. The
`pass` line is the last frame; the `particles:` block is the average over the run.)

The `particles:` block splits the cost into the four stages a particle goes through
each frame, averaged over the run. "What it costs" below says what each one means.

## Reload effects

Every effect file and the textures and models it uses are watched. Save any of them and
the effects that use them reload within half a second. The Console logs
`Reloading Effects/laser.efkefc`. Scene effects start again from their first frame. This
works in the editor, during Play and in the player.

| To do this | In the editor | In a text file | On the command line |
|---|---|---|---|
| Add an effect to a scene | Create > Particle effect | a `ParticleEffect` block in the `.swscene` | |
| Pick the effect | Inspector > the effect list | `effect "Effects/laser.efkefc"` | |
| Edit an effect | Inspector > Show file, then open it in Effekseer | | |
| Play it again | Inspector > Restart | | |
| Reload everything | Inspector > Reload | | |
| Hide effects in the viewport | View > Particle effects | | |
| Check for mistakes | Inspector, Console | | `player --check` |
| See it | the viewport | | `player --screenshot out.png` |
| Measure it | Window > Stats > Particle effects, and the `particles` GPU pass | | `player --benchmark 5` |
| Stress test it | open `Scenes/particle-stress-16v16.swscene` | | `player --scene .../particle-stress-16v16.swscene --benchmark 20` |

## In the editor

While you edit, effects play in the viewport so you can see your changes. When Play
starts or stops, every effect starts again from its first frame, as it would in the game.
While Play is paused, effects freeze.

## What it costs

Measured on the sample's two lasers at 1280 x 720, on the software Vulkan driver
(llvmpipe), which is much slower than any real GPU:

| Part | Time per frame |
|---|---|
| GPU, `particles` pass | 0.41 ms |
| CPU, simulation (on a worker thread, alongside the rest of the frame) | 0.16 ms |
| CPU, building the triangles (main thread) | 0.08 ms |

With no effect on screen, the `particles` pass is left out of the frame, so it costs
nothing. Window > Stats shows the same numbers for your own effects while the editor
runs, under Particle effects and GPU time per pass.

Each frame, a particle goes through four stages, and `player --benchmark` times each:

| Stage | Where | What it is |
|---|---|---|
| simulate | a worker thread | Effekseer moves, spawns and ages every particle. The main thread only pays for it when it has to wait for the worker before building (`main thread waited`). |
| build quads | main thread | Each particle becomes a camera-facing quad: 4 vertices of 84 bytes, or, for plain sprites with `particle_gpu_sprites` on, one 64-byte record the GPU turns into the quad. |
| upload | main thread | The renderer gathers the frame's quads and copies them into GPU memory. |
| gpu draw | GPU | The `particles` pass: every quad blended into the scene. Big, overlapping smoke costs the most here. |

### The particle stress test

`Games/Sample/Scenes/particle-stress-<N>v<N>.swscene` is a firefight: two teams of N
rifles behind cover, 30 m apart, every rifle firing about twelve rounds a second (muzzle
flash, flame, sparks, a tracer and smoke per shot), bullets landing on both lines of
cover (flash, sparks, dust), burning wrecks with smoke columns, and grenades going off.
The camera stands just behind one team, so the near flashes and smoke overlap the far
ones. `Games/Sample/Tools/MakeParticleStress.py` writes the scenes and the four
`firefight-*.efkefc` effects they use; change it and run it again rather than editing
the files (the effects carry no Effekseer editor data).

```sh
build/bin/player --project Games/Sample/Sample.swproject \
    --scene Games/Sample/Scenes/particle-stress-16v16.swscene \
    --benchmark 20 --vsync off --fps 0 --json out.json
```

In the editor, open the scene and look at Window > Stats > Particle effects.

Particles alive on average, measured with the null renderer (counts don't depend on the
GPU), and the CPU stages on the cloud build machine:

| Scene | Particles | Peak | simulate | build quads |
|---|---|---|---|---|
| 4v4 | 2,700 | 3,000 | 0.51 ms | 1.28 ms |
| 8v8 | 5,300 | 5,800 | 1.20 ms | 2.95 ms |
| 16v16 | 10,700 | 11,200 | 2.03 ms | 4.36 ms |
| 24v24 | 16,000 | 16,700 | 3.57 ms | 5.79 ms |
| 32v32 | 17,800 | 20,000 | 4.16 ms | 5.50 ms |

32v32 is at the limit: it wants about 21,700 particles, more than the 20,000 budget. The
scenes give each effect a priority: impacts on cover and smoke columns are background (0),
rifles normal (1), grenades important (2). When the pool fills, background effects give
way (see [Budget, priority and culling](#budget-priority-and-culling)), so the grenades
still play in full:

| 32v32 | Important (grenade) particles, average |
|---|---|
| Unlimited pool (`max_particles 100000`) | 432 |
| Everything normal priority (`STRESS_BACKGROUND_PRIORITY=1`), the old behaviour | 122 |
| Background effects give way | 431 |

How to read a run, to decide what to change first:

- **build quads and upload are most of the main thread's time**: check that
  `particle_gpu_sprites` is on (see [GPU sprites](#gpu-sprites)), and that your sprites can
  use it.
- **main thread waited is large, or you need more than 20,000 particles**: the
  simulation itself is the limit, which only moving it to compute shaders on the GPU
  fixes.
- **gpu draw is the biggest number**: it's the pixels, not the particle count. Fewer or
  smaller blended quads (smoke especially), or drawing particles at a lower resolution,
  help; neither change above does.

To keep frames steady, effects don't allocate memory each frame once they've settled.
Effekseer keeps its particles in a fixed pool, and the triangle lists and GPU buffers are
reused, growing only when a frame needs more. By default at most 20,000 particles are
alive at once, across every effect (the project key `max_particles`). Past that, new
particles aren't spawned.

## GPU sprites

With `particle_gpu_sprites true` (the default in every preset), plain camera-facing sprites
skip Effekseer's corner maths and the CPU's triangles: each sprite becomes one 64-byte
record (`ParticleSprite`), and `particle_sprite.vert` makes its quad. It looks exactly the
same (the GPU check compares both ways: RMSE 0.0). A sprite uses it when its node is:

- a *Billboard* or *Rotated Billboard* sprite (not fixed-axis or free-rotation),
- drawn with Effekseer's basic unlit shader (no lighting, distortion, alpha texture, UV
  distortion, blend texture or custom material),
- not depth sorted by Effekseer (*Depth sort* off), with no view offset,
- in an effect not sorted `per_particle`,
- and the sprite itself is a rectangle with one colour (no per-corner colours or custom
  corner positions). Those sprites of the node are drawn after the others, on the
  triangle path.

Everything else (lit smoke, ribbons, tracks, rings, models) keeps the triangle path.
`particle_gpu_sprites false` puts every sprite back on it, exactly as before. A renderer
that doesn't draw sprites gets them turned into triangles first (`Renderer::drawParticles`).

The 16v16 stress scene, 1280 x 720 on the software Vulkan driver of the cloud build
machine (busy, so a few runs each; the GPU numbers are the software driver's):

| | build quads | upload | uploaded a frame |
|---|---|---|---|
| `particle_gpu_sprites false` | 7.1 to 7.3 ms | 1.07 ms | 3.4 MB |
| `particle_gpu_sprites true` | 4.9 to 5.1 ms | 0.18 ms | 0.65 MB |

With the null renderer (build alone), build quads drops 30 to 45% across runs. The rest is
Effekseer walking its instances, which no drawing change removes.

## Half-resolution smoke

Big soft clouds are mostly overdraw: many layers of see-through sprites over a lot of the
screen. Mark such an effect `low_res` (the `ParticleEffect` field, or `low_res 1` in its
`.swfx` bundle), and with the `particle_resolution half` setting its alpha-blended parts
are drawn at half the screen's width and height, a quarter of the pixels:

1. *particles (half)*: a half-size depth is made from the scene's, each pixel the farthest
   of the 2 x 2 under it, so smoke is never hidden by something it's really in front of.
   Then the marked parts draw into a half-size colour target, premultiplied, tested
   against that depth (soft particles, lighting and shadows work as at full size).
2. *particles (half) composite*: the half picture is blended over the scene. Each pixel
   takes its four nearest half pixels, weighted by distance and by how close their depth is
   to its own, so the smoke stays off the edges of nearer things (a post in front of a
   cloud keeps a clean outline).

Only alpha-blended, non-distortion parts go to half size. Additive sparks, heat haze and
everything in effects that aren't marked stay at full size. Mark clouds, dust and fog
banks; not sparks or small detailed sprites, which blur.

`particle_resolution full` (the default in every preset) draws everything at full size,
pixel for pixel as before: no extra passes, no memory. With `half`, the targets are made
the first frame a marked effect is on screen and freed when none is (or the setting goes
back to full). `player --graphics-report` shows the passes, `half_draws` and the targets'
memory under *half-resolution particles*.

Thirty big puffs filling the screen, 1280 x 720 on the software Vulkan driver of the cloud
build machine:

| | particles' GPU time | difference from full |
|---|---|---|
| `particle_resolution full` | 163 ms | |
| `particle_resolution half` | 58 ms (45 half, 12 composite, 0.4 the rest) | RMSE 0.55 |

A real GPU is far faster at both, but the saving comes from the same place: a quarter of
the pixels shaded.

## Budget, priority and culling

Three things keep a busy scene within its particle budget, so the effects that matter are
the ones that still play.

**Priority.** `ParticleEffect` has `priority`: 0 background (ambient smoke, dust, impacts
on scenery), 1 normal (the default), 2 important (explosions near the player, anything
the player must see). One-shots from code pass it in `Effects::PlayOptions`, and bundles
have a `priority` line ([EffectBundles.md](EffectBundles.md)). As the pool fills:

| Pool in use | What happens |
|---|---|
| under 85% | Everything plays. |
| 85% | New priority 0 plays are refused. |
| 95% | New priority 1 plays are refused too, and the oldest priority 0 effect stops making particles each frame (the ones it made finish). |
| any | Priority 2 always plays. If the pool is past 95%, it stops the oldest priority 0 effect to make room. |

A refused looping effect starts once there's room again. `player --benchmark` and
Window > Stats count the refused plays and stopped effects, and the benchmark shows live
particles by priority.

**Off screen.** Each effect has a bounding sphere: its `bounds` radius from a bundle, or
the furthest particle seen from its centre so far plus 25%. Outside the camera's view its
triangles aren't built, but it keeps simulating, so it looks right when you turn back. An
effect that hasn't been drawn yet is always built once, to measure it. Select an entity
and open Window > Effects to see its bounds as three rings in the viewport.

**Far away.** `max_distance` (metres, 0: never) on `ParticleEffect` and in bundles: beyond
it a one-shot isn't started, and a running effect is paused and hidden until the camera
comes back within range.

**particle_quality** (graphics setting: `low`, `medium`, `high`; the Low preset uses low,
Medium medium, High and Ultra high):

| | high | medium | low |
|---|---|---|---|
| `max_distance` | as authored | x 0.8 | x 0.6 |
| Priority 0 effects | as above | start only under 50% pool use | never start |
| Effekseer dynamic input 3 | 1 | 0.5 | 0 |

An effect author can read dynamic input 3 in the Effekseer editor (for example to thin a
spawn rate on lower settings). The engine sets it on every effect it plays and uses no
other dynamic input.

**Switching it off.** With every priority left at 1 and `max_distance` 0, nothing is
stopped, nothing is hidden for distance, and only plays that couldn't have spawned anyway
(pool 95% full) are refused. `particle_quality high` keeps effects as authored; off-screen
effects are still skipped, which changes nothing on screen (tested byte for byte).

## Limits

- Custom materials made in Effekseer's material editor (`.efkmat`) aren't drawn yet.
  Those parts are skipped, and `player --check` warns about them.
- Effekseer's GPU particles aren't drawn yet.
- Heat haze is one layer: see-through particles drawn before it are covered, and two
  hazes don't bend each other.
- Particles take shadows (lit parts) but don't cast them.
- With soft particles on, see-through parts that write depth (*ZWrite* on a blended
  part) no longer do, because the scene's depth is being read. Solid parts still do.
  `player --effect-info` names those parts.
- Half-resolution smoke is drawn before the other see-through particles, so a full-size
  spark behind a `low_res` cloud is drawn over it, not through it. Keep `low_res` for
  clouds that are mostly behind the rest of the effect.
- Sounds inside an effect aren't played. Put an `AudioSource` next to the effect instead.
- Particles are sorted one by one only with `sorting per_particle`, and only inside a
  part: two parts that cross each other can still overlap in the wrong order. Ribbons,
  rings and tracks keep their order (their pieces are joined).

## How it works

For people changing the engine:

- `Source/Runtime/Effects` is the module. `Effects` owns an Effekseer `Manager` with
  every running effect. The editor and the player each make one, and call `update()`
  and `render()` once per frame. `EffectsWorld` is `game.effects()`, one per Play session.
- `update()` matches the running effects to the world's `ParticleEffect`s, checks files
  for changes, and starts the frame's simulation as a job on the job system. `render()`
  waits for that job, then builds the triangles. Every other call waits for it too, so
  Effekseer is only ever used by one thread at a time.
- `EffekseerBridge` is a "capture" renderer. Effekseer's own sprite, ribbon, ring, track
  and model renderers write their vertices into it on the CPU, and it turns them into a
  `ParticleDrawList` (`Renderer/Particles.h`): world-space vertices, indices, and one
  batch per texture and blend mode.
- `Renderer::drawParticles` hands that list to the renderer plugin. The Vulkan renderer
  draws it in a `particles` render graph pass, after the `scene` pass, into the HDR scene
  color with depth testing (`RendererParticles.cpp`, `particle.vert`, `particle.frag`).
  When soft particles or heat haze read the scene's depth, the pass keeps depth
  read-only and samples it from a bindless slot; solid parts that write depth are drawn
  first, in a *particles (depth writing)* pass. Heat haze reads a *particle background
  copy* of the scene color made just before. Lit parts read the light table and the
  cluster lists. The null renderer ignores it.
- Each running effect is captured as its own group, so batches never merge across
  effects. `sortBatches` orders the groups back to front by the middle of their bounds
  (or each batch by its own, for `sorting parts`), keeping the made order on ties. For
  `sorting per_particle`, `CaptureRenderer::sortParticles` first reorders each Alpha or
  Multiply batch's indices, a sprite quad or model instance at a time, far to near
  (a stable radix sort on 16-bit distances; vertices stay put).
- Effekseer's textures are loaded with Shockwave's image loader into the renderer's
  bindless texture table. Effekseer can free a texture during the simulation job, so the
  handle is queued and freed on the main thread at the next `update()`.
- Effekseer counts time in frames at 60 per second. The simulation is given the real frame
  time in those units, so effects run at the same speed at any frame rate.
- `cmake/Effekseer.cmake` builds only Effekseer's runtime, from release 1.7.3.0. It's MIT
  licensed; the license is copied to `build/bin/licenses/Effekseer-LICENSE.txt`.

The sample's `laser.efkefc` is Effekseer's `Laser01` example, under the same MIT license.
Its three textures in `Content/Effects/Texture/` are drawn by
`Games/Sample/Tools/GenerateEffectTextures.py` and are part of this project, also under
MIT.
