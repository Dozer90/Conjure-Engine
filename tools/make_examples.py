"""Build the editor's example catalogue and flat release payloads, or compare them byte for byte."""
import argparse
import hashlib
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import project_file  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
ARCHIVE = "Conjure-grid-sweeper.pack"


def grid_sweeper(tag: str) -> tuple[dict, bytes]:
    root = ROOT / "samples/games/grid_sweeper"
    project = project_file.require(root)
    settings = json.loads(project.read_bytes())
    assets = root / settings["assets_root"]
    pack = "grid-sweeper"
    items = []
    owners = {project: pack}

    def include(path: Path, owner: str) -> None:
        if path in owners or path.is_symlink() or not path.is_file():
            raise ValueError(f"duplicate or missing example file: {path}")
        owners[path] = owner

    def item(group: str, name: str, stem: str, *needs: str) -> None:
        # Match by logical name. The sample decides the file type and its full ending.
        location = assets / stem
        pair = sorted(location.parent.glob(location.name + ".*"))
        if len(pair) != 2 or pair[1].name != pair[0].name + ".meta":
            raise ValueError(f"expected one source and sidecar for {location}")
        key = f"{pack}.{group.lower()}.{location.name.lower()}"
        for path in pair:
            include(path, key)
        items.append(dict(id=key, name=name, groups=[group], requires=[pack + "." + dep for dep in needs]))

    item("Pictures", "Dishes", "Dishes")
    item("Pictures", "Relay", "Relay")
    item("Prefabs", "Cell", "prefabs/Cell", "pictures.relay")
    item("Scenes", "Relay", "scenes/relay", "prefabs.cell", "scripts.flight")
    item("Scripts", "Board View", "scripts/BoardView", "scripts.survey")
    screens = ("Hud", "Lose", "Pause", "Settings", "Title", "Win")
    item("Scripts", "Flight", "scripts/Flight", "scripts.boardview", "scripts.flighthints", "scripts.flightsounds",
         *("ui." + screen.lower() for screen in screens))
    registry = assets / settings["ui"]["registry"].removeprefix("assets://")
    for file in [registry, Path(str(registry) + ".meta"), *sorted((assets / "scripts/Generated/UI").glob("*"))]:
        include(file, items[-1]["id"])
    item("Scripts", "Flight Hints", "scripts/FlightHints", "scripts.survey")
    sounds = ("Lose", "Pickup", "Step", "Switch", "Win")
    item("Scripts", "Flight Sounds", "scripts/FlightSounds", *("sounds." + sound.lower() for sound in sounds))
    item("Scripts", "Survey", "scripts/Survey")
    for sound in sounds:
        item("Sounds", sound, "Starter/Sounds/" + sound)
    for screen in screens:
        needs = [] if screen == "Settings" else ["pictures.relay"]
        if screen == "Title":
            needs.append("pictures.dishes")
        item("UI", "HUD" if screen == "Hud" else screen, "ui/" + screen, *needs)

    for path in assets.rglob("*.meta"):
        if path not in owners:
            raise ValueError(f"unassigned example asset: {path}")
    payload = bytearray()
    files = []
    for path in sorted(owners, key=lambda p: p.relative_to(root).as_posix()):
        relative = path.relative_to(root).as_posix()
        data = path.read_bytes()
        bundled = relative.startswith("assets/Starter/Sounds/")
        if bundled:
            if (ROOT / "editor/starter" / relative).read_bytes() != data:
                raise ValueError(f"example and built-in sound differ: {relative}")
        else:
            payload.extend(data)
        files.append(dict(path=relative, item=owners[path], size=len(data),
                          sha256=hashlib.sha256(data).hexdigest(), bundled=bundled))
    return dict(id=pack, name=settings["name"], scene=settings["startup_scene"], tag=tag,
                summary="A drone puzzle in three flights",
                description="Pilot a drone across three puzzle boards. Collect the relics and reach the dock "
                            "before you run out of charge.",
                size=len(payload), sha256=hashlib.sha256(payload).hexdigest(), files=files, items=items), bytes(payload)


def make(folder: Path, tag: str, check: bool) -> None:
    entry, archive = grid_sweeper(tag)
    catalogue = json.dumps({"schema": 1, "packs": [entry]}, indent=2) + "\n"
    image = ROOT / "docs/api/images/grid-sweeper-give-the-flight-a-voice/flight.jxl"
    for name, data in [("grid-sweeper.jxl", image.read_bytes()), (ARCHIVE, archive),
                       ("catalogue.json", catalogue.encode())]:
        path = folder / name
        if path.is_file() and path.read_bytes() == data:
            continue
        if check:
            raise ValueError(f"out of date: {path}. Rebuild conjure_editor_starter.")
        folder.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--tag", default="")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    make(args.output, args.tag, args.check)
