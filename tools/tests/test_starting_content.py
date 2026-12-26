"""Checks the shipped starting assets against the offline recipe, independently of an editor build."""

import base64
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
CONTENT = ROOT / "engine/content"


class StartingContent(unittest.TestCase):
    def test_reproducible(self):
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run([sys.executable, "-I", str(ROOT / "tools/make_starting_content.py"), directory], check=True)
            files = [path for path in Path(directory).rglob("*") if path.is_file()]
            self.assertEqual(len(files), 16)
            self.assertLessEqual(sum(path.stat().st_size for path in files), 256 * 1024)
            ids = set()
            for path in files:
                self.assertEqual(path.read_bytes(), (CONTENT / path.relative_to(directory)).read_bytes(), path)
                if path.suffix == ".meta":
                    meta = json.loads(path.read_text(encoding="utf-8"))
                    ids.update([meta["uuid"], *meta["subAssets"].values()])
            self.assertEqual(len(ids), 13)
            self.assertIn(b"-Y 128 +X 256\n", (CONTENT / "skies/day.hdr").read_bytes()[:100])

    def test_daylight_orientation(self):
        # equirect_image::sample uses the top for +Y and u = 0.5 at +Z, increasing towards +X.
        data = (CONTENT / "skies/day.hdr").read_bytes()
        start = data.index(b"-Y 128 +X 256\n") + len(b"-Y 128 +X 256\n")

        def rgb(x, y):
            offset = start + y * (4 + 4 * 258)
            self.assertEqual(data[offset:offset + 4], bytes((2, 2, 1, 0)))
            offset += 5 + x + x // 128
            r, g, b, e = (data[offset + channel * 258] for channel in range(4))
            return tuple(math.ldexp(c, e - 136) for c in (r, g, b))

        self.assertGreater(rgb(128, 0)[2], rgb(128, 127)[2])
        # The warm glow is above the horizon, on the negative-X side of +Z.
        self.assertGreater(rgb(84, 41)[0], rgb(171, 41)[0])
        self.assertGreater(rgb(84, 41)[0], rgb(84, 86)[0])

    def test_geometry(self):
        def winding(coords, a, b, c):
            du, dv = (end - base for base, end in zip(coords[a], coords[b]))
            ds, dt = (end - base for base, end in zip(coords[a], coords[c]))
            return du * dt - ds * dv

        reference = json.loads((ROOT / "samples/stress_test/assets/meshes/cube.gltf").read_bytes())
        raw = base64.b64decode(reference["buffers"][0]["uri"].split(",")[1])

        def reference_values(index, fmt):
            accessor = reference["accessors"][index]
            view = reference["bufferViews"][accessor["bufferView"]]
            start = view["byteOffset"] + accessor.get("byteOffset", 0)
            return [struct.unpack_from(fmt, raw, start + n * struct.calcsize(fmt)) for n in range(accessor["count"])]

        mesh = reference["meshes"][0]["primitives"][0]
        coords = reference_values(mesh["attributes"]["TEXCOORD_0"], "<2f")
        faces = [i for i, in reference_values(mesh["indices"], "<H")]
        for start in range(0, len(faces), 3):
            self.assertLess(winding(coords, *faces[start:start + 3]), 0)

        for name in ("cube", "sphere", "plane", "cylinder", "capsule"):
            with self.subTest(name=name):
                data = (CONTENT / f"shapes/{name}.glb").read_bytes()
                magic, version, size, length, kind = struct.unpack_from("<4sIII4s", data)
                self.assertEqual((magic, version, size, kind), (b"glTF", 2, len(data), b"JSON"))
                gltf = json.loads(data[20:20 + length])
                primitive = gltf["meshes"][0]["primitives"][0]
                attributes = primitive["attributes"]
                self.assertEqual(set(attributes), {"POSITION", "NORMAL", "TANGENT", "TEXCOORD_0"})

                def read(index, fmt):
                    accessor = gltf["accessors"][index]
                    view = gltf["bufferViews"][accessor["bufferView"]]
                    offset = 28 + length + view["byteOffset"] + accessor.get("byteOffset", 0)
                    step = view.get("byteStride", struct.calcsize(fmt))
                    return [struct.unpack_from(fmt, data, offset + n * step) for n in range(accessor["count"])]

                positions = read(attributes["POSITION"], "<3f")
                normals = read(attributes["NORMAL"], "<3f")
                tangents = read(attributes["TANGENT"], "<4f")
                uv = read(attributes["TEXCOORD_0"], "<2f")
                extent = [max(axis) - min(axis) for axis in zip(*positions)]
                self.assertEqual(extent, {"plane": [10, 0, 10], "capsule": [.5, 1, .5]}.get(name, [1, 1, 1]))
                for values in (normals, tangents, uv):
                    self.assertEqual(len(values), len(positions))
                for normal, tangent in zip(normals, tangents):
                    self.assertAlmostEqual(math.hypot(*normal), 1, places=5)
                    self.assertAlmostEqual(math.hypot(*tangent[:3]), 1, places=5)
                    self.assertAlmostEqual(sum(n * t for n, t in zip(normal, tangent)), 0, places=5)
                    self.assertEqual(abs(tangent[3]), 1)
                indices = [i for i, in read(primitive["indices"], "<H")]
                self.assertGreater(len(indices), 0)
                for start in range(0, len(indices), 3):
                    a, b, c = indices[start:start + 3]
                    x, y, z = (end - base for base, end in zip(positions[a], positions[b]))
                    u, v, w = (end - base for base, end in zip(positions[a], positions[c]))
                    cross = (y * w - z * v, z * u - x * w, x * v - y * u)
                    self.assertGreater(sum(n * t for n, t in zip(normals[a], cross)), 0)
                    det = winding(uv, a, b, c)
                    self.assertLess(det, 0, (name, start // 3))
                    du, dv = (end - base for base, end in zip(uv[a], uv[b]))
                    ds, dt = (end - base for base, end in zip(uv[a], uv[c]))
                    edges = list(zip((x, y, z), (u, v, w)))
                    right = [(p * dt - q * dv) / det for p, q in edges]
                    up = [(p * ds - q * du) / det for p, q in edges]
                    for index in (a, b, c):
                        nx, ny, nz = normals[index]
                        tx, ty, tz, sign = tangents[index]
                        green = (ny * tz - nz * ty, nz * tx - nx * tz, nx * ty - ny * tx)
                        self.assertGreater(sum(t * d for t, d in zip(tangents[index], right)), 0)
                        self.assertGreater(sign * sum(t * d for t, d in zip(green, up)), 0)
                        if abs(ny) < 0.99:
                            self.assertGreater(sign * green[1], 0)


if __name__ == "__main__":
    unittest.main()
