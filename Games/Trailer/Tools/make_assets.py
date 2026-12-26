#!/usr/bin/env python3
"""Makes every model, texture and sky the trailer uses, except the mannequin and the effect
library:

    python3 Games/Trailer/Tools/make_assets.py [terrain|hall|props|nature|textures|skies ...]

Everything is worked out here from numbers, so it's ours to give away (CC0), and the same
bytes come out every time. Needs numpy and Pillow. setup.py runs this and everything after it.
"""
import json
import math
import os
import struct
import sys

import numpy as np
from PIL import Image

CONTENT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'Content')


# ---- Models: boxes and tubes with UVs in metres, written as .glb -----------------------

class Model:
    def __init__(self):
        self.parts = {}   # material: ([positions], [normals], [uvs], [indices])

    def add(self, material, positions, normals, uvs, indices):
        p, n, t, i = self.parts.setdefault(material, ([], [], [], []))
        base = sum(len(x) for x in p)
        p.append(np.asarray(positions, np.float32))
        n.append(np.asarray(normals, np.float32))
        t.append(np.asarray(uvs, np.float32))
        i.append(np.asarray(indices, np.uint32) + base)

    def box(self, material, centre, size, yaw=0.0, pitch=0.0, roll=0.0, tile=2.0, bevel=0.0):
        """A box; with a bevel, edges are cut so they catch the light."""
        c, h = np.array(centre, float), np.array(size, float) / 2
        ry, rx, rz = (math.radians(a) for a in (yaw, pitch, roll))
        turn = (np.array([[math.cos(ry), 0, math.sin(ry)], [0, 1, 0], [-math.sin(ry), 0, math.cos(ry)]])
                @ np.array([[1, 0, 0], [0, math.cos(rx), -math.sin(rx)], [0, math.sin(rx), math.cos(rx)]])
                @ np.array([[math.cos(rz), -math.sin(rz), 0], [math.sin(rz), math.cos(rz), 0], [0, 0, 1]]))
        b = min(bevel, 0.45 * 2 * h.min())

        def face(corners, normal, uv):
            corners = np.array(corners)
            if np.dot(np.cross(corners[1] - corners[0], corners[2] - corners[0]), normal) < 0:
                corners, uv = corners[::-1], uv[::-1]
            order = [0, 1, 2, 0, 2, 3] if len(corners) == 4 else [0, 1, 2]
            self.add(material, corners @ turn.T + c, np.tile(turn @ normal, (len(corners), 1)), uv, order)

        for axis in range(3):
            u, v = [(2, 1), (0, 2), (0, 1)][axis]
            for sign in (-1, 1):
                normal = np.zeros(3)
                normal[axis] = sign
                corners, uvs = [], []
                for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                    p = np.zeros(3)
                    p[axis], p[u], p[v] = sign * h[axis], su * (h[u] - b), sv * (h[v] - b)
                    corners.append(p)
                    uvs.append([(c[u] + p[u]) / tile, -(c[v] + p[v]) / tile])
                face(corners, normal, uvs)
        if b <= 0:
            return
        for axis in range(3):   # the twelve edges
            u, v = (axis + 1) % 3, (axis + 2) % 3
            for su in (-1, 1):
                for sv in (-1, 1):
                    corners, uvs = [], []
                    for along, out in ((-1, 0), (1, 0), (1, 1), (-1, 1)):
                        p = np.zeros(3)
                        p[axis] = along * (h[axis] - b)
                        p[u] = su * (h[u] - (b if out else 0))
                        p[v] = sv * (h[v] - (0 if out else b))
                        corners.append(p)
                        uvs.append([(c[axis] + p[axis]) / tile, out * b / tile])
                    normal = np.zeros(3)
                    normal[u], normal[v] = su, sv
                    face(corners, normal / math.sqrt(2), uvs)
        for sx in (-1, 1):   # and the eight corners
            for sy in (-1, 1):
                for sz in (-1, 1):
                    s = np.array([sx, sy, sz])
                    corners = [s * (h - b * (np.arange(3) != k)) for k in range(3)]
                    face(corners, s / math.sqrt(3), [[0, 0], [0.01, 0], [0, 0.01]])

    def tube(self, material, start, end, radius, end_radius=None, sides=16, caps=True, tile=2.0):
        a, b = np.array(start, float), np.array(end, float)
        r0, r1 = radius, radius if end_radius is None else end_radius
        along = (b - a) / np.linalg.norm(b - a)
        side = np.cross(along, [0, 1, 0] if abs(along[1]) < 0.9 else [1, 0, 0])
        side /= np.linalg.norm(side)
        up = np.cross(side, along)
        angles = np.linspace(0, 2 * math.pi, sides + 1)
        ring = np.cos(angles)[:, None] * side + np.sin(angles)[:, None] * up
        length = np.linalg.norm(b - a)
        slope = (r0 - r1) / length
        normals = ring + along * slope
        normals /= np.linalg.norm(normals, axis=1)[:, None]
        around = angles * max(r0, r1) / tile
        self.add(material, np.vstack([a + ring * r0, b + ring * r1]), np.vstack([normals, normals]),
                 np.vstack([np.c_[around, np.zeros(sides + 1)], np.c_[around, np.full(sides + 1, length / tile)]]),
                 [k for i in range(sides) for k in (i, i + sides + 1, i + 1, i + 1, i + sides + 1, i + sides + 2)])
        for centre, r, n in ((a, r0, -along), (b, r1, along)) if caps else ():
            if r <= 0:
                continue
            tri = [k for i in range(sides) for k in ((0, i + 2, i + 1) if n is along else (0, i + 1, i + 2))]
            if np.dot(np.cross(ring[0], ring[1]), n) > 0 and n is along:
                tri = [k for i in range(sides) for k in (0, i + 1, i + 2)]
            elif np.dot(np.cross(ring[0], ring[1]), n) < 0:
                tri = [k for i in range(sides) for k in (0, i + 2, i + 1)]
            self.add(material, np.vstack([[centre], centre + ring * r]), np.tile(n, (sides + 2, 1)),
                     np.vstack([[[0, 0]], ring[:, :2] * r / tile]), tri)

    def fix_winding(self):
        """Every triangle faces the way its normals do."""
        for p, n, t, i in self.parts.values():
            pos, nor, idx = np.vstack(p), np.vstack(n), np.concatenate(i).reshape(-1, 3)
            tri = pos[idx]
            wrong = np.einsum('ij,ij->i', np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0]), nor[idx].sum(1)) < 0
            idx[wrong] = idx[wrong][:, ::-1]
            i[:] = [idx.reshape(-1)]

    def save(self, name, colours):
        self.fix_winding()
        blob, views, accessors, primitives, materials = b'', [], [], [], []

        def view(array, kind, component, target):
            nonlocal blob
            data = array.tobytes()
            views.append({'buffer': 0, 'byteOffset': len(blob), 'byteLength': len(data), 'target': target})
            entry = {'bufferView': len(views) - 1, 'componentType': component, 'count': len(array), 'type': kind}
            if kind == 'VEC3':
                entry['min'], entry['max'] = ([float(x) for x in f(axis=0)] for f in (array.min, array.max))
            accessors.append(entry)
            blob += data + b'\0' * (-len(data) % 4)
            return len(accessors) - 1

        for material, (p, n, t, i) in self.parts.items():
            colour = colours[material]
            entry = {'name': material, 'pbrMetallicRoughness': {
                'baseColorFactor': list(colour[:3]) + [1], 'roughnessFactor': colour[3], 'metallicFactor': colour[4]}}
            if material in ('needles', 'blade'):
                entry['doubleSided'] = True
            if len(colour) > 5:
                entry['emissiveFactor'] = list(colour[5])
            materials.append(entry)
            pos = np.vstack(p).astype('<f4')
            idx = np.concatenate(i).astype('<u4')
            primitives.append({'attributes': {
                'POSITION': view(pos, 'VEC3', 5126, 34962), 'NORMAL': view(np.vstack(n).astype('<f4'), 'VEC3', 5126, 34962),
                'TEXCOORD_0': view(np.vstack(t).astype('<f4'), 'VEC2', 5126, 34962)},
                'indices': view(idx, 'SCALAR', 5125, 34963), 'material': len(materials) - 1})
        doc = json.dumps({'asset': {'version': '2.0', 'generator': 'Shockwave trailer make_assets.py'},
                          'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': [{'mesh': 0, 'name': name}],
                          'meshes': [{'name': name, 'primitives': primitives}], 'materials': materials,
                          'bufferViews': views, 'accessors': accessors, 'buffers': [{'byteLength': len(blob)}]},
                         separators=(',', ':')).encode()
        doc += b' ' * (-len(doc) % 4)
        path = os.path.join(CONTENT, 'models', name + '.glb')
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'wb') as f:
            f.write(struct.pack('<4sII', b'glTF', 2, 28 + len(doc) + len(blob)))
            f.write(struct.pack('<I4s', len(doc), b'JSON') + doc + struct.pack('<I4s', len(blob), b'BIN\0') + blob)
        print(name, sum(len(np.concatenate(x[3])) // 3 for x in self.parts.values()), 'triangles')


# red, green, blue, roughness, metallic: what a model shows without a .swmaterial in its place
COLOURS = {
    'concrete': (0.15, 0.145, 0.135, 0.9, 0), 'floor': (0.2, 0.2, 0.2, 0.5, 0), 'steel': (0.2, 0.21, 0.23, 0.5, 1),
    'paint': (0.35, 0.16, 0.03, 0.6, 0), 'dark': (0.02, 0.02, 0.022, 0.6, 0.2), 'gunmetal': (0.055, 0.058, 0.065, 0.38, 0.9),
    'polymer': (0.018, 0.019, 0.02, 0.62, 0), 'sight': (0.02, 0.0, 0.0, 0.3, 0, (0.2, 1.0, 1.4)),
    'wood': (0.13, 0.075, 0.04, 0.85, 0), 'glass': (0.16, 0.24, 0.25, 0.08, 0), 'bark': (0.1, 0.065, 0.045, 0.95, 0),
    'needles': (0.03, 0.052, 0.018, 0.85, 0), 'blade': (0.09, 0.13, 0.035, 0.8, 0), 'rock': (0.13, 0.125, 0.12, 0.92, 0),
}


def hall():
    """The interior: 14 m wide, 44 m long, 8 m high, the big fan at the -Z end."""
    m = Model()
    m.box('floor', (0, -0.25, 0), (16, 0.5, 46), tile=4)
    m.box('concrete', (0, 8.25, 0), (16, 0.5, 46), tile=4)
    for x in (-1, 1):   # side walls, with a row of high openings for the light
        m.box('concrete', (x * 7.25, 2.2, 0), (0.5, 4.4, 46), tile=4)
        m.box('concrete', (x * 7.25, 7.25, 0), (0.5, 1.5, 46), tile=4)
        for k in range(10):
            m.box('concrete', (x * 7.25, 5.45, -22 + k * 5 - 0.5), (0.5, 2.1, 1.9), tile=4)
        m.box('steel', (x * 6.96, 4.42, 0), (0.12, 0.14, 45), tile=1, bevel=0.02)
    # The far wall leaves a square hole the fan's ring sits in.
    for centre, size in (((-4.9, 4, -22.25), (4.7, 8, 0.5)), ((4.9, 4, -22.25), (4.7, 8, 0.5)),
                         ((0, 0.9, -22.25), (5.2, 1.8, 0.5)), ((0, 7.45, -22.25), (5.2, 1.1, 0.5))):
        m.box('concrete', centre, size, tile=4)
    m.box('concrete', (0, 4, 22.25), (16, 8, 0.5), tile=4)
    ring = [(math.cos(a), math.sin(a)) for a in np.linspace(0, 2 * math.pi, 33)]
    for (x0, y0), (x1, y1) in zip(ring, ring[1:]):
        m.box('steel', ((x0 + x1) * 1.2 , 4.35 + (y0 + y1) * 1.2, -22.1), (0.5, 0.22, 0.8),
              roll=math.degrees(math.atan2(y1 - y0, x1 - x0)), tile=1)
        far = 2.42 / max(abs(x0 + x1) / 2, abs(y0 + y1) / 2, 0.01)
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        mid = (2.45 + min(far, 3.5)) / 2
        m.box('dark', (cx * mid, 4.35 + cy * mid, -22.2), (max(min(far, 3.5) - 2.45, 0.05) + 0.1, 0.62, 0.3),
              roll=math.degrees(math.atan2(cy, cx)), tile=1)
    # Columns with a painted foot, and the beams they carry.
    for z in range(-18, 20, 6):
        for x in (-5.6, 5.6):
            m.box('concrete', (x, 4, z), (0.7, 8, 0.7), tile=2, bevel=0.06)
            m.box('paint', (x, 0.55, z), (0.76, 1.1, 0.76), tile=1, bevel=0.03)
        m.box('steel', (0, 7.55, z), (14, 0.08, 0.34), tile=1)
        m.box('steel', (0, 7.95, z), (14, 0.08, 0.34), tile=1)
        m.box('steel', (0, 7.75, z), (14, 0.4, 0.06), tile=1)
        for k in range(-6, 7, 2):   # stiffeners
            m.box('steel', (k, 7.75, z), (0.05, 0.36, 0.3), tile=1)
    # Pipes down the left, a duct down the right, brackets on both.
    for y, r in ((6.55, 0.17), (6.1, 0.11), (5.86, 0.07)):
        m.tube('steel' if r > 0.1 else 'paint', (-6.2, y + 0.55, -22), (-6.2, y + 0.55, 22), r, sides=20, tile=1)
    m.box('steel', (6.0, 6.95, 0), (0.95, 0.75, 44), tile=1.5, bevel=0.04)
    for z in np.arange(-21, 22, 3.0):
        m.box('steel', (6.0, 6.95, z), (1.05, 0.85, 0.07), tile=1)
        m.box('dark', (-6.2, 6.75, z), (0.08, 1.3, 0.06), tile=1)
        m.box('dark', (-6.55, 6.1, z), (0.8, 0.06, 0.06), tile=1)
    # A walkway on the right wall.
    m.box('steel', (6.2, 3.3, -6), (1.7, 0.08, 30), tile=1)
    for z in np.arange(-21, 9.1, 1.5):
        m.tube('steel', (5.4, 3.34, z), (5.4, 4.4, z), 0.025, sides=8, tile=1)
    for y in (3.85, 4.4):
        m.tube('steel', (5.4, y, -21), (5.4, y, 9), 0.028, sides=8, tile=1)
    m.box('paint', (5.38, 3.3, -6), (0.06, 0.2, 30), tile=1)
    # Drain gratings along the floor, and lamp housings overhead.
    for z in np.arange(-20, 21, 0.18):
        m.box('dark', (-3.9, 0.004, z), (0.5, 0.012, 0.06), tile=1)
    for z in (-15, -9, -3, 3, 9, 15):
        m.box('dark', (0, 7.2, z), (0.36, 0.14, 1.7), tile=1, bevel=0.03)
        for x in (-0.12, 0.12):
            m.tube('steel', (x, 7.25, z), (x, 7.6, z), 0.012, sides=6, tile=1)
    m.save('hall', COLOURS)


def props():
    m = Model()   # the fan, turning about its own Z
    for k in range(5):
        a = k * 72
        for step in range(8):
            r = 0.45 + step * 0.24
            m.box('steel', (r * math.cos(math.radians(a)), r * math.sin(math.radians(a)), 0),
                  (0.25, 0.5 + step * 0.06, 0.035), roll=a, yaw=0, pitch=0, tile=1)
    m.tube('dark', (0, 0, -0.25), (0, 0, 0.25), 0.42, 0.34, sides=24, tile=1)
    m.save('fan', COLOURS)

    m = Model()   # the rifle: barrel along -Z, grip at the origin
    g, p = 'gunmetal', 'polymer'
    m.box(g, (0, 0.085, -0.10), (0.046, 0.062, 0.36), tile=0.5, bevel=0.007)   # upper receiver
    m.box(g, (0, 0.035, -0.09), (0.04, 0.05, 0.27), tile=0.5, bevel=0.006)   # lower
    m.box(p, (0, -0.045, 0.012), (0.032, 0.125, 0.05), pitch=-16, tile=0.5, bevel=0.01)   # grip
    m.box(p, (0, 0.08, -0.37), (0.05, 0.056, 0.22), tile=0.5, bevel=0.012)   # handguard
    for k in range(5):
        for x in (-1, 1):
            m.box(g, (x * 0.0252, 0.08, -0.29 - k * 0.038), (0.003, 0.02, 0.022), tile=0.5)
    m.box(g, (0, 0.121, -0.2), (0.022, 0.012, 0.52), tile=0.5, bevel=0.002)   # rail
    for k in range(26):
        m.box(g, (0, 0.13, 0.045 - k * 0.0195), (0.022, 0.008, 0.009), tile=0.5)
    m.tube(g, (0, 0.082, -0.47), (0, 0.082, -0.60), 0.0095, sides=16, tile=0.5)   # barrel and brake
    m.tube(g, (0, 0.082, -0.585), (0, 0.082, -0.665), 0.0155, 0.0145, sides=16, tile=0.5)
    for k in range(3):
        m.tube(p, (0, 0.082, -0.6 - k * 0.018), (0, 0.082, -0.607 - k * 0.018), 0.0165, sides=16, tile=0.5)
    m.tube(g, (0, 0.082, 0.08), (0, 0.082, 0.21), 0.016, sides=16, tile=0.5)   # stock
    m.box(p, (0, 0.066, 0.225), (0.036, 0.075, 0.11), tile=0.5, bevel=0.012)
    m.box(p, (0, 0.045, 0.283), (0.038, 0.135, 0.026), tile=0.5, bevel=0.009)
    m.box(g, (0, 0.148, -0.055), (0.036, 0.022, 0.075), tile=0.5, bevel=0.004)   # sight
    for x in (-1, 1):
        m.box(g, (x * 0.018, 0.176, -0.075), (0.004, 0.044, 0.03), tile=0.5)
    m.box(g, (0, 0.199, -0.075), (0.04, 0.005, 0.03), tile=0.5)
    m.box('sight', (0, 0.176, -0.076), (0.004, 0.004, 0.001), tile=0.5)
    for z, h in ((-0.075, 0), (-0.022, 0)):   # trigger guard
        m.box(g, (0, -0.002, z), (0.01, 0.036, 0.004), tile=0.5)
    m.box(g, (0, -0.02, -0.048), (0.01, 0.004, 0.056), tile=0.5)
    m.box(g, (0, 0.0, -0.044), (0.006, 0.026, 0.006), pitch=14, tile=0.5)
    m.save('rifle-body', COLOURS)   # the hero's: the reload takes its magazine out

    def magazine(model):   # where it sits in the gun
        model.box(p, (0, -0.055, -0.125), (0.026, 0.15, 0.062), pitch=9, tile=0.5, bevel=0.005)
        model.box(p, (0, -0.135, -0.139), (0.032, 0.022, 0.07), pitch=9, tile=0.5, bevel=0.004)
    magazine(m)
    m.save('rifle', COLOURS)
    m = Model()
    magazine(m)
    m.save('magazine', COLOURS)

    for name, material, size in (('pillar', 'concrete', (0.9, 4.2, 0.9)), ('pane', 'glass', (2.2, 2.6, 0.03)),
                                 ('crate', 'wood', (1, 1, 1))):
        m = Model()   # closed boxes, for the fracture tool
        m.box(material, (0, 0, 0), size, tile=1 if name == 'crate' else 2)
        m.save(name, COLOURS)
    m = Model()   # a road barrier for cover
    m.box('concrete', (0, 0.14, 0), (2.4, 0.28, 0.7), tile=2, bevel=0.04)
    m.box('concrete', (0, 0.62, 0), (2.4, 0.76, 0.32), tile=2, bevel=0.05)
    m.box('paint', (0, 0.88, 0), (2.41, 0.12, 0.33), tile=1)
    m.save('barrier', COLOURS)
    m = Model()   # the frame the glass stands in
    for x in (-1.16, 1.16):
        m.box('steel', (x, 1.42, 0), (0.12, 2.84, 0.14), tile=1, bevel=0.015)
    for y in (0.06, 2.78):
        m.box('steel', (0, y, 0), (2.44, 0.12, 0.14), tile=1, bevel=0.015)
    m.save('frame', COLOURS)


def nature():
    rng = np.random.default_rng(7)
    for variant, (height, tiers, width) in enumerate(((9.5, 15, 2.3), (12.5, 19, 2.6), (7.0, 12, 2.0))):
        m = Model()   # a conifer: drooping boughs of narrow blades around a trunk
        m.tube('bark', (0, -0.4, 0), (0, height * 0.97, 0), 0.02 * height, 0.02, sides=8, tile=1)
        for tier in range(tiers):
            f = tier / (tiers - 1)
            y = height * (0.13 + 0.85 * f ** 0.92)
            reach = width * (1 - f) ** 0.85 + 0.18
            boughs = int(13 - 6 * f)
            for b in range(boughs):
                a = 2 * math.pi * (b + rng.uniform(-0.3, 0.3)) / boughs + tier * 2.4
                long = reach * rng.uniform(0.78, 1.12)
                out = np.array([math.cos(a), 0, math.sin(a)])
                across = np.array([-math.sin(a), 0, math.cos(a)])
                droop = 0.42 - 0.75 * f + rng.uniform(-0.08, 0.08)
                segments = 5
                for s in range(segments):   # side blades down each bough, like a feather
                    t0 = 0.12 + 0.88 * s / segments
                    root = out * long * t0 + np.array([0, y - droop * long * t0 ** 1.5, 0])
                    size = long * 0.42 * (1 - 0.62 * t0) + 0.07
                    for side in (-1, 1):
                        tip = root + (out * 0.75 + across * side * 0.85) * size + [0, -0.22 * size, 0]
                        back = root + out * size * 0.55
                        normal = np.array([0, 1, 0]) * 0.75 + out * 0.55 + across * side * 0.25
                        normal /= np.linalg.norm(normal)
                        m.add('needles', [root, tip, back], [normal] * 3, [[0, 0], [1, 0], [0, 1]], [0, 1, 2])
                end = out * long + np.array([0, y - droop * long, 0])
                m.add('needles', [end - across * 0.09, end + out * 0.3 + [0, -0.12, 0], end + across * 0.09],
                      [[0.3 * out[0], 0.95, 0.3 * out[2]]] * 3, [[0, 0], [1, 0], [0, 1]], [0, 1, 2])
        m.save('pine-' + 'abc'[variant], COLOURS)
    for name, seed in (('rock-a', 3), ('rock-b', 9)):   # a ball, cut flat by planes from all sides
        cuts = np.random.default_rng(seed).normal(size=(17, 3))
        cuts /= np.linalg.norm(cuts, axis=1)[:, None]
        depth = np.random.default_rng(seed + 1).uniform(0.55, 0.95, 17)
        rows, columns = 14, 22
        a, b = np.meshgrid(np.linspace(0, math.pi, rows + 1), np.linspace(0, 2 * math.pi, columns + 1), indexing='ij')
        ball = np.dstack([np.sin(a) * np.cos(b), np.cos(a), np.sin(a) * np.sin(b)])
        far = np.min(np.where(ball @ cuts.T > 0.05, depth / np.maximum(ball @ cuts.T, 0.05), 9), axis=2).clip(0.4, 1.05)
        ball = ball * far[..., None] * [0.75, 0.55, 0.6]
        m = Model()
        for i in range(rows):
            for j in range(columns):
                for tri in (((i, j), (i + 1, j), (i, j + 1)), ((i, j + 1), (i + 1, j), (i + 1, j + 1))):
                    p = np.array([ball[t] for t in tri])
                    n = np.cross(p[1] - p[0], p[2] - p[0])
                    if np.linalg.norm(n) < 1e-7:
                        continue
                    n = n / np.linalg.norm(n) * (1 if n @ p.mean(0) > 0 else -1)
                    m.add('rock', p, [n] * 3, p[:, [0, 2]], [0, 1, 2])
        m.save(name, COLOURS)
    m = Model()   # a tuft of grass
    for k in range(26):
        a, r = rng.uniform(0, 2 * math.pi), 0.32 * math.sqrt(rng.uniform())
        base = np.array([r * math.cos(a), -0.03, r * math.sin(a)])
        lean = rng.uniform(0, 2 * math.pi)
        out = np.array([math.cos(lean), 0, math.sin(lean)])
        side = np.array([-out[2], 0, out[0]]) * rng.uniform(0.008, 0.014)
        tall, bend = rng.uniform(0.28, 0.62), rng.uniform(0.05, 0.3)
        points = [base + out * bend * t * t + np.array([0, tall * t * (1 - 0.18 * t), 0]) for t in (0, 0.4, 0.75, 1)]
        positions = [q for t, c in zip((1, 0.85, 0.5), points) for q in (c - side * t, c + side * t)] + [points[3]]
        normal = np.array([0, 0.86, 0]) + out * 0.5
        m.add('blade', positions, [normal] * 7, [[0, 0]] * 7, [0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5, 4, 5, 6])
    m.save('tuft', COLOURS)


# ---- Textures: noise that tiles, made in the frequency domain -------------------------

def noise(size, power, seed, low=1, high=None):
    """Tiling noise, 0 to 1: `power` 2 is cloudy, 1 is gritty."""
    rng = np.random.default_rng(seed)
    f = np.hypot(np.fft.fftfreq(size)[:, None] * size, np.fft.rfftfreq(size)[None, :] * size)
    f[0, 0] = 1
    spectrum = np.exp(2j * np.pi * rng.uniform(size=f.shape)) * f ** -power * (f >= low)
    if high:
        spectrum *= np.exp(-(f / high) ** 2)
    n = np.fft.irfft2(spectrum, s=(size, size))
    n = (n - n.mean()) / n.std()
    return np.clip(0.5 + n / 5, 0, 1)


def normal_map(height, strength):
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * strength
    n = np.dstack([-dx, dy, np.ones_like(height)])
    return n / np.linalg.norm(n, axis=2)[..., None] * 0.5 + 0.5


def step(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def save_texture(name, data):
    path = os.path.join(CONTENT, 'textures', name + '.png')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    Image.fromarray((np.clip(data, 0, 1) * 255 + 0.5).astype(np.uint8), 'RGB').save(path)


def surface(name, colour, height, strength, roughness, metallic):
    save_texture(name + '-color', colour)
    save_texture(name + '-normal', normal_map(height, strength))
    save_texture(name + '-mr', np.dstack([np.ones_like(roughness), roughness, np.broadcast_to(metallic, roughness.shape)]))


def textures():
    s = 1024
    y, x = np.mgrid[0:s, 0:s] / s
    rgb = lambda *c: np.array(c)[None, None, :]
    cloudy, fine, grit = noise(s, 1.7, 1), noise(s, 1.0, 2, 8), noise(s, 0.4, 3, 60)

    # Cast concrete: shuttering seams, tie holes, stains that run down.
    seam = np.minimum(np.abs((x * 2) % 1 - 0.5), np.abs((y * 2) % 1 - 0.5)) * s / 2
    seam = np.exp(-(np.minimum(np.abs((x * 2) % 1 - 0), 1 - (x * 2) % 1) * s / 2 / 1.8) ** 2) \
        + np.exp(-(np.minimum((y * 2) % 1, 1 - (y * 2) % 1) * s / 2 / 1.8) ** 2)
    hx, hy = (x * 4) % 1 - 0.5, (y * 4) % 1 - 0.5
    holes = 1 - step(9, 12, np.hypot(hx, hy) * s / 4)
    runs = np.repeat(noise(s, 1.2, 5, 6)[:1], s, 0) * (0.5 + 0.5 * cloudy)
    pits = step(0.77, 0.84, noise(s, 0.7, 6, 20, 160))
    value = 0.27 + 0.2 * (cloudy - 0.5) + 0.1 * (fine - 0.5) + 0.07 * (grit - 0.5)
    value *= (1 - 0.35 * np.clip(seam, 0, 1)) * (1 - 0.6 * holes) * (1 - 0.3 * pits) * (0.78 + 0.45 * runs)
    colour = value[..., None] ** (1 / 1.35) * rgb(1.0, 0.985, 0.95)
    height = 0.6 * fine + 0.2 * grit - 1.1 * np.clip(seam, 0, 1) - 3 * holes - 0.9 * pits
    surface('concrete', colour, height, 1.6, 0.78 + 0.25 * (fine - 0.5) + 0.1 * grit, 0.0)

    # A worn floor with water lying in its hollows.
    wet = step(0.52, 0.6, noise(s, 2.0, 11, 1, 24))
    cracks = np.exp(-(np.abs(noise(s, 1.6, 12, 2) - 0.5) * 210) ** 2) * step(0.45, 0.62, noise(s, 1.8, 13))
    value = 0.24 + 0.16 * (cloudy - 0.5) + 0.14 * (fine - 0.5) + 0.08 * (grit - 0.5)
    value *= (1 - 0.48 * wet) * (1 - 0.6 * cracks)
    colour = value[..., None] ** (1 / 1.35) * rgb(1.0, 0.98, 0.95)
    height = (0.7 * fine + 0.35 * grit - 1.6 * cracks) * (1 - wet)
    surface('floor', colour, height, 1.4, np.where(wet > 0, 0.62 - 0.44 * wet, 0.62) + 0.2 * (fine - 0.5) * (1 - wet), 0.0)

    # Painted steel worn back to metal on the high spots.
    worn = step(0.6, 0.68, noise(s, 1.1, 21, 3))
    scratches = step(0.86, 0.95, np.repeat(noise(s, 0.6, 22, 30)[:, :1], s, 1) * 0.55 + 0.45 * noise(s, 1.3, 23, 4) + 0.12)
    value = 0.2 + 0.08 * (cloudy - 0.5) + 0.05 * (grit - 0.5) + 0.2 * scratches
    rust = rgb(0.42, 0.2, 0.09) * (0.6 + 0.7 * fine[..., None])
    colour = np.clip(value, 0, 1)[..., None] ** (1 / 1.35) * rgb(0.93, 0.98, 1.05) * (1 - worn[..., None]) + rust * worn[..., None]
    surface('steel', colour, 0.3 * grit - 0.7 * worn * fine, 1.3, 0.42 + 0.4 * worn + 0.2 * (fine - 0.5), 1 - 0.9 * worn)

    # Hazard yellow, chipped.
    chips = step(0.6, 0.63, noise(s, 1.0, 31, 6))
    stripe = step(0.48, 0.52, np.abs(((x + y) * 4) % 1 - 0.5) * 2)
    paint = rgb(0.86, 0.5, 0.05) * stripe[..., None] + rgb(0.055, 0.055, 0.06) * (1 - stripe[..., None])
    colour = paint * (0.75 + 0.4 * cloudy[..., None]) * (1 - chips[..., None]) + rgb(0.27, 0.25, 0.23) * chips[..., None]
    surface('paint', colour, 0.25 * grit - 1.2 * chips, 1.2, 0.5 + 0.3 * chips + 0.15 * (fine - 0.5), 0.0)

    # Planks, for the crates (1 m a tile).
    plank = np.floor(y * 6)
    grain = np.zeros((s, s))
    for k in range(6):
        g = noise(s, 1.1, 40 + k, 3)
        grain += (plank == k) * (0.6 * np.repeat(g[:, :1], s, 1) + 0.4 * g[:, np.arange(s) // 8])
    gap = np.exp(-(np.minimum((y * 6) % 1, 1 - (y * 6) % 1) * s / 6 / 3) ** 2)
    edge = step(0.0, 0.004, 0.09 - np.minimum(np.minimum(x, 1 - x), np.minimum(y, 1 - y)))   # a frame round each face
    value = (0.55 + 0.7 * (grain - 0.5) + 0.12 * (plank % 3 - 1)) * (1 - 0.8 * gap * (1 - edge)) * (1 + 0.12 * edge)
    lip = np.exp(-((np.minimum(np.minimum(x, 1 - x), np.minimum(y, 1 - y)) - 0.09) * s / 3) ** 2)
    colour = np.clip(value, 0, 1)[..., None] * rgb(0.72, 0.52, 0.33) * (1 - 0.6 * lip[..., None])
    surface('wood', colour, 1.2 * grain - 2 * gap * (1 - edge) + 2.5 * edge, 1.0, 0.72 + 0.2 * (grain - 0.5), 0.0)

    # The ground outside: grass, earth and rock.
    for name, dark, light, seed, bump in (('grass', (0.12, 0.17, 0.06), (0.26, 0.29, 0.11), 51, 1.4),
                                          ('earth', (0.17, 0.12, 0.08), (0.36, 0.27, 0.18), 52, 1.6),
                                          ('cliff', (0.2, 0.19, 0.18), (0.44, 0.42, 0.39), 53, 3.0)):
        a = 0.5 * noise(s, 1.3, seed, 2) + 0.5 * noise(s, 0.7, seed + 10, 10)
        a = step(0.25, 0.75, a)
        surface(name, rgb(*dark) * (1 - a[..., None]) + rgb(*light) * a[..., None], a, bump, 0.92 - 0.12 * a, 0.0)

    ripples = noise(512, 1.5, 61, 3, 60)
    save_texture('ripples', normal_map(ripples, 5.0))


# ---- Skies: panoramas with real brightness (.hdr) -------------------------------------

def save_hdr(name, rgb):
    h, w, _ = rgb.shape
    top = rgb.max(2)
    mantissa, exponent = np.frexp(np.maximum(top, 1e-32))
    scale = np.where(top > 1e-32, mantissa * 256 / np.maximum(top, 1e-32), 0)
    data = np.dstack([np.clip(rgb * scale[..., None], 0, 255), np.where(top > 1e-32, exponent + 128, 0)]).astype(np.uint8)
    path = os.path.join(CONTENT, 'Sky', name + '.hdr')
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(b'#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n' % (h, w))
        for row in data:   # new-style runs, each channel on its own: what every reader takes
            f.write(struct.pack('>BBH', 2, 2, w))
            for channel in range(4):
                line = row[:, channel].tobytes()
                for i in range(0, w, 128):
                    part = line[i:i + 128]
                    f.write(bytes([len(part)]) + part)


def skies():
    w, h = 2048, 1024
    v, u = np.mgrid[0:h, 0:w]
    up = np.sin(np.pi * (0.5 - (v + 0.5) / h))
    flat = np.sqrt(1 - up ** 2)
    around = 2 * np.pi * (u + 0.5) / w
    direction = np.dstack([flat * np.cos(around), up, flat * np.sin(around)])
    # Clouds: noise on a flat layer overhead, so they crowd together toward the horizon.
    layer = np.maximum(up, 0.015)
    cx, cz = direction[..., 0] / layer, direction[..., 2] / layer

    def clouds(scale, seed, low, high):
        n = noise(1024, 1.75, seed, 2)
        ix, iz = (cx * scale) % 1024, (cz * scale) % 1024
        x0, z0 = np.floor(ix).astype(int), np.floor(iz).astype(int)
        fx, fz = ix - x0, iz - z0
        g = lambda a, b: n[(z0 + b) % 1024, (x0 + a) % 1024]
        value = (g(0, 0) * (1 - fx) + g(1, 0) * fx) * (1 - fz) + (g(0, 1) * (1 - fx) + g(1, 1) * fx) * fz
        return step(low, high, value) * step(0.01, 0.16, up)

    for name, height, zenith, horizon, glow, sun, cover, ground in (
            ('day', 32, (0.12, 0.27, 0.62), (0.62, 0.72, 0.85), (1.0, 0.9, 0.7), 1.0, (0.5, 0.78), (0.16, 0.15, 0.12)),
            ('dusk', 5, (0.05, 0.075, 0.2), (0.62, 0.29, 0.2), (2.6, 1.0, 0.28), 1.0, (0.47, 0.72), (0.05, 0.04, 0.045)),
            ('night', 28, (0.004, 0.007, 0.02), (0.018, 0.028, 0.05), (0.05, 0.06, 0.09), 0.05, (0.5, 0.75),
             (0.004, 0.005, 0.007))):
        a = math.radians(height)
        to_sun = np.array([0, math.sin(a), -math.cos(a)])   # the sun is towards -Z before environment_rotation
        near = np.clip(direction @ to_sun, -1, 1)
        t = np.clip(up, 0, 1)[..., None] ** 0.42
        sky = np.array(horizon) * (1 - t) + np.array(zenith) * t
        warm = (np.clip(near, 0, 1) ** 6 * np.exp(-np.maximum(up, 0) * (6 if name == 'dusk' else 2)))[..., None]
        sky = sky + np.array(glow) * (0.55 * warm + 0.8 * np.clip(near, 0, 1)[..., None] ** 90)
        sky += np.array(glow) * 60 * sun * step(math.cos(math.radians(0.9)), math.cos(math.radians(0.55)), near)[..., None]
        thick = clouds(70, 71, *cover)
        thin = clouds(150, 72, 0.45, 0.95) * 0.4
        lit = np.array(horizon) * 0.65 + np.array(zenith) * 0.7 + np.array(glow) * (0.1 + 0.75 * np.clip(near, 0, 1)[..., None] ** 5)
        shade = np.array(zenith) * 0.8 + np.array(horizon) * 0.25
        for amount in (thin, thick):
            body = lit * (1 - 0.65 * amount[..., None]) + shade * 0.65 * amount[..., None]
            sky = sky * (1 - 0.85 * amount[..., None]) + body * 0.85 * amount[..., None]
        if name == 'night':
            stars = np.random.default_rng(5).uniform(size=(h, w)) > 1 - 0.0011 * flat
            sky += (stars * step(0.05, 0.3, up) * (1 - thick) * np.random.default_rng(6).uniform(0.03, 0.4, (h, w)))[..., None]
        below = step(-0.03, 0.005, up)[..., None]
        sky = sky * below + np.array(ground) * (1 - below)
        save_hdr(name, sky.astype(np.float64))
        print(name)


# ---- The valley: a lake among hills, mountains round the rim -----------------------------

TERRAIN = 257   # samples a side
SPACING = 1.5   # metres
HEIGHTS = 90.0   # metres from black to white


def terrain():
    n = TERRAIN
    y, x = np.mgrid[0:n, 0:n] * SPACING - (n - 1) * SPACING / 2
    r = np.hypot(x, y)
    hills = noise(512, 2.1, 81, 2)[:n, :n]
    rough = noise(512, 1.6, 82, 6)[:n, :n]
    ridge = 1 - np.abs(noise(512, 1.9, 83, 2)[:n, :n] * 2 - 1) ** 0.8
    rim = step(95, 190, np.hypot(x * 1.12, y * 0.95) + 34 * (hills - 0.5))
    lake = step(1.05, 0.55, np.hypot((x + 8) / 74, (y - 6) / 48) + 0.5 * (hills - 0.5))
    height = 9 + 13 * (hills - 0.4) + 2.4 * (rough - 0.5)
    height = height * (1 - lake) + (1.5 + 2 * rough) * lake
    height += rim * (12 + 58 * ridge ** 1.6 + 9 * rough)
    height = np.clip(height, 0, HEIGHTS)
    slope = np.hypot(*np.gradient(height, SPACING))
    cliff = step(0.62, 0.95, slope + 0.3 * (rough - 0.5))
    earth = np.maximum(step(7.0, 5.6, height), step(0.62, 0.7, rough) * 0.8) * (1 - cliff)
    grass = np.clip(1 - cliff - earth, 0, 1)
    folder = os.path.join(CONTENT, 'terrain')
    os.makedirs(folder, exist_ok=True)
    Image.fromarray((height / HEIGHTS * 65535 + 0.5).astype(np.uint16)).save(os.path.join(folder, 'valley.png'))
    weights = np.dstack([grass, earth, cliff, np.zeros_like(cliff)])
    Image.fromarray((weights * 255 + 0.5).astype(np.uint8), 'RGBA').save(os.path.join(folder, 'valley.weights.png'))
    print('valley', height.min().round(1), height.max().round(1))


if __name__ == '__main__':
    makers = {'terrain': terrain, 'hall': hall, 'props': props, 'nature': nature, 'textures': textures, 'skies': skies}
    for which in sys.argv[1:] or makers:
        makers[which]()
