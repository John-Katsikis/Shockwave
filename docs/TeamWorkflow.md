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
