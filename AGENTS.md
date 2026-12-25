# Shockwave contributor instructions

These are the rules for AI coding agents working on Shockwave. Follow all of them. Read
`docs/Architecture.md` before you change engine code.

## Ground rules

- Preserve existing user changes.
- Every feature needs both an editor UI for people and a text or command-line path for
  tools. That means:
  - a field in the schema;
  - a `--check` rule where mistakes are likely;
  - a way to verify it from the command line.

## Verify your work

- Build the affected targets and run the relevant CTest checks.
- Every new test needs a `TIMEOUT` and one of the labels `unit`, `integration`, `gpu`,
  `timing`, `installed`, `online_mock` or `online_real`; configuring stops otherwise. A test
  every CI build must have goes in `Tests/RequiredTests.txt` (`docs/Testing.md`).
- Visually inspect editor UI changes where a display is available.
- Report any verification limitation honestly.

## Edit scenes and projects

When you write or edit `.swscene` or `.swproject` files:

1. Follow `docs/SceneSchema.md`. After adding components or assets, regenerate it:

   ```sh
   build/bin/player --schema docs/SceneSchema.md
   ```

2. Run the checker, and fix what it reports until it reports no problems:

   ```sh
   build/bin/player --check
   ```

3. Reusable groups of entities are prefabs (`.swprefab` in Content). A scene entity with
   a `Prefab` component lists only what it changes. See `docs/Prefabs.md`.

4. To see a scene, render it to an image:

   ```sh
   build/bin/player --scene <file> --screenshot out.png
   ```

`docs/Projects.md` (section "Authoring with tools and AI") explains this workflow in
more detail.

## Edit circuits

Circuits are visual scripts: `.swcircuit` files in Content (`docs/Circuits.md`). An entity
runs one through its `Circuit` component; the `.swproject`'s `game_circuit` runs for the
whole game. Nodes are listed in `docs/CircuitNodes.md`; regenerate it after adding nodes or
components:

```sh
build/bin/player --node-schema docs/CircuitNodes.md
```

`build/bin/player --check` compiles every circuit and reports problems as file:line. To see
what a circuit compiles to:

```sh
build/bin/player --circuit Circuits/Spinner.swcircuit --dump
```

## Edit procedural graphs

Procedural graphs are `.swpcg` files in Content that fill a scene's `PcgVolume`s
(`docs/Procedural.md`). Nodes are listed in `docs/PcgNodes.md`; regenerate it after changing
them, and bake the scenes that use a graph after changing it:

```sh
build/bin/player --pcg-schema docs/PcgNodes.md
build/bin/player --pcg-bake --scene Scenes/pcg.swscene
```

## Edit controls

Controls live in `Config/Input.swinput`. Follow `docs/InputSchema.md`, and regenerate it
when it needs updating:

```sh
build/bin/player --input-schema docs/InputSchema.md
```

To see which controllers are plugged in and how their inputs are named:

```sh
build/bin/player --devices
```

## Optimise assets

Texture compression and levels of detail are set by `texture_compression`, `mesh_lods`
and `lod_error_pixels` in the `.swproject`, and per asset by a `<asset>.swimport` file
next to it. Check them with:

```sh
build/bin/player --check
build/bin/player --optimise --renderer vulkan --json out.json
```

See `docs/Optimisation.md`.

## Measure performance

Run the benchmark before and after a change, and compare:

```sh
build/bin/player --benchmark 5 --json out.json
```

It reports frame rate, 1% and 0.1% lows, jitter, and GPU time per pass. See
`docs/FramePacing.md`.

## Package a game

Package settings live in `Config/Package.swpackage` (`docs/Packaging.md`). Validate them
with `build/bin/player --check`, then package and verify in one step:

```sh
build/bin/player --package --project <file.swproject> [--output folder] [--no-build]
```

It exits with 1 on any problem and prints `package`, `archive` and `run` lines with the
paths it made.

## Player data

An installed game writes only to per-user folders named by its application ID, never beside
itself (`docs/UserPaths.md`). Run from source, it uses the project's `Saved/`. Tests that
run a packaged game must pass `--user-dir <temp>`, so they never touch real player data:

```sh
build/bin/player --project <file.swproject> --user-paths [--json -]
```

## Diagnostics and crashes

A player playing keeps a rotating log and a session marker in its Logs folder, and every
run writes a crash report to its Crashes folder on a fatal fault (`docs/Diagnostics.md`).
Name a report's frames, and see whether the last run ended cleanly, with:

```sh
build/bin/player --symbolize <report.crash.txt> [--symbols <package>-symbols]
build/bin/player --project <file.swproject> --diagnostics [--json -]
```

Never add a way for a shipped program to crash on request: tests crash `crash_program`.
`--inject-device-lost N` tests the lost-GPU path instead (a package refuses it).

Start programs with `shockwave::runProcess` (Core/Process.h): an argument vector, never a
command string through a shell. Check paths read from data files with
`shockwave::checkRelativePath` (Core/SafePath.h) before using them.

## Levels

A game's levels, their scenes, kinds, entry and links are in an optional level catalog named
by the project's `levels` key (`docs/Levels.md`, `docs/LevelSchema.md`). Without one, the
startup scene is the only level. `--check` loads every level's scene and follows its
LevelExits, LevelSpawns and Checkpoints; `--levels [--json -]` lists them, and
`--level <id>` starts in one. After changing the format, components or codes, regenerate
the schema:

```sh
build/bin/player --level-schema docs/LevelSchema.md
```

## Level lifetime

One level plays at a time, owned by `LevelHost` (`docs/LevelLifetime.md`). Game code asks
for another with `game.flow().request(id, spawn)` (or `game.requestLevel(id)`), which gives
a ticket or a stable `TravelError` code; one travel is active at a time (`Busy`). Never
keep a `GameContext` or `game.flow()` past its level, never destroy a GameMode or swap
the world from inside a callback: the host does it in `process()`, after the frame, and
staged travel takes two frames. An `EntityRef` from an
earlier level doesn't resolve. Editor Play runs on a copy of the authored scene, so code
that edits the scene must check `playing()`.

The player's own menu, pause, loading and error screens are `AppShell`
(`docs/AppShell.md`, project key `app_shell`), with a separate UI context and a `flow`
data model; never reach it from game code. Check a change to travel or menus with
`player --flow-test scenario.json --json report.json` (`docs/FlowTest.md`,
`Tests/fixtures/flow`); a click there runs the same handler as the button.

## Asset dependencies

`Assets/AssetGraph.h` follows what every file refers to, through a provider per file kind
(`docs/AssetResidency.md`). A new file format that names other files needs a provider
(`registerAssetProvider`); a component String field that holds a Content path needs
`registerAssetPathField`. Never find references with a regex over text. Each level holds a
lease (`Assets/AssetResidency.h`) on its closure during Play. `player --asset-dependencies`
and `--check` report missing files, wrong case and cycles. With `asset_loading levels` a
level's assets are imported only when its lease loads them and unloaded when the last
lease goes: create GPU objects and register names on the main thread only, and destroy
textures and meshes through the renderer, which frees them once no frame in flight reads
them (`Renderer::pendingFrees`). Never wait for the device to go idle to free one.

## Release contract

Shipping is built in batches from `docs/ShippingImplementation.md`; record each batch's
evidence in `docs/ShippingVerification.md`. What a project promises to ship lives in
`Config/Release.swrelease` (`docs/Release.md`, `docs/ReleaseSchema.md`). `--check` checks
it against the project's other settings, and `--release-info` reports every release gate.
A gate is passed, failed or unverified, and is never ticked by hand. After changing its
fields, gates or codes, regenerate the schema:

```sh
build/bin/player --release-schema docs/ReleaseSchema.md
build/bin/player --project <file.swproject> --release-info [--json out.json]
build/bin/player --verify-install <package> --flow-test <scenario> --renderer null [--json out.json]
```

`--verify-install` installs a package read-only at an awkward path and plays it with a
clean environment; `--update-from <older package>` adds the update, downgrade and reinstall
steps; `--install-record "<machine>" --project <game>` keeps the evidence the platform
gates read (`docs/Release.md#platforms`).

`docs/ShippingTutorial.md` and the pages of `docs/Tutorials` (in order, in one project) are
followed literally by `Tests/FollowTutorial.py` (nightly CI):
their `<!-- tutorial: file PATH -->` and `<!-- tutorial: run -->` blocks are the steps, so
change a tutorial's code and commands only to things that build and run, and run the
script after changing it. Release rehearsals (`docs/ReleaseRehearsal.md`) are records in
`Release/Rehearsals/` written by a person who watched a new tester; never write one that
says `passed` for a rehearsal that didn't happen.

The final acceptance run (S16, `docs/Acceptance.md`): install records' `proves` lines are
written by `--verify-install` from the game's flow reports and feed the level, save,
settings, package and acceptance gates; never add one by hand. A new error code in section
24 of the plan needs a row in `docs/ErrorCatalog.md` (the `error_catalog` test checks it).
`player --flow-test <scenario> --laps N` measures round trips for leaks
(`acceptance_round_trips`).

## Networking

Multiplayer is built in batches from `docs/SteamMultiplayerImplementation.md`; record
each batch's evidence in `docs/NetworkingVerification.md`. `docs/Networking.md` covers
what exists. After changing a message in `Network/Messages.h`, regenerate the protocol
reference and run the network tests:

```sh
build/bin/network_wire_test --write-reference docs/NetworkProtocol.md
ctest --test-dir build -R "network_|test_steam|test_sdr|test_snapshot|test_rewind|test_replication" --output-on-failure
```

Steam code lives in `Source/Runtime/SteamServices` and talks to Steam only through
`SteamApi`; only `Private/SteamSdk.cpp` may include Steam headers. Test it with
`MockSteamApi`. The Steamworks SDK is never downloaded or committed: builds with
`-DSHOCKWAVE_STEAMWORKS=ON` use a copy the developer supplies. `player --steam-status`
starts Steam; nothing else on the command line does.

A project's multiplayer settings are `Config/Network.swnetwork` and its manifest
(`docs/NetworkSchema.md`). After changing settings fields, components, or a game's
`SW_NETWORK_TYPES`, regenerate the schema, then check and inspect the project:

```sh
build/bin/player --project Games/Arena/Arena.swproject --network-schema docs/NetworkSchema.md
build/bin/player --project <file.swproject> --check
build/bin/player --project <file.swproject> --network-info [--json out.json]
```

## Player command line

Every `player` flag is a row in the table in `Source/Programs/Player/Private/PlayerFlags.h`,
added by `PlayerFlagsProject.cpp`, `PlayerFlagsGraphics.cpp`, `PlayerFlagsRelease.cpp` or
`PlayerFlagsNetwork.cpp`: its names, how many values it takes and a function that applies
it. Add a flag as a row there, its value in `ParseState`, a line in `PlayerHelp.cpp`, and a
wrong value as `throw player::UsageError("...")` (exit 2). Checks across flags (modes that
can't combine) stay in `main()` after the loop. `player_cli` (Tests/PlayerCliCheck.cmake)
replays `Tests/fixtures/cli/cases.txt` and compares exit codes and messages with the
recordings beside it; add a case for a new flag and record it with
`cmake -DPLAYER=build/bin/player -DSOURCE=$PWD -DTEMP=/tmp/cli -DRECORD=ON -DONLY=<id> -P Tests/PlayerCliCheck.cmake`.
Re-record an existing case only for a change you mean to make.

## Engine and editor UI

- Follow `docs/UI.md` when adding or changing engine or editor UI.
- Use the shared `shockwave::gui` controls and the global ImGui style. New options then
  inherit square corners, crisp borders, dense spacing and theme palettes.
- Keep colors in `.swtheme` files and `gui::Theme`, never in individual tool panels.
- For inspector fields, extend the registered component metadata rather than writing
  duplicate UI.

## Code layout

The engine is split into modules the way Unreal's is. `docs/Architecture.md` explains
them.

### Where files go

| Code | Folder |
|---|---|
| Engine modules | `Source/Runtime/<Module>/` |
| A module's API, included as `<Module/Header.h>` | `Source/Runtime/<Module>/Public/<Module>/` |
| Everything else in a module | `Source/Runtime/<Module>/Private/` |
| Editor | `Source/Editor/` |
| Executables | `Source/Programs/` |
| Sample game | `Games/Sample/` |

- New files go in the module they belong to.
- A new module gets `shockwave_module()`.

### Module dependencies

- A module only depends on modules listed before it in `Source/Runtime/CMakeLists.txt`.
  It declares them in its own `CMakeLists.txt`.
- Never include another module's `Private/` headers.
- Vulkan stays inside RHI and the Vulkan renderer plugin
  (`Source/Plugins/RendererVulkan`). Everything else uses `Renderer`.

### Plugins and game code

- Renderers are plugins, built with `shockwave_plugin()`.
- Game code is a game module, built with `shockwave_game_module()`.
- Both hot reload. See `docs/Plugins.md`.
- Game code uses GameMode, GameInstance and Subsystems on top of the ECS. Components
  hold data, and systems in a Schedule do the work in parallel. No per-entity virtual
  Tick. `docs/Projects.md` shows how to write game code.

## Code style

- Log with `SW_LOG(Category, Level, "...")` from `Core/Log.h`, not printf.
- Tool results that scripts read stay on standard output. Examples: `player --check`
  and `player --schema -`.
- Format with `clang-format -i`, using the repo's `.clang-format`.
- Put includes in groups, in this order:
  1. own header;
  2. local headers;
  3. Shockwave modules;
  4. third-party;
  5. standard library.
