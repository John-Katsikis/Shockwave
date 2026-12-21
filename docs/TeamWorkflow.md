# Team workflow

What keeps several people's work on one Shockwave game from colliding: the editor never
saves over someone else's change, assets move with their references, large files go
through Git LFS, scenes merge and split into layers, compressed textures are shared, and CI
checks every project. How
changes get in (branches, pull requests, rules): [Contributing](Contributing.md).

## Outside changes

The editor remembers the open scene (or the prefab open for editing) as it was loaded or
saved: its size, modification time and a hash of its bytes. Once a second while the window
has focus, and as soon as it gets focus back, it compares size and time; when either
differs it hashes the file to be sure, so a file touched without a change in content
(a checkout that rewrites the same bytes) isn't reported.

- **Changed on disk, nothing unsaved here:** the editor reloads it, keeps the selection by
  identity (else by name) and says so in the Console: "factory.swscene changed on disk and
  was reloaded."
- **Changed on disk, with unsaved edits here:** a dialog offers **Keep mine** (the next save
  overwrites the file on disk) and **Reload theirs** (your edits are written first to
  `Saved/autosave/<scene>.before-reload.swscene`, which the Console names, then the
  file is opened as it is on disk). **Merge** combines both with the
  [scene merge](#scene-diff-and-merge): the file as you loaded it is the base, what is open
  is yours, the disk's is theirs. The result opens as unsaved edits (Ctrl+Z goes back to
  yours); where you both changed one field yours is kept, and a list of the conflicts opens
  (also in the Console).
- **Save never overwrites blindly:** before writing, the editor compares again; a change
  since the load opens the same dialog instead of saving. Saving itself writes a temporary
  file and renames it over the scene, so a crash mid-save never leaves half a file.
- **Deleted on disk:** one Console line; saving writes it again.
- **During Play** nothing is checked; the check runs once Play stops.

Tests: `file_watch` (unit: unchanged, touched, changed, deleted, replaced by a file of the
same size, forgotten) and `editor_outside_change` (gpu: `editor <project>
--outside-change-test` has another "program" rewrite the open scene; the editor reloads it
with the selection kept, then with an unsaved edit a second change stops Save until Keep
mine).

## Moving assets

Renaming a file on disk breaks everything that names it. Move it with the editor or the
player instead, and every reference follows:

```sh
build/bin/player --project <file.swproject> --move-asset textures/wood.png textures/timber/wood.png --dry-run
build/bin/player --project <file.swproject> --move-asset textures/wood.png textures/timber/wood.png [--json out]
```

Paths are inside Content. A folder moves with everything in it; an asset's `.swimport`
goes with it. The plan comes first ("6 references in 4 files will be updated"), with each
line as it will read; `--dry-run` prints it and changes nothing. In the editor, right-click
a Content tile for **Rename or move...**, or drop a tile on a folder; the dialog shows the
same plan, and the open scene is reloaded afterwards when it changed.

How references are found: the asset graph ([AssetResidency.md](AssetResidency.md)) reads
each format with its own parser and says which file and line name which asset (scenes,
prefabs, materials, circuits, UI documents and stylesheets, sequences, effects, surfaces,
post-process profiles). On those lines only the words that resolve to a moving file are
rewritten, in the form they were written in: a Content name, a path relative to the file
(an RML document's stylesheet), or a project path (the project's `game_circuit`). A moving
file's own relative links are rewritten too. Text model files (`.gltf`, `.mtl`) are read
for relative names. A `#` comment, or a path inside a longer path, is never touched.

Refused, with nothing changed: the source is missing, the target exists, a path leaves
Content, or a reference isn't where its file says (`AssetMoveUnfound`: fix that line by
hand). In the editor also: the open scene refers to it and has unsaved changes.

All or nothing: the edits are written first, then the files move; any failure puts every
file back as it was. The tool doesn't call git: after a move, `git add -A` records it as a
rename.

Test: `asset_move_cli` (on a copy of Sample: the dry run changes no file, a failure forced
part-way with `SHOCKWAVE_TEST_ASSET_MOVE_FAIL_AFTER` restores every byte, a texture used by
scenes, a prefab and a material moves and `--check` stays clean, a folder moves, a comment
naming a path is untouched, refusals).

## Large files and locking

Textures, models and sounds are large binary files that git can't merge. A new project's
`.gitattributes` sends `*.png *.jpg *.tga *.exr *.hdr *.glb *.fbx *.blend *.ogg *.wav *.ttf`
through [Git LFS](https://git-lfs.com) and marks them `lockable`; baked `.swnavmesh` files go
through LFS too. Run `git lfs install` once on each machine. An existing project can copy the
lines from `Templates/Blank/gitattributes.in` (then `git add --renormalize .`).

**A clone without Git LFS** has small text "pointer" files where the real files should be.
Shockwave recognises them (under 1 KiB, starting `version https://git-lfs.github.com/spec/v1`)
instead of failing to decode them: the Content panel and `player --check` say, for each one,
"Content/textures/grid.png is a Git LFS pointer, not the real file. Install Git LFS and run
git lfs pull." (`--check` code `AssetLfsPointer`, exit 1).

**Locking (optional).** File > Preferences > **Git status and locks in Content** (the
preference `source_control = git`; default `none`) makes the editor run git in the background,
every 10 seconds and after each save, with a 5 second limit per command:

- Content tiles show **M** (modified since the last commit), **+** (new) and **L** (locked:
  the accent color when the lock is yours, the error color when someone else's; hover for
  their name).
- A tile's menu offers **Lock (Git LFS)** and **Unlock** (`git lfs lock` / `git lfs unlock`;
  the result is in the Console).
- Saving a scene someone else has locked asks first: **Save anyway** or **Cancel**.

A project folder that isn't in a git repository, or a machine without git or Git LFS, gives
one Console note and no marks (or marks without locks); nothing else changes. Without the
preference the editor never runs git.

Tests: `source_control` (status and lock output parsed from fixed text, and a real temporary
repository's modified and new files), `line_endings` (an LFS pointer texture fails `--check`
with the message), `editor_source_control` (CI: the note outside a repository, marks inside).

## Line endings

Every Shockwave text format is read the same with `\n` or `\r\n` line endings (a Windows
checkout without `.gitattributes` can give `\r\n`), and every writer (scenes, prefabs,
preferences, graphics settings, `.gitignore`, `editor.swstate`) writes `\n` on every
platform, so a save never turns a whole file into a diff. The template's `.gitattributes`
also pins the text formats to `eol=lf`.

Test: `line_endings` (each of Sample, ShippingDemo and Arena with every text file converted
to `\r\n`: `--check` finds nothing, and a scene written from them has no `\r`).

## Identities

Each entity can carry a `PersistentIdentity` (a lowercase UUID, unique in the scene; see
[Levels](Levels.md)). Scene format 3 writes a link to such an entity as `@<id>`:

```text
entity "Lamp"
  Parent
    entity @0f8fad5b-d9cb-469f-a165-70867728950e
end
```

so the link survives the target being renamed, moved to another place in the file or both
people adding entities around it. Without an identity a link is the target's name when
that's unique, else its block position; `--check` warns about a block position in a
version 3 file ("give the target an identity"). Version 2 files load as before (they never
contain `@`) and are saved as version 3.

- File > Preferences > **Give new entities an identity** (`identity_for_new_entities`, on by
  default): every entity made in the editor gets one.
- Edit > **Give every entity an identity**: for scenes made before; one undo step.
- Duplicate gives each copy a new identity, and so does unpacking a prefab copy (its parts
  become ordinary entities). Parts inside a prefab copy keep combining with the copy's
  identity, as before.
- `--check`: two entities in one scene with the same identity is an error (what a bad merge
  makes; `LevelDuplicatePersistentId` for a catalog level's scene).

Test: `ecs` (a link survives its target's block moving and a rename; a missing identity;
the block-position warning; version 2 saves as 3 with the same world; copies get new ids).

## Scene diff and merge

```sh
player --diff-scene old.swscene new.swscene [--json out.json]
player --merge-scene base.swscene ours.swscene theirs.swscene --out merged.swscene
```

Both read the files' structure (entities, components, each field's value), not lines of
text, so reordered blocks and spacing aren't differences, and numbers compare by value.
Neither needs a project or loads assets, so git can run them in any folder and every
component, field and asset name is kept exactly as written. Entities match by identity,
then by name when it's unique in both files, then by position among the rest.

`--diff-scene` prints what changed, entity by entity, and exits 0 when equal, 1 when
different, 2 when a file can't be read:

```text
factory.swscene: 1 added, 1 removed, 1 changed
+ entity "Guard 3" (@5b1e0f8f...)
- entity "Old crate" (@77a0b3c1...)
~ entity "Blast door" (@c41d0a12...)
  Transform.position 4 0 -2 -> 4 0 -3.5
  Collider.enabled 1 -> 0
```

`--merge-scene` is a three-way merge: a change on one side is taken; the same change on both
is taken once; an entity or component removed on one side and untouched on the other is
removed; additions on either side are kept (ours' first), after the entity they followed.
A field both sides changed differently, or an entity one side edited and the other deleted,
is a **conflict**: the scene is written with ours' value there, the conflicts are listed in
`<out>.conflicts.txt` (entity, field, base, ours, theirs) and the exit code is 1, which
tells git the merge needs a look. Conflict markers are never written into a scene: a scene
with markers wouldn't load, so the editor couldn't open it to fix it.

To have git use them, add to the project's `.gitattributes`:

```text
*.swscene diff=swscene merge=swscene
*.swprefab diff=swscene merge=swscene
```

and run once per clone (with `player` from your build, or its full path):

```sh
git config diff.swscene.command "sh -c 'player --diff-scene \"$2\" \"$5\"; true' --"
git config merge.swscene.driver "player --merge-scene %O %A %B --out %A"
```

Shockwave never writes to your git configuration itself.

Test: `scene_merge_cli` (both sides add different entities; both move different ones; an
edit against a delete conflicts; two fields of one component both kept; one field changed
both ways conflicts with ours kept; a file merged with itself over its base is unchanged;
reordered blocks diff as equal; every merged scene passes `--check`; a duplicated identity
fails `--check`).

## Scene layers

A big level can be split into **layers**, one file each, so the lighting artist, the level
designer and the gameplay scripter edit different files and rarely touch the same one. The
level's own file names its layers:

```text
layer "Lighting" factory.lighting.swscene
layer "Gameplay" factory.gameplay.swscene
```

and each layer file names its parent on its first line:

```text
layer_of "factory.swscene"
```

Paths are relative to the parent scene's folder (the plan's example used project-relative
paths; relative to the scene keeps a level and its layers movable as one folder). Layers are
one level deep: a layer file can't name layers of its own. A layer file isn't a level of its
own: `--check`, the navmesh and cover bakes, the editor's scene list and the Levels panel
skip it, and a catalog level that names a layer is an error ("... is a layer of ...; name
the scene itself"). Cook and packaging follow the `layer` lines through the asset graph, so
a packaged level carries all its files.

Loading a layered scene reads every file into one world; each entity remembers its layer.
Links between entities in one file work as before. A link to an entity in another layer
uses the target's identity (`@id`, see Identities): a name link across layers is left empty
with a warning, since another person may rename or add a same-named entity in their file.
Moving an entity to another layer gives it (and what links to it) an identity first.

Saving writes only the files whose text changed, so a lighting tweak touches only the
lighting file. Saves, autosaves and `writeScene` outside the editor stay one flat file
(a save game doesn't care how the level was split).

In the editor (File > New layer..., File > Remove layer):

- the Hierarchy groups entities by layer, with an eye (hide while editing) and a lock (can't
  be selected) per layer, a `*` on a layer with unsaved changes and `>` on the active layer;
- new entities go to the active layer (right-click a layer > Make active);
- right-click an entity > Move to layer, or drag it onto a layer's header;
- removing a layer moves its entities to the main file and leaves the old file on disk (the
  log says where), so nothing is deleted behind your back;
- opening a layer file opens its parent scene;
- outside-change detection watches every file of the scene; Merge isn't offered for a
  layered scene yet (Keep mine and Reload theirs are).

Tests: `ecs` (a three-file scene loads to the same world as the single file; an untouched
save writes nothing; a lighting change rewrites only that file and leaves the others' bytes
and times alone; a cross-layer `@id` link survives; a cross-layer name link warns; nested
layers and loading from a stream are errors) and `scene_layers_cli` (a layered startup scene
passes `--check` with no layer file listed as a level, the cook manifest lists all three
files, and a cross-layer name link fails `--check`).

## Doctor

```sh
player --doctor [--project P] [--renderer null] [--json file]
```

Runs the checks a new team member trips over and prints one line each, `ok`, `FAIL` or
`skip`, with a fix under every failure:

| Check | Fails when |
|---|---|
| `git lfs` | `.gitattributes` sends files through Git LFS and Git LFS isn't installed |
| `lfs pointers` | a file in Content is a Git LFS pointer instead of the real file (fix: `git lfs pull`) |
| `scene merge` | `.gitattributes` names `diff=swscene` or `merge=swscene` and git has no such driver (the fix gives the `git config` lines) |
| `games` | the build leaves out a game the repository's `CMakeLists.txt` lists by default (a build folder keeps its first games list) |
| `gpu` | no GPU can run Shockwave (as `player --gpus`); skipped with `--renderer null` |
| `shared cache` | `SHOCKWAVE_SHARED_CACHE` names a folder that can't be reached (skipped when it's unset) |

The git checks are skipped when the project isn't in a git repository or git isn't
installed; `games` when the engine folder the player was built from isn't there (a packaged
player). It reads git's configuration and never writes it. Exit 0 when nothing failed, 1
otherwise. Test: `doctor_cli` (a project with a pointer file and missing scene drivers
reports both and exits 1; the same project set up exits 0; `--json` agrees).

## Shared texture cache

Compressing a texture takes seconds to minutes, and every machine used to do it for every
texture. With a shared cache the first person, or the build machine, compresses it and
everyone else copies the result.

Point everyone at one folder (a network share, or a folder synced with Dropbox, OneDrive,
Syncthing...): the editor's **File > Preferences > Shared texture cache**, or the
`SHOCKWAVE_SHARED_CACHE` environment variable for the player and tools (the editor's
preference wins when both are set). Only machines with **Add new textures to the shared
cache** on (`shared_cache_write` in the editor's preferences, or
`SHOCKWAVE_SHARED_CACHE_WRITE=1`) add to it: off for people, on for the build machine, so a
half-finished experiment never lands in everyone's cache.

When a texture is needed:

1. the project's own cache (`Saved/Cache/Textures`) is used if it has it;
2. else the shared cache, and its copy is kept in the project's cache;
3. else the texture is compressed here, kept in the project's cache, and added to the
   shared cache when this machine adds to it.

An entry is named after its key alone: a hash of the source file's bytes, the compression
mode, whether it's colour or data, the alpha coverage cutoff and the encoder version. A
path or a time never goes in, so two identical files in different folders share one entry,
and an edited file or a changed `.swimport` setting gets a new one. Entries are written
under a temporary name and renamed. Each starts with a header holding the SHA-256 of what
follows; an entry that doesn't match is ignored (one Console line) and compressed again,
never trusted. A folder that can't be reached costs one 2 s wait, then is skipped until the
editor or player restarts, with one Console line. With neither the preference nor the
variable set, nothing here runs.

```sh
player --cache-info [--json file]   # the project's and the shared cache's entries and size
player --cache-trim 2               # the project's cache down to 2 GiB, least recently used first
```

`--cache-trim` never touches the shared folder: whoever runs it trims it by hand (deleting
old `.swtex` files is always safe). Packaging runs `player --optimise`, so it reads the
shared cache too; cooked data is copied from the same texture cache and isn't cached
anywhere else, so nothing more is shared.

Test: `shared_texture_cache` (two identical files share one entry and every setting changes
the key; a warm shared cache with a cold local one loads without compressing, and the copies
are byte-identical to those compressed without it; a damaged entry is ignored and rebuilt;
an unreachable folder is asked once; trimming removes the least recently used first).
