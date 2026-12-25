#!/usr/bin/env python3
"""Makes the files the tutorials start from, in the folder it's given (this one by default):

    python3 docs/Tutorials/files/make_files.py [folder]

hills.png          129 by 129 heights, 16 bits: rolling hills with a hollow for a lake
hills.weights.png  how much of each of the four painted layers is where: 0 grass, 1 dirt
ripples.png        a tiling normal map of small waves for the lake
crate.glb          a wooden crate, one closed box 1 m wide with its origin in the middle

grass.glb is Tests/fixtures/graphics' grass-tuft.glb, made by that folder's own tools.

Only the standard library, and the same bytes every time.
"""
import json
import math
import os
import struct
import sys
import zlib

SIZE = 129
RANGE = 20.0   # metres from black to white: --height-range 0 20
ROAD = [(6, -64), (-6, -30), (8, 0), (-4, 32), (4, 64)]   # x, z in metres; the Road spline's points
LAKE = (-34, 22, 17)   # x, z and radius


def png(path, colour, depth, rows, size=SIZE):
    def chunk(kind, data):
        body = kind + data
        return struct.pack('>I', len(data)) + body + struct.pack('>I', zlib.crc32(body))
    raw = b''.join(b'\0' + row for row in rows)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, depth, colour, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


def smooth(edge0, edge1, x):
    t = min(max((x - edge0) / (edge1 - edge0), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def road_distance(x, z):
    """Metres to a smooth curve through ROAD (near enough to the engine's for painting)."""
    best = 1e9
    for i in range(len(ROAD) - 1):
        p = [ROAD[max(i - 1, 0)], ROAD[i], ROAD[i + 1], ROAD[min(i + 2, len(ROAD) - 1)]]
        for step in range(33):
            t = step / 32
            at = [0.5 * (2 * p[1][k] + (p[2][k] - p[0][k]) * t
                         + (2 * p[0][k] - 5 * p[1][k] + 4 * p[2][k] - p[3][k]) * t * t
                         + (3 * p[1][k] - p[0][k] - 3 * p[2][k] + p[3][k]) * t ** 3) for k in (0, 1)]
            best = min(best, math.hypot(x - at[0], z - at[1]))
    return best


def height(x, z):
    hills = 7 + 2.6 * math.sin(x * 0.075 + 1.2) * math.cos(z * 0.06) + 1.6 * math.sin(z * 0.11 + x * 0.05)
    edge = 7 * smooth(38, 64, abs(x))   # the ground climbs to both sides, so the horizon is near
    hollow = smooth(1.0, 0.25, math.hypot(x - LAKE[0], z - LAKE[1]) / (LAKE[2] * 1.5))
    return (hills + edge) * (1 - hollow) + 1.5 * hollow


def ripples(path, size=128):
    """Sums of waves that fit the tile a whole number of times; blue also breaks up the foam."""
    waves = [(1, 2, 0.3, 1.0), (3, -1, 1.7, 0.8), (-2, 4, 4.1, 0.6), (5, 3, 2.6, 0.45), (-6, 2, 0.9, 0.35),
             (4, -7, 5.2, 0.3), (9, 1, 3.3, 0.2), (2, 10, 1.1, 0.2)]
    rows = []
    for j in range(size):
        row = b''
        for i in range(size):
            dx = dy = 0.0
            for kx, ky, phase, weight in waves:
                slope = weight * math.cos(2 * math.pi * (kx * i + ky * j) / size + phase) / math.hypot(kx, ky)
                dx += slope * kx
                dy += slope * ky
            n = (-0.16 * dx, -0.16 * dy, 1.0)
            length = math.sqrt(sum(c * c for c in n))
            row += bytes(round(127.5 + 127.5 * c / length) for c in n)
        rows.append(row)
    png(path, 2, 8, rows, size)


def crate(path):
    points, normals, triangles = [], [], []
    for axis in range(3):
        for side in (-1, 1):
            u, v = [0, 0, 0], [0, 0, 0]
            u[(axis + 1) % 3], v[(axis + 2) % 3] = side, 1
            normal = [side if k == axis else 0 for k in range(3)]
            first = len(points)
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                points.append([0.5 * (normal[k] + a * u[k] + b * v[k]) for k in range(3)])
                normals.append(normal)
            triangles += [first, first + 1, first + 2, first, first + 2, first + 3]
    data = b''.join(struct.pack('<3f', *p) for p in points) + b''.join(struct.pack('<3f', *n) for n in normals)
    indices = struct.pack(f'<{len(triangles)}H', *triangles)
    vertex = {'buffer': 0, 'byteLength': 12 * len(points), 'target': 34962}
    text = json.dumps({
        'asset': {'version': '2.0', 'generator': 'docs/Tutorials/files/make_files.py'},
        'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'mesh': 0, 'name': 'Crate'}],
        'meshes': [{'name': 'Crate', 'primitives': [
            {'attributes': {'POSITION': 0, 'NORMAL': 1}, 'indices': 2, 'material': 0}]}],
        'materials': [{'name': 'Wood', 'pbrMetallicRoughness': {
            'baseColorFactor': [0.35, 0.2, 0.09, 1], 'metallicFactor': 0, 'roughnessFactor': 0.85}}],
        'accessors': [
            {'bufferView': 0, 'componentType': 5126, 'count': len(points), 'type': 'VEC3',
             'min': [-0.5] * 3, 'max': [0.5] * 3},
            {'bufferView': 1, 'componentType': 5126, 'count': len(points), 'type': 'VEC3'},
            {'bufferView': 2, 'componentType': 5123, 'count': len(triangles), 'type': 'SCALAR'}],
        'bufferViews': [{**vertex, 'byteOffset': 0}, {**vertex, 'byteOffset': 12 * len(points)},
                        {'buffer': 0, 'byteOffset': len(data), 'byteLength': len(indices), 'target': 34963}],
        'buffers': [{'byteLength': len(data) + len(indices)}]}, separators=(',', ':')).encode()
    text += b' ' * (-len(text) % 4)
    body = data + indices
    body += b'\0' * (-len(body) % 4)
    with open(path, 'wb') as f:
        f.write(struct.pack('<4sII', b'glTF', 2, 28 + len(text) + len(body)))
        f.write(struct.pack('<I4s', len(text), b'JSON') + text + struct.pack('<I4s', len(body), b'BIN\0') + body)


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    heights, weights = [], []
    for j in range(SIZE):
        row, paint = b'', b''
        for i in range(SIZE):
            x, z = i - 64, j - 64
            row += struct.pack('>H', round(min(max(height(x, z) / RANGE, 0), 1) * 65535))
            dirt = round(255 * max(smooth(4.5, 2.5, road_distance(x, z)), smooth(4.2, 3.2, height(x, z))))
            paint += bytes((255 - dirt, dirt, 0, 0))
        heights.append(row)
        weights.append(paint)
    png(os.path.join(folder, 'hills.png'), 0, 16, heights)
    png(os.path.join(folder, 'hills.weights.png'), 6, 8, weights)
    ripples(os.path.join(folder, 'ripples.png'))
    crate(os.path.join(folder, 'crate.glb'))


if __name__ == '__main__':
    main()
