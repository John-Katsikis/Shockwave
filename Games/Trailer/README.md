# The Shockwave trailer

Ninety seconds of the engine, rendered by the engine: every shot is a
[sequence](../../docs/Sequences.md) played through `player --render-sequence`. Change a shot, a
light or a caption, run one script, and there's a new trailer.

## Make it

From the engine folder, with Python 3, numpy, Pillow and ffmpeg installed:

```sh
cmake -B build -DSHOCKWAVE_EXTRA_GAMES=$PWD/Games/Trailer    # it isn't built unless you ask
cmake --build build --target player
python3 Games/Trailer/Tools/setup.py                          # once: makes the models, textures and forest
python3 Games/Trailer/Tools/render.py                         # 1080p, the 90 s and the 30 s cut
```

The videos land in `Games/Trailer/Saved/render/`. For 4K, add `--size 3840x2160 --preset ultra`.
On a machine without a graphics card, `--size 960x540 --preset medium --draft` takes an hour or two.
A run that was stopped carries on, and only shots that changed are drawn again.

## What's in it

| Folder | What |
|---|---|
| `Scenes/` | The industrial hall and the mountain valley |
| `Content/Sequences/` | One file a shot: camera, people, shots fired, captions |
| `Source/Trailer.cpp` | What the shots need from code: held guns, tracers, hits, the title cards |
| `Arena/` | Four cameras for a bot match in Arena, for the multiplayer shot |
| `Tools/cuts.py` | The edit: which shot, how long, and what the music does |
| `Tools/soundtrack.py` | The music, made from sums of waves, and the sound effects, placed by the sequences' events |
| `Tools/make_assets.py` | Every model, texture and sky, made from numbers |

Watch a shot in the editor with **Window > Sequencer**, or draw one alone with
`render.py --shot pillar`.

## What is staged

It's a trailer, so some of it is choreographed: the squads in the hall follow their sequence, not an
AI, and a hit lands because its event says so. The "replay" shot films the same hit from a second
camera, rather than playing a `.swreplay`. The four multiplayer views are one local bot match in
Arena, seen by four cameras. Everything on screen is drawn, simulated and broken by the engine.

## Where things come from

The character is Quaternius's Universal Animation Library mannequin (CC0, `Content/models/LICENSE.txt`).
The particle effects, their sounds and the decals are the engine's [effect library](../../docs/EffectLibrary.md).
Everything else is made by the two scripts above. None of the big files are in git: `setup.py` makes
the same ones every time.
