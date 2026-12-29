"""Recreate editor/starter from maths, the five editable C# source files and Conjure's cube ID.

Run python tools/make_starter.py with CONJURE_JXL_TOOLS set as for the documentation pictures.
Only the author needs cjxl. The checkout and editor download carry the finished files.
"""

import json
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import tempfile
import uuid
import wave


ROOT = Path(__file__).resolve().parents[1]
STARTER = ROOT / "editor/starter"
RATE = 22050
SKIES = {
    # Linear RGB overhead and at the horizon, sun height, and sun intensity.
    "Dawn": ((0.12, 0.18, 0.46), (1.55, 0.69, 0.35), 0.11, 6),
    "Clear": ((0.09, 0.35, 0.92), (0.88, 1.23, 1.62), 0.78, 12),
    "Overcast": ((0.32, 0.40, 0.52), (0.82, 0.87, 0.91), 0.58, 0.4),
    "Dusk": ((0.028, 0.015, 0.15), (0.71, 0.20, 0.32), 0.04, 3),
}
MATERIALS = {
    # Linear base colour, roughness, and metal content.
    "Chalk": ((0.9, 0.87, 0.8), 0.95, 0),
    "Clay": ((0.68, 0.19, 0.09), 0.8, 0),
    "Grass": ((0.09, 0.39, 0.14), 0.85, 0),
    "Steel": ((0.67, 0.72, 0.78), 0.3, 1),
    "Glow": ((1, 0.46, 0.06), 0.45, 0),
    "Checker": ((1, 1, 1), 0.75, 0),
    "Planks": ((1, 1, 1), 0.55, 0),
    "Stone": ((1, 1, 1), 0.9, 0),
}
PICTURES = {"Checker": 128, "Planks": 128, "Stone": 128, "Player": 64, "Star": 64, "Heart": 64}
SOUNDS = {
    # Seconds, start and end frequencies, noise mix, and exponential decay.
    "Click": (.065, 1480, 820, .12, 8),
    "Back": (.13, 620, 250, .04, 4),
    "Step": (.18, 180, 75, .63, 6),
    "Land": (.22, 140, 40, .38, 5),
    "Jump": (.18, 220, 740, .01, 2),
    "Pickup": (.27, 610, 1720, 0, 3),
    "Hit": (.31, 220, 35, .48, 8),
    "Switch": (.27, 1020, 250, .32, 9),
    "Door": (.4, 98, 59, .2, 3),
    "Checkpoint": (.49, 460, 920, 0, 2),
    "Win": (.73, 510, 1530, 0, 2.7),
    "Lose": (.54, 420, 70, .02, 2.4),
}
IMPORTERS = {
    "scripts": ("conjure.scripting.script_source_importer", 1),
    "materials": ("conjure.renderer.material", 1),
    "skies": ("conjure.renderer.environment", 4),
    "sounds": ("conjure.audio.clip", 1),
    "pictures": ("conjure.renderer.texture", 2),
    "scenes": ("conjure.scene.scene_importer", 1),
}


def stable_id(key):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "conjure:starter/" + key))


def fingerprint(data):
    """The engine's FNV-1a for content fingerprints and script class names."""
    total = 14695981039346656037
    for b in data:
        total = ((total ^ b) * 1099511628211) % (1 << 64)
    return total


def document(path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, indent=2) + "\n", encoding="utf8", newline="\n")


def metadata(path, group, key):
    importer, version = IMPORTERS[group]
    settings = {}
    if group == "skies":
        settings = {"skySize": 128, "prefilteredSize": 32, "sampleCount": 64}
    if group == "pictures":
        sprite = path.stem in ("Player", "Star", "Heart")
        settings = {"colourSpace": "srgb", "filter": "point" if sprite else "linear",
                    "wrap": "clamp" if sprite else "repeat", "generateMips": not sprite}
    document(Path(str(path) + ".meta"), {"schema": 1, "uuid": stable_id(key), "importer": importer,
                                         "importerVersion": version, "settings": settings, "subAssets": {}})


def material(path):
    colour, roughness, metallic = MATERIALS[path.stem]
    data = {"name": path.stem, "baseColourFactor": [*colour, 1], "roughnessFactor": roughness,
            "metallicFactor": metallic}
    if path.stem == "Glow":
        data.update(emissiveFactor=[1, .46, .06], emissiveStrength=4)
    if path.stem in PICTURES:
        data["textures"] = {"baseColour": stable_id("pictures." + path.stem.lower())}
    document(path, data)


def sound(path):
    duration, start, end, noise, decay = SOUNDS[path.stem]
    random_sample = random.Random(path.stem)
    phase = 0
    samples = bytearray()
    count = round(RATE * duration)
    for i in range(count):
        u = i / (count - 1)
        phase += math.tau * start * (end / start) ** u / RATE
        tone = math.sin(phase) + .25 * math.sin(2.01 * phase)
        grain = random_sample.uniform(-1, 1)
        # Fast attack and soft release to avoid a pop at the cut.
        gain = min(1, i / 64, (count - 1 - i) / 320) * math.exp(-decay * u)
        samples.extend(struct.pack("<h", round(21000 * gain * ((1 - noise) * tone + noise * grain))))
    with wave.open(str(path), "wb") as wav:
        wav.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        wav.writeframes(samples)


def picture(name, x, y):
    if name == "Checker":
        return (57, 86, 112) if (x // 16 + y // 16) % 2 else (220, 237, 240)
    if name == "Planks":
        row = y // 32
        if y % 32 < 2 or (x + row * 32) % 128 < 2:
            return (74, 40, 22)
        grain = y + 2 * math.sin(x * math.tau / 128 + row) + math.cos(x * math.tau / 32)
        light = round(9 * math.sin(grain * 2) + 5 * math.cos(grain * .35) + row * 3)
        return (171 + light, 101 + light, 53 + light)
    if name == "Stone":
        row = y // 32
        across = (x + row * 32) % 64
        edge = min(across, 63 - across, y % 32, 31 - y % 32)
        value = 62 if edge < 1 else (162 if edge == 1 else 112 + 4 * ((7 * x ^ y * 17) % 7))
        return (value, value + 7, value + 15)

    # Draw in sixteen-pixel cells. Keep the shapes readable at half size.
    x, y = x // 4, y // 4
    clear = (0, 0, 0, 0)
    rim = (32, 25, 56)
    if name == "Player":
        if 4 <= x <= 11 and 3 <= y <= 12:
            if x in (5, 10) and y in (6, 7):
                return rim
            if y == 10:
                return (251, 112, 71)
            return (115, 237, 246) if x < 10 else (47, 175, 209)
        if (y in (1, 2) and x in (4, 11)) or (y in (13, 14) and x in (4, 5, 10, 11)):
            return (248, 242, 195)
        return clear
    if name == "Star":
        half = [-1, .5, .5, 1.5, 1.5, 6.5, 5.5, 4.5, 3.5, 3.5, 3.5, 4.5, 4.5, 4.5, -1, -1][y]
        if abs(x - 7.5) > half or (y >= 11 and abs(x - 7.5) < y - 10):
            return clear
        return (255, 245, 135) if x + y < 15 else (255, 183, 32)
    # Mirror the two lobes and hold the full width for three rows before tapering to the point.
    edge = min(x, 15 - x)
    lobe = (y == 2 and 3 <= edge <= 5) or (3 <= y <= 4 and 2 <= edge <= y + 3)
    if lobe or (5 <= y <= 13 and edge >= max(1, y - 6)):
        return (255, 161, 165) if x < 5 and y < 5 else (243, 63, 102)
    return clear


def encode(path, encoder, data, extension):
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        source = Path(folder) / ("pixels." + extension)
        source.write_bytes(data)
        result = source.with_suffix(".jxl")
        subprocess.run([encoder, source, result, "-d", "0", "-e", "7", "--num_threads=1"], check=True)
        result.replace(path)


def texture(path, encoder):
    size = PICTURES[path.stem]
    data = bytearray(f"P7\nWIDTH {size}\nHEIGHT {size}\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", "ascii")
    for y in range(size):
        for x in range(size):
            colour = picture(path.stem, x, y)
            data.extend(colour if len(colour) == 4 else (*colour, 255))
    encode(path, encoder, data, "pam")


def sky(path, encoder):
    top, horizon, altitude, intensity = SKIES[path.stem]
    # PFM stores linear floats from the bottom up. Use a small palette of radiances for lossless coding.
    width, height = 256, 128
    data = bytearray(f"PF\n{width} {height}\n-1.0\n", "ascii")
    for y in range(height):
        latitude = math.pi * ((y + .5) / height - .5)
        blend = min(1, abs(math.sin(latitude)) ** .65)
        pole = top if latitude >= 0 else (.07, .065, .06)
        for x in range(width):
            longitude = math.tau * ((x + .5) / width - .5)
            dot = (math.sin(latitude) * math.sin(altitude) +
                   math.cos(latitude) * math.cos(altitude) * math.cos(longitude))
            sun = intensity * (max(0, dot) ** 1000 + .12 * max(0, dot) ** 55)
            colour = [h + blend * (p - h) + sun * tint for h, p, tint in zip(horizon, pole, (1, .9, .72))]
            data.extend(struct.pack("<fff", *(round(c * 512) / 512 for c in colour)))
    encode(path, encoder, data, "pfm")


def scene(template, script):
    objects = []
    roots = []

    def add(name, position, parts, scale=(1, 1, 1), rotation=(0, 0, 0, 1)):
        guid = stable_id(template + "/" + name)
        roots.append(guid)
        objects.append({"components": {
            "conjure.scene.guid": {"value": guid},
            "conjure.scene.name": {"value": name},
            "conjure.scene.local_transform": {"position": position, "rotation": rotation, "scale": scale},
            **{"conjure." + k: v for k, v in parts.items()},
        }})

    class_name = "Game.Starter." + script
    behaviour = {"scripting.script_component": {"scripts": [
        {"class": class_name, "hash": fingerprint(class_name.encode()), "fields": {}}
    ]}}
    if template == "game-2d":
        add("Camera", (0, 0, 10), {"renderer.camera": {
            "isMain": True, "postProcess": False,
            "cameraData": {"projection": "ORTHOGRAPHIC", "orthographicHeight": 9},
        }})
        player = {"texture": stable_id("pictures.player"), "order": 1}
        add("Player", (-6, 0, 0), {"renderer.sprite": player, **behaviour})
        for i, position in enumerate([(-3, 2, 0), (1, -2, 0), (6, 1, 0)]):
            add(f"Star {i + 1}", position, {"renderer.sprite": {"texture": stable_id("pictures.star")}})
    else:
        cube = json.loads((ROOT / "engine/content/shapes/cube.glb.meta").read_text())["subAssets"]["mesh/0"]

        def block(name, position, scale, colour, solid=True):
            mesh = {"mesh": cube, "materials": [stable_id("materials." + colour)] + [None] * 7}
            parts = {"renderer.mesh_renderer": mesh}
            if solid:
                parts["physics.box_collider"] = {"halfExtents": [.5, .5, .5]}
            add(name, position, parts, scale)

        add("Camera", (0, 1.65, 5), {"renderer.camera": {"isMain": True}})
        add("Player", (0, .05, 5), {"physics.character_controller": {}, **behaviour})
        add("Sun", (0, 6, 3), {"renderer.light": {
            "lightData": {"type": "DIRECTIONAL", "intensity": 3, "castsShadows": True}
        }}, rotation=(.3, 0, 0, math.sqrt(.91)))
        add("Sky", (0, 0, 0), {"renderer.environment": {"environment": stable_id("skies.clear")}})
        block("Grass", (0, -.5, 0), (14, 1, 18), "grass")
        for i in range(4):
            height = (i + 1) * .25
            block(f"Step {i + 1}", (0, height / 2, 2 - i), (3, height, 1), "chalk")
        block("Platform", (0, .875, -3), (4, 1.75, 3), "clay")
        block("Goal", (0, 2.4, -3.5), (.8, .8, .8), "glow", False)

    return {"format": "conjure.scene", "version": 1, "name": "Main",
            "settings": {"gravity": [0, -9.81, 0], "layers": ["Default"]},
            "roots": roots, "archive": {"entities": objects}}


def entry(key, name, source, root, dependencies):
    files = {path.relative_to(root).as_posix(): f"{fingerprint(path.read_bytes()):016x}" for path in source}
    return {"id": key, "name": name, "requires": dependencies, "files": files}


def pair(path):
    return path, Path(str(path) + ".meta")


def project(key, name, script, dependencies, items):
    root = STARTER / "templates" / key
    project_file = root / (name + ".cnjr")
    main = root / "assets/scenes/main.scene.json"
    code = root / "assets/scripts/Starter" / (script + ".cs")
    settings = {"schema_version": 1, "name": name, "assets_root": "assets", "startup_scene": "scenes/main.scene.json"}
    if key == "game-2d":
        settings["window"] = {"aspect_ratio": "16:9"}
    document(project_file, settings)
    document(main, scene(key, script))
    metadata(main, "scenes", key + ".main")
    metadata(code, "scripts", key + ".script")
    sources = [project_file, *pair(main), *pair(code)]
    # Include the required sources so the template folder is also a complete, ordinary Conjure project.
    for item in items:
        if item["id"] in dependencies:
            for relative in item["files"]:
                target = root / relative
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes((STARTER / relative).read_bytes())
                sources.append(target)
    return entry(key, name, sources, root, dependencies)


def main():
    folder = os.environ.get("CONJURE_JXL_TOOLS")
    if not folder:
        raise SystemExit("Set CONJURE_JXL_TOOLS to the directory containing cjxl.")
    encoder = Path(folder) / ("cjxl.exe" if os.name == "nt" else "cjxl")
    if not encoder.is_file():
        raise SystemExit(f"No JPEG XL encoder at {encoder}")
    packs = []
    items = []
    scripts = ("Fly Camera", "Follow Camera", "Spin and Bob")
    for group, sources, suffix in [("Scripts", scripts, ".cs"), ("Materials", MATERIALS, ".cmat"),
                                   ("Skies", SKIES, ".jxl"), ("Sounds", SOUNDS, ".wav"),
                                   ("Pictures", PICTURES, ".jxl")]:
        directory = "scripts/Starter" if group == "Scripts" else "Starter/" + group
        pack = {"name": group, "items": []}
        for title in sources:
            key = group.lower() + "." + title.lower().replace(" ", "-")
            leaf = title.title().replace(" ", "") if group == "Scripts" else title
            path = STARTER / "assets" / directory / (leaf + suffix)
            path.parent.mkdir(parents=True, exist_ok=True)
            if group == "Materials":
                material(path)
            elif group == "Skies":
                sky(path, encoder)
            elif group == "Sounds":
                sound(path)
            elif group == "Pictures":
                texture(path, encoder)
            metadata(path, group.lower(), key)
            dependencies = ["pictures." + title.lower()] if group == "Materials" and title in PICTURES else []
            item = entry(key, title, pair(path), STARTER, dependencies)
            pack["items"].append(item)
            items.append(item)
        packs.append(pack)
    templates = [
        project("game-2d", "2D Game", "CollectStars", ["pictures.player", "pictures.star"], items),
        project("first-person", "First Person", "ClimbSteps",
                ["materials.chalk", "materials.clay", "materials.grass", "materials.glow", "skies.clear"], items),
    ]
    document(STARTER / "catalogue.json", {"schema": 1, "packs": packs, "templates": templates})


if __name__ == "__main__":
    main()
