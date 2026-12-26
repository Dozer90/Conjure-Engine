#!/usr/bin/env python3
"""Write Conjure's starting shapes and daylight to engine/content or a supplied output directory."""

import argparse
import json
from pathlib import Path
import struct
import uuid


# A turn has 24 steps. Shared exact quadrants keep seams, poles and the collision ring coincident.
SINE = (0, 258819045, 500000000, 707106781, 866025404, 965925826, 1000000000)
SIDES = 24
NAMESPACE = uuid.UUID("124f1fc6-b7d9-4803-95f8-a7c06f00b4c7")


def sine(step):
    i = step % 12
    return SINE[min(i, 12 - i)] / (1000000000 if step % 24 < 12 else -1000000000)


def circle(step):
    return sine(step + 6), sine(step)


def cross(a, b):
    x, y, z = a
    u, v, w = b
    return y * w - z * v, z * u - x * w, x * v - y * u


def flat(plane):
    vertices = []
    indices = []
    for normal in [(0, 1, 0), (0, -1, 0), (1, 0, 0), (-1, 0, 0), (0, 0, 1), (0, 0, -1)]:
        # Right as seen from outside. The shader's green channel points up, towards decreasing v.
        tangent = (0, 0, -normal[0]) if normal[0] else (normal[2] or 1, 0, 0)
        bitangent = cross(normal, tangent)
        base = len(vertices)
        for u, v in ((0, 0), (1, 0), (1, 1), (0, 1)):
            position = tuple((u - .5) * t + (v - .5) * b for t, b in zip(tangent, bitangent))
            position = tuple(p * 10 if plane else p + .5 * n for p, n in zip(position, normal))
            vertices.append((*position, *normal, *tangent, 1, u, 1 - v))
        indices.extend(base + i for i in (0, 1, 2, 0, 2, 3))
        if plane:
            break
    return vertices, indices


def round_shape(name):
    # Latitude, radius, and the offset of the centre of that hemisphere.
    if name == "cylinder":
        rings = [(0, .5, -.5), (0, .5, .5)]
    elif name == "capsule":
        rings = [(i, .25, -.25) for i in range(-6, 1)] + [(i, .25, .25) for i in range(7)]
    else:
        rings = [(i, .5, 0) for i in range(-6, 7)]
    vertices = []
    indices = []
    for row, (latitude, radius, offset) in enumerate(rings):
        horizontal, up = circle(latitude)
        for step in range(SIDES + 1):
            x, z = circle(step)
            normal = (horizontal * x, up, horizontal * z)
            position = (normal[0] * radius, up * radius + offset, normal[2] * radius)
            vertices.append((*position, *normal, z, 0, -x, 1, 1 - step / SIDES, 1 - row / (len(rings) - 1)))
            if row and step:
                high = len(vertices) - 2
                low = high - SIDES - 1
                if rings[row - 1][0] != -6:
                    indices.extend((low, high, low + 1))
                if latitude != 6:
                    indices.extend((low + 1, high, high + 1))
    if name == "cylinder":
        for side in (-1, 1):
            base = len(vertices)
            for step in range(SIDES):
                x, z = circle(step)
                vertices.append((x / 2, side / 2, z / 2, 0, side, 0, 1, 0, 0, 1, .5 + x / 2, .5 + side * z / 2))
            for step in range(1, SIDES - 1):
                b = base + step
                indices.extend((base, b + 1, b) if side > 0 else (base, b, b + 1))
    return vertices, indices


def glb(name, vertices, indices):
    data = b"".join(struct.pack("<12f", *vertex) for vertex in vertices)
    triangles = struct.pack(f"<{len(indices)}H", *indices)
    axes = list(zip(*vertices))[:3]
    accessors = [{"bufferView": 0, "byteOffset": offset, "componentType": 5126, "count": len(vertices), "type": kind}
                 for offset, kind in ((0, "VEC3"), (12, "VEC3"), (24, "VEC4"), (40, "VEC2"))]
    accessors[0].update(min=list(map(min, axes)), max=list(map(max, axes)))
    accessors.append({"bufferView": 1, "componentType": 5123, "count": len(indices), "type": "SCALAR"})
    primitive = {"attributes": {"POSITION": 0, "NORMAL": 1, "TANGENT": 2, "TEXCOORD_0": 3}, "indices": 4}
    document = {
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
        "buffers": [{"byteLength": len(data) + len(triangles)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": 0, "byteStride": 48, "byteLength": len(data), "target": 34962},
            {"buffer": 0, "byteOffset": len(data), "byteLength": len(triangles), "target": 34963},
        ],
        "accessors": accessors,
        "meshes": [{"name": name.title(), "primitives": [primitive]}],
    }

    def chunk(kind, payload, padding):
        payload += padding * (-len(payload) % 4)
        return struct.pack("<I4s", len(payload), kind) + payload

    header = json.dumps(document, sort_keys=True, separators=(",", ":")).encode()
    chunks = chunk(b"JSON", header, b" ") + chunk(b"BIN\0", data + triangles, b"\0")
    return struct.pack("<4sII", b"glTF", 2, 12 + len(chunks)) + chunks


def cylinder_hull(vertices, indices):
    # OBJ has no normal/UV splits. Share each position across a cap and the barrel.
    points = {}
    faces = []
    for start in range(0, len(indices), 3):
        face = [points.setdefault(vertices[i][:3], len(points) + 1) for i in indices[start:start + 3]]
        faces.append("f {} {} {}\n".format(*face))
    positions = ["v {:.9f} {:.9f} {:.9f}\n".format(*point) for point in points]
    return "".join(positions + faces).encode()


def daylight():
    """Linear RGBE. Soft ground bounce, a band of haze and broad sunlight, continuous around the seam."""
    data = bytearray(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 128 +X 256\n")
    for row in range(128):
        scan = []
        height = (63.5 - row) / 64
        sky = max(0, min(1, .5 + height * 3))
        blend = sky * sky * (3 - 2 * sky)
        haze = 1 / (1 + 10 * height * height)
        for column in range(256):
            distance = abs(column - 84)
            across = min(distance, 256 - distance) / 28
            vertical = (height - .36) * 5
            glow = (1 - height * height) / (1 + across * across + vertical * vertical)
            colour = (.16 + .12 * blend + .43 * haze + 1.6 * glow,
                      .17 + .33 * blend + .32 * haze + 1.45 * glow,
                      .19 + .68 * blend + .12 * haze + 1.08 * glow)
            exponent = 128
            scale = 256
            while max(colour) * scale >= 256:
                scale /= 2
                exponent += 1
            while max(colour) * scale < 128:
                scale *= 2
                exponent -= 1
            scan.append((*[int(value * scale) for value in colour], exponent))
        data.extend((2, 2, 1, 0))
        for channel in zip(*scan):
            # Two literal packets per channel in Radiance's scanline format.
            for start in (0, 128):
                data.append(128)
                data.extend(channel[start:start + 128])
    return data


def identifier(path):
    return str(uuid.uuid5(NAMESPACE, path))


def generate(root):
    def save(path, payload, importer, version, settings=None, parts=()):
        source = root / path
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_bytes(payload)
        meta = {"schema": 1, "uuid": identifier(path), "importer": "conjure." + importer, "importerVersion": version,
                "settings": settings or {}, "subAssets": {part: identifier(path + "#" + part) for part in parts}}
        encoded = (json.dumps(meta, indent=4, sort_keys=True) + "\n").encode()
        source.with_name(source.name + ".meta").write_bytes(encoded)

    for name in ("cube", "sphere", "plane", "cylinder", "capsule"):
        vertices, indices = flat(name == "plane") if name in ("cube", "plane") else round_shape(name)
        save(f"shapes/{name}.glb", glb(name, vertices, indices), "renderer.gltf", 4, parts=("mesh/0",))
        if name == "cylinder":
            save("shapes/cylinder-hull.obj", cylinder_hull(vertices, indices), "physics.collision_mesh_importer", 2)
    material = {"name": "Neutral", "baseColourFactor": [.6, .6, .6, 1], "metallicFactor": 0, "roughnessFactor": .8}
    neutral = (json.dumps(material, indent=4, sort_keys=True) + "\n").encode()
    save("shapes/neutral.cmat", neutral, "renderer.material", 1)
    save("skies/day.hdr", daylight(), "renderer.environment", 4,
         {"skySize": 64, "prefilteredSize": 32, "sampleCount": 64})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    output = Path(__file__).resolve().parents[1] / "engine/content"
    parser.add_argument("directory", nargs="?", type=Path, default=output)
    generate(parser.parse_args().directory)
