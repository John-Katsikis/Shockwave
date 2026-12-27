# Packaging your game

Packaging turns your project into a folder you can hand to players. They run one file
and play, without the editor, the engine's source code or a build folder. Shockwave
also makes an archive of that folder, ready to upload or send: a `.zip` on Windows and
macOS, a `.tar.gz` on Linux. Each platform gets what its players expect: an `.app` with the
game's icon on macOS, a program with its icon on Windows, and an application menu entry on
Linux (see [Platforms](#platforms)).

Packages are made for the platform you package on. Linux is the platform packages are
tested on: CI packages and plays one in every run, and
[`player --verify-install`](Release.md#platforms) proves one on a given machine. The packager
also has macOS code (the package ships MoltenVK, so players need nothing installed, and
runs on macOS 26 or newer) and Windows code (players start `Binaries/<game>.exe`). CI
packages the Sample for players on all three on every push and keeps each build for a week
(the `sample-linux`, `sample-macos` and `sample-windows` artifacts), and packages, installs, updates and reinstalls one
on both on every push, on the null renderer ([Testing](Testing.md#ci)). That proves the
install, not the graphics, so neither is a supported target until that platform has an
install record from a real machine with a real GPU.

## Package your game

In the editor, choose Build > Package game, then press Package. The window shows each
step as it runs, and its output. When it's done, Open folder shows the package and Run
game starts it the way a player would.

From a terminal, run this in the engine folder:

```sh
build/bin/player --package --project Games/Sample/Sample.swproject
```

It prints each step, then where the package and archive are, and how to run it:

```
package /path/to/Games/Sample/Saved/Packages/ShockwaveSample-1.0.0-linux-x86_64
archive /path/to/Games/Sample/Saved/Packages/ShockwaveSample-1.0.0-linux-x86_64.tar.gz
run /path/to/Games/Sample/Saved/Packages/ShockwaveSample-1.0.0-linux-x86_64/ShockwaveSample
```

On macOS an `app` line names the `.app` too, and the archive is a `.zip`.

It exits with 1 when something stops it, and the lines starting with `error:` say why.

Package from a Release build. A Debug build, or one configured without any
`CMAKE_BUILD_TYPE` (CMake then doesn't optimise at all), works but runs many times
slower: a game that should run at 60 fps can take seconds a frame. Packaging warns about
both, and `player --check --release` and `player --cook --release` refuse them
([Cooking](Cooking.md)). Configuring without a build type now picks Release. To make a
Release build:

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
```

## What players get

```
ShockwaveSample-1.0.0-linux-x86_64/
  ShockwaveSample      run this to play
  README.txt           how to run it and what it needs
  Binaries/            the game program, the engine's libraries, shaders and fonts
  Game/                your project: the .swproject, Content/, Scenes/, Config/
  Licenses/            the licenses of the engine and the libraries in it
```

That's the Linux layout; [Platforms](#platforms) shows the macOS and Windows ones.

Players run `ShockwaveSample`, by double-clicking it or typing `./ShockwaveSample` in a
terminal. It's your project's player, renamed after your game, and it accepts the
player's options, like `--fps 144` or `--size 1920x1080`.

The packaged player always runs the project packaged with it, wherever it's started
from. `Binaries/shockwave-package.txt` tells it which one, and also records the
version, the platform, the build type, the program players start (`executable`) and the
oldest system the package runs on.

These parts of your project stay out of packages:

- `Source/`: your game code ships compiled, in `Binaries/modules`.
- `Saved/`: editor state, autosaves, screenshots and earlier packages. The one exception
  is `Saved/Cache/Textures`: your textures ship already compressed (see
  [Optimisation](Optimisation.md)), so players' machines never compress anything.
- `Tools/`, `CMakeLists.txt`, hidden files like `.gitignore`, and
  `Config/Package.swpackage`.
- Anything matching your own exclude patterns (see below).

## Change the package settings

Settings live in `Config/Package.swpackage` in your project. The Package game window
edits it, and so can you or an AI tool, as text. Every line is optional. A project
without the file packages with the defaults below.

```
shockwave_package 1
name "Space Ace"
version "1.2.0"
icon "Config/icon.png"
identifier "com.studio.spaceace"
exclude "*.blend" "Content/Raw"
```

| Key | Default | What it does |
|---|---|---|
| `name` | the project's name | What players see. The program and folder are named after it. |
| `executable` | the name without spaces | The program's file name, like `SpaceAce`. |
| `version` | `1.0.0` | Goes into the folder name and the README. |
| `output` | `Saved/Packages` | Where packages go: relative to the project, or a full path. |
| `exclude` | nothing | File patterns to leave out. Repeat the key or list several. |
| `include` | nothing | Content files game code loads by name, which no level names, like `"Content/Audio/*.wav"`: the [cook](Cooking.md#files-no-level-names) keeps them. |
| `build` | `true` | Build the player and your game code first, so the package is never out of date. |
| `archive` | `true` | Also make an archive of the folder. |
| `archive_format` | `auto` | `zip`, `tar.gz`, or `auto`: a `.zip` on Windows and macOS, a `.tar.gz` on Linux. A `.zip` on Linux needs the `zip` program. |
| `icon` | none | The game's icon: a square PNG in the project, 256 to 4096 pixels (1024 is sharpest everywhere), like `Config/icon.png`. See [Icons](#icons). |
| `identifier` | `shockwave.<executable>` | A reverse-DNS name for the game, like `com.studio.spaceace`: the macOS bundle ID, the Linux menu entry's name and the window's app ID. Pick yours once and keep it. |
| `mac_app` | `true` | On macOS, put the game in `<name>.app`. `false` keeps the Linux-style folder. |
| `menu_entry` | `true` | On Linux, the launcher can add the game to the application menu (`--install-menu-entry`). |
| `strip` | `true` | Leave out symbol tables players don't need. Packages get about half as big. |
| `keep_symbols` | `true` | Before stripping, keep each program and library's full copy in `<package>-symbols/<build ID>/`, beside the package and never in it or its archive, so `player --symbolize` can read players' crash reports ([Diagnostics](Diagnostics.md)). Keep that folder with the build. |
| `cpp_runtime` | `true` | Ship your machine's C++ runtime for older systems (see below). |

In the editor these are the fields of the Package game window. Save settings writes the
file without packaging, and Package saves it first. When the file changes on disk, the
open window picks up the change.

An exclude pattern without a `/` matches a file or folder name anywhere, like `*.psd`.
One with a `/` matches a path from the project folder, like `Content/Raw`. `*` matches
any run of characters within a name, and `?` matches one character.

The output folder can't be inside your project, except in `Saved/`, because the next
package would copy it. `player --check` reports that, and any other mistake in the
file, with the line it's on.

From the command line, these options change one run without editing the file:

| Option | Does |
|---|---|
| `--output folder` | Put the package in this folder |
| `--no-build` | Don't build first |
| `--no-archive` | Don't make the archive |
| `--dev-package` | A development package: allows Steam AppID 480 (see [Steam](#steam)) |
| `--release` | A release package: only what the cook says the game needs, checked against it ([Cooking](Cooking.md#release-packages)) |

## What packaging checks

Each package goes through five steps. If one fails, packaging stops, and any earlier
package of the same version is left as it was.

1. **Build.** Builds the `player` target in the build folder the engine came from. That
   also builds the renderer plugins and your game module.
2. **Check.** Runs `player --check` on your project. A scene with a missing asset or
   another problem stops packaging here, with the problem listed.
   Then it compresses any textures not yet in the cache, as `player --optimise` does.
3. **Copy.** Copies the engine and your project into a new folder next to the old
   package, on a few threads of its own. Then it strips symbols and writes the launcher
   and README.
4. **Verify.** Makes sure the package stands on its own. Every library it uses must be
   inside it or on every Linux system, and nothing that never ships (`steam_appid.txt`,
   captures) is there. A program or library built for another architecture (32-bit, or
   AArch64 in an x86-64 package) stops packaging, and so does one that looks for libraries
   in this machine's build folder. Then the packaged game runs its own
   `--check`, which proves it finds its project, code and plugins from inside the folder.
5. **Archive.** Swaps the new folder in for the old one and makes the archive: `tar` for
   a `.tar.gz`, `ditto` on macOS and Windows' own `tar` for a `.zip`.

Building and checking run without a window or sound device, so packaging also works on
a server, in CI or for an AI agent.

To prove a finished package on a machine, installed read-only at an awkward path with a
clean environment and played there, run [`player --verify-install`](Release.md#platforms).
Its record is the evidence a release needs for that platform.

## Platforms

Each platform's package is laid out the way its players expect. The game inside is the
same: `Binaries/`, `Game/` and `Licenses/`, and the packaged player finds everything next to
itself.

**Linux** gets the folder shown above, in a `.tar.gz`. With `menu_entry` on, players can
add the game to their desktop's application menu, with its icon:

```sh
./ShockwaveSample --install-menu-entry    # adds it, pointing at this folder
./ShockwaveSample --remove-menu-entry     # takes it out again
```

That writes `<identifier>.desktop` to `~/.local/share/applications` and the icon to
`~/.local/share/icons/hicolor/256x256/apps` (or under `$XDG_DATA_HOME`), so no root
is needed. Move the folder, and run it again to update the entry. The window carries the
identifier as its app ID, so the desktop groups it with its menu entry.

**macOS** gets an `.app` named after the game, in a `.zip`:

```
ShockwaveSample-1.0.0-macos-arm64/
  Shockwave Sample.app/      double-click to play, or drag to Applications
    Contents/
      Info.plist             name, identifier, version, icon, macOS 26 or newer
      MacOS/ShockwaveSample  starts the player in Resources/Binaries
      Resources/
        ShockwaveSample.icns the icon, 16 to 1024 pixels
        Binaries/  Game/  Licenses/
  ShockwaveSample            the same game from a terminal
  README.txt
```

The `.app` runs on its own once copied out of the folder. Packaging signs it ad hoc
(`codesign --sign -`), which seals it so macOS on Apple silicon runs it. The first time a
downloaded copy starts, macOS asks players to confirm (Control-click, then Open): stopping
that needs your Apple developer ID and Apple's notarisation, which you do after packaging
with your own account. The zip is made with `ditto`, which keeps the signature.

Packages run on macOS 26 or newer: `CMAKE_OSX_DEPLOYMENT_TARGET` defaults to 26.0, as far
back as Apple's C++ library reads decimal numbers the way the engine does (`std::from_chars`).
A build folder configured before this default keeps its own setting (empty means the building
Mac's version); set `-DCMAKE_OSX_DEPLOYMENT_TARGET=26.0` there to match.

**Windows** gets the folder in a `.zip`, made with Windows' own `tar`. Players start
`Binaries/<game>.exe`, which holds the icon as its program icon: Explorer, the taskbar
and the window show it.

### Icons

Set `icon` to one square PNG, 1024 pixels if you can, and packaging makes every size each
desktop wants from it:

| Platform | What it makes |
|---|---|
| Linux | `Binaries/icon.png` (256 pixels), for the menu entry and the window |
| macOS | `<executable>.icns` in the `.app` (16, 32, 64, 128, 256, 512 and 1024 pixels, up to your image's size), and `Binaries/icon.png` |
| Windows | the icon inside `<game>.exe` (16, 24, 32, 48, 64, 128 and 256 pixels), and `Binaries/icon.png` |

Shrinking averages every pixel it covers, weighted by transparency, so edges stay clean.
The game's window shows the icon too, on every platform, and so does the player run from
your project while you develop (`player --project ...`), straight from your settings. `player --check` reports an icon that's missing,
not a PNG, not square, or smaller than 256 pixels, with the settings file's name. The
Sample's icon is `Games/Sample/Config/icon.png`.

## Steam

A game whose `Config/Network.swnetwork` turns multiplayer on over Steam
([Networking.md](Networking.md#steam)) packages with these rules:

- It needs its own `steam_app_id`. AppID 480 (Spacewar, Valve's shared test app) stops
  packaging unless you ask for a development package: `player --package --dev-package`,
  or tick **Development package** in the editor's window. That choice is never saved in
  `Package.swpackage`, so a release can't ship as a test build by mistake.
- An engine built with the Steamworks SDK (`-DSHOCKWAVE_STEAMWORKS=ON`) ships Valve's
  runtime library (`libsteam_api.so`) in `Binaries/`; packaging fails if it's missing.
  The SDK itself never ships. The README says online play needs Steam running.
- An engine built without the SDK still packages the game, with a warning: it plays
  offline only, and its online buttons say why.
- `steam_appid.txt` and `.swnetcap` packet captures never ship, wherever they are in
  the project; Verify fails if one ever reaches the package.
- A packaged Steam game started outside Steam asks Steam to start it (except a
  development package, which runs as it was started; put a `steam_appid.txt` with 480
  next to the program to test it outside Steam).

## Which Linux systems can run it

Linux programs need a C library (glibc) at least as new as the one they were built
against. Packaging finds the oldest version your package needs. It shows it in the log,
writes it to the README and records it in `Binaries/shockwave-package.txt`.

The C++ runtime (libstdc++) works the same way, and rolling distributions like CachyOS
and Arch ship a newer one than LTS distributions like Ubuntu. So by default the package
also carries your machine's C++ runtime in `Binaries/cpp-runtime`. The launcher uses it
only when the player's own is too old for the game, so a newer system keeps its own.

For the widest reach, package on the oldest distribution you want to support, for
example in a container. Players also need a Vulkan 1.3 driver: Mesa 23 or newer for AMD
and Intel, or NVIDIA's driver 525 or newer.

## Third-party licenses

The engine is proprietary (all rights reserved, see `LICENSE`), and the libraries in it
each have a license that asks you to include it when you ship. Packages do that for you, in `Licenses/`. They come from
`build/bin/licenses`. If you add a library to the engine, copy its license there in its
CMake file, the way `cmake/RmlUi.cmake` and `Source/Runtime/Packaging/CMakeLists.txt`
do.

## Limits

- Packages are for the platform you package on. Only Linux packages are verified so far;
  macOS and Windows packages pass CI's install checks without a GPU (see the top of this
  page).
- The Windows icon and `.zip` code is built and run in CI, which keeps that step advisory
  until it has passed three times in a row; it hasn't been tried on a Windows desktop yet.
- macOS packages are signed ad hoc, not with a developer ID, and aren't notarised: players
  confirm the first start. Notarise with your own Apple account to remove that.
- Packages need macOS 26 or newer (see [Platforms](#platforms)).
- Linux gets a menu entry on request, not an installer or a Flatpak, AppImage or Snap.
- Packages use the modular build: the engine as shared libraries next to the program.
  A build with `SHOCKWAVE_MODULAR=OFF` packages too, as one program.

## How it works

`Packaging/Package.h` (`Source/Runtime/Packaging`) holds the settings file and
`packageProject()`. The editor's window and `player --package` both call it. The editor
runs it on a background thread, so editing stays smooth while it works. The copy step
uses a few threads of its own and leaves the engine's job workers free for frames.

The new package is built in a `.partial` folder and only replaces the old one after it
passes Verify. The packager makes and marks that folder itself; a folder of that name it
didn't make stops packaging and is left alone. Every tool it runs (`player --check`,
`--cook`, `--optimise`, `cmake`, `strip`, `tar`) gets an argument vector, never a shell
command, so no project or file name is ever run as a command (`ditto`, `codesign` and `zip`
too); Cancel ends the tool and
anything it started ([Diagnostics](Diagnostics.md#child-processes)). Files the cook names
must stay inside the game and not differ only by case, and a link out of the project
stops packaging ([Diagnostics](Diagnostics.md#paths-from-data-files)). The Verify step reads each program and library in the package to see
which libraries it needs and where it looks for them. It has to find every one of them
inside the package, through `$ORIGIN`, or on every Linux system.
