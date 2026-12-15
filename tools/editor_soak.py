#!/usr/bin/env python3
"""Soak tests the windowed editor through the real mouse and keyboard: the driver of the editor's interactive and stress
checks (docs/design/08_testing.md 7.5). Tooling outside the engine (AGENTS.md rule 12): it drives the editor through
its protocol and the operating system's input and adds no engine or editor code.

    python tools/editor_soak.py --editor <conjure_editor> --minutes N [--seed S] [--focus AREA[,AREA]]
        [--scenario FILE] [--replay actions.jsonl] [--project samples/<x>] [--out FOLDER] [--run-root FOLDER]
        [--stop-at HH:MM] [--picture-minutes M]
    python tools/editor_soak.py --areas          the layout map's areas, which --focus names

The editor starts as tools/docs_screenshots.py starts it (its EditorSession, run root and staging, the window placed
with a WINDOW_SIZE client area at 100 % scale, a fresh user configuration), on a copy of the project in the run root:
every file the run makes, saved scenes included, stays in the run root, which is emptied when the run ends. The run
root may neither hold nor lie in the repository, the editor's folder, the project or --out.

What it does comes from the layout map (LAYOUT_FILE): hand-measured window points of the default layout
(editor.layout.reset), since the editor cannot say where a panel is and no command is added for tests. Each target of
the map names its area and its kind (a menu and its items, table rows with their context menu, fields, a scene view,
dock tabs, splitters, keys). A picker seeded with --seed chooses weighted actions on the targets: clicks, menus (an
item, or Escape), rows and their context menus, typed fields, scrubbed numbers, clicks, orbit drags and wheel turns in
the scene view, gizmo drags (a row selected, F to frame it, a drag from the view's centre), dock tab and splitter drags
(the layout is reset after each), and key chords (undo, redo, save, play and stop, the gizmo's keys, Delete, F). Menu
items that leave the run (Quit, New project, Open project, Recent projects), that reach outside it (Import, Export) or
that touch the user's clipboard (Copy UUID) are marked "avoid" in the map and never chosen. Typed text never holds a
path. --focus keeps the targets of the areas it names ("menu" names every menu: area, "dock" every dock: area) and
refuses an unknown one before the editor starts. --scenario runs a short list of steps first, in the docs command
files' words (click, move, drag, text, key, requests, "shot" for a picture, "waitFrames"), plus "chord" and "wheel",
with "repeat" groups; a point may be a target of the map ("toolbar:play", "toolbar:play#2", "menu:File/Save scene",
or {"target": name, "offset": [dx, dy]}); its optional "tail" runs random actions in its own focus for its minutes.
MAP_CHECK_FILE is the scenario of a new or changed map's first run, and of a desktop the driver has not run on: it
opens every menu and context menu and takes their pictures, clicking no item, so the map's points are seen to land
where it says before a random run clicks them.
Every action goes to actions.jsonl in --out before it runs, and --replay runs such a file again.

The guards are docs_window's: the run stops at once, letting go of every button, once anyone else uses the mouse or
keyboard, moves the pointer, or brings another window to the front or over the editor. A dialog window of the editor's
own process gets Escape alone, noted in the report; one that stays is an incident. Between actions the run ends at
--minutes, at --stop-at, when a file named STOP_FILE appears in --out, or on Ctrl+C; the report is written however it
ends. After each action the editor must draw ACTION_WAIT_FRAMES frames within WATCHDOG_SECONDS: a hang, a crash or a
failed capture is an incident, which keeps the last KEPT_ACTIONS actions, the log's tail and a picture, then starts
the editor again on the same project copy, up to INCIDENT_CAP incidents. Every METRICS_SECONDS metrics.csv gets the
editor's working set, private bytes, handles and GDI and USER objects, and the log's new warnings and errors; after
each action frames.csv gets profiler.frame_stats' frame times. A picture is taken every --picture-minutes and at each
incident. report.md sums it up: the seed, the time, the actions by target, the incidents, memory at the start, end
and peak with its slope per hour, frame times per FRAME_WINDOW_MINUTES, handle growth, log counts and the pictures.

Exit code 0 when the run ended at its time or stop with no incident, 1 after an incident or a guard's stop, 2 on usage
errors.
"""

from __future__ import annotations

import argparse
import collections
import contextlib
import csv
import datetime
import json
import os
import pathlib
import random
import shutil
import statistics
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import docs_screenshots as shots  # noqa: E402
import docs_window  # noqa: E402

ROOT = shots.ROOT
LAYOUT_FILE = ROOT / "tools" / "editor_soak_layout.json"
MAP_CHECK_FILE = ROOT / "tools" / "editor_soak_map_check.json"  # the scenario of a new or changed map's first run
DEFAULT_PROJECT = pathlib.Path("samples/feature_test")
DEFAULT_RUN_ROOT = pathlib.Path("C:/ConjureSoak")
DEFAULT_OUT = ROOT / "build" / "soak"
STOP_FILE = "STOP"
# After each action the editor draws this many frames, within WATCHDOG_SECONDS. At the fixed frame delta of 1/60 s it
# is more than ImGui's double-click time (0.30 s), so two actions' clicks on one spot never make a double click, which
# no logged action means and a replay might not repeat.
ACTION_WAIT_FRAMES = 20
STEP_WAIT_FRAMES = 4  # between the steps of one action, as a menu opening before its item is clicked
SETTLE_WAIT_FRAMES = 30  # after a layout reset, a focus or a dialog's text, before the next step
WATCHDOG_SECONDS = 30.0
INCIDENT_CAP = 5
KEPT_ACTIONS = 20
LOG_TAIL_LINES = 60
DIALOG_ATTEMPTS = 3
METRICS_SECONDS = 10.0
DEFAULT_PICTURE_MINUTES = 15.0
FRAME_WINDOW_MINUTES = 10
MEMORY_SLOPE_FLAG_MB_PER_HOUR = 50.0
# The menu bar's empty part, right of the scene's name: the pointer rests there before Escape closes a menu, since a
# hovered submenu row opens again at once (the editor's kit popups).
REST_POINT = (1200, 13)
# What a field gets typed: numbers of every size and sign, words and other scripts. Never a path: no separator, colon
# or "..", so no save can be pointed out of the project.
TEXTS = ("0", "1", "-1", "0.5", "2.5", "-3.75", "10", "100", "1000", "1e6", "-1e-6", "999999999", "abc", "Soak",
         "Rock_01", "x", "a b c", "NaN", "\u00c6\u00d8\u00c5", "\U0001f600")
WEIGHTS = {"click": 3.0, "menu": 2.0, "rows": 3.0, "field": 2.0, "scrub": 1.5, "view": 3.0, "gizmo": 1.5, "drag": 0.5,
           "splitter": 0.5, "keys": 1.5}
CONTEXT_CHANCE = 0.35  # how often a rows action opens the row's context menu
ESCAPE_CHANCE = 0.2  # how often a menu or context menu is closed with Escape instead of an item
# What an action's steps do (actions.jsonl's "do"), and the kinds of a scenario's steps.
STEP_KINDS = ("click", "move", "drag", "text", "key", "chord", "wheel", "request", "picture", "wait")
SCENARIO_KINDS = ("click", "move", "drag", "text", "key", "chord", "wheel", "shot", "cmd", "repeat", "waitFrames")


UsageError = shots.UsageError  # one kind of usage error, the run root's check included


class Incident(Exception):
    """The editor hung, quit, or could not be followed: 'kind' is hang, crash, capture or dialog."""

    def __init__(self, kind: str, message: str):
        super().__init__(message)
        self.kind = kind


# ---------------------------------------------------------------------------------------------------------------------
# The layout map

def load_layout(path: pathlib.Path) -> list[dict]:
    """The map's targets, checked: UsageError naming each problem."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise UsageError(f"the layout map {path} cannot be read: {error}") from error
    if data.get("window") != list(shots.WINDOW_SIZE):
        raise UsageError(f"the layout map {path} is measured for {data.get('window')}, not {list(shots.WINDOW_SIZE)}")
    problems = []
    names = set()
    for index, target in enumerate(data.get("targets", []), start=1):
        name = target.get("name")
        where = f"target {index} ({name})"
        if not isinstance(name, str) or name in names:
            problems.append(f"{where}: needs a name of its own")
        names.add(name)
        if not isinstance(target.get("area"), str):
            problems.append(f"{where}: needs an area")
        if target.get("kind") not in WEIGHTS:
            problems.append(f"{where}: kind must be one of {', '.join(WEIGHTS)}")
        problems += [f"{where}: {point} lies outside the window" for point in points_of(target)
                     if shots.window_point(list(point)) is None]
        problems += [f"{where}: the chord {chord} is not [modifier, ..., key] in docs_window's names"
                     for chord in target.get("chords", []) if not chord or chord[-1] not in docs_window.CHORD_KEYS
                     or any(name not in docs_window.MODIFIERS for name in chord[:-1])]
        entries = target.get("items", []) + target.get("context", [])
        thens = [target.get("then")] + [entry.get("then") for entry in entries]
        problems += [f"{where}: then must be escape or text, not {then!r}" for then in thens
                     if then not in (None, "escape", "text")]
    if problems:
        raise UsageError(f"the layout map {path} is wrong: " + "; ".join(problems))
    return data["targets"]


def points_of(target: dict) -> list[tuple[int, int]]:
    """Every window point a target names, for the map's check."""
    found = [target[key] for key in ("at", "center", "from", "hover") if key in target]
    found += target.get("points", []) + target.get("to", [])
    for item in target.get("items", []):
        found += [item["at"]] + ([item["sub"]] if "sub" in item else [])
    if "rect" in target:
        x, y, width, height = target["rect"]
        found += [[x, y], [x + width - 1, y + height - 1]]
    for rows in (target, target.get("rows", {})):
        if "pitch" in rows:
            found.append([rows["at"][0], rows["at"][1] + rows["pitch"] * (rows["count"] - 1)])
    return [(int(point[0]), int(point[1])) for point in found]


def areas(targets: list[dict]) -> list[str]:
    return sorted({target["area"] for target in targets})


def focused(targets: list[dict], focus: list[str]) -> list[dict]:
    """The targets of the areas 'focus' names ("menu" names every "menu:" area); all of them without a focus.
    UsageError for a name that is no area."""
    if not focus:
        return targets
    known = areas(targets)
    prefixes = {area.split(":", 1)[0] for area in known if ":" in area}
    unknown = [name for name in focus if name not in known and name not in prefixes]
    if unknown:
        raise UsageError(f"--focus {', '.join(unknown)}: no such area in the layout map; the areas: {', '.join(known)}")
    return [target for target in targets
            if target["area"] in focus or target["area"].split(":", 1)[0] in focus]


# ---------------------------------------------------------------------------------------------------------------------
# Actions: an action is a label and the steps it takes, each a JSON object, so that actions.jsonl replays it.

def click(point, button: str = "left") -> dict:
    return {"do": "click", "at": list(point), "button": button}


def key(name: str) -> dict:
    return {"do": "key", "key": name}


def wait(frames: int) -> dict:
    return {"do": "wait", "frames": frames}


def reset_layout() -> list[dict]:
    return [wait(SETTLE_WAIT_FRAMES), {"do": "request", "cmd": "editor.layout.reset", "args": {}}]


def close_menus() -> list[dict]:
    """Moves to the empty menu bar, then Escape twice: a submenu, then its menu."""
    return [{"do": "move", "at": list(REST_POINT)}, key("escape"), key("escape")]


def typed(rng: random.Random) -> list[dict]:
    return [{"do": "text", "text": rng.choice(TEXTS)}, key("enter")]


def then_steps(rng: random.Random, then: str | None) -> list[dict]:
    """What follows a click that opens something: Escape for a popup or dialog, text and Enter for a name, then
    Escape in case the dialog stayed."""
    if then == "escape":
        return [wait(STEP_WAIT_FRAMES), key("escape")]
    if then == "text":
        return [wait(SETTLE_WAIT_FRAMES), *typed(rng), wait(STEP_WAIT_FRAMES), key("escape")]
    return []


def in_rect(rect, point) -> list[int]:
    """'point' moved to the nearest point of 'rect'."""
    x, y, width, height = rect
    return [min(max(point[0], x), x + width - 1), min(max(point[1], y), y + height - 1)]


WINDOW_RECT = (0, 0, *shots.WINDOW_SIZE)  # the pointer may not leave the client area, even while a button is held


def row_point(rows: dict, index: int) -> list[int]:
    return [rows["at"][0], rows["at"][1] + rows["pitch"] * index]


def menu_steps(rng: random.Random, target: dict) -> list[dict]:
    steps = [click(target["at"]), wait(STEP_WAIT_FRAMES)]
    items = [item for item in target["items"] if not item.get("avoid")]
    if not items or rng.random() < ESCAPE_CHANCE:
        return steps + close_menus()
    item = rng.choice(items)
    if "sub" in item:
        steps += [{"do": "move", "at": item["at"]}, wait(STEP_WAIT_FRAMES), click(item["sub"])]
    else:
        steps.append(click(item["at"]))
    steps += then_steps(rng, item.get("then")) + close_menus()
    return steps + (reset_layout() if item.get("layout") else [])


def rows_steps(rng: random.Random, target: dict) -> list[dict]:
    point = row_point(target, rng.randrange(target["count"]))
    items = [item for item in target.get("context", []) if not item.get("avoid")]
    if not items or rng.random() >= CONTEXT_CHANCE:
        return [click(point)]
    steps = [click(point, "right"), wait(STEP_WAIT_FRAMES)]
    if rng.random() < ESCAPE_CHANCE:
        return steps + [key("escape")]
    item = rng.choice(items)
    steps.append(click([point[0] + item["offset"][0], point[1] + item["offset"][1]]))
    return steps + then_steps(rng, item.get("then"))


def field_steps(rng: random.Random, target: dict) -> list[dict]:
    point = rng.choice(target["points"])
    steps = [click(point), wait(STEP_WAIT_FRAMES), *typed(rng)]
    if target.get("clear"):  # a filter: emptied again, so the rows it hides come back
        steps += [wait(STEP_WAIT_FRAMES), click(point), {"do": "chord", "keys": ["ctrl", "a"]}, key("backspace"),
                  key("enter")]
    return steps


def view_steps(rng: random.Random, target: dict) -> list[dict]:
    rect = target["rect"]
    point = [rng.randrange(rect[0], rect[0] + rect[2]), rng.randrange(rect[1], rect[1] + rect[3])]
    roll = rng.random()
    if roll < 0.4:
        return [click(point)]
    if roll < 0.75:  # an orbit: the right button looks around
        to = in_rect(rect, [point[0] + rng.randint(-300, 300), point[1] + rng.randint(-200, 200)])
        return [{"do": "drag", "from": point, "to": to, "button": "right"}]
    return [{"do": "wheel", "at": point, "notches": rng.choice((-3, -2, -1, 1, 2, 3))}]


def gizmo_steps(rng: random.Random, target: dict) -> list[dict]:
    """Selects a row, frames it with F so it lies at the view's centre, then drags from near the centre, where the
    gizmo's handles are."""
    rows = target["rows"]
    center = target["center"]
    start = [center[0] + rng.randint(-60, 60), center[1] + rng.randint(-60, 60)]
    to = in_rect(WINDOW_RECT, [start[0] + rng.randint(-150, 150), start[1] + rng.randint(-150, 150)])
    return [click(row_point(rows, rng.randrange(rows["count"]))), wait(STEP_WAIT_FRAMES),
            {"do": "move", "at": center}, {"do": "chord", "keys": ["f"]}, wait(SETTLE_WAIT_FRAMES),
            {"do": "drag", "from": start, "to": to, "button": "left"}]


def drag_steps(rng: random.Random, target: dict) -> list[dict]:
    return [{"do": "drag", "from": target["from"], "to": rng.choice(target["to"]), "button": "left"}, *reset_layout()]


def splitter_steps(rng: random.Random, target: dict) -> list[dict]:
    x, y, axis = rng.choice(target["points"])
    reach = rng.choice((-1, 1)) * rng.randint(20, target["reach"])
    to = in_rect(WINDOW_RECT, [x + reach, y] if axis == "x" else [x, y + reach])
    return [{"do": "drag", "from": [x, y], "to": to, "button": "left"}, *reset_layout()]


def keys_steps(rng: random.Random, target: dict) -> list[dict]:
    steps = [{"do": "move", "at": target["hover"]}] if "hover" in target else []
    return steps + [{"do": "chord", "keys": list(rng.choice(target["chords"]))}]


def click_steps(rng: random.Random, target: dict) -> list[dict]:
    return [click(rng.choice(target["points"]))] + then_steps(rng, target.get("then"))


def scrub_steps(rng: random.Random, target: dict) -> list[dict]:
    point = rng.choice(target["points"])
    to = in_rect(WINDOW_RECT, [point[0] + rng.choice((-1, 1)) * rng.randint(10, target["reach"]), point[1]])
    return [{"do": "drag", "from": point, "to": to, "button": "left"}]


STEPS = {"click": click_steps, "menu": menu_steps, "rows": rows_steps, "field": field_steps, "scrub": scrub_steps,
         "view": view_steps, "gizmo": gizmo_steps, "drag": drag_steps, "splitter": splitter_steps,
         "keys": keys_steps}


class Picker:
    """Seeded, weighted actions on the targets."""

    def __init__(self, targets: list[dict], seed: int):
        if not targets:
            raise UsageError("no target to act on")
        self.targets = targets
        self.weights = [target.get("weight", WEIGHTS[target["kind"]]) for target in targets]
        self.rng = random.Random(seed)

    def next(self) -> dict:
        target = self.rng.choices(self.targets, self.weights)[0]
        return {"target": target["name"], "area": target["area"], "steps": STEPS[target["kind"]](self.rng, target)}


# ---------------------------------------------------------------------------------------------------------------------
# Scenarios

def target_point(value, targets: dict, where: str, problems: list[str]):
    """A scenario's point: [x, y] as it is, or a target of the map by name ("name", "name#n" for its n-th point,
    "menu:X/Item" for a menu's item), or {"target": name, "offset": [dx, dy]}."""
    offset = [0, 0]
    if isinstance(value, dict):
        offset = value.get("offset", [0, 0])
        value = value.get("target")
    if not isinstance(value, str):
        return value
    name, _, index = value.partition("#")
    name, _, item = name.partition("/")
    target = targets.get(name)
    point = None
    if target is not None and item:
        point = next((entry.get("sub", entry["at"]) for entry in target.get("items", [])
                      if entry["label"] == item), None)
    elif target is not None:
        found = target.get("points") or [target.get("at") or target.get("from") or target.get("center")]
        number = int(index) if index.isdigit() else 1
        point = found[number - 1] if 0 < number <= len(found) and found[number - 1] is not None else None
    if point is None:
        problems.append(f"{where}: {value!r} names no point of the layout map")
        return None
    return [point[0] + offset[0], point[1] + offset[1]]


def scenario_step(entry: dict, targets: dict, where: str, problems: list[str]) -> list[dict]:
    """One scenario entry as steps; a repeat group as its steps over and over."""
    kinds = [kind for kind in SCENARIO_KINDS if kind in entry]
    if not kinds:
        problems.append(f"{where}: a step is one of {', '.join(SCENARIO_KINDS)}")
        return []
    kind = kinds[0]
    if kind == "repeat":
        count = entry["repeat"]
        if isinstance(count, bool) or not isinstance(count, int) or count < 1:
            problems.append(f"{where}: repeat must be a whole number from 1")
            return []
        inner = [step for index, item in enumerate(entry.get("steps", []), start=1)
                 for step in scenario_step(item, targets, f"{where} step {index}", problems)]
        return inner * count
    if kind == "cmd":
        return [{"do": "request", "cmd": entry["cmd"], "args": entry.get("args", {})}]
    if kind == "shot":
        return [{"do": "picture", "name": entry["shot"]}]
    if kind == "chord":
        names = entry["chord"]
        if not isinstance(names, list) or not names or names[-1] not in docs_window.CHORD_KEYS \
                or any(name not in docs_window.MODIFIERS for name in names[:-1]):
            problems.append(f"{where}: chord must be [modifier, ..., key] with modifiers of "
                            f"{', '.join(docs_window.MODIFIERS)}")
            return []
        return [{"do": "chord", "keys": names}]
    if kind == "wheel":
        point = shots.window_point(target_point(entry.get("at"), targets, where, problems))
        notches = entry["wheel"]
        if point is None or isinstance(notches, bool) or not isinstance(notches, int) or not notches:
            problems.append(f"{where}: wheel must be a whole number of notches, not 0, with \"at\" a window point")
            return []
        return [{"do": "wheel", "at": list(point), "notches": notches}]
    if kind == "waitFrames" and len(entry) == 1:
        return [wait(entry["waitFrames"])]
    resolved = dict(entry)
    if kind in ("click", "move"):
        resolved[kind] = target_point(entry[kind], targets, where, problems)
    elif kind == "drag" and isinstance(entry["drag"], list):
        resolved["drag"] = [target_point(point, targets, where, problems) for point in entry["drag"]]
    step, found = shots.parse_input(resolved, where)
    problems += found
    if step is None:
        return []
    if kind == "drag":
        done = {"do": "drag", "from": list(step.value[0]), "to": list(step.value[1]), "button": step.button}
    elif kind in ("click", "move"):
        done = {"do": kind, "at": list(step.value), "button": step.button}
    else:
        done = {"do": kind, kind: step.value}
    return [done, wait(step.wait_frames)]


def load_scenario(path: pathlib.Path, targets: list[dict]) -> tuple[list[dict], dict | None]:
    """A scenario's actions, one per entry, and its tail ({"minutes": M, "focus": [areas]}), checked against the map
    before the editor starts. Its "vars" work as in a command file."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise UsageError(f"the scenario {path} cannot be read: {error}") from error
    problems: list[str] = []
    variables = data.get("vars", {})
    by_name = {target["name"]: target for target in targets}
    actions = []
    for index, entry in enumerate(data.get("steps", []), start=1):
        where = f"{path.name} step {index}"
        entry = shots.expand(entry, variables, where, problems)
        if not isinstance(entry, dict):
            problems.append(f"{where}: a step is an object")
            continue
        steps = scenario_step(entry, by_name, where, problems)
        if steps:
            actions.append({"target": f"scenario#{index}", "area": "scenario", "steps": steps})
    tail = data.get("tail")
    if tail is not None:
        if not isinstance(tail, dict) or isinstance(tail.get("minutes"), bool) \
                or not isinstance(tail.get("minutes"), (int, float)) or tail["minutes"] <= 0:
            problems.append(f"{path.name}: tail is {{\"minutes\": M, \"focus\": [areas]}} with M above 0")
        else:
            try:
                focused(targets, tail.get("focus", []))
            except UsageError as error:
                problems.append(f"{path.name} tail: {error}")
    if problems:
        raise UsageError(f"the scenario {path} is wrong: " + "; ".join(problems))
    return actions, tail


def load_replay(path: pathlib.Path) -> list[dict]:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
        actions = [json.loads(line) for line in lines if line.strip()]
    except (OSError, json.JSONDecodeError) as error:
        raise UsageError(f"--replay {path} cannot be read: {error}") from error
    if not all(isinstance(action, dict) and isinstance(action.get("steps"), list)
               and all(isinstance(step, dict) and step.get("do") in STEP_KINDS for step in action["steps"])
               for action in actions):
        raise UsageError(f"--replay {path} holds a line that is no action of actions.jsonl")
    return [{key: action[key] for key in ("target", "area", "steps") if key in action} for action in actions]


# ---------------------------------------------------------------------------------------------------------------------
# The run

def stage(root: pathlib.Path, source: pathlib.Path, editor: pathlib.Path) -> pathlib.Path:
    """Empties the run root, writes the editor's fresh user configuration, and copies the project into it as the
    screenshot runs stage a sample (downloaded assets, the built game assembly). The project's copy."""
    run = shots.fresh_root(root)
    user = run / "user"
    user.mkdir(parents=True)
    settings = {"schema_version": shots.SETTINGS_SCHEMA_VERSION, "activeTheme": shots.THEME, "uiScale": shots.UI_SCALE}
    (user / shots.SETTINGS_FILE_NAME).write_text(json.dumps(settings, indent=2) + "\n", encoding="utf-8")
    project = root / source.name
    shots.note_made(root, project.name)  # listed before it is made, so a killed run's copy is the next run's to delete
    shutil.copytree(source, project, ignore=shutil.ignore_patterns(*shots.PROJECT_COPY_IGNORED))
    shots.stage_downloaded(source, project,
                           pathlib.Path(os.environ.get(shots.DOWNLOADED_ROOT_VARIABLE) or shots.DOWNLOADED_ROOT))
    shots.stage_game_assembly(editor, source, project)
    return project


class LogCounter:
    """The editor log's warnings and errors ("[WARN ]", "[ERROR]", "[FATAL]" lines), read as it grows: whole lines
    only, from where the last read stopped, in bytes."""

    def __init__(self):
        self.warnings = 0
        self.errors = 0
        self.first_errors: list[str] = []
        self.offset = 0

    def restart(self) -> None:
        self.offset = 0  # each launch writes the log anew

    def read(self, path: pathlib.Path) -> None:
        try:
            with path.open("rb") as log:
                log.seek(self.offset)
                data = log.read()
        except OSError:
            return
        end = data.rfind(b"\n") + 1
        self.offset += end
        for line in data[:end].decode("utf-8", errors="replace").splitlines():
            if "[WARN" in line:
                self.warnings += 1
            elif "[ERROR" in line or "[FATAL" in line:
                self.errors += 1
                if len(self.first_errors) < 10:
                    self.first_errors.append(line.strip())


class Soak:
    """One run: the editor started, acted on, watched and measured, and the report written."""

    def __init__(self, options, capture, actions: list[dict], picker: Picker | None, tail: dict | None,
                 targets: list[dict], out: pathlib.Path, clock=time.monotonic):
        self.options = options
        self.capture = capture
        self.queue = collections.deque(actions)  # the scenario's or the replay's actions, run first
        self.picker = picker
        self.tail = tail
        self.targets = targets
        self.out = out
        self.clock = clock
        self.started = clock()
        self.wall_start = datetime.datetime.now()
        self.ends = self.started + options.minutes * 60
        if options.stop_at is not None:
            self.ends = min(self.ends, self.started + seconds_until(options.stop_at, self.wall_start))
        self.session = None
        self.window = 0
        self.pointer = None
        self.project = None
        self.launches = 0
        self.count = 0
        self.kept = collections.deque(maxlen=KEPT_ACTIONS)
        self.by_target = collections.Counter()
        self.incidents: list[dict] = []
        self.notes: list[str] = []
        self.metrics: list[dict] = []
        self.frames: list[tuple[float, float]] = []
        self.pictures: list[pathlib.Path] = []
        self.log = LogCounter()
        self.next_metrics = self.started
        self.next_picture = self.started + options.picture_minutes * 60
        self.ended = "the run ended"
        self.stopped = False  # a guard or Ctrl+C ended the run, not its time, its stop or its list
        for folder in ("pictures", "incidents", "logs"):
            (out / folder).mkdir(parents=True, exist_ok=True)
        self.actions_file = (out / "actions.jsonl").open("a", encoding="utf-8")

    def elapsed(self) -> float:
        return self.clock() - self.started

    # The editor --------------------------------------------------------------------------------------------------

    def launch(self) -> None:
        self.launches += 1
        self.log.restart()
        self.session = shots.EditorSession(
            shots.editor_arguments(self.options.editor, self.options.run_root, self.project),
            self.options.run_root / shots.TOOL_FOLDER)
        self.window = self.capture.attach(self.session.process.pid, shots.WINDOW_SIZE, shots.EDITOR_START_SECONDS)
        self.pointer = self.capture.pointer(self.window)
        self.pointer.park()
        self.session.wait_frames(shots.SETTLE_FRAMES, WATCHDOG_SECONDS)
        self.request("editor.layout.reset", {})
        self.session.wait_frames(SETTLE_WAIT_FRAMES, WATCHDOG_SECONDS)

    def shut(self) -> None:
        """Lets go of every button and ends the editor, keeping its log in --out."""
        try:
            if self.pointer is not None:
                self.pointer.let_go()
        finally:
            if self.session is not None:
                self.session.close()
                with contextlib.suppress(OSError):
                    shutil.copyfile(self.session.log_path, self.out / "logs" / f"editor-{self.launches}.log")
                self.log.read(self.session.log_path)
            if self.pointer is not None:
                self.pointer.leave()
            self.session = self.pointer = None

    def request(self, command: str, args: dict) -> dict:
        answer = self.session.request({"id": f"soak:{command}", "cmd": command, "args": args}, WATCHDOG_SECONDS,
                                      self.check)
        if not answer["ok"]:
            self.notes.append(f"{self.stamp()} {command} failed: {shots.failure(answer)}")
        return answer

    def stamp(self) -> str:
        return str(datetime.timedelta(seconds=int(self.elapsed())))

    # Acting --------------------------------------------------------------------------------------------------------

    def check(self) -> None:
        """The pointer's guard, once a dialog window of the editor's own process in front got Escape: the guard takes
        any window in front but the editor's for someone else's, which stops the run, but a dialog the editor opened
        (a file dialog, a message box) is the editor's to close. Someone's input still stops the run first."""
        self.capture.check()
        self.dialogs()
        self.pointer.check()

    def dialogs(self) -> None:
        """Escape to a dialog of the editor's own in front, noted; an incident when it stays."""
        for _ in range(DIALOG_ATTEMPTS):
            dialog = self.capture.editor_dialog(self.window)
            if not dialog:
                return
            self.notes.append(f"{self.stamp()} a dialog window of the editor's own came to the front: Escape")
            self.capture.dismiss(dialog)
            self.session.wait_frames(SETTLE_WAIT_FRAMES, WATCHDOG_SECONDS)
            self.capture.check()
        if self.capture.editor_dialog(self.window):
            raise Incident("dialog", f"a dialog window of the editor's own stayed after {DIALOG_ATTEMPTS} Escapes")

    def step(self, step: dict) -> None:
        do = step["do"]
        if do in ("click", "move", "drag", "text", "key"):
            value = {"click": step.get("at"), "move": step.get("at"), "drag": (step.get("from"), step.get("to")),
                     "text": step.get("text"), "key": step.get("key")}[do]
            if do == "drag":
                value = (tuple(value[0]), tuple(value[1]))
            elif do in ("click", "move"):
                value = tuple(value)
            shots.give_input(shots.Input(do, value, step.get("button", "left"), 0), self.window, self.capture,
                             self.pointer, self.session)
        elif do == "chord":
            *modifiers, name = step["keys"]
            self.pointer.chord(modifiers, name)
        elif do == "wheel":
            self.pointer.move(*step["at"])
            self.session.wait_frames(1, WATCHDOG_SECONDS, self.check)
            self.pointer.wheel(step["notches"])
        elif do == "request":
            self.request(step["cmd"], step.get("args", {}))
        elif do == "picture":
            self.picture(step["name"])
        else:  # wait
            self.session.wait_frames(step["frames"], WATCHDOG_SECONDS, self.check)
            return
        self.session.wait_frames(STEP_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)

    def act(self, action: dict) -> None:
        self.count += 1
        record = {"n": self.count, "at": round(self.elapsed(), 3), **action}
        self.actions_file.write(json.dumps(record) + "\n")
        self.actions_file.flush()
        self.kept.append(record)
        self.by_target[action.get("target", "?")] += 1
        for step in action["steps"]:
            self.check()
            self.step(step)
        # The watchdog: the editor must go on drawing.
        self.session.wait_frames(ACTION_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)
        stats = self.request("profiler.frame_stats", {})
        if stats["ok"] and isinstance((stats.get("result") or {}).get("cpuMs"), (int, float)):
            self.frames.append((self.elapsed(), float(stats["result"]["cpuMs"])))

    def next_action(self) -> dict | None:
        if self.queue:
            return self.queue.popleft()
        if self.tail is not None:  # the scenario's random tail, once its steps ran
            tail, self.tail = self.tail, None
            self.picker = Picker(focused(self.targets, tail.get("focus", [])), self.options.seed)
            self.ends = min(self.ends, self.clock() + tail["minutes"] * 60)
        return self.picker.next() if self.picker is not None else None

    def stop_reason(self) -> str:
        if (self.out / STOP_FILE).exists():
            return f"the {STOP_FILE} file in the output folder stopped it"
        if self.clock() >= self.ends:
            return "it reached its time"
        return ""

    # Watching ------------------------------------------------------------------------------------------------------

    def measure(self) -> None:
        self.log.read(self.session.log_path)
        row = {"seconds": round(self.elapsed(), 1), "launch": self.launches, "actions": self.count}
        try:
            row.update(self.capture.metrics(self.session.process.pid))
        except docs_window.Interrupted:
            raise
        except docs_window.CaptureError as error:
            self.notes.append(f"{self.stamp()} no memory counts: {error}")
        row.update({"warnings": self.log.warnings, "errors": self.log.errors})
        self.metrics.append(row)
        self.next_metrics = self.clock() + METRICS_SECONDS

    def picture(self, reason: str) -> pathlib.Path | None:
        name = f"{int(self.elapsed()):06d}s-{reason}.png"
        try:
            picture = self.capture.capture(self.window, True)
        except docs_window.Interrupted:
            raise
        except docs_window.CaptureError as error:
            self.notes.append(f"{self.stamp()} no picture for {reason}: {error}")
            return None
        path = self.out / "pictures" / name
        docs_window.write_png(path, picture)
        self.pictures.append(path)
        return path

    def incident(self, error: Incident) -> None:
        number = len(self.incidents) + 1
        folder = self.out / "incidents" / f"{number}-{error.kind}"
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "actions.jsonl").write_text("".join(json.dumps(record) + "\n" for record in self.kept),
                                              encoding="utf-8")
        picture = self.picture(f"incident-{number}") if error.kind != "crash" else None
        self.shut()
        log = self.out / "logs" / f"editor-{self.launches}.log"
        with contextlib.suppress(OSError):
            lines = log.read_text(encoding="utf-8", errors="replace").splitlines()[-LOG_TAIL_LINES:]
            (folder / "log-tail.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.incidents.append({"at": self.stamp(), "kind": error.kind, "message": str(error),
                               "folder": folder.relative_to(self.out).as_posix(),
                               "picture": picture.relative_to(self.out).as_posix() if picture else None})

    def classify(self, error: Exception) -> Incident:
        if self.session is not None and self.session.process.poll() is not None:
            return Incident("crash", f"the editor quit (exit code {self.session.process.returncode}): {error}")
        if isinstance(error, shots.SessionError) and "got no answer within" in str(error):  # EditorSession.request
            return Incident("hang", str(error))
        if isinstance(error, shots.SessionError):
            return Incident("crash", str(error))
        return Incident("capture", str(error))

    def run(self) -> int:
        try:
            self.project = stage(self.options.run_root, self.options.project, self.options.editor)
            self.loop()
        except (OSError, ValueError) as error:
            if self.project is not None:
                raise
            self.ended = f"the project could not be staged: {error}"
            self.incidents.append({"at": self.stamp(), "kind": "staging", "message": str(error), "folder": "-"})
        except docs_window.Interrupted as error:
            self.ended = f"a guard stopped it: {error}"
            self.stopped = True
        except KeyboardInterrupt:
            self.ended = "Ctrl+C stopped it"
            self.stopped = True
        finally:
            with contextlib.suppress(Exception):
                self.shut()
            self.actions_file.close()
            left = shots.clear_root(self.options.run_root)
            if left:
                self.notes.append(f"the run root kept {', '.join(left)}")
            write_report(self)
        return 1 if self.incidents or self.stopped else 0

    def loop(self) -> None:
        while True:
            if self.session is None:
                try:
                    self.launch()
                except docs_window.Interrupted:
                    raise
                except Incident as error:  # a dialog of the editor's own that stayed as it started
                    if self.cap(error):
                        return
                    continue
                except (shots.SessionError, docs_window.CaptureError, OSError) as error:
                    if self.cap(Incident("crash", f"the editor did not start: {error}")):
                        return
                    continue
            reason = self.stop_reason()
            if reason:
                self.ended = reason
                return
            action = self.next_action()
            if action is None:
                self.ended = "its listed actions ran out"
                return
            try:
                self.act(action)
                if self.clock() >= self.next_metrics:
                    self.measure()
                if self.clock() >= self.next_picture:
                    self.picture("periodic")
                    self.next_picture = self.clock() + self.options.picture_minutes * 60
            except docs_window.Interrupted:
                raise
            except Incident as error:
                if self.cap(error):
                    return
            except (shots.SessionError, docs_window.CaptureError) as error:
                if self.cap(self.classify(error)):
                    return

    def cap(self, error: Incident) -> bool:
        """Records the incident; whether the run ends, at INCIDENT_CAP."""
        self.incident(error)
        if len(self.incidents) >= INCIDENT_CAP:
            self.ended = f"too many incidents ({INCIDENT_CAP})"
            return True
        return False


def seconds_until(clock_time: datetime.time, now: datetime.datetime) -> float:
    """Seconds from 'now' to the next time the clock shows 'clock_time'."""
    target = datetime.datetime.combine(now.date(), clock_time)
    if target <= now:
        target += datetime.timedelta(days=1)
    return (target - now).total_seconds()


# ---------------------------------------------------------------------------------------------------------------------
# The report

def percentile(values: list[float], fraction: float) -> float:
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(fraction * len(ordered)))]


def slope_per_hour(points: list[tuple[float, float]]) -> float | None:
    """The least-squares slope of (seconds, value) points, per hour; None with fewer than two times."""
    if len({x for x, _ in points}) < 2:
        return None
    mean_x = statistics.fmean(x for x, _ in points)
    mean_y = statistics.fmean(y for _, y in points)
    numerator = sum((x - mean_x) * (y - mean_y) for x, y in points)
    denominator = sum((x - mean_x) ** 2 for x, _ in points)
    return numerator / denominator * 3600


def write_report(soak: Soak) -> None:
    out = soak.out
    if soak.metrics:
        with (out / "metrics.csv").open("w", newline="", encoding="utf-8") as file:
            columns = sorted({name for row in soak.metrics for name in row}, key=lambda name: (name != "seconds", name))
            writer = csv.DictWriter(file, columns)
            writer.writeheader()
            writer.writerows(soak.metrics)
    with (out / "frames.csv").open("w", newline="", encoding="utf-8") as file:
        writer = csv.writer(file)
        writer.writerow(["seconds", "cpuMs"])
        writer.writerows((round(seconds, 3), cpu) for seconds, cpu in soak.frames)
    options = soak.options
    mode = ("replay " + options.replay.name if options.replay else
            "scenario " + options.scenario.name if options.scenario else
            "focus " + ", ".join(options.focus) if options.focus else "random")
    lines = [f"# Editor soak run, {soak.wall_start:%Y-%m-%d %H:%M}", "",
             f"- Editor: {options.editor}",
             f"- Project: {options.project.as_posix()}; mode: {mode}; seed: {options.seed}",
             f"- Ran {soak.stamp()} for {soak.count} action(s) in {soak.launches} launch(es); {soak.ended}.", "",
             "## Actions by target", "", "| Target | Actions |", "|---|---|"]
    lines += [f"| {name} | {count} |" for name, count in sorted(soak.by_target.items())]
    lines += ["", "## Incidents", ""]
    lines += [f"{index}. {item['at']} {item['kind']}: {item['message']} (evidence: {item['folder']})"
              for index, item in enumerate(soak.incidents, start=1)] or ["None."]
    if soak.notes:
        lines += ["", "## Notes", ""] + [f"- {note}" for note in soak.notes]
    lines += ["", "## Memory and handles", ""]
    rows = [row for row in soak.metrics if "privateBytes" in row]
    if rows:
        for name, label in (("privateBytes", "Private bytes"), ("workingSetBytes", "Working set")):
            values = [row[name] / 2 ** 20 for row in rows]
            lines.append(f"- {label}: start {values[0]:.0f} MB, end {values[-1]:.0f} MB, peak {max(values):.0f} MB")
        last = [row for row in rows if row["launch"] == rows[-1]["launch"]]
        slope = slope_per_hour([(row["seconds"], row["privateBytes"] / 2 ** 20) for row in last])
        if slope is not None:
            flag = " (FLAGGED: above " f"{MEMORY_SLOPE_FLAG_MB_PER_HOUR:.0f} MB/h)" \
                if slope > MEMORY_SLOPE_FLAG_MB_PER_HOUR else ""
            lines.append(f"- Private bytes slope over the last launch: {slope:+.1f} MB/h{flag}")
        for name, label in (("handles", "Handles"), ("gdiObjects", "GDI objects"), ("userObjects", "USER objects")):
            values = [row[name] for row in rows]
            lines.append(f"- {label}: start {values[0]}, end {values[-1]}, peak {max(values)}")
    else:
        lines.append("No samples.")
    lines += ["", f"## Frame time (CPU ms per {FRAME_WINDOW_MINUTES} minutes)", "",
              "| Minutes | Frames | p50 | p95 | p99 | max |", "|---|---|---|---|---|---|"]
    windows = collections.defaultdict(list)
    for seconds, cpu in soak.frames:
        windows[int(seconds // (FRAME_WINDOW_MINUTES * 60))].append(cpu)
    for index, values in sorted(windows.items()):
        start = index * FRAME_WINDOW_MINUTES
        lines.append(f"| {start}-{start + FRAME_WINDOW_MINUTES} | {len(values)} | {percentile(values, 0.5):.2f} | "
                     f"{percentile(values, 0.95):.2f} | {percentile(values, 0.99):.2f} | {max(values):.2f} |")
    lines += ["", "## Log", "", f"- Warnings: {soak.log.warnings}; errors: {soak.log.errors}"]
    lines += [f"- `{line}`" for line in soak.log.first_errors]
    lines += ["", "## Pictures", ""]
    lines += [f"- {path.relative_to(out).as_posix()}" for path in soak.pictures] or ["None."]
    (out / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


# ---------------------------------------------------------------------------------------------------------------------
# The command line

def parse_clock(value: str) -> datetime.time:
    try:
        return datetime.datetime.strptime(value, "%H:%M").time()
    except ValueError as error:
        raise argparse.ArgumentTypeError(f"{value!r} is no HH:MM time") from error


def check_options(options, targets: list[dict]) -> tuple[list[dict], Picker | None, dict | None]:
    """The run's first actions, its picker and its scenario's tail, once every option is checked; UsageError."""
    if options.editor is None or not options.editor.is_file():
        raise UsageError(f"no editor at {options.editor}" if options.editor else "pass --editor")
    if options.minutes <= 0:
        raise UsageError("--minutes must be above 0")
    project = options.project if options.project.is_absolute() else ROOT / options.project
    if not (project / "project.json").is_file():
        raise UsageError(f"--project {options.project} holds no project.json")
    options.project = project
    options.out = options.out.absolute()
    if options.out.exists() and any(options.out.iterdir()):
        raise UsageError(f"--out {options.out} is not empty: each run writes a folder of its own")
    if shots.overlaps(options.out, options.run_root.absolute()):
        raise UsageError(f"--out {options.out} and --run-root {options.run_root} overlap, and the run root is emptied")
    protected = [ROOT, options.editor.parent, project]
    for folder in protected:
        if shots.overlaps(options.run_root.absolute(), folder):
            raise UsageError(f"--run-root {options.run_root.absolute()} holds or lies in {folder}, and the run empties "
                             f"it: pick a folder apart from the repository, the editor and the project, such as "
                             f"{DEFAULT_RUN_ROOT}")
    options.run_root = shots.check_run_root(options.run_root, shots.user_names(), protected)
    focus = [name for value in options.focus for name in value.split(",") if name]
    options.focus = focus
    if options.replay is not None:
        if focus or options.scenario:
            raise UsageError("--replay runs its file's actions alone, without --focus or --scenario")
        return load_replay(options.replay), None, None
    if options.scenario is not None:
        if focus:
            raise UsageError("--focus and --scenario do not go together: a scenario's tail names its own focus")
        actions, tail = load_scenario(options.scenario, targets)
        return actions, None, tail  # without a tail the run ends with the scenario's steps
    return [], Picker(focused(targets, focus), options.seed), None


def main(argv: list[str] | None = None, capture=None, clock=time.monotonic) -> int:
    """The command line. 'capture' stands in for docs_window.WindowsCapture in the tests."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--editor", type=pathlib.Path, help="the conjure_editor to soak")
    parser.add_argument("--minutes", type=float, default=60.0, help="how long the run lasts (default 60)")
    parser.add_argument("--seed", type=int, default=None, help="the picker's seed (default: from the clock)")
    parser.add_argument("--project", type=pathlib.Path, default=DEFAULT_PROJECT, help="the project, copied first")
    parser.add_argument("--focus", action="append", default=[], help="areas of the layout map to act on")
    parser.add_argument("--scenario", type=pathlib.Path, help="a scenario file of steps to run first")
    parser.add_argument("--replay", type=pathlib.Path, help="an actions.jsonl to run again")
    parser.add_argument("--out", type=pathlib.Path, help="the run's report folder (default build/soak/<time>)")
    parser.add_argument("--run-root", type=pathlib.Path, default=DEFAULT_RUN_ROOT,
                        help=f"the folder the project is copied to, emptied at the end (default {DEFAULT_RUN_ROOT})")
    parser.add_argument("--stop-at", type=parse_clock, help="the clock time the run ends at, HH:MM")
    parser.add_argument("--picture-minutes", type=float, default=DEFAULT_PICTURE_MINUTES,
                        help=f"minutes between pictures (default {DEFAULT_PICTURE_MINUTES:.0f})")
    parser.add_argument("--layout", type=pathlib.Path, default=LAYOUT_FILE, help=argparse.SUPPRESS)
    parser.add_argument("--areas", action="store_true", help="list the layout map's areas and stop")
    options = parser.parse_args(argv)
    if options.seed is None:
        options.seed = int(time.time())
    if options.out is None:
        options.out = DEFAULT_OUT / datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    owned = None
    try:
        targets = load_layout(options.layout)
        if options.areas:
            print("\n".join(areas(targets)))
            return 0
        actions, picker, tail = check_options(options, targets)
        if capture is None:
            if os.name != "nt":
                raise UsageError("the soak driver needs Windows, whose input and capture it uses")
            capture = owned = shots.start_capture()
    except (UsageError, docs_window.CaptureError) as error:
        print(f"editor_soak: {error}", file=sys.stderr)
        return 2
    options.out.mkdir(parents=True, exist_ok=True)
    print(f"editor_soak: seed {options.seed}; the report goes to {options.out}; a file named {STOP_FILE} there "
          "stops the run", flush=True)
    with contextlib.ExitStack() as stack:
        if owned is not None:
            stack.callback(owned.close)
            for warning in stack.enter_context(docs_window.kept_awake()):
                print(f"editor_soak: {warning}")
        soak = Soak(options, capture, actions, picker, tail, targets, options.out, clock)
        code = soak.run()
    print(f"editor_soak: {soak.ended}; {soak.count} actions, {len(soak.incidents)} incident(s); "
          f"{options.out / 'report.md'}")
    return code


if __name__ == "__main__":
    sys.exit(main())
