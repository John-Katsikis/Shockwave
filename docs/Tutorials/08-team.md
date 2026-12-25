# Working together without breaking each other's work

Two people change the same level on the same day. In most engines that's a bad afternoon. You'll play both
people, merge their work, move a file without breaking anything, and split a level so it happens less.

**You need** the [Outpost project](README.md#set-up-outpost) and [Breaking things](07-break.md), whose
files you'll move in step 3. It takes about 20 minutes, all of it in the
terminal. The editor does each of these things as well, and the page says where.

## 1. One level, two people

A small level everyone starts from. The long numbers are identities, which the editor gives to everything
you make. They're how a tool knows it's the same lamp after somebody has renamed it:

<!-- tutorial: file Scenes/shared.swscene -->
```text
shockwave_scene 3

entity "Camera"
  Transform
    position 0 4 9
    rotation -20 0 0
  Camera
    primary 1
end

entity "Sun"
  Transform
    rotation -45 30 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7b01"
  Light
    type Directional
    intensity 2
end

entity "Door"
  Transform
    position 0 1 0
    scale 1 2 0.1
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7b02"
  MeshRenderer
    mesh cube
    texture white
end
```

Now you're Ada, who lights it, and then Ben, who moves the door and adds a crate:

<!-- tutorial: run -->
```sh
cd "$GAME/Scenes"
sed 's/intensity 2/intensity 3.5/; s/rotation -45 30 0/rotation -20 30 0/' shared.swscene > ada.swscene
sed 's/position 0 1 0/position 2 1 0/; s/"Door"/"Front door"/' shared.swscene > ben.swscene
cat >> ben.swscene <<'END'

entity "Crate"
  Transform
    position -2 0.5 1
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7b03"
  MeshRenderer
    mesh cube
    texture white
end
END
cd -
```

What did Ben do? Not which lines changed. What *changed*:

<!-- tutorial: run expect "1 added, 0 removed, 1 changed" -->
```sh
build/bin/player --diff-scene "$GAME/Scenes/shared.swscene" "$GAME/Scenes/ben.swscene" || true
```

## 2. Both, please

A merge takes the file you both started from, yours, and theirs:

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player --merge-scene "$GAME/Scenes/shared.swscene" "$GAME/Scenes/ada.swscene" \
    "$GAME/Scenes/ben.swscene" --out "$GAME/Scenes/merged.swscene"
build/bin/player "$GAME" --check "$GAME/Scenes/merged.swscene"
grep -A 3 "Sun\|Front door\|Crate" "$GAME/Scenes/merged.swscene"
```

Ada's light, Ben's door and his crate. When both change the *same* field, yours is kept, the result still
opens, and `merged.swscene.conflicts.txt` lists what to look at. A scene is never filled with
`<<<<<<<` marks.

You won't often type this. Teach it to git once, and `git merge` does it by itself. Two lines in the
project's `.gitattributes`:

```text
*.swscene diff=swscene merge=swscene
*.swprefab diff=swscene merge=swscene
```

and two commands on each computer, with the full path to your `player`:

```sh
git config diff.swscene.command "sh -c 'player --diff-scene \"$2\" \"$5\"; true' --"
git config merge.swscene.driver "player --merge-scene %O %A %B --out %A"
```

**In the editor:** if a level changes on disk while you have it open, because you pulled or somebody
saved to a shared folder, it asks. **Merge** does what you just did.

## 3. Moving a file

Renaming a texture in your file manager breaks everything that uses it. Let Shockwave do it. First look:

<!-- tutorial: run expect "will be updated" -->
```sh
build/bin/player "$GAME" --move-asset Effects/Library/impact_metal.swfx Effects/Hits/metal.swfx --dry-run
```

It lists every line that would change, in every file. Nothing has moved yet. Now for real:

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player "$GAME" --move-asset Effects/Library/impact_metal.swfx Effects/Hits/metal.swfx
build/bin/player "$GAME" --check
```

If anything goes wrong half way, every file is put back. **In the editor:** right-click a file in Content and
choose **Rename or move...**, or drag it onto a folder.

## 4. Split a level into layers

Merging is good. Not having to is better. A level can be several files, one for each kind of work:

<!-- tutorial: file Scenes/shared.lighting.swscene -->
```text
shockwave_scene 3
layer_of "shared.swscene"

entity "Sun"
  Transform
    rotation -20 30 0
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7b01"
  Light
    type Directional
    intensity 3.5
end
```

<!-- tutorial: file Scenes/shared.swscene -->
```text
shockwave_scene 3
layer "Lighting" shared.lighting.swscene

entity "Camera"
  Transform
    position 0 4 9
    rotation -20 0 0
  Camera
    primary 1
end

entity "Door"
  Transform
    position 0 1 0
    scale 1 2 0.1
  PersistentIdentity
    id "0a5f7e10-6c1d-4b52-8a3e-2f6d1c9b7b02"
  MeshRenderer
    mesh cube
    texture white
end
```

<!-- tutorial: run expect "shared.swscene \(3 entities\)" -->
```sh
build/bin/player "$GAME" --check "$GAME/Scenes/shared.swscene"
```

Three entities, though the file has two: it plays as one level. Ada saves only the lighting file, Ben only
the other. **In the editor:** **File > New layer...**, then drag things onto a layer in the Hierarchy. Each
layer has an eye to hide it and a lock so you can't grab it by accident.

## 5. Somebody new joins

Most first-day trouble has the same few causes. One command looks for all of them, and prints the fix under
each:

```sh
build/bin/player "$GAME" --doctor
```

## What you know now

- Scenes merge by what's in them, not by lines.
- Move files with the tool, and everything that names them follows.
- Layers keep two people out of one file.
- `--check` before you push. It's quick, and it's what CI runs.

More: [TeamWorkflow.md](../TeamWorkflow.md) covers locking big files and sharing compressed textures, and
[Contributing.md](../Contributing.md) how changes get in.
