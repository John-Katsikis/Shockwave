#!/usr/bin/env python3
"""Keep only some animation clips of a binary glTF (.glb), dropping the rest.

Used to make Games/Sample/Content/models/Mannequin.glb from Quaternius' Universal
Animation Library (CC0), whose 43 clips make a 7.6 MB file:

    python3 Games/Sample/Tools/TrimGlbClips.py UAL1_Standard.glb \
        Games/Sample/Content/models/Mannequin.glb Idle_Loop Walk_Loop ...

Everything that is not an animation (nodes, skin, mesh, materials) is kept as it is.
A channel whose every key holds the same value becomes a single key with that value,
which glTF defines to mean the same thing (most of this library's translation and scale
channels never change). Buffer views and accessors no longer used by anything are removed and the binary chunk
is repacked, 4-byte aligned. Only single-buffer GLBs are handled.
"""

import json
import struct
import sys


def read_glb(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, version, length = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF" or version != 2:
        raise SystemExit(f"{path}: not a glTF 2 binary")
    offset, doc, binary = 12, None, b""
    while offset < length:
        size, kind = struct.unpack_from("<I4s", data, offset)
        chunk = data[offset + 8 : offset + 8 + size]
        if kind == b"JSON":
            doc = json.loads(chunk)
        elif kind == b"BIN\0":
            binary = chunk
        offset += 8 + size
    return doc, binary


def accessor_refs(value, refs):
    """Collects every accessor index used outside animations."""
    if isinstance(value, dict):
        for key, child in value.items():
            if key in ("attributes",) and isinstance(child, dict):
                refs.update(child.values())
            elif key in ("indices", "inverseBindMatrices") and isinstance(child, int):
                refs.add(child)
            elif key == "targets" and isinstance(child, list):
                for target in child:
                    refs.update(target.values())
            else:
                accessor_refs(child, refs)
    elif isinstance(value, list):
        for child in value:
            accessor_refs(child, refs)


COMPONENTS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def floats(doc, binary, index):
    accessor = doc["accessors"][index]
    if accessor["componentType"] != 5126 or accessor.get("sparse"):
        return None, 0
    view = doc["bufferViews"][accessor["bufferView"]]
    width = COMPONENTS[accessor["type"]]
    if view.get("byteStride", width * 4) != width * 4:
        return None, 0
    start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
    count = accessor["count"] * width
    return struct.unpack_from(f"<{count}f", binary, start), width


def collapse_constant_channels(doc, binary):
    """Replaces samplers whose output never changes by one-key samplers. The new keys
    share accessors: one per start time and one per distinct value."""
    shared = {}

    def accessor(key, type_name, numbers, bounds):
        if key not in shared:
            while len(binary) % 4:
                binary.append(0)
            doc["bufferViews"].append({"buffer": 0, "byteOffset": len(binary), "byteLength": 4 * len(numbers)})
            binary.extend(struct.pack(f"<{len(numbers)}f", *numbers))
            entry = {"bufferView": len(doc["bufferViews"]) - 1, "componentType": 5126, "count": 1, "type": type_name}
            if bounds:
                entry["min"] = entry["max"] = list(numbers)
            doc["accessors"].append(entry)
            shared[key] = len(doc["accessors"]) - 1
        return shared[key]

    for animation in doc["animations"]:
        first_sampler = dict(animation["samplers"][0]) if animation["samplers"] else None
        # Morph-target weights hold one value per target per key: never collapsed.
        weights = {c["sampler"] for c in animation["channels"] if c["target"]["path"] == "weights"}
        for index, sampler in enumerate(animation["samplers"]):
            if index in weights:
                continue
            values, width = floats(doc, binary, sampler["output"])
            times, _ = floats(doc, binary, sampler["input"])
            if values is None or times is None or sampler.get("interpolation") == "CUBICSPLINE":
                continue
            first = values[:width]
            if len(values) == width or any(v != first[i % width] for i, v in enumerate(values)):
                continue
            type_name = doc["accessors"][sampler["output"]]["type"]
            sampler["input"] = accessor(("time", times[0]), "SCALAR", (times[0],), True)
            sampler["output"] = accessor((type_name, first), type_name, first, False)
        if first_sampler and all(doc["accessors"][x["input"]]["count"] == 1 for x in animation["samplers"]):
            animation["samplers"][0] = first_sampler   # a held pose keeps its length
    return bytes(binary)


def main(argv):
    if len(argv) < 4:
        raise SystemExit(__doc__)
    source, target, keep = argv[1], argv[2], argv[3:]
    doc, binary = read_glb(source)
    if any("sparse" in a for a in doc.get("accessors", [])):
        raise SystemExit(f"{source}: sparse accessors aren't handled")
    if len(doc.get("buffers", [])) > 1:
        raise SystemExit(f"{source}: only single-buffer files are handled")
    names = [a.get("name", "") for a in doc.get("animations", [])]
    missing = [k for k in keep if k not in names]
    if missing:
        raise SystemExit(f"no clip named {', '.join(missing)}; the file has {', '.join(names)}")
    doc["animations"] = [a for a in doc["animations"] if a.get("name") in keep]
    binary = collapse_constant_channels(doc, bytearray(binary))

    used = set()
    accessor_refs({k: v for k, v in doc.items() if k != "animations"}, used)
    for animation in doc["animations"]:
        for sampler in animation["samplers"]:
            used.update((sampler["input"], sampler["output"]))
    accessor_map = {}
    accessors = []
    for index, accessor in enumerate(doc["accessors"]):
        if index in used:
            accessor_map[index] = len(accessors)
            accessors.append(accessor)

    views_used = sorted({a["bufferView"] for a in accessors if "bufferView" in a} |
                        {img["bufferView"] for img in doc.get("images", []) if "bufferView" in img})
    view_map = {}
    views = []
    packed = bytearray()
    for index in views_used:
        view = dict(doc["bufferViews"][index])
        start = view.get("byteOffset", 0)
        piece = binary[start : start + view["byteLength"]]
        while len(packed) % 4:
            packed.append(0)
        view["byteOffset"] = len(packed)
        packed += piece
        view_map[index] = len(views)
        views.append(view)
    while len(packed) % 4:
        packed.append(0)

    for accessor in accessors:
        if "bufferView" in accessor:
            accessor["bufferView"] = view_map[accessor["bufferView"]]
    for image in doc.get("images", []):
        if "bufferView" in image:
            image["bufferView"] = view_map[image["bufferView"]]
    doc["accessors"] = accessors
    doc["bufferViews"] = views
    doc["buffers"] = [{"byteLength": len(packed)}]

    def remap(value):
        if isinstance(value, dict):
            for key, child in value.items():
                if key == "attributes" or key == "targets":
                    if isinstance(child, dict):
                        value[key] = {k: accessor_map[v] for k, v in child.items()}
                    else:
                        value[key] = [{k: accessor_map[v] for k, v in t.items()} for t in child]
                elif key in ("indices", "inverseBindMatrices") and isinstance(child, int):
                    value[key] = accessor_map[child]
                else:
                    remap(child)
        elif isinstance(value, list):
            for child in value:
                remap(child)

    remap(doc.get("meshes", []))
    remap(doc.get("skins", []))
    for animation in doc["animations"]:
        for sampler in animation["samplers"]:
            sampler["input"] = accessor_map[sampler["input"]]
            sampler["output"] = accessor_map[sampler["output"]]

    text = json.dumps(doc, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    total = 12 + 8 + len(text) + 8 + len(packed)
    with open(target, "wb") as f:
        f.write(struct.pack("<4sII", b"glTF", 2, total))
        f.write(struct.pack("<I4s", len(text), b"JSON") + text)
        f.write(struct.pack("<I4s", len(packed), b"BIN\0") + bytes(packed))
    print(f"{target}: {len(doc['animations'])} clips, {total} bytes")


if __name__ == "__main__":
    main(sys.argv)
