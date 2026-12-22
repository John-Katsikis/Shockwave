#!/usr/bin/env python3
"""Renders the effect library (PT5, docs/EffectLibrary.md) as one contact sheet: each effect
played with `player --play-bundle` in a plain grey room, pictured at frame 3 (the core), then
10%, 40% and 80% of its length (ambient ones at 1, 4 and 8 seconds), one row per effect.

    python3 Tools/EffectContactSheet.py [--player build/bin/player] [--out effects.png]
                                        [--only grenade,impact_metal]

It renders through the Sample project, which carries a copy of the library
(Tools/MakeEffects.py Games/Sample). Needs a Vulkan device (lavapipe works, slowly) and
Pillow for the tiling.
"""

import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
SAMPLE = REPO / "Games" / "Sample"
LIBRARY = SAMPLE / "Content" / "Effects" / "Library"
SHOT = (320, 240)
MOMENTS = (0.1, 0.4, 0.8)
CORE_FRAMES = 3   # a first column at frame 3, for the flash and fire that are gone by 10%
AMBIENT_SECONDS = 10.0


def room(size):
    """A grey floor and back wall, the camera back far enough to see size metres. Impacts
    and muzzles play on the floor facing up; the camera looks across at them."""
    distance = max(0.7, size * 1.4)
    height = max(0.25, size * 0.45)
    size = max(size, 1.5)   # the room itself, never smaller than a corner
    return f"""shockwave_scene 2
# Written by Tools/EffectContactSheet.py: a grey room to look at one effect in.

entity "Environment"
  Environment
    sky_color 0.3 0.32 0.36 1
    ground_color 0.18 0.18 0.18 1
    ambient_intensity 0.4
end

entity "Sun"
  Transform
    rotation -55 35 0
  Light
    type Directional
    color 1 0.97 0.92 1
    intensity 1.1
end

entity "Floor"
  Transform
    scale {size * 6:g} 1 {size * 6:g}
  MeshRenderer
    mesh floor
    tint 0.22 0.22 0.22 1
end

entity "Wall"
  Transform
    position 0 {size * 2:g} {-size * 1.2:g}
    scale {size * 8:g} {size * 4:g} 0.2
  MeshRenderer
    mesh cube
    tint 0.26 0.26 0.26 1
end

entity "Main Camera"
  Transform
    position 0 {height:g} {distance:g}
    rotation -12 0 0
  Camera
    fov 60
    near_plane 0.05
    primary 1
end
"""


def stated(bundle):
    m = re.search(r"# library: budget (\d+) seconds (\S+) size (\S+) m", bundle.read_text())
    if not m:
        sys.exit(f"{bundle}: no '# library:' line (written by Tools/MakeEffects.py)")
    seconds = None if m.group(2) == "ambient" else float(m.group(2))
    return seconds, float(m.group(3))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--player", default=str(REPO / "build" / "bin" / "player"))
    parser.add_argument("--out", default="effect-library.png")
    parser.add_argument("--only", default="")
    args = parser.parse_args()
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        sys.exit("Pillow is needed to tile the pictures: pip install pillow")

    bundles = sorted(LIBRARY.glob("*.swfx"))
    if args.only:
        wanted = set(args.only.split(","))
        bundles = [b for b in bundles if b.stem in wanted]
    if not bundles:
        sys.exit(f"no bundles in {LIBRARY}: run Tools/MakeEffects.py Games/Sample first")
    label = 18
    sheet = Image.new("RGB", (SHOT[0] * (len(MOMENTS) + 1), (SHOT[1] + label) * len(bundles)), (24, 24, 24))
    draw = ImageDraw.Draw(sheet)
    with tempfile.TemporaryDirectory() as temp:
        temp = pathlib.Path(temp)
        for row, bundle in enumerate(bundles):
            seconds, size = stated(bundle)
            scene = temp / f"{bundle.stem}.swscene"
            # The tracer flies 45 m: frame its first few metres, like the rest, near the muzzle.
            scene.write_text(room(min(size, 6.0)))
            length = seconds if seconds is not None else AMBIENT_SECONDS
            top = row * (SHOT[1] + label)
            draw.text((6, top + 3), f"{bundle.stem}  ({'ambient' if seconds is None else f'{seconds:g} s'})",
                      fill=(230, 230, 230))
            for col, moment in enumerate((None,) + MOMENTS):
                frames = CORE_FRAMES if moment is None else max(1, round(length * moment * 60))
                shot = temp / f"{bundle.stem}-{col}.png"
                command = [args.player, "--project", str(SAMPLE / "Sample.swproject"), "--no-user-graphics",
                           "--scene", str(scene), "--fixed-step", "--size", f"{SHOT[0]}x{SHOT[1]}",
                           "--frames", str(frames), "--play-bundle",
                           f"Effects/Library/{bundle.name}", "0", "0.02", "0", "--screenshot", str(shot)]
                result = subprocess.run(command, capture_output=True, text=True)
                if result.returncode != 0:
                    sys.exit(f"{bundle.stem} at frame {frames} didn't render:\n{result.stdout}\n{result.stderr}")
                sheet.paste(Image.open(shot).convert("RGB").resize(SHOT), (col * SHOT[0], top + label))
                draw.text((col * SHOT[0] + 6, top + label + 4), ("core" if moment is None else f"{moment:.0%}") + f"  frame {frames}", fill=(255, 255, 255))
            print(f"{bundle.stem}: done", flush=True)
    sheet.save(args.out)
    print(args.out)


if __name__ == "__main__":
    main()
