# Contributing

How changes get into Shockwave. Coding rules for people and AI agents alike are in
[AGENTS.md](../AGENTS.md); read it and [Architecture](Architecture.md) before changing engine
code. Team set-up (Git LFS, scene merging, layers) is in [Team workflow](TeamWorkflow.md).

## Branches and pull requests

- Never push to `master`. Work on a branch named for what it does:
  `<who>/<topic>`, e.g. `yianni/foliage-wind` or `claude/team-workflow`.
- **One batch per pull request.** A batch is one tab section of a plan (TW1, AN3...) or one
  fix. Several commits are fine (one per part); unrelated changes go in their own PR.
- Fill in the pull request template: what changed, how it was tested (the `ctest` summary
  line), schemas regenerated (yes, no, not needed), and what is not done. Say plainly what
  you couldn't verify.
- A pull request that only changes `Games/*/Content`, `Games/*/Scenes` or `Games/*/Config`
  gets a fast `content-only` check: `--check` on every game and the flow tests, run with the
  default branch's player build, in minutes. The full jobs still run.
- Each merge to `master` uploads a playable shipping-demo package (the `shipping-demo-linux`
  artifact of the Build run, kept 14 days) for designers and testers.

## Rules that always apply

1. Don't start a planned batch until it has been agreed, by name.
2. Every new feature has an editor control, a field in a text file with a schema entry, a
   `player --check` rule for likely mistakes, and a command-line way to verify it.
3. Every new feature can be switched off. Off means exactly the old behaviour: for graphics,
   the same picture, no extra render pass and no extra GPU memory. A test proves it.
4. Vulkan code goes only in `Source/Runtime/RHI` and `Source/Plugins/RendererVulkan`.
5. Log with `SW_LOG(...)`. The player's command-line tools print results with `std::printf`
   and errors with `std::fprintf(stderr, "Player: ...")`.
6. `clang-format -i` every C++ file you touch.
7. Never skip, disable or weaken a test to make it pass: fix the cause.
8. Don't rename or reorder existing enum values, setting names or file keys. Add new ones at
   the end.
9. If the plan doesn't match the code you find, stop and ask.

## Before you open the pull request

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release   # first time only
cd build && ninja                                 # no new warnings
ctest -j4 --output-on-failure                     # every test passes; paste the summary line
```

Every new test has a `TIMEOUT` and a label; one every build must have goes in
`Tests/RequiredTests.txt` ([Testing](Testing.md)). Regenerate each schema you affected (the
commands are in AGENTS.md) and commit the result. A new `player` flag is a row in the flags
table, a line in `PlayerHelp.cpp` and a case in `Tests/fixtures/cli/cases.txt`.

## Set up a clone

Once per machine, and once per clone. `player --doctor` checks all of it and says what to
fix:

```sh
git lfs install            # Git LFS, for textures, models and audio
git lfs pull
git config diff.swscene.command "sh -c 'player --diff-scene \"$2\" \"$5\"; true' --"
git config merge.swscene.driver "player --merge-scene %O %A %B --out %A"
build/bin/player --doctor --project Games/Sample
```

The scene drivers only take effect where a `.gitattributes` names them
(`*.swscene diff=swscene merge=swscene`, see [Team workflow](TeamWorkflow.md#scene-diff-and-merge)).
Shockwave never writes your git configuration itself.
