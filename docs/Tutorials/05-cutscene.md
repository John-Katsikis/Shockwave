# A cutscene: the gate opens

Someone walks up to a gate. It grinds open, they walk through, and three cameras catch it, with black
bars and a shake as the gate hits the top. You'll write it as a sequence, then render it to pictures you
can make a video from.

![Three moments from the cutscene](images/cutscene.jpg)

**You need** the [Outpost project](README.md#set-up-outpost). It takes about 30 minutes.

## 1. An actor

Borrow the Sample's mannequin, a free character with nine animations:

<!-- tutorial: run expect "Walk_Loop" -->
```sh
mkdir -p "$GAME/Content/models" "$GAME/Content/Sequences"
cp Games/Sample/Content/models/Mannequin.glb "$GAME/Content/models/"
build/bin/player "$GAME" --animations models/Mannequin.glb
```

That lists its *clips*. You play one by its name, exactly as written there.

## 2. The set

Save this as `Scenes/gate.swscene`:

<!-- tutorial: file Scenes/gate.swscene -->
```text
shockwave_scene 3

entity "Environment"
  Environment
    sky_color 0.42 0.5 0.65 1
    ground_color 0.2 0.17 0.14 1
    ambient_intensity 0.9
    shadow_distance 40
end

entity "Sun"
  Transform
    rotation -28 145 0
  Light
    type Directional
    color 1 0.84 0.64 1
    intensity 3
end

entity "Ground"
  Transform
    position 0 -0.5 0
    scale 60 1 60
  MeshRenderer
    mesh cube
    texture white
    tint 0.2 0.17 0.12 1
    roughness 0.95
end

entity "Wall left"
  Transform
    position -7 2 0
    scale 10 4 1
  MeshRenderer
    mesh cube
    texture white
    tint 0.34 0.3 0.26 1
    roughness 0.9
end

entity "Wall right"
  Transform
    position 7 2 0
    scale 10 4 1
  MeshRenderer
    mesh cube
    texture white
    tint 0.34 0.3 0.26 1
    roughness 0.9
end

entity "Lintel"
  Transform
    position 0 6 0
    scale 24 4 1.2
  MeshRenderer
    mesh cube
    texture white
    tint 0.28 0.25 0.22 1
    roughness 0.9
end

entity "Gate"
  Transform
    position 0 2 0
    scale 4 4 0.3
  MeshRenderer
    mesh cube
    texture white
    tint 0.12 0.13 0.15 1
    roughness 0.4
    metallic 0.8
end

entity "Traveller"
  Transform
    position 0 0 9
    rotation 0 180 0
  ModelRenderer
    model models/Mannequin.glb
  Animator
    clip Walk_Loop
end

entity "Wide camera"
  Transform
    position 7 2.6 13
    rotation -5 32 0
  Camera
    fov 50
    primary 1
end

entity "Close camera"
  Transform
    position 1.3 1.7 0.9
  Camera
    fov 40
    near_plane 0.05
    primary 0
  CameraTarget
    look_at "Traveller head"
    damping 0
end

entity "Traveller head"
  Parent
    entity "Traveller"
  Transform
    position 0 1.5 0
end

entity "Behind camera"
  Transform
    position 0 2.2 6.5
    rotation -6 0 0
  Camera
    fov 45
    primary 0
  CameraShake
    max_angle 1.5
    max_offset 0.05
end

entity "Gate opens"
  SequencePlayer
    sequence "Sequences/gate.swsequence"
    play_on_start 1
end
```

Two helpers do quiet work here. A `CameraTarget` keeps a camera looking at something, so you place
it once and it follows by itself. It looks at an empty entity at head height, because the character's
own origin is between its feet.

## 3. Time

A sequence is a list of things that happen at times. Save it as `Content/Sequences/gate.swsequence`:

<!-- tutorial: file Content/Sequences/gate.swsequence -->
```text
swsequence 1
duration 11

bind who entity "Traveller"
bind gate entity "Gate"
bind wide entity "Wide camera"
bind close entity "Close camera"
bind behind entity "Behind camera"

# Walk up, wait, walk through.
track who Transform.position
  key 0 0 0 9
  key 4 0 0 3
  key 7.5 0 0 3
  key 11 0 0 -2.25
track who Animator.clip
  key 0 "Walk_Loop"
  key 4 "Idle_Loop"
  key 7.5 "Walk_Loop"

# Up it goes: slow to start, slow to stop.
track gate Transform.position
  key 4.6 0 2 0
  key 7 0 5.6 0 smooth

# A thump as it reaches the top.
track behind CameraShake.trauma
  key 6.9 0
  key 7 0.7
  key 7.8 0

camera 0 wide
camera 3.4 close
camera 5 behind
camera 8.6 wide blend 1.6

letterbox 0 on fade 0.6
letterbox 10.2 off fade 0.6

event 4.6 gate_moves
event 7 gate_open
```

- **`bind`** gives a thing in the scene a short name.
- **`track`** moves one field through its keys. Any field of any component will do: a light's
  intensity, a fog volume's weight, a clip's name.
- The character covers 6 m in the first 4 s, which is 1.5 m/s: about the pace of the walk clip. When
  feet slide, change the time or the distance until those agree.
- **`smooth`** eases in and out. Leave it off for machines that jerk.
- **`camera`** cuts, or with `blend` glides. Cut on something that happens. It's what makes a cut
  feel right.
- **`event`** lets the game react. A circuit hears it with `Sequence.OnEvent`, code with
  `game.sequences().events()`.

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player "$GAME" --sequences Sequences/gate.swsequence
build/bin/player "$GAME" --check "$GAME/Scenes/gate.swscene"
```

Watch it:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/gate.swscene"
```

Hold **Space** to skip it. Players can always skip, unless you untick `skippable`.

## 4. The same thing, by hand

Now open the scene in the editor, select **Gate opens** and press **Edit in Sequencer**. Everything you
typed is on a timeline.

1. Drag the red playhead. The scene follows, and nothing you do here is saved into it.
2. Tick **Look through** to see it as the cameras do.
3. Drag the `close` shot a little later. Does the cut feel better?
4. Tick **Auto-key**, put the playhead at 2 s, and move the Traveller to one side. You made a key.
5. **Ctrl+S** saves the file, laid out just like the one you wrote.

> **Try it**
> - Swap a camera's order, and tell the story from behind first.
> - Add sound: `audio 4.6 "Audio/Library/..." on gate`, with a clip from `Content/Audio/Library`.
> - Key the Sun's `Light.intensity` so the picture brightens as the gate opens.

## 5. Make a film of it

The player can render a sequence frame by frame. However slow your computer is, the result is smooth:

```sh
build/bin/player "$GAME" --scene "$GAME/Scenes/gate.swscene" \
    --render-sequence "Gate opens" --out frames --fps 30 --size 1920x1080 --graphics-preset ultra
ffmpeg -framerate 30 -i frames/frame_%06d.png -pix_fmt yuv420p gate.mp4
```

([ffmpeg](https://ffmpeg.org) is a free tool of its own.) Rendering twice gives the same frames, so you
can change one shot and render again without surprises.

## What you know now

- A sequence binds things, moves their fields, and cuts between cameras.
- Match distance and time to the clip, and feet stay put.
- Cameras can aim themselves.
- The file and the panel are the same thing. Use whichever is quicker.

More: [Sequences.md](../Sequences.md) and [Animation.md](../Animation.md).
