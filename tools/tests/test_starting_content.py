"""Checks the shipped starting assets against the offline recipe, independently of an editor build."""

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

    def test_geometry(self):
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


if __name__ == "__main__":
    unittest.main()
