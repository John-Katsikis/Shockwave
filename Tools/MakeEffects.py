#!/usr/bin/env python3
"""Writes Shockwave's shooter effect library (PT5, docs/EffectLibrary.md): twenty effects,
each a .swfx bundle (docs/EffectBundles.md) with its .efkefc, and everything they use:
noise-made smoke and fire flipbooks (with normal maps for the lit smoke), sparks and glows,
decals and sounds. Original work dedicated to CC0 1.0; Python standard library only.

    python3 Tools/MakeEffects.py                  # Templates/Effects (new projects get it)
    python3 Tools/MakeEffects.py Games/Sample Games/Arena
                                                  # also copy it into these games' Content

Everything goes under Effects/Library, Audio/Library and Decals/Library in Content. Running
it again writes the same bytes. The effects carry no Effekseer editor data: change them here
and run it again, or replace any of them with one made in the Effekseer editor (keep the
name, and its bundle keeps working). The textures are made here too; a better flipbook
from Blender or EmberGen can replace any sheet with the same layout (8 x 8 cells).

Every effect fires along its +Y axis: playBundle turns +Y to BundlePlay::normal (the
barrel's direction for a muzzle, the surface's normal for an impact, up for the rest).
"""

import math
import pathlib
import random
import shutil
import struct
import sys
import wave
import zlib

sys.dont_write_bytecode = True
REPO = pathlib.Path(__file__).resolve().parent.parent
TEMPLATE = REPO / "Templates" / "Effects"
LIBRARY = "Effects/Library"
AUDIO = "Audio/Library"
DECALS = "Decals/Library"

# ---- Images ---------------------------------------------------------------------------------


def png_bytes(w, h, pixels):
    """pixels: a bytearray of w*h*4 RGBA bytes."""
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        rows.extend(pixels[y * w * 4:(y + 1) * w * 4])

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def image(w, h, pixel):
    """pixel(x, y) -> (r, g, b, a), each 0..1."""
    out = bytearray(w * h * 4)
    i = 0
    for y in range(h):
        for x in range(w):
            for v in pixel(x, y):
                out[i] = max(0, min(255, int(v * 255 + 0.5)))
                i += 1
    return png_bytes(w, h, out)


class Noise:
    """Tileable value noise on a lattice of `period` cells, summed over octaves."""

    def __init__(self, seed, period=8):
        r = random.Random(seed)
        self.period = period
        self.values = [r.random() for _ in range(period * period * 64)]

    def at(self, x, y, octave):
        p = self.period << octave
        xi, yi = int(math.floor(x)), int(math.floor(y))
        fx, fy = x - xi, y - yi
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        base = octave * 997

        def v(i, j):
            return self.values[(base + (i % p) * 31 + (j % p) * 131) % len(self.values)]

        a, b = v(xi, yi), v(xi + 1, yi)
        c, d = v(xi, yi + 1), v(xi + 1, yi + 1)
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy

    def fbm(self, x, y, octaves=4):
        total, amp, norm = 0.0, 1.0, 0.0
        for o in range(octaves):
            s = 1 << o
            total += amp * self.at(x * s, y * s, o)
            norm += amp
            amp *= 0.5
        return total / norm


CELLS, CELL = 8, 48   # flipbooks: 8 x 8 frames of 48 pixels, played left to right, top to bottom
SHEET = CELLS * CELL


def smoke_density(noise, frame, u, v):
    """A puff at time frame/63: the noise warps its edge into billows and varies it inside;
    it grows, loosens and thins as it goes."""
    t = frame / (CELLS * CELLS - 1)
    radius = 0.55 + 0.25 * t
    drift = t * 1.5   # the noise rolls slowly through the frames
    warp = noise.fbm(u * 1.6 + 3.0 + drift * 0.4, v * 1.6 + 5.0 - drift, 5) - 0.5
    detail = noise.fbm(u * 3.5 + 11.0 - drift * 0.3, v * 3.5 + 2.0 - drift * 0.8, 4)
    r = math.hypot(u, v)
    d = r / radius + warp * (1.1 + 0.6 * t)
    body = max(0.0, min(1.0, (1.0 - d) / (0.35 + 0.3 * t)))
    body = body * body * (3 - 2 * body)
    density = body * (0.35 + 0.95 * detail)
    # No stray wisps far from the puff, and never touching the cell's edge.
    border = max(0.0, min(1.0, (1.0 - abs(u)) / 0.15, (1.0 - abs(v)) / 0.15, (radius * 1.2 - r) / (radius * 0.3)))
    return max(0.0, min(1.0, density)) * (1.0 - 0.7 * t * t) * border


def smoke_sheets():
    """The colour sheet (white; alpha is density) and its normal map, from the density as a
    height field: lit, the puffs look round."""
    noise = Noise(7)
    height = [[0.0] * SHEET for _ in range(SHEET)]
    for y in range(SHEET):
        for x in range(SHEET):
            frame = (y // CELL) * CELLS + x // CELL
            u = ((x % CELL) + 0.5) / CELL * 2 - 1
            v = ((y % CELL) + 0.5) / CELL * 2 - 1
            height[y][x] = smoke_density(noise, frame, u, v)
    color = bytearray(SHEET * SHEET * 4)
    normal = bytearray(SHEET * SHEET * 4)
    for y in range(SHEET):
        for x in range(SHEET):
            h = height[y][x]
            # Neighbours within the same cell, so frames don't bleed into each other.
            cx, cy = x % CELL, y % CELL
            hl = height[y][x - 1] if cx > 0 else h
            hr = height[y][x + 1] if cx < CELL - 1 else h
            hu = height[y - 1][x] if cy > 0 else h
            hd = height[y + 1][x] if cy < CELL - 1 else h
            nx, ny, nz = (hl - hr) * 1.6, (hu - hd) * 1.6, 1.0
            k = 1.0 / math.sqrt(nx * nx + ny * ny + nz * nz)
            i = (y * SHEET + x) * 4
            shade = 0.82 + 0.18 * h
            color[i:i + 4] = bytes((int(shade * 255), int(shade * 255), int(shade * 255), int(min(1.0, h) * 255)))
            normal[i:i + 4] = bytes((int((nx * k * 0.5 + 0.5) * 255), int((ny * k * 0.5 + 0.5) * 255),
                                     int((nz * k * 0.5 + 0.5) * 255), 255))
    return png_bytes(SHEET, SHEET, color), png_bytes(SHEET, SHEET, normal)


def fire_sheet():
    """Licking flames, hot white at the base to red at the tips, rising through the frames.
    Additive: black is nothing."""
    noise = Noise(19)
    out = bytearray(SHEET * SHEET * 4)
    for y in range(SHEET):
        for x in range(SHEET):
            frame = (y // CELL) * CELLS + x // CELL
            t = frame / (CELLS * CELLS - 1)
            u = ((x % CELL) + 0.5) / CELL * 2 - 1
            v = ((y % CELL) + 0.5) / CELL * 2 - 1   # +1 at the bottom
            rise = t * 3.0
            n = noise.fbm(u * 2.5 + 11, (v + rise) * 2.0 + 2, 4)
            width = 0.55 * (0.4 + 0.6 * (v * 0.5 + 0.5))   # narrower at the top
            body = max(0.0, 1.0 - abs(u) / max(width, 1e-3)) * max(0.0, min(1.0, (v + 1.0) * 0.8))
            heat = max(0.0, min(1.0, body * (0.4 + 1.1 * n) - 0.15 - 0.3 * t))
            fade = 1.0 - t * t
            r = min(1.0, heat * 2.2) * fade
            g = min(1.0, heat * 1.4) ** 1.5 * fade
            b = min(1.0, heat * 0.9) ** 3 * fade
            i = (y * SHEET + x) * 4
            out[i:i + 4] = bytes((int(r * 255), int(g * 255), int(b * 255), int(min(1.0, heat * 1.5) * fade * 255)))
    return png_bytes(SHEET, SHEET, out)


def radial(n, falloff):
    def pixel(x, y):
        r = math.hypot((x + 0.5) / n * 2 - 1, (y + 0.5) / n * 2 - 1)
        a = falloff(r)
        return (1, 1, 1, max(0.0, min(1.0, a)))

    return image(n, n, pixel)


def glow():
    return radial(64, lambda r: max(0.0, 1 - r) ** 2.2)


def spark():
    return radial(32, lambda r: max(0.0, 1 - r * 1.6) ** 1.2 + 0.25 * max(0.0, 1 - r) ** 3)


def ring():
    return radial(128, lambda r: math.exp(-((r - 0.78) / 0.09) ** 2) * (1 - max(0.0, r - 0.95) * 20))


def chunk():
    """A ragged dark fragment: debris, dirt clods, splinters (tinted by the particle)."""
    rnd = random.Random(5)
    spikes = [rnd.uniform(0.55, 0.95) for _ in range(9)]

    def pixel(x, y):
        u, v = (x + 0.5) / 32 * 2 - 1, (y + 0.5) / 32 * 2 - 1
        a = math.atan2(v, u)
        k = (a + math.pi) / (2 * math.pi) * len(spikes)
        i = int(k) % len(spikes)
        edge = spikes[i] + (spikes[(i + 1) % len(spikes)] - spikes[i]) * (k - int(k))
        inside = 1.0 if math.hypot(u, v) < edge else 0.0
        shade = 0.55 + 0.45 * (0.5 - 0.5 * (u + v) * 0.5)
        return (shade, shade, shade, inside)

    return image(32, 32, pixel)


def shell():
    """A brass casing seen side on."""
    def pixel(x, y):
        u, v = (x + 0.5) / 32, (y + 0.5) / 32
        inside = 0.38 < v < 0.62 and 0.12 < u < 0.88
        shine = 0.75 + 0.25 * math.cos((v - 0.46) * 18)
        rim = 0.12 < u < 0.2
        c = (0.85 * shine, 0.62 * shine, 0.25 * shine) if not rim else (0.6, 0.45, 0.2)
        return (*c, 1.0 if inside else 0.0)

    return image(32, 32, pixel)


def droplet():
    return radial(32, lambda r: (1 - r * r) ** 0.6 if r < 1 else 0.0)


TEXTURES = {
    "smoke.png": None,   # with smoke_normal.png, made together
    "fire.png": fire_sheet,
    "glow.png": glow,
    "spark.png": spark,
    "ring.png": ring,
    "chunk.png": chunk,
    "shell.png": shell,
    "droplet.png": droplet,
}
COLOR_TEXTURES = ["Texture/smoke.png", "Texture/fire.png", "Texture/glow.png", "Texture/spark.png",
                  "Texture/ring.png", "Texture/chunk.png", "Texture/shell.png", "Texture/droplet.png"]
SMOKE, FIRE, GLOW, SPARK, RING, CHUNK, SHELL, DROP = range(len(COLOR_TEXTURES))
NORMAL_TEXTURES = ["Texture/smoke_normal.png"]
SMOKE_NORMAL = 0

# ---- Effekseer's binary format --------------------------------------------------------------
# Field order follows Effekseer 1.7.3's loader for version 1610 (as in
# Games/Sample/Tools/MakeParticleStress.py, which this extends with lit materials, normal
# maps, soft particles and flipbooks). Times in frames at 60 a second, distances in metres.

VERSION = 1610
UNLIT, LIT = 0, 7   # RendererMaterialType
OPAQUE, ALPHA, ADD = 0, 1, 2   # AlphaBlendType
BIND_WHEN_CREATING, BIND_ALWAYS = 1, 2
INFINITE = 2**31 - 1
G = 9.81 / 3600   # gravity, metres per frame per frame


def i32(*values):
    return struct.pack(f"<{len(values)}i", *values)


def f32(*values):
    return struct.pack(f"<{len(values)}f", *values)


def rng(lo, hi=None):
    return f32(lo if hi is None else hi, lo)   # random_float: max, then min


def rng3(lo, hi=None):
    hi = lo if hi is None else hi
    return f32(*hi, *lo)   # random_vector3d: max xyz, then min xyz


def rgba(c):
    return bytes(max(0, min(255, round(v * 255))) for v in c)


def sprite(texture, blend, *, count, life, rate=(0, 0), delay=(0, 0), bind=BIND_WHEN_CREATING,
           at=((0, 0, 0), (0, 0, 0)), sphere=None, velocity=((0, 0, 0), (0, 0, 0)),
           accel=((0, 0, 0), (0, 0, 0)), size=(1, 1), grow=(0, 0), grow_accel=(0, 0), spin=(0, 0),
           color=(1, 1, 1, 1), end_color=None, fade_in=0, fade_out=0, lit=False, soft=0.0,
           flipbook=None, children=()):
    """One sprite node: count billboards, each living life (min, max) frames, one every rate
    frames after delay. lit: the Lighting material, with the smoke normal map when the texture
    is the smoke sheet (PT1). soft: metres to fade over against the scene. flipbook: frames a
    cell lasts, for the 8 x 8 sheets (smoke, fire), blended between cells."""
    return dict(kind=2, texture=texture, blend=blend, count=count, life=life, rate=rate, delay=delay,
                bind=bind, at=at, sphere=sphere, velocity=velocity, accel=accel, size=size, grow=grow,
                grow_accel=grow_accel, spin=spin, color=color, end_color=end_color, fade_in=fade_in,
                fade_out=fade_out, lit=lit, soft=soft, flipbook=flipbook, children=children)


def group(*, count, life, rate=(0, 0), delay=(0, 0), at=((0, 0, 0), (0, 0, 0)), velocity=((0, 0, 0), (0, 0, 0)),
          children=()):
    """A node that draws nothing: its children spawn each time it does, and follow it."""
    return dict(kind=0, count=count, life=life, rate=rate, delay=delay, bind=BIND_ALWAYS, at=at, sphere=None,
                velocity=velocity, accel=((0, 0, 0), (0, 0, 0)), children=children)


def uv(n):
    if not n.get("flipbook"):
        return i32(0)
    frames = n["flipbook"]
    # Animation: the first cell's rectangle, frames a cell, 8 x 8 cells, played once, from
    # the first cell, blended (lerp) between cells.
    return b"".join([i32(2), f32(0, 0, 1 / CELLS, 1 / CELLS), i32(frames, CELLS, CELLS, 0), i32(0, 0), i32(1)])


def node_bytes(n, numbers):
    out = [i32(n["kind"], 1, next(numbers))]
    out += [i32(80), i32(-1, -1, -1, -1, -1, -1, -1), i32(n["count"], n["bind"], n["bind"], n["bind"]),
            i32(1, 0, 0), i32(n["life"][1], n["life"][0]), rng(*n["rate"]), rng(*n["delay"])]
    out += [i32(1, 96), i32(*[-1] * 6), rng3((0, 0, 0)), rng3(*n["velocity"]), rng3(*n["accel"])]
    out += [i32(4)] + [i32(0) + f32(1, 0, 0, 0, 0, 0, 0) + i32(0)] * 4   # no local force fields
    if n["kind"] == 2:
        spin = n["spin"]
        out += [i32(1, 96), i32(*[-1] * 6), rng3((0, 0, 0), (0, 0, 2 * math.pi) if spin != (0, 0) else (0, 0, 0)),
                rng3((0, 0, spin[0]), (0, 0, spin[1])), rng3((0, 0, 0))]
        out += [i32(3, 24), rng(*n["size"]), rng(*n["grow"]), rng(*n["grow_accel"])]
    else:
        out += [i32(0, 16, -1) + f32(0, 0, 0), i32(0, 16, -1) + f32(1, 1, 1)]
    if n["sphere"]:
        out += [i32(0, 1), rng(*n["sphere"]), rng(-math.pi, math.pi), rng(-math.pi, math.pi)]
    else:
        out += [i32(0, 0), rng3(*n["at"])]
    out += [f32(0), i32(0, 0), f32(1, 3.4028234663852886e38), i32(0, 0), f32(1)]   # depth: defaults
    texture = n.get("texture", -1)
    lit = n.get("lit", False)
    normal = SMOKE_NORMAL if lit and texture == SMOKE else -1
    out += [i32(LIT if lit else UNLIT), f32(1), i32(texture, normal, *[-1] * 5), i32(n.get("blend", ALPHA))]
    out += [i32(1, 1) * 7, i32(1, 0)]   # linear, clamped textures; depth test, no depth write
    fade_in, fade_out = n.get("fade_in", 0), n.get("fade_out", 0)
    out += [i32(1) + f32(fade_in, 0, 0, 1) if fade_in else i32(0)]
    out += [i32(1) + f32(fade_out, 0, 0, 1) if fade_out else i32(0)]
    out += [uv(n), i32(0, 0), f32(0.01), i32(0, -1, 0, 0), f32(0.01)]   # no other UV animation
    out += [i32(0), f32(1), i32(0, 0), i32(0), i32(0), f32(n.get("soft", 0.0), 0, 0)]
    if n["kind"] == 2:
        out += [i32(2, 0, 0)]   # sprite, drawing order, camera-facing billboard
        if n["end_color"]:
            out += [i32(2), b"\0\0" + rgba(n["color"]) + rgba(n["color"]), b"\0\0" + rgba(n["end_color"]) * 2,
                    f32(0, 0, 1)]
        else:
            out += [i32(0), rgba(n["color"])]
        out += [i32(0), i32(1), f32(-0.5, -0.5, 0.5, -0.5, -0.5, 0.5, 0.5, 0.5)]
    else:
        out += [i32(0)]
    out += [i32(0), i32(len(n["children"]))]   # no sound
    return b"".join(out) + b"".join(node_bytes(c, numbers) for c in n["children"])


def count_nodes(nodes):
    return sum(1 + count_nodes(n["children"]) for n in nodes)


def effect_file(*nodes):
    body = [b"SKFE", i32(VERSION), i32(len(COLOR_TEXTURES))]
    for path in COLOR_TEXTURES:
        body += [i32(len(path) + 1), (path + "\0").encode("utf-16-le")]
    body += [i32(len(NORMAL_TEXTURES))]
    for path in NORMAL_TEXTURES:
        body += [i32(len(path) + 1), (path + "\0").encode("utf-16-le")]
    body += [i32(0) * 6]   # distortion images, sounds, models, materials, curves, procedural models
    body += [i32(4), f32(0, 0, 0, 0), i32(0)]   # dynamic inputs, no equations
    body += [i32(count_nodes(nodes), 0), f32(1), i32(-1), i32(0)]   # magnification 1, random seed, no culling
    numbers = iter(range(count_nodes(nodes)))
    body += [i32(-1, len(nodes))] + [node_bytes(n, numbers) for n in nodes]
    runtime = b"".join(body)
    return b"EFKE" + i32(0) + b"BIN_" + i32(len(runtime)) + runtime


def once(*children, delay=(0, 0)):
    """Everything below spawns once, at the start."""
    return group(count=1, life=(2, 2), delay=delay, children=children)


# ---- Layers every effect is built from ----------------------------------------------------
# The brief (docs/EffectLibrary.md): a bright core under 0.1 s, a body for 0.3 to 1 s, and
# lingering lit smoke for 2 to 6 s. Fire, sparks and flashes are additive and unlit; smoke
# and dust are lit, normal mapped and soft.

def flash(size, color=(1, 0.8, 0.5, 1), life=(2, 4), count=1):
    return sprite(GLOW, ADD, count=count, life=life, bind=BIND_ALWAYS, size=size, color=color)


def sparks(count, speed, life=(10, 24), size=(0.02, 0.04), color=(1, 0.85, 0.5, 1), spread=1.0, gravity=1.0):
    s = speed
    return sprite(SPARK, ADD, count=count, life=life,
                  velocity=((-s * spread, s * 0.3, -s * spread), (s * spread, s, s * spread)),
                  accel=((0, -G * gravity, 0), (0, -G * gravity, 0)), size=size, color=color,
                  end_color=(color[0], color[1] * 0.4, color[2] * 0.1, 0))


def smoke(count, size, life, rise=0.01, spread=0.006, color=(0.5, 0.48, 0.46, 0.6), grow=(0.006, 0.012),
          sphere=None, delay=(0, 0), rate=(0, 0), soft=0.5, fade_in=4):
    lifetime = sum(life) / 2
    return sprite(SMOKE, ALPHA, count=count, life=life, rate=rate, delay=delay, sphere=sphere,
                  velocity=((-spread, rise * 0.5, -spread), (spread, rise, spread)), size=size, grow=grow,
                  spin=(-0.012, 0.012), color=color, fade_in=fade_in, fade_out=int(lifetime * 0.5), lit=True,
                  soft=soft, flipbook=max(1, int(lifetime / 64)))


def fireball(count, size, life=(14, 26), speed=0.03, color=(1, 0.75, 0.45, 1), sphere=(0.05, 0.4)):
    lifetime = sum(life) / 2
    return sprite(FIRE, ADD, count=count, life=life, sphere=sphere,
                  velocity=((-speed, 0, -speed), (speed, speed * 1.5, speed)), size=size, grow=(0.01, 0.03),
                  spin=(-0.03, 0.03), color=color, end_color=(color[0], color[1] * 0.5, color[2] * 0.3, 0),
                  soft=0.3, flipbook=max(1, int(lifetime / 64)))


def debris(count, speed, color, life=(20, 40), size=(0.03, 0.06), texture=CHUNK):
    s = speed
    return sprite(texture, ALPHA, count=count, life=life, velocity=((-s, s * 0.4, -s), (s, s, s)),
                  accel=((0, -G, 0), (0, -G, 0)), size=size, spin=(-0.3, 0.3), color=color, fade_out=8)


# ---- The twenty-one effects -------------------------------------------------------------------
# Each: (group, file name, effect nodes, particle budget, seconds it lasts or None for
# ambient, size in metres at scale 1, bundle lines besides particles).

def muzzle_rifle():
    return once(
        flash((0.35, 0.5), (1, 0.85, 0.55, 1), (2, 3)),   # core
        sprite(FIRE, ADD, count=3, life=(3, 5), velocity=((-0.01, 0.03, -0.01), (0.01, 0.08, 0.01)),
               size=(0.12, 0.22), grow=(0.02, 0.04), spin=(-0.2, 0.2), color=(1, 0.8, 0.5, 1),
               end_color=(1, 0.4, 0.1, 0), flipbook=1),   # flame along the barrel
        sparks(8, 0.12, life=(4, 10), size=(0.015, 0.025)),
        smoke(3, (0.08, 0.14), (50, 80), rise=0.012, color=(0.6, 0.58, 0.56, 0.35), soft=0.2),
    )


def muzzle_pistol():
    return once(
        flash((0.22, 0.32), (1, 0.85, 0.55, 1), (2, 3)),
        sprite(FIRE, ADD, count=2, life=(2, 4), velocity=((-0.008, 0.02, -0.008), (0.008, 0.05, 0.008)),
               size=(0.08, 0.14), grow=(0.015, 0.03), color=(1, 0.8, 0.5, 1), end_color=(1, 0.4, 0.1, 0),
               flipbook=1),
        sparks(5, 0.08, life=(4, 8), size=(0.012, 0.02)),
        smoke(2, (0.06, 0.1), (40, 70), rise=0.01, color=(0.6, 0.58, 0.56, 0.3), soft=0.2),
    )


def muzzle_smoke():
    return once(smoke(14, (0.1, 0.2), (100, 180), rise=0.008, spread=0.004, color=(0.62, 0.6, 0.58, 0.4),
                      grow=(0.004, 0.008), soft=0.3, fade_in=8))


def shell_eject():
    # Flicks out sideways (+X), up a little (+Y is the barrel), tumbles and falls.
    return once(
        sprite(SHELL, ALPHA, count=1, life=(50, 60), velocity=((0.035, 0.0, -0.005), (0.05, 0.01, 0.005)),
               accel=((0, -G * 0.2, -G), (0, -G * 0.2, -G)), size=(0.05, 0.05), spin=(-0.5, 0.5),
               color=(1, 1, 1, 1), fade_out=6),
        sprite(SMOKE, ALPHA, count=1, life=(30, 40), velocity=((0.01, 0, 0), (0.015, 0.004, 0)), size=(0.04, 0.05),
               grow=(0.003, 0.004), color=(0.7, 0.7, 0.7, 0.25), fade_out=20, lit=True, flipbook=1),
    )


def tracer():
    # A glowing head racing up +Y at 180 m/s for a quarter of a second, leaving a short trail.
    head = group(count=1, life=(15, 15), velocity=((0, 3.0, 0), (0, 3.0, 0)), children=[
        sprite(GLOW, ADD, count=1, life=(15, 15), bind=BIND_ALWAYS, size=(0.1, 0.1), color=(1, 0.85, 0.55, 1)),
        sprite(GLOW, ADD, count=INFINITE, life=(3, 4), rate=(1, 1), size=(0.06, 0.07), grow=(-0.015, -0.015),
               color=(1, 0.6, 0.25, 0.8)),
    ])
    return head


def impact(core_color, chunks_color, dust_color, sparks_count=0, chunk_count=8, dust_count=5, chunk_speed=0.06,
           texture=CHUNK, extra=()):
    nodes = [flash((0.15, 0.25), core_color, (2, 3))]
    if sparks_count:
        nodes.append(sparks(sparks_count, 0.12, size=(0.015, 0.03)))
    if chunk_count:
        nodes.append(debris(chunk_count, chunk_speed, chunks_color, texture=texture))
    if dust_count:
        nodes.append(smoke(dust_count, (0.1, 0.2), (60, 110), rise=0.008, spread=0.008, color=dust_color,
                           grow=(0.005, 0.01), soft=0.3))
    nodes += list(extra)
    return once(*nodes)


def impact_flesh():
    return once(
        sprite(SMOKE, ALPHA, count=6, life=(10, 20), velocity=((-0.02, 0.02, -0.02), (0.02, 0.05, 0.02)),
               size=(0.08, 0.15), grow=(0.006, 0.012), color=(0.42, 0.02, 0.02, 0.85),
               end_color=(0.3, 0.01, 0.01, 0), lit=True, flipbook=1),
        debris(10, 0.04, (0.45, 0.02, 0.02, 1), life=(12, 24), size=(0.015, 0.03), texture=DROP),
    )


def impact_water():
    return once(
        sprite(DROP, ALPHA, count=24, life=(18, 36), velocity=((-0.025, 0.05, -0.025), (0.025, 0.11, 0.025)),
               accel=((0, -G, 0), (0, -G, 0)), size=(0.02, 0.045), color=(0.8, 0.9, 1, 0.8), fade_out=6),
        sprite(RING, ALPHA, count=1, life=(30, 30), size=(0.1, 0.1), grow=(0.012, 0.012),
               color=(0.85, 0.92, 1, 0.6), fade_out=24),
        smoke(3, (0.1, 0.16), (30, 50), rise=0.006, color=(0.9, 0.95, 1, 0.3), soft=0.2),
    )


def grenade():
    return once(
        flash((2.0, 2.6), (1, 0.85, 0.6, 1), (3, 5)),
        fireball(14, (1.0, 1.6), life=(18, 30), speed=0.035),
        sparks(50, 0.25, life=(20, 45), size=(0.04, 0.07)),
        debris(20, 0.15, (0.25, 0.22, 0.2, 1), life=(30, 60), size=(0.05, 0.1)),
        smoke(24, (1.0, 1.8), (180, 300), rise=0.015, spread=0.02, color=(0.32, 0.3, 0.28, 0.75),
              grow=(0.012, 0.022), sphere=(0.2, 1.0), soft=1.0),
        sprite(RING, ADD, count=1, life=(10, 10), size=(0.5, 0.5), grow=(0.5, 0.5), color=(1, 0.8, 0.6, 0.5),
               fade_out=8),   # the shock front
    )


def explosion_large():
    return once(
        flash((5.0, 6.0), (1, 0.85, 0.6, 1), (4, 6)),
        fireball(40, (2.5, 4.0), life=(30, 50), speed=0.06, sphere=(0.2, 1.5)),
        fireball(20, (1.5, 2.5), life=(40, 70), speed=0.05, color=(1, 0.55, 0.25, 1), sphere=(0.5, 2.0)),
        sparks(120, 0.4, life=(30, 70), size=(0.05, 0.1)),
        debris(60, 0.25, (0.22, 0.2, 0.18, 1), life=(40, 90), size=(0.08, 0.18)),
        smoke(80, (2.5, 4.0), (240, 360), rise=0.025, spread=0.035, color=(0.24, 0.22, 0.21, 0.8),
              grow=(0.02, 0.035), sphere=(0.5, 2.5), soft=2.0),
        sprite(RING, ADD, count=1, life=(14, 14), size=(1.0, 1.0), grow=(0.9, 0.9), color=(1, 0.8, 0.6, 0.5),
               fade_out=10),
    )


def airburst():
    return once(
        flash((3.0, 3.5), (1, 0.9, 0.7, 1), (3, 4)),
        fireball(10, (0.8, 1.2), life=(12, 20), speed=0.05, sphere=(0.1, 0.5)),
        sparks(110, 0.35, life=(25, 50), size=(0.03, 0.06), spread=1.0, gravity=0.6),
        smoke(18, (1.2, 1.8), (150, 240), rise=0.004, spread=0.025, color=(0.38, 0.36, 0.34, 0.6),
              grow=(0.015, 0.025), sphere=(0.3, 1.2), soft=0.5),
        sprite(RING, ADD, count=1, life=(10, 10), size=(0.6, 0.6), grow=(0.7, 0.7), color=(1, 0.9, 0.7, 0.6),
               fade_out=8),
    )


def smoke_grenade():
    # A pop, then a thick plume for about 18 seconds.
    return once(
        flash((0.4, 0.5), (1, 0.95, 0.85, 1), (2, 3)),
        group(count=1, life=(1080, 1080), children=[
            smoke(INFINITE, (1.2, 2.0), (220, 320), rise=0.012, spread=0.01, color=(0.78, 0.77, 0.76, 0.75),
                  grow=(0.01, 0.018), rate=(3, 4), soft=1.5, fade_in=20),
        ]),
    )


def fire(scale, count_rate, smoke_rate):
    return [
        sprite(FIRE, ADD, count=INFINITE, life=(30, 50), rate=count_rate,
               at=((-0.25 * scale, 0, -0.25 * scale), (0.25 * scale, 0.1 * scale, 0.25 * scale)),
               velocity=((-0.002, 0.012 * scale, -0.002), (0.002, 0.022 * scale, 0.002)),
               size=(0.5 * scale, 0.8 * scale), grow=(-0.004 * scale, 0.0), spin=(-0.01, 0.01),
               color=(1, 0.75, 0.45, 1), end_color=(1, 0.35, 0.1, 0), soft=0.3, flipbook=1),
        sprite(GLOW, ADD, count=INFINITE, life=(20, 30), rate=(6, 8), size=(1.2 * scale, 1.5 * scale),
               color=(1, 0.45, 0.15, 0.25), fade_in=6, fade_out=10),   # warm light on the smoke
        sparks(1, 0.03 * scale, life=(40, 70), size=(0.015, 0.025), gravity=-0.3) | dict(
            count=INFINITE, rate=(8, 14)),   # embers rising
        smoke(INFINITE, (0.6 * scale, 1.0 * scale), (150, 220), rise=0.02 * scale, spread=0.004,
              color=(0.2, 0.19, 0.18, 0.6), grow=(0.008 * scale, 0.014 * scale), rate=smoke_rate, soft=0.8),
    ]


def steam_vent():
    return [sprite(SMOKE, ALPHA, count=INFINITE, life=(70, 110), rate=(2, 3),
                   velocity=((-0.003, 0.03, -0.003), (0.003, 0.045, 0.003)), accel=((0, -0.0002, 0), (0, -0.0002, 0)),
                   size=(0.15, 0.25), grow=(0.01, 0.016), spin=(-0.02, 0.02), color=(0.92, 0.93, 0.95, 0.45),
                   fade_in=6, fade_out=50, lit=True, soft=0.4, flipbook=1)]


def dust_motes():
    return [sprite(GLOW, ADD, count=INFINITE, life=(240, 400), rate=(6, 9),
                   at=((-2, 0, -2), (2, 2.5, 2)), velocity=((-0.0015, -0.0005, -0.0015), (0.0015, 0.001, 0.0015)),
                   size=(0.02, 0.04), color=(1, 0.95, 0.8, 0.6), fade_in=60, fade_out=80)]


def sparks_shower():
    return [sprite(SPARK, ADD, count=INFINITE, life=(30, 60), rate=(1, 2),
                   velocity=((-0.04, -0.01, -0.04), (0.04, 0.03, 0.04)), accel=((0, -G, 0), (0, -G, 0)),
                   size=(0.025, 0.045), color=(1, 0.8, 0.45, 1), end_color=(1, 0.3, 0.05, 0)),
            sprite(GLOW, ADD, count=INFINITE, life=(4, 8), rate=(4, 10), size=(0.2, 0.35),
                   color=(1, 0.75, 0.45, 0.8))]


# Group, name, nodes, budget, seconds (None: ambient), size, extra bundle lines.
EFFECTS = [
    ("weapons", "muzzle_rifle", muzzle_rifle, 40, 1.4, 0.5,
     ["light color 1 0.75 0.45 intensity 12 range 4 time 0.03 fade 0.04", "sound {audio}/rifle.wav volume 1 pitch_random 0.06",
      "noise radius 40"]),
    ("weapons", "muzzle_pistol", muzzle_pistol, 40, 1.2, 0.3,
     ["light color 1 0.75 0.45 intensity 8 range 3 time 0.03 fade 0.03", "sound {audio}/pistol.wav volume 0.9 pitch_random 0.06",
      "noise radius 30"]),
    ("weapons", "muzzle_smoke", muzzle_smoke, 40, 3.2, 0.6, []),
    ("weapons", "shell_eject", shell_eject, 40, 1.1, 0.1, ["sound {audio}/shell.wav volume 0.4 pitch_random 0.15"]),
    ("weapons", "tracer", tracer, 40, 0.4, 45.0, []),
    ("impacts", "impact_concrete",
     lambda: impact((1, 0.85, 0.6, 1), (0.55, 0.53, 0.5, 1), (0.6, 0.58, 0.55, 0.5), sparks_count=4), 40, 2.0, 0.4,
     ["decal {decals}/hole.swmaterial size 0.08 life 30", "sound {audio}/impact_concrete.wav volume 0.6 pitch_random 0.1"]),
    ("impacts", "impact_metal",
     lambda: impact((1, 0.9, 0.7, 1), (0.4, 0.4, 0.42, 1), (0.45, 0.45, 0.45, 0.3), sparks_count=16, chunk_count=0,
                    dust_count=2), 40, 1.6, 0.4,
     ["decal {decals}/scuff.swmaterial size 0.06 life 30", "sound {audio}/impact_metal.wav volume 0.6 pitch_random 0.1",
      "light color 1 0.8 0.5 intensity 3 range 1.5 time 0.02 fade 0.03"]),
    ("impacts", "impact_wood",
     lambda: impact((1, 0.85, 0.6, 1), (0.7, 0.55, 0.36, 1), (0.62, 0.52, 0.4, 0.4), chunk_count=12), 40, 1.8, 0.4,
     ["decal {decals}/splinter.swmaterial size 0.09 life 30", "sound {audio}/impact_wood.wav volume 0.6 pitch_random 0.1"]),
    ("impacts", "impact_glass",
     lambda: impact((0.85, 0.95, 1, 1), (0.8, 0.9, 1, 0.8), (0.8, 0.85, 0.9, 0.2), chunk_count=16, dust_count=1,
                    chunk_speed=0.07, texture=SPARK), 40, 1.5, 0.4,
     ["decal {decals}/cracks.swmaterial size 0.2 life 60", "sound {audio}/impact_glass.wav volume 0.6 pitch_random 0.1"]),
    ("impacts", "impact_dirt",
     lambda: impact((1, 0.85, 0.6, 1), (0.32, 0.25, 0.18, 1), (0.45, 0.38, 0.3, 0.55), chunk_count=14, dust_count=6,
                    chunk_speed=0.05), 40, 2.0, 0.5,
     ["decal {decals}/hole.swmaterial size 0.1 life 30", "sound {audio}/impact_dirt.wav volume 0.6 pitch_random 0.1"]),
    ("impacts", "impact_flesh", impact_flesh, 40, 0.5, 0.3,
     ["sound {audio}/impact_flesh.wav volume 0.6 pitch_random 0.1"]),
    ("impacts", "impact_water", impact_water, 40, 1.0, 0.5,
     ["sound {audio}/impact_water.wav volume 0.6 pitch_random 0.1"]),
    ("explosions", "grenade", grenade, 150, 5.2, 6.0,
     ["light color 1 0.7 0.35 intensity 40 range 9 time 0.12 fade 0.3", "light_offset 0 0.6 0",
      "sound {audio}/explosion.wav volume 1 pitch_random 0.05", "decal {decals}/scorch.swmaterial size 2.4 life 60",
      "shake trauma 0.6 radius 15", "noise radius 60"]),
    ("explosions", "explosion_large", explosion_large, 400, 6.2, 14.0,
     ["light color 1 0.65 0.3 intensity 120 range 20 time 0.2 fade 0.6", "light_offset 0 1.5 0",
      "sound {audio}/explosion_large.wav volume 1 pitch_random 0.04",
      "decal {decals}/scorch.swmaterial size 5 life 90", "shake trauma 1 radius 40", "noise radius 120"]),
    ("explosions", "airburst", airburst, 150, 4.2, 8.0,
     ["light color 1 0.8 0.5 intensity 50 range 14 time 0.08 fade 0.25",
      "sound {audio}/airburst.wav volume 1 pitch_random 0.05", "shake trauma 0.4 radius 20", "noise radius 80"]),
    ("explosions", "smoke_grenade", smoke_grenade, 400, 24.0, 8.0,
     ["sound {audio}/smoke_grenade.wav volume 0.7 pitch_random 0.05", "noise radius 15"]),
    ("ambient", "fire_small", lambda: fire(0.6, (5, 7), (10, 14)), 150, None, 1.5, []),
    ("ambient", "fire_large", lambda: fire(1.6, (2, 3), (4, 6)), 300, None, 4.0, []),
    ("ambient", "steam_vent", steam_vent, 120, None, 2.0, []),
    ("ambient", "dust_motes", dust_motes, 120, None, 4.0, []),
    ("ambient", "sparks_shower", sparks_shower, 150, None, 1.5, []),
]


# ---- Decals and sounds --------------------------------------------------------------------

def decal_images():
    """Bullet marks as Games/Sample/Tools/MakeImpacts.py draws them, and a scorch."""
    sys.path.insert(0, str(REPO / "Games" / "Sample" / "Tools"))
    import MakeImpacts as impacts   # noqa: E402

    noise = Noise(3)

    def scorch(x, y):
        u, v = (x + 0.5) / 128 * 2 - 1, (y + 0.5) / 128 * 2 - 1
        r = math.hypot(u, v)
        n = noise.fbm(u * 3 + 7, v * 3 + 1, 4)
        a = max(0.0, min(1.0, (1 - r) * (0.6 + 0.8 * n) * 1.4))
        return (0.03, 0.025, 0.02, a)

    out = {name: image(impacts.N, impacts.N, pixel) for name, pixel in
           [("hole", impacts.hole), ("scuff", impacts.scuff), ("splinter", impacts.splinter),
            ("cracks", impacts.cracks)]}
    out["scorch"] = image(128, 128, scorch)
    return out


RATE = 24000


def wav_bytes(seconds, signal, seed):
    noise = random.Random(seed)
    count = round(seconds * RATE)
    pcm = bytearray()
    state = {"lp": 0.0, "lp2": 0.0}
    for frame in range(count):
        t = frame / RATE
        value = max(-1.0, min(1.0, signal(t, noise.uniform(-1, 1), state)))
        pcm.extend(struct.pack("<h", round(value * 32767)))
    import io
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as clip:
        clip.setnchannels(1)
        clip.setsampwidth(2)
        clip.setframerate(RATE)
        clip.writeframes(bytes(pcm))
    return buffer.getvalue()


def lp(state, x, k, key="lp"):
    state[key] += k * (x - state[key])
    return state[key]


def env(t, attack, decay):
    return min(1.0, t / attack) * math.exp(-t / decay)


SOUNDS = {
    # A sharp crack and a chesty thump.
    "rifle": (0.45, lambda t, n, s: 0.9 * (env(t, 0.0003, 0.012) * n + env(t, 0.001, 0.07) * lp(s, n, 0.08) * 3 +
                                         0.4 * env(t, 0.001, 0.05) * math.sin(2 * math.pi * 90 * t))),
    "pistol": (0.3, lambda t, n, s: 0.8 * (env(t, 0.0003, 0.008) * n + env(t, 0.001, 0.04) * lp(s, n, 0.12) * 2.5)),
    "shell": (0.25, lambda t, n, s: 0.4 * env(t, 0.0005, 0.04) * (math.sin(2 * math.pi * 3100 * t) +
                                                                  0.6 * math.sin(2 * math.pi * 4700 * t))),
    "impact_concrete": (0.25, lambda t, n, s: 0.7 * env(t, 0.0005, 0.03) * (lp(s, n, 0.25) * 2 + 0.3 * n)),
    "impact_metal": (0.5, lambda t, n, s: 0.5 * (env(t, 0.0005, 0.006) * n + env(t, 0.001, 0.15) * (
        math.sin(2 * math.pi * 1870 * t) + 0.6 * math.sin(2 * math.pi * 2930 * t)) / 2)),
    "impact_wood": (0.25, lambda t, n, s: 0.7 * (env(t, 0.0005, 0.01) * n * 0.6 +
                                               env(t, 0.001, 0.05) * math.sin(2 * math.pi * 320 * t))),
    "impact_glass": (0.45, lambda t, n, s: 0.45 * (env(t, 0.0005, 0.03) * (n - lp(s, n, 0.3)) +
                                                 env(t, 0.001, 0.1) * 0.5 * (math.sin(2 * math.pi * 3300 * t) +
                                                                             math.sin(2 * math.pi * 5200 * t)))),
    "impact_dirt": (0.3, lambda t, n, s: 0.8 * env(t, 0.001, 0.05) * lp(s, n, 0.08) * 3),
    "impact_flesh": (0.2, lambda t, n, s: 0.8 * env(t, 0.002, 0.03) * lp(s, n, 0.06) * 3),
    "impact_water": (0.4, lambda t, n, s: 0.5 * env(t, 0.002, 0.08) * (n - lp(s, n, 0.4)) *
                     (0.6 + 0.4 * math.sin(2 * math.pi * 23 * t))),
    # Booms: a crack, then low rumbling noise that rolls off.
    "explosion": (1.6, lambda t, n, s: 0.95 * (env(t, 0.0005, 0.02) * n * 0.7 +
                                             env(t, 0.004, 0.45) * lp(s, lp(s, n, 0.05, "lp2"), 0.2) * 8)),
    "explosion_large": (2.6, lambda t, n, s: 0.95 * (env(t, 0.0005, 0.03) * n * 0.6 +
                                                   env(t, 0.008, 0.8) * lp(s, lp(s, n, 0.03, "lp2"), 0.15) * 11)),
    "airburst": (1.4, lambda t, n, s: 0.9 * (env(t, 0.0003, 0.015) * n + env(t, 0.01, 0.4) *
                                           lp(s, lp(s, n, 0.06, "lp2"), 0.2) * 7)),
    # A pop and a long hiss.
    "smoke_grenade": (3.0, lambda t, n, s: 0.6 * (env(t, 0.0005, 0.01) * n + min(1.0, t / 0.2) *
                                                math.exp(-max(0.0, t - 2.2) / 0.3) * (n - lp(s, n, 0.5)) * 0.4)),
}


# ---- Writing ------------------------------------------------------------------------------

def last_frame(nodes):
    """The latest frame any particle of these nodes can still live, whatever the random
    rolls: the last one made (delay and gaps at their longest) living its longest, and its
    children's after it. None when a node makes particles without end."""
    end = 0
    for node in nodes:
        if node["count"] >= INFINITE:
            return None
        start = node["delay"][1] + (node["count"] - 1) * node["rate"][1]
        children = last_frame(node["children"])
        if children is None:
            return None
        end = max(end, start + max(node["life"][1], children))
    return end


def stated_seconds(seconds, nodes):
    """The bundle's seconds: as chosen, raised to the longest it can run when the random
    rolls (which differ between platforms' runtimes) can make it run longer."""
    frames = last_frame(nodes)
    if seconds is None or frames is None:
        return seconds
    return max(seconds, math.ceil((frames + 1) / 60 * 10) / 10)


def bundle_text(group_name, name, budget, seconds, size, extra):
    lines = [
        "swfx 1",
        f"# Shockwave effect library (PT5, docs/EffectLibrary.md): {group_name}. Written by",
        "# Tools/MakeEffects.py; change it there and run it again.",
        f"# library: budget {budget} seconds {seconds if seconds is not None else 'ambient'} size {size:g} m",
        f"particles {LIBRARY}/{name}.efkefc",
    ]
    lines += [line.format(audio=AUDIO, decals=DECALS) for line in extra]
    return "\n".join(lines) + "\n"


def write_library(content):
    """Writes the library into a Content folder (or the template, which mirrors one)."""
    effects, textures = content / LIBRARY, content / LIBRARY / "Texture"
    audio, decals = content / AUDIO, content / DECALS
    for folder in (effects, textures, audio, decals):
        folder.mkdir(parents=True, exist_ok=True)
    smoke_color, smoke_normal = smoke_sheets()
    (textures / "smoke.png").write_bytes(smoke_color)
    (textures / "smoke_normal.png").write_bytes(smoke_normal)
    for name, make in TEXTURES.items():
        if make:
            (textures / name).write_bytes(make())
    for name, data in decal_images().items():
        (decals / f"{name}.png").write_bytes(data)
        (decals / f"{name}.swmaterial").write_text(
            "# Written by Tools/MakeEffects.py; edit that, not this file.\n"
            f"swmaterial 1\nroughness 0.85\ntexture base_color \"{DECALS}/{name}.png\"\n")
    for i, (name, (seconds, signal)) in enumerate(SOUNDS.items()):
        (audio / f"{name}.wav").write_bytes(wav_bytes(seconds, signal, 200 + i))
    for group_name, name, make, budget, seconds, size, extra in EFFECTS:
        nodes = make()
        nodes = nodes if isinstance(nodes, list) else [nodes]
        (effects / f"{name}.efkefc").write_bytes(effect_file(*nodes))
        seconds = stated_seconds(seconds, nodes)
        (effects / f"{name}.swfx").write_text(bundle_text(group_name, name, budget, seconds, size, extra))
    (effects / "README.md").write_text(README)


README = """# Effect library

Twenty-one effects for shooters (PT5), each a `.swfx` bundle with its `.efkefc`. Play one with
`playBundle(game, "Effects/Library/grenade.swfx", play)` (docs/EffectBundles.md), or put an
`.efkefc` on a `ParticleEffect`. docs/EffectLibrary.md lists them with their budgets.

Written by `Tools/MakeEffects.py` in the Shockwave repository (CC0). Replace any of them
with your own: keep the file name and every bundle and scene that uses it follows.
"""


def copy_tree(source, destination):
    for path in sorted(source.rglob("*")):
        if path.is_file():
            target = destination / path.relative_to(source)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)


def main():
    write_library(TEMPLATE)
    print(TEMPLATE)
    for game in [pathlib.Path(a) for a in sys.argv[1:]]:
        copy_tree(TEMPLATE, game / "Content")
        print(game / "Content")


if __name__ == "__main__":
    main()
