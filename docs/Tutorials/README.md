# Feature tutorials

Short, hands-on lessons for the tools Shockwave gained after its first release. Each one ends
with something on screen that you made yourself, and explains why it works, so you can change
it into what your game needs.

They share one small project, **Outpost**. Set it up once, below. The three on procedural
generation build on each other, so start those at the first. The rest can be done in any order,
except where the table says to do another first.

| | You make | You learn |
|---|---|---|
| **Procedural generation** | | |
| 1 | [A field of rocks](01-pcg-scatter.md) | graphs, volumes, filters, params, the preview |
| 2 | [A wood with a road through it](02-pcg-world.md) | terrain, splines, foliage, graphs inside graphs |
| 3 | [A yard that's different every time](03-pcg-at-play.md) | level seeds, generating at play, your own node in C++ |
| **Making it look good** | | |
| 4 | [Water, fog and glowing stone](04-look.md) (after 2) | the look of a scene, water, material graphs |
| 5 | [A cutscene](05-cutscene.md) | sequences, camera cuts, events, rendering a movie |
| **Making it play** | | |
| 6 | [A guard with a mind](06-guard.md) | behaviour trees, senses, animation graphs, circuits |
| 7 | [Breaking things](07-break.md) | fracture, prefabs, surfaces, effect bundles |
| **Working together** | | |
| 8 | [Two people, one level](08-team.md) (after 7) | merging scenes, moving files, layers |

New to Shockwave? Do [your first game](../Tutorial.md) before these. To get a whole game out
of the door, there's [from an empty folder to a packaged game](../ShippingTutorial.md).

## Set up Outpost

You need a Shockwave checkout and its build tools ([README](../../README.md#get-started)).
Run every command in these pages from the engine folder, in a POSIX shell (on Windows,
Git's bash).

Pick a folder that doesn't exist yet. Every page uses this variable, so set it again when you
open a new terminal:

```sh
GAME="$HOME/Games/Outpost"
```

Build the player if you haven't, make the project with it, then build the project's own
module and the editor:

<!-- tutorial: run -->
```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target player -j4
build/bin/player --new-project "$GAME" --name "Outpost" --module outpost
cmake -B build "-DSHOCKWAVE_EXTRA_GAMES=$GAME"
cmake --build build --target player editor game_outpost -j4
```

`SHOCKWAVE_EXTRA_GAMES` adds your game to the ones the build already has. If you use it for
another game, list both, with a `;` between them.

Check that it all fits together:

<!-- tutorial: run expect "0 problems" -->
```sh
build/bin/player "$GAME" --check
```

## How the pages work

- **Files** are shown whole, with their path in the project. Copy them, or make the same thing
  in the editor: every page says how.
- **To look at a scene**, open the project in the editor (`build/bin/editor "$GAME"`) and
  double-click the scene in the Content browser, or take a picture with the player, as the
  pages do.
- **Try it** boxes are where you learn the most. Nothing in them is needed later.
- If a page and your screen disagree, run `build/bin/player "$GAME" --check`. It names the file
  and the line.

These pages are followed literally every night by `Tests/FollowTutorial.py`, so a step that
stops working is found by CI and not by you.
