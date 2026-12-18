#!/usr/bin/env python3
"""Writes bullet impacts for a game (DS1, docs/Surfaces.md): the surface table, decals,
one-shot effects and sounds. Original work dedicated to CC0 1.0; Python standard library only.

    python3 Games/Sample/Tools/MakeImpacts.py Games/Arena Games/ShippingDemo

For each game folder it writes:
    Config/Surfaces.swsurfaces         default, metal, wood, glass, flesh
    Content/Decals/bullet_*.png        a hole, a scuff, a splinter, a crack star (64x64)
    Content/Decals/bullet_*.swmaterial
    Content/Effects/impact_*.efkefc    dust, sparks, splinters, glass, blood: one burst each
    Content/Effects/Texture/*.png      the particle textures they use
    Content/Audio/Impacts/*.wav        a short hit per surface

Each effect bursts out along its +Y axis: spawnImpact turns +Y to the hit's normal. Running
the script again writes the same bytes. The effects carry no Effekseer editor data: change
them here and run it again.
"""

import math
import pathlib
import random
import struct
import sys
import wave
import zlib

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import MakeParticleStress as fx  # noqa: E402  (sprite, effect_file and the textures' names)

RATE = 48000
G = fx.G


# ---- Images ---------------------------------------------------------------------------------
def png(path, w, h, pixel):
    """pixel(x, y) -> (r, g, b, a), each 0..1."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            rows.extend(max(0, min(255, int(v * 255 + 0.5))) for v in pixel(x, y))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


N = 64


def polar(x, y):
    u, v = (x + 0.5) / N * 2 - 1, (y + 0.5) / N * 2 - 1
    return math.hypot(u, v), math.atan2(v, u)


def smooth(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3 - 2 * t)


def hole(x, y):
    """A dark hole with a soot ring: the default mark."""
    r, a = polar(x, y)
    wobble = 0.04 * math.sin(a * 7) + 0.03 * math.sin(a * 13 + 1)
    core = 1 - smooth(0.16 + wobble, 0.22 + wobble, r)
    soot = (1 - smooth(0.2, 0.75 + wobble, r)) * 0.65
    alpha = max(core, soot)
    shade = 0.03 if core > 0.5 else 0.12
    return (shade, shade * 0.95, shade * 0.9, alpha)


def scuff(x, y):
    """A bright dent with a dark rim: metal."""
    r, a = polar(x, y)
    dent = 1 - smooth(0.12, 0.2, r)
    rim = math.exp(-((r - 0.24) / 0.06) ** 2)
    streaks = (1 - smooth(0.2, 0.7, r)) * (0.5 + 0.5 * math.sin(a * 11)) * 0.4
    alpha = min(1.0, dent + rim * 0.8 + streaks)
    c = 0.75 if dent > 0.5 else 0.08 if rim > streaks else 0.35
    return (c, c, c * 1.02, alpha)


def splinter(x, y):
    """A torn hole with pale splinters along the grain: wood."""
    u, v = (x + 0.5) / N * 2 - 1, (y + 0.5) / N * 2 - 1
    r, a = polar(x, y)
    core = 1 - smooth(0.14, 0.2, r)
    grain = math.exp(-(u / 0.12) ** 2) * (1 - smooth(0.3, 0.9, abs(v))) * (0.6 + 0.4 * math.sin(v * 40))
    alpha = max(core, grain * 0.9)
    return (0.05, 0.03, 0.02, alpha) if core > 0.5 else (0.78, 0.62, 0.42, alpha)


rng = random.Random(11)
CRACKS = [rng.uniform(0, 2 * math.pi) for _ in range(9)]


def cracks(x, y):
    """A small hole, a white craze ring and radial cracks: glass."""
    r, a = polar(x, y)
    core = 1 - smooth(0.06, 0.1, r)
    craze = math.exp(-((r - 0.16) / 0.04) ** 2) * 0.9
    line = 0.0
    for c in CRACKS:
        d = abs(math.remainder(a - c - 0.15 * r, 2 * math.pi)) * r
        line = max(line, math.exp(-(d / 0.012) ** 2) * (1 - smooth(0.6, 0.98, r)))
    ring = math.exp(-((r - 0.55) / 0.015) ** 2) * 0.6
    alpha = max(core, craze, line, ring)
    c = 0.1 if core > 0.5 else 0.95
    return (c, c, c, alpha)


DECALS = {"generic": hole, "metal": scuff, "wood": splinter, "glass": cracks}


# ---- Effects --------------------------------------------------------------------------------
def burst(*children):
    return fx.effect_file(fx.group(count=1, life=(2, 2), children=children))


def dust():
    return burst(
        fx.sprite(fx.GLOW, fx.BLEND_ADD, count=1, life=(2, 3), bind=fx.BIND_ALWAYS, size=(0.12, 0.18),
                  color=(1, 0.85, 0.6, 1)),
        fx.sprite(fx.SPARK, fx.BLEND_ALPHA, count=10, life=(12, 24),
                  velocity=((-0.04, 0.03, -0.04), (0.04, 0.09, 0.04)), accel=((0, -G, 0), (0, -G, 0)),
                  size=(0.015, 0.03), color=(0.35, 0.32, 0.28, 1)),   # grit
        fx.sprite(fx.SMOKE, fx.BLEND_ALPHA, count=4, life=(40, 70),
                  velocity=((-0.006, 0.006, -0.006), (0.006, 0.016, 0.006)), size=(0.12, 0.2),
                  grow=(0.006, 0.01), spin=(-0.02, 0.02), color=(0.55, 0.5, 0.44, 0.45), fade_in=2,
                  fade_out=30),
    )


def sparks():
    return burst(
        fx.sprite(fx.GLOW, fx.BLEND_ADD, count=1, life=(2, 3), bind=fx.BIND_ALWAYS, size=(0.2, 0.3),
                  color=(1, 0.85, 0.55, 1)),
        fx.sprite(fx.SPARK, fx.BLEND_ADD, count=18, life=(8, 20),
                  velocity=((-0.09, 0.03, -0.09), (0.09, 0.14, 0.09)), accel=((0, -G, 0), (0, -G, 0)),
                  size=(0.02, 0.035), color=(1, 0.85, 0.5, 1), end_color=(1, 0.35, 0.08, 0)),
        fx.sprite(fx.SMOKE, fx.BLEND_ALPHA, count=2, life=(30, 50),
                  velocity=((-0.004, 0.006, -0.004), (0.004, 0.012, 0.004)), size=(0.08, 0.14),
                  grow=(0.004, 0.008), color=(0.4, 0.4, 0.4, 0.35), fade_out=25),
    )


def splinters():
    return burst(
        fx.sprite(fx.SPARK, fx.BLEND_ALPHA, count=12, life=(14, 26),
                  velocity=((-0.05, 0.04, -0.05), (0.05, 0.11, 0.05)), accel=((0, -G, 0), (0, -G, 0)),
                  size=(0.02, 0.04), spin=(-0.2, 0.2), color=(0.7, 0.55, 0.36, 1)),
        fx.sprite(fx.SMOKE, fx.BLEND_ALPHA, count=3, life=(40, 60),
                  velocity=((-0.005, 0.005, -0.005), (0.005, 0.012, 0.005)), size=(0.1, 0.16),
                  grow=(0.005, 0.008), color=(0.62, 0.52, 0.4, 0.4), fade_out=30),
    )


def shards():
    return burst(
        fx.sprite(fx.GLOW, fx.BLEND_ADD, count=1, life=(2, 3), bind=fx.BIND_ALWAYS, size=(0.12, 0.16),
                  color=(0.85, 0.95, 1, 1)),
        fx.sprite(fx.SPARK, fx.BLEND_ADD, count=16, life=(14, 28),
                  velocity=((-0.06, 0.02, -0.06), (0.06, 0.1, 0.06)), accel=((0, -G, 0), (0, -G, 0)),
                  size=(0.015, 0.03), spin=(-0.3, 0.3), color=(0.8, 0.9, 1, 0.9), end_color=(0.8, 0.9, 1, 0)),
    )


def blood():
    return burst(
        fx.sprite(fx.SMOKE, fx.BLEND_ALPHA, count=5, life=(10, 18),
                  velocity=((-0.02, 0.02, -0.02), (0.02, 0.05, 0.02)), size=(0.08, 0.14), grow=(0.006, 0.01),
                  color=(0.45, 0.02, 0.02, 0.85), end_color=(0.3, 0.01, 0.01, 0)),
        fx.sprite(fx.SPARK, fx.BLEND_ALPHA, count=10, life=(12, 22),
                  velocity=((-0.04, 0.03, -0.04), (0.04, 0.08, 0.04)), accel=((0, -G, 0), (0, -G, 0)),
                  size=(0.015, 0.03), color=(0.5, 0.02, 0.02, 1)),
    )


EFFECTS = {"dust": dust, "sparks": sparks, "wood": splinters, "glass": shards, "blood": blood}


# ---- Sounds ---------------------------------------------------------------------------------
def write_wav(path, seconds, signal, seed):
    noise = random.Random(seed)
    count = round(seconds * RATE)
    pcm = bytearray()
    state = {"lp": 0.0}
    for frame in range(count):
        t = frame / RATE
        value = max(-1.0, min(1.0, signal(t, noise.uniform(-1, 1), state)))
        pcm.extend(struct.pack("<h", round(value * 32767)))
    with wave.open(str(path), "wb") as clip:
        clip.setnchannels(1)
        clip.setsampwidth(2)
        clip.setframerate(RATE)
        clip.writeframes(bytes(pcm))


def lowpass(state, x, k):
    state["lp"] += k * (x - state["lp"])
    return state["lp"]


def env(t, attack, decay):
    return min(1.0, t / attack) * math.exp(-t / decay)


SOUNDS = {
    # A dull thud: filtered noise and a low knock.
    "generic": (0.25, lambda t, n, s: 0.7 * env(t, 0.001, 0.04) * (lowpass(s, n, 0.15) * 1.6 +
                                                                0.5 * math.sin(2 * math.pi * 140 * t))),
    # A ring: a click and three inharmonic partials.
    "metal": (0.6, lambda t, n, s: 0.5 * (env(t, 0.0005, 0.006) * n + env(t, 0.001, 0.18) * (
        math.sin(2 * math.pi * 1870 * t) + 0.6 * math.sin(2 * math.pi * 2930 * t) +
        0.4 * math.sin(2 * math.pi * 4410 * t)) / 2)),
    # A knock with a crack: low resonance and short noise.
    "wood": (0.3, lambda t, n, s: 0.7 * (env(t, 0.0005, 0.012) * n * 0.6 +
                                       env(t, 0.001, 0.05) * math.sin(2 * math.pi * 320 * t))),
    # A tinkle: bright noise and fast-decaying high partials.
    "glass": (0.5, lambda t, n, s: 0.45 * (env(t, 0.0005, 0.03) * (n - lowpass(s, n, 0.3)) +
                                         env(t, 0.001, 0.12) * 0.5 * (math.sin(2 * math.pi * 3300 * t) +
                                                                      math.sin(2 * math.pi * 5200 * t)))),
    # A wet slap: low filtered noise.
    "flesh": (0.2, lambda t, n, s: 0.8 * env(t, 0.002, 0.03) * lowpass(s, n, 0.06) * 3),
}

# ---- The table ------------------------------------------------------------------------------
TABLE = """swsurfaces 1
# What a bullet hit makes on each surface (docs/Surfaces.md). Written by
# Games/Sample/Tools/MakeImpacts.py; a material picks one with "surface <name>".
surface default decal Decals/bullet_generic.swmaterial size 0.08 life 20 effect Effects/impact_dust.efkefc sound Audio/Impacts/generic.wav
surface metal decal Decals/bullet_metal.swmaterial size 0.06 life 30 effect Effects/impact_sparks.efkefc sound Audio/Impacts/metal.wav
surface wood decal Decals/bullet_wood.swmaterial size 0.09 life 30 effect Effects/impact_wood.efkefc sound Audio/Impacts/wood.wav
surface glass decal Decals/bullet_glass.swmaterial size 0.2 life 60 effect Effects/impact_glass.efkefc sound Audio/Impacts/glass.wav
surface flesh effect Effects/impact_blood.efkefc sound Audio/Impacts/flesh.wav
"""

SAMPLE = pathlib.Path(__file__).resolve().parent.parent


def write_game(game):
    content = game / "Content"
    for folder in ["Config", "Content/Decals", "Content/Effects/Texture", "Content/Audio/Impacts"]:
        (game / folder).mkdir(parents=True, exist_ok=True)
    (game / "Config" / "Surfaces.swsurfaces").write_text(TABLE)
    for name, pixel in DECALS.items():
        png(content / "Decals" / f"bullet_{name}.png", N, N, pixel)
        (content / "Decals" / f"bullet_{name}.swmaterial").write_text(
            f"# Written by Games/Sample/Tools/MakeImpacts.py; edit that, not this file.\n"
            f"swmaterial 1\nroughness 0.8\ntexture base_color \"Decals/bullet_{name}.png\"\n")
    for name, make in EFFECTS.items():
        (content / "Effects" / f"impact_{name}.efkefc").write_bytes(make())
    for texture in fx.TEXTURES:
        (content / "Effects" / texture).write_bytes((SAMPLE / "Content" / "Effects" / texture).read_bytes())
    for i, (name, (seconds, signal)) in enumerate(SOUNDS.items()):
        write_wav(content / "Audio" / "Impacts" / f"{name}.wav", seconds, signal, 100 + i)
    print(game)


def main():
    games = [pathlib.Path(a) for a in sys.argv[1:]]
    if not games:
        sys.exit("usage: MakeImpacts.py <game folder>...")
    for game in games:
        write_game(game)


if __name__ == "__main__":
    main()
