# Effect library

Twenty-one ready-made effects for shooters (PT5). Each one is an [effect bundle](EffectBundles.md)
(`.swfx`): the particles plus the light flash, sound, decal, camera shake and AI noise that go
with them. They live in `Content/Effects/Library`, with their sounds in `Content/Audio/Library`
and decals in `Content/Decals/Library`.

Every new project gets them: `player --new-project` copies `templates/Effects` into its Content,
and so does the editor's project hub. To leave them out, pass `--no-effect-library`, or untick
**Include the effect library** in the hub. Sample and Arena carry a copy too.

Play one from game code:

```cpp
BundlePlay play;
play.position = hit.point;
play.normal = hit.normal;   // the effect's +Y turns to face along this
playBundle(game, "Effects/Library/impact_metal.swfx", play);
```

Or look at one without writing code:

```sh
build/bin/player --project Games/Sample/Sample.swproject --play-bundle Effects/Library/grenade.swfx 0 0 0
```

## The effects

Budget is the most particles alive at once; the `effect_library` test holds every effect to
it. Seconds is the longest a one-shot can last before it ends by itself; ambient effects run until
stopped. Size is roughly how far the effect reaches, in metres, at scale 1.

| Group | Effect | Budget | Seconds | Size | Besides particles |
|---|---|---|---|---|---|
| Weapons | `muzzle_rifle` | 40 | 1.4 | 0.5 | flash light, sound, AI noise |
| Weapons | `muzzle_pistol` | 40 | 1.2 | 0.3 | flash light, sound, AI noise |
| Weapons | `muzzle_smoke` | 40 | 3.2 | 0.6 | |
| Weapons | `shell_eject` | 40 | 1.1 | 0.1 | sound (flicks out along +X) |
| Weapons | `tracer` | 40 | 0.4 | 45 | (flies 180 m/s along the normal) |
| Impacts | `impact_concrete` | 40 | 2.0 | 0.4 | hole decal, sound |
| Impacts | `impact_metal` | 40 | 1.9 | 0.4 | scuff decal, sound, spark light |
| Impacts | `impact_wood` | 40 | 1.9 | 0.4 | splinter decal, sound |
| Impacts | `impact_glass` | 40 | 1.9 | 0.4 | cracks decal, sound |
| Impacts | `impact_dirt` | 40 | 2.0 | 0.5 | hole decal, sound |
| Impacts | `impact_flesh` | 40 | 0.5 | 0.3 | sound |
| Impacts | `impact_water` | 40 | 1.0 | 0.5 | sound |
| Explosions | `grenade` | 150 | 5.2 | 6 | light, sound, scorch, shake, noise |
| Explosions | `explosion_large` | 400 | 6.2 | 14 | light, sound, scorch, shake, noise |
| Explosions | `airburst` | 150 | 4.2 | 8 | light, sound, shake, noise |
| Explosions | `smoke_grenade` | 400 | 24 | 8 | sound, noise (about 18 s of smoke) |
| Ambient | `fire_small` | 150 | ambient | 1.5 | |
| Ambient | `fire_large` | 300 | ambient | 4 | |
| Ambient | `steam_vent` | 120 | ambient | 2 | |
| Ambient | `dust_motes` | 120 | ambient | 4 | |
| Ambient | `sparks_shower` | 150 | ambient | 1.5 | |

Each bundle states its own budget, seconds and size in a `# library:` comment line, which the
test and the contact sheet read.

## How they're built

Every one-shot follows the same layers:

- a **core** under 0.1 s: the bright flash;
- a **body** for 0.3 to 1 s: fire, sparks, debris, droplets;
- **lingering smoke or dust** for 2 to 6 s.

Fire, sparks and flashes are additive and unlit. Smoke and dust use the Lighting material
with a normal map, so the sun and lamps light them and their shadows fall on them
([particle shadows](Graphics.md)). Anything that touches a surface uses soft particles.

The textures are 8 × 8 flipbooks of 48-pixel cells, blended between cells:

- `smoke.png` and `smoke_normal.png`: billowing puffs made from noise, with normals from the
  puff's density, so lit smoke looks round;
- `fire.png`: licking flames, hot at the base;
- `glow.png`, `spark.png`, `ring.png`, `chunk.png`, `shell.png`, `droplet.png`: single images.

## Changing them

Everything is written by `Tools/MakeEffects.py` (Python standard library only; CC0). Change
an effect there and run it again:

```sh
python3 Tools/MakeEffects.py                          # Templates/Effects
python3 Tools/MakeEffects.py Games/Sample Games/Arena  # and copy into these games
```

Running it again writes the same bytes. The effects carry no Effekseer editor data, so they
don't open in the Effekseer editor. You can still replace any of them with one made there:
keep the file name, and its bundle and every scene that uses it keep working.

Better textures can replace the noise ones. A flipbook from Blender (Mantaflow) or EmberGen
with the same layout (8 × 8 cells, played left to right, top to bottom) drops straight in.

## Checking them

- `effect_library` (unit, required): every bundle reads with no problems and names files
  that exist. Each effect is simulated at 60 Hz with no GPU, and must stay within its budget,
  end within its seconds (ambient ones keep running) and build no vertex that isn't a number.
- `project_create_cli`: a new project gets the library, and `--no-effect-library` leaves it
  out.
- `player --check` reads every bundle in a project's Content.
- `Tools/EffectContactSheet.py` renders each effect with `--play-bundle` in a grey room at
  frame 3 and at 10%, 40% and 80% of its length, and tiles the pictures into one PNG:

  ```sh
  python3 Tools/EffectContactSheet.py --out effect-library.png [--only grenade,impact_metal]
  ```
