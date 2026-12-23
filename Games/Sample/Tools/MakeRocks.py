#!/usr/bin/env python3
"""Make the rocks the procedural generation sample scatters (docs/Procedural.md).

    python3 Games/Sample/Tools/MakeRocks.py [game folder, default Games/Sample]

Each is a ball cut flat by random planes, stretched and sunk a little under its origin, so
it sits in the ground it's placed on. Written as Content/models/Rocks/rock-a.glb and on:
flat shaded, one stone material, no textures. Standard library only; the same script gives
the same files.
"""
import json
import math
import random
import struct
import sys
from pathlib import Path

# name, seed, size across (x, y, z) in metres, planes cut
ROCKS = [
    ("rock-a", 11, (1.3, 0.95, 1.1), 16, (0.36, 0.34, 0.31)),
    ("rock-b", 23, (0.9, 0.6, 1.2), 13, (0.40, 0.37, 0.33)),
    ("rock-c", 37, (0.6, 0.5, 0.55), 11, (0.33, 0.32, 0.31)),
]
SUNK = 0.18   # of the height, below the origin


def unit(v):
    length = math.sqrt(sum(c * c for c in v))
    return tuple(c / length for c in v)


def ball(splits):
    """An icosahedron with every face split in four, splits times, on the unit sphere."""
    t = (1 + math.sqrt(5)) / 2
    points = [unit(p) for p in [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t), (0, -1, -t),
                                (0, 1, -t), (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2), (10, 7, 6),
             (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11), (6, 2, 10),
             (8, 6, 7), (9, 8, 1)]
    for _ in range(splits):
        middles, smaller = {}, []

        def middle(a, b):
            key = (min(a, b), max(a, b))
            if key not in middles:
                middles[key] = len(points)
                points.append(unit(tuple((points[a][i] + points[b][i]) / 2 for i in range(3))))
            return middles[key]

        for a, b, c in faces:
            ab, bc, ca = middle(a, b), middle(b, c), middle(c, a)
            smaller += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
        faces = smaller
    return points, faces


def rock(seed, size, planes):
    rng = random.Random(seed)
    cuts = [(unit(tuple(rng.gauss(0, 1) for _ in range(3))), rng.uniform(0.62, 0.9)) for _ in range(planes)]
    points, faces = ball(3)
    shaped = []
    for p in points:
        reach = 1.0
        for normal, distance in cuts:
            towards = sum(normal[i] * p[i] for i in range(3))
            if towards > 1e-6:
                reach = min(reach, distance / towards)
        shaped.append(tuple(c * reach for c in p))
    low = [min(p[i] for p in shaped) for i in range(3)]
    high = [max(p[i] for p in shaped) for i in range(3)]
    return [tuple((p[i] - (low[i] + high[i]) / 2) / (high[i] - low[i]) * size[i] + (size[i] * (0.5 - SUNK) if i == 1 else 0)
                  for i in range(3)) for p in shaped], faces


def glb(name, points, faces, colour):
    positions, normals = [], []
    for face in faces:
        a, b, c = (points[i] for i in face)
        u, v = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
        n = unit((u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]))
        positions += [a, b, c]
        normals += [n, n, n]
    pack = lambda rows: b"".join(struct.pack("<3f", *row) for row in rows)
    data = pack(positions) + pack(normals)
    count, half = len(positions), len(data) // 2
    doc = {
        "asset": {"version": "2.0", "generator": "Shockwave MakeRocks.py"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": name, "mesh": 0}],
        "materials": [{"name": "Stone", "pbrMetallicRoughness": {
            "baseColorFactor": [*colour, 1], "metallicFactor": 0, "roughnessFactor": 0.92}}],
        "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "material": 0}]}],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": count, "type": "VEC3",
             "min": [min(struct.unpack("<f", struct.pack("<f", p[i]))[0] for p in positions) for i in range(3)],
             "max": [max(struct.unpack("<f", struct.pack("<f", p[i]))[0] for p in positions) for i in range(3)]},
            {"bufferView": 1, "componentType": 5126, "count": count, "type": "VEC3"}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": half},
                        {"buffer": 0, "byteOffset": half, "byteLength": half}],
        "buffers": [{"byteLength": len(data)}],
    }
    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    return (struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(data)) + struct.pack("<I4s", len(text), b"JSON") +
            text + struct.pack("<I4s", len(data), b"BIN\0") + data)


def main():
    game = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[1]
    folder = game / "Content" / "models" / "Rocks"
    folder.mkdir(parents=True, exist_ok=True)
    for name, seed, size, planes, colour in ROCKS:
        (folder / f"{name}.glb").write_bytes(glb(name, *rock(seed, size, planes), colour))
        print(folder / f"{name}.glb")


if __name__ == "__main__":
    main()
