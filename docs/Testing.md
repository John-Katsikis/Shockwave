# Testing

Shockwave's tests are CTest tests. Build, then run them all:

```sh
cmake --build build
ctest --test-dir build -j6 --output-on-failure
```

Headless runs need `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy` (the tests that
need it set it themselves).

## Labels

Every test has a label that says what it needs, so a machine can run what it can:

| Label | What it needs |
|---|---|
| `unit` | Nothing but the program: no window, GPU or game package. |
| `integration` | The player or editor on real projects, often a game module and a window (offscreen). |
| `gpu` | A Vulkan device. Mesa's software Vulkan counts in CI; a hosted runner without one can't. |
| `timing` | A machine that keeps time well: frame pacing and GPU timings. Shared runners oversleep. |
| `installed` | A package made, installed and played (`player --verify-install`). |
| `online_mock` | The online services, mocked (the Steam mock, SDR transport mock). |
| `online_real` | Real Steam. None yet; these will need a signed-in Steam client. |

A test can have more than one (`installed_game_flow` is `integration;installed`). Pick with
CTest's `-L` and `-LE`:

```sh
ctest --test-dir build -L unit                 # the quick ones
ctest --test-dir build -LE "gpu|timing"        # everything a GPU-less runner can do
```

Every test also has a `TIMEOUT`. Configuring stops on a test without a timeout or with no
label, or a label not in the table: each folder with tests ends with
`cmake_language(DEFER CALL shockwave_check_tests)` (the function is in the top
`CMakeLists.txt`). `-DSHOCKWAVE_TEST_TIMEOUT_SCALE=5` multiplies every timeout, for slow
sanitizer builds.

## The CI gate

CI never runs a bare `ctest -R` or `-L`: a filter that matches nothing passes, so a renamed
test or a changed label would quietly stop being tested. `cmake/CTestGate.cmake` runs the
same filter in two steps. It lists what the filter selects (`ctest --show-only=json-v1`) and
refuses it when that's nothing, fewer than expected, or missing a test it must include.
Only then does it run exactly those, with `--no-tests=error`:

```sh
cmake -DBUILD=build -DLABELS=unit -DEXPECT=40 -DREQUIRE="install_records" -P cmake/CTestGate.cmake
cmake -DBUILD=build -DEXCLUDE_LABELS="gpu|timing" -DEXPECT=90 \
    -DREQUIRE_FILE=Tests/RequiredTests.txt -DPLATFORM=macos -P cmake/CTestGate.cmake
```

It also takes `-DTESTS` / `-DEXCLUDE_TESTS` (regexes), `-DCONFIG` (Windows' multi-config
builds), `-DREPEAT=until-fail:5`, `-DPARALLEL` and `-DNAME`. In GitHub Actions it writes what
it selected, how many were expected and the result to the job summary.

`Tests/RequiredTests.txt` lists the tests each platform's build must define at all, whatever
the job's filter: the shipping plan's inventory and the long-standing checks. A name alone is
required everywhere; platform names after it (`linux`, `macos`, `windows`) limit it. Add a
test there when CI must never lose it.

## CI

`.github/workflows/build.yml` runs on every push and pull request:

- **build** (Linux): every test that needs no GPU, four at a time; every game in the default
  games list passes `--check` and stays unchanged (`cmake/CheckProjects.cmake`, which lists
  every failing game before it fails); every generated reference (scene, input,
  circuit nodes, graphics, lighting, materials, post-processing, levels, preferences,
  release, network) regenerates byte for byte.
- **linux-gpu**: the same build, then the `gpu` tests on Mesa's software Vulkan. A job of
  its own so they run beside the rest. When one fails, the pictures the tests wrote (and their
  diff images) are kept as the `test-pictures-linux` artifact, so a reviewer can see what
  changed without running anything (`test-pictures-windows` likewise for **windows-gpu**).
- **content-only** (pull requests): when a pull request changes only `Games/*/Content`,
  `Games/*/Scenes` or `Games/*/Config`, it runs the default branch's latest player build
  (the `player-linux` artifact) instead of compiling: `--check` on every game, the shipping
  demo's flow tests and the Sample's sequence flows. With no such build yet it builds the
  player itself. On any other pull request it checks nothing and passes.
- On pushes to `master`, **build** also packages the shipping demo (`--package --release`)
  and keeps it as the `shipping-demo-linux` artifact for 14 days: the build designers and
  testers download. It's published nowhere else.
- **macos** and **windows**: every test that needs no GPU (and on macOS no stopwatch). The
  GPU tests run afterwards as advisory: they report but don't decide the job, since hosted
  runners may have no usable Vulkan.
- Tests run in parallel (`-DPARALLEL`: 4 on Linux and Windows, 3 on macOS). A `gpu` test
  counts as two processors unless it sets its own `PROCESSORS` (the root `CMakeLists.txt`
  does it when the folder's tests are checked), because the software driver runs several
  threads per test; `timing` tests are `RUN_SERIAL`. Every test writes to its own folder
  (`-DTEMP=` is unique): a test that fails only in parallel shares one, so give it its own
  rather than making it serial.
- **windows-gpu**: the `gpu` tests on Windows, on Mesa's lavapipe (`pal1000/mesa-dist-win`,
  a pinned version checked by its sha256) and the LunarG Vulkan runtime. The graphics report
  must name the software driver first. The runner runs elevated, so the driver is registered
  in the registry (the Vulkan loader ignores `VK_DRIVER_FILES` in elevated processes), and the
  tests open real windows (`-DSHOCKWAVE_TEST_VIDEO_DRIVER=windows`): this lavapipe has no
  `VK_EXT_headless_surface` for SDL's offscreen driver. Advisory until it has been green on master three runs
  in a row; then the tests decide the job and the old advisory GPU step in **windows** goes.
- **windows-modular**: Windows with `SHOCKWAVE_MODULAR` on (engine modules as DLLs that
  export every function, `WINDOWS_EXPORT_ALL_SYMBOLS`), every test that needs no GPU,
  `hot_reload` included. Windows' default stays off until this job has been green on master
  three times in a row.
- **macos** also packages the Sample as an ad-hoc signed `.app` in a `.zip`, checks the
  signature and `Info.plist`, starts it for five frames on the null renderer from the
  launcher and from the `.app` copied on its own, and fails if the player or any `.dylib`
  in it loads a library from the build folder or Homebrew (`otool -L`). No developer ID or
  notarisation: those need an Apple account.
- Every job packages the Sample for players and keeps the archive for a week:
  `sample-linux` (a `.tar.gz`; **build** also adds and removes its menu entry),
  `sample-macos` and `sample-windows` (a `.zip` with the icon in the program; advisory until
  it has passed three times in a row) ([Packaging](Packaging.md#platforms)).
- Linux, macOS and Windows each keep a CPU-only performance record of the shipping demo's
  tour on the null renderer (`perf-record-<os>`, machine `ci-<os>`). It is for reading
  trends by hand: never compared against a limit, and never GPU timings.
- Every job keeps a compiler cache between runs (`hendrikmuhs/ccache-action`: ccache on
  Linux and macOS, sccache on Windows, which builds with Ninja inside the MSVC environment),
  so a change to a few files rebuilds only those. Each job has its own cache.
- On all three, `installed_game_flow` packages Reactor Run, installs it the hard way, plays,
  updates it from 1.0.0 to 1.1.0, goes back, and reinstalls it. Each job keeps the install
  records as an artifact (`install-records-<os>`). They're CI-only evidence: played on the
  null renderer, they prove the install, not the graphics, so they never pass a platform's
  release gate ([Release](Release.md#platforms)).

`.github/workflows/nightly.yml` runs every night, on demand (Actions > Nightly > Run
workflow), and on a pull request that changes it, the gate or a tutorial:

- **asan-ubsan**: a RelWithDebInfo build with `-DSHOCKWAVE_SANITIZE=address,undefined` runs
  every test without a GPU, a stopwatch or a package (a sanitized program needs the
  sanitizer's runtime, which packaging rightly refuses to ship). Leaks count. The two
  crash-handler tests (`diagnostics_cli`, `failure_recovery`) sit this one out: the
  sanitizer installs its own handlers for the same signals. The regular jobs run them.
- **tsan**: `-DSHOCKWAVE_SANITIZE=thread` over the parts that run on several threads: jobs,
  streaming, level lifetime and travel, processes, the transport and sessions, diagnostics.
  See [Third-party code](#third-party-code) for what it doesn't check.
- **repeated**: travel, Stop and saves five times over; the cooks and the installed game
  three times; every network fault preset for two minutes of play with that night's seed
  (`arena_network_test Games/Arena --soak all 120 --seed N` replays a failure); the network
  fault tests three times.
- **tutorial**: follows [the shipping tutorial](ShippingTutorial.md) word for word into a
  new folder outside the checkout, with only that game registered:
  `python3 Tests/FollowTutorial.py docs/ShippingTutorial.md /new/folder/TwoRooms`. Every
  file it writes and command it runs comes from the Markdown, and each expected output is
  checked, ending with `--verify-install` of the release package. Then it does the same with
  the [feature tutorials](Tutorials/README.md), all pages in order in one new project:
  `python3 Tests/FollowTutorial.py docs/Tutorials/README.md docs/Tutorials/0*.md /new/folder/Outpost`.

Release candidates need more than CI can give: real GPUs on each supported hardware tier,
real Steam, the platform records from real machines, and a [rehearsal](ReleaseRehearsal.md)
with a new tester. Those are recorded evidence in `Release/`, gathered as
[Release](Release.md) describes.

## Third-party code

The sanitizers check Shockwave's own code fully. A few findings in dependencies we build but
don't own are switched off narrowly, each with its reason beside it:

- **basisu** reads bits through deliberately unaligned pointers (`-fno-sanitize=alignment`).
- **Recast/Detour** hash with int overflow on purpose (`-fno-sanitize=signed-integer-overflow`).
- **SDL3** copies zero display modes from a null array when a display has none
  (`-fno-sanitize=nonnull-attribute`).
- **Jolt** frees jobs after an acquire fence, which TSan can't see; TSan builds define
  `JPH_TSAN_ENABLED` so Jolt uses its acq_rel path instead.
- `Tests/lsan.supp`: SDL3's per-thread error buffer on threads it didn't create (the job
  workers), and what its X11 backend keeps from video init past `SDL_Quit`.
- `Tests/tsan.supp`: SDL3's HIDAPI libusb backend stopping its event thread through a
  plain flag, and libdbus taking its own two locks in opposite orders at SDL's init and quit.

The flags are set in the top `CMakeLists.txt` (only with `SHOCKWAVE_SANITIZE`). A new entry
needs a finding traced into that library's code and a reason; a finding in Shockwave's code
gets fixed, not suppressed.

Time budgets inside otherwise functional tests (`test_snapshot_delta`'s per-tick cost) are
stretched ten times in sanitizer builds, not dropped.

## Sanitizer builds at home

```sh
cmake -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    -DSHOCKWAVE_SANITIZE=address,undefined -DSHOCKWAVE_TEST_TIMEOUT_SCALE=5
cmake --build build-asan
LSAN_OPTIONS=suppressions=$PWD/Tests/lsan.supp ctest --test-dir build-asan \
    -LE "gpu|timing|installed" -E "^package|^cook_|^diagnostics_cli$|^failure_recovery$"
```

GCC and Clang only. For `thread`, newer kernels may need `sudo sysctl vm.mmap_rnd_bits=28`.
