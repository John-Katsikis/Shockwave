# Team workflow

What keeps several people's work on one Shockwave game from colliding: the editor never
saves over someone else's change, and (as the later parts land) assets move with their
references, large files go through Git LFS, scenes merge, and CI checks every project.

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
  file is opened as it is on disk).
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

**Locking (optional).** Edit > Preferences > **Git status and locks in Content** (the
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
