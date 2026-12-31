#!/usr/bin/env python3
"""Soak tests the windowed editor through the real mouse and keyboard: the driver of the editor's interactive and stress
checks (docs/design/08_testing.md 7.5). Tooling outside the engine (AGENTS.md rule 12): it drives the editor through
its protocol and the operating system's input and adds no engine or editor code.

    python tools/editor_soak.py --editor <conjure_editor> [--minutes N] [--seed S] [--focus AREA[,AREA]]
        [--scenario FILE] [--replay actions.jsonl] [--project samples/<x>] [--out FOLDER] [--run-root FOLDER]
        [--stop-at HH:MM] [--picture-minutes M]
    python tools/editor_soak.py --areas          the layout map's areas, which --focus names

The editor starts as tools/docs_screenshots.py starts it (its EditorSession, run root and staging, the window placed
with a WINDOW_SIZE client area at 100 % scale, a fresh user configuration), on a copy of the project in the run root:
every file the run makes, saved scenes included, stays in the run root, which is emptied when the run ends. The run
root may neither hold nor lie in the repository, the editor's folder, the project or --out. The copy's scenes lose the
scripts of OUTSIDE_SCRIPTS' entities, which reach outside the editor at Play (feature_test's InputProbe writes the
clipboard), since a soak presses Play over and over.

What it does comes from the layout map (LAYOUT_FILE): hand-measured window points of the default layout
(editor.layout.reset), since the editor cannot say where a panel is and no command is added for tests. Each target of
the map names its area and its kind (a menu and its items, table rows with their context menu, fields, a scene view,
dock tabs, splitters, keys). A picker seeded with --seed chooses weighted actions on the targets: clicks, menus (an
item, or left open), rows and their context menus, typed fields, scrubbed numbers, clicks, Alt + left-button orbits
and wheel turns in the scene view (no flying), gizmo drags (select, F, drag near the centre), dock tab and splitter
drags, and key chords (undo, redo, save, play and stop, the gizmo's keys, Delete, F). Menu items that leave the run
(Quit, New project, Open project, Recent projects, Show Start Screen) or that reach outside it (Import, Export) are
marked "avoid" in the map and never chosen; a row's context menu holds only the items every row's menu has in the same
place, and one that the map only opens ("opensMenu": an asset row's, whose items open Windows' Explorer or write the
user's clipboard) has none of them pressed. An item that opens a dialog is closed with Escapes, never typed into. Typed
text never holds a path, and no chord copies, cuts or pastes (clipboard_chord). --focus keeps the targets of the areas
it names ("menu" names every menu: area, "dock" every dock: area) and refuses an unknown one before the editor starts.

--scenario runs a list of entries first, each built by the driver into one action from names of the map, never from raw
points (a raw point could land on a menu the driver did not open, or on a panel a drag moved): "click" a target's point
or row, a menu's item through its title (and its submenu's parent) or a row's context item through its row's right click
("toolbar:play", "toolbar:play#2", "hierarchy:rows#3", "menu:File/Save scene", "hierarchy:rows#3/Duplicate"), with
"button" right for a context menu; "open" a menu, a submenu (by one of its items) or a row's context menu, clicking
nothing in it; "move"; "drag" from a point of a drag, splitter, scrub or gizmo target to a name or {"target": name,
"offset": [dx, dy]}; "text" "into" a field, which its click opens and Enter ends; "key" and "chord" ("at" a name first),
never a key of FOCUS_KEYS (Enter, Space, the arrows, Tab, Home and End press, or move the focus or a list's cursor in,
whatever has the keyboard's focus) and no chord that ends in one of them or in Escape; "wheel" "at" a view (a panel's
scroll would outlast the layout's reset); "shot", "cmd", "waitFrames", and "repeat" groups (an action per repetition).
The optional "tail" runs random actions in its own focus for its minutes. MAP_CHECK_FILE is the scenario of a new or
changed map's first run, and of a desktop the driver has not run on: it opens every menu and context menu and takes
their pictures, clicking no item, so the map's points are seen to land where it says before a random run clicks them.

Every action goes to actions.jsonl in --out before it runs, with the launch of the editor it ran in, how it was made
(the picker's seed, focus and index, or the scenario's entry) and the lines' format (ACTIONS_FORMAT). --replay builds
each again from that and the current map, refuses a line that does not say how it was made, whose steps differ from what
it builds (the map changed since the run, or the line was edited) or whose format is not this driver's (its steps ran
otherwise), and runs them, starting the editor again where its run did. So a scenario or a replay runs only actions the
driver builds itself. After every action, a picker's, a scenario's or a replay's, and between the entries of a repeat
group, the driver normalises: it closes what may be open (close_menus: the rest point, then Escape twice, which also
closes Preferences and Project Settings, windows that belong to no layout) and resets the layout (editor.layout.reset
closes every panel the default layout does not show, such as the Themes panel, which floats, and brings each region's
default tab to the front again; refused, it is an incident that ends the run). So no list says which steps open or move
what, and each action starts with nothing open and every dock, open panel and front tab where the map measured them.
What lies inside a panel is not reset: a tree's expanded rows, a list's scroll, a collapsed section and the selection
stay as earlier actions left them, so a panel's points name whatever lies there by then. Avoided items stay avoided by
name, and everything stays inside the editor. Before every Escape key of a step (a chord ends in none) the driver moves
to REST_POINT and lets the editor draw a frame, since a hovered submenu row opens again at once and a posted key comes
before a move the editor has not yet seen.

So, by construction, a scenario cannot: click a widget the map does not name and measure (a new widget gets a target,
and the map check's pictures, first); work a widget from the keyboard (no key of FOCUS_KEYS but the Enter that ends a
field's text); carry an open menu, a hover state or half-typed text from one entry to the next (normalise follows each);
keep docks, panels or tabs where a drag or a click left them; or replay a run made under another map or another format
(its lines no longer build the same steps, or say another format).

The guards are docs_window's: the run stops at once, letting go of every button, once anyone else uses the mouse or
keyboard, moves the pointer, or brings another window to the front or over the editor; a stop that only saw the
editor end (its process or its window gone, and nobody's input) is a crash. A dialog window of the editor's own
process gets Escape alone, noted in the report, every DIALOG_ESCAPE_SECONDS; one that stays DIALOG_ATTEMPTS Escapes,
or comes while a button is held, is an incident. The guard sends the editor nothing, since it runs while a request
waits for its answer. Before each step and each start of the editor the run ends at --minutes (60 by default, none
when --stop-at alone is given), at --stop-at, when a file named STOP_FILE appears in --out, or on Ctrl+C; the report
says which, and is written however it ends. Every wait is bounded and guarded: after each action the editor must draw
ACTION_WAIT_FRAMES frames within WATCHDOG_SECONDS, and with a button held each frame within HELD_WAIT_SECONDS. A hang, a
held button with no frame, a crash or a failed capture is an incident, which lets go of every button first, keeps this
editor's last KEPT_ACTIONS actions, the log's tail and a picture (none of an editor that crashed or that Windows takes
for hung), then starts the editor again on the same project copy, up to INCIDENT_CAP incidents. A refused layout reset
is an incident that ends the run, since the map's points may then name other widgets. Every METRICS_SECONDS metrics.csv
gets the editor's working set, private bytes, handles and GDI and USER objects, the live entities the last action's
profiler.frame_stats counted (during Play, what the game made too: memory is read against the scene's growth), and the
log's new warnings and errors; after each action frames.csv gets profiler.frame_stats' frame times. A picture is taken
every --picture-minutes (MIN_PICTURE_MINUTES or more) and at each incident, each file numbered so none overwrites
another. report.md sums it up: the seed, the time, the actions by target, the incidents, memory at the start, end and
peak with its slope per hour, the live entities, frame times per FRAME_WINDOW_MINUTES, handle growth, log counts and the
pictures.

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
import math
import os
import pathlib
import random
import shutil
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import docs_screenshots as shots  # noqa: E402
import project_file  # noqa: E402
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
# After every action: the watchdog's frames, which also let the layout's reset settle (the editor brings the default
# tabs to the front over up to 8 frames, editor_workspace_layout.cpp DEFAULT_TABS_FRAMES).
ACTION_WAIT_FRAMES = 20
STEP_WAIT_FRAMES = 4  # between the steps of one action, as a menu opening before its item is clicked
SETTLE_WAIT_FRAMES = 30  # after the launch's layout reset and a gizmo's focus (F), before the next step
WATCHDOG_SECONDS = 30.0
INCIDENT_CAP = 5
KEPT_ACTIONS = 20
LOG_TAIL_LINES = 60
DIALOG_ATTEMPTS = 3
DIALOG_ESCAPE_SECONDS = 2.0  # between the Escapes a dialog of the editor's own gets
GONE_SECONDS = 1.0  # how long a guard's stop waits to see whether the editor ended under it
METRICS_SECONDS = 10.0
DEFAULT_MINUTES = 60.0
DEFAULT_PICTURE_MINUTES = 15.0
FRAME_WINDOW_MINUTES = 10
MEMORY_SLOPE_FLAG_MB_PER_HOUR = 50.0
# The menu bar's empty part, right of the scene's name: the pointer rests there, and the editor draws a frame, before
# every Escape key, since a hovered submenu row opens again at once (the editor's kit popups).
REST_POINT = (1200, 13)
# What a field gets typed: numbers of every size and sign, words and other scripts. Never a path: no separator, colon
# or "..", so no save can be pointed out of the project.
TEXTS = ("0", "1", "-1", "0.5", "2.5", "-3.75", "10", "100", "1000", "1e6", "-1e-6", "999999999", "abc", "Soak",
         "Rock_01", "x", "a b c", "NaN", "\u00c6\u00d8\u00c5", "\U0001f600")
WEIGHTS = {"click": 3.0, "menu": 2.0, "rows": 3.0, "field": 2.0, "scrub": 1.5, "view": 3.0, "gizmo": 1.5, "drag": 0.5,
           "splitter": 0.5, "keys": 1.5}
CONTEXT_CHANCE = 0.35  # how often a rows action opens the row's context menu
ESCAPE_CHANCE = 0.2  # how often a menu or context menu is left open, for normalise to close, instead of an item
# What an action's steps do (actions.jsonl's "do") and the keys each takes besides "do".
STEP_KEYS = {"click": {"at", "button"}, "move": {"at", "button"}, "drag": {"from", "to", "button", "alt"},
             "text": {"text"}, "key": {"key"}, "chord": {"keys"}, "wheel": {"at", "notches"},
             "request": {"cmd", "args"}, "picture": {"name"}, "wait": {"frames"}}
# The only requests a run sends, a scenario's and a replay's too: none opens, imports, exports, saves, quits or
# writes outside the editor's frame.
ALLOWED_REQUESTS = ("editor.layout.reset", "editor.state", "profiler.frame_stats")
PATH_CHARACTERS = ("/", "\\", ":")  # typed text holds none of them, nor "..", so it never names a path
MAX_WAIT_FRAMES = 600  # 10 s of frames: a longer wait is no step of a soak
MAX_NOTCHES = 10
MAX_REPEAT = 1000
# Repeat groups inside one another, and how deep an entry's values may nest: a group is two levels (its object and its
# steps), the deepest other entry four (a drag's end, {"target", "offset": [dx, dy]}, in its list in the entry).
# Measured without recursion before anything recurses on an entry, so a deeper one is refused, never a RecursionError.
MAX_REPEAT_DEPTH = 10
MAX_ENTRY_DEPTH = 2 * MAX_REPEAT_DEPTH + 4
# actions.jsonl's format: it changes whenever the driver would run a line's steps otherwise, so that a replay never
# runs a line the way its run did not. 2: normalise after every action and between a group's entries, and a drawn frame
# at the rest point before every Escape key (1, without "format": close_menus alone, Escape without the frame).
ACTIONS_FORMAT = 2
MAX_ACTION_STEPS = 10000
# How far a view's rectangle keeps from a menu's title and from a point of a target that opens a popup, since a click
# lands anywhere in it (the map's check): half the widest title's box across (Window's, x 254 to 320) and half the
# menu bar's height.
OPENER_REACH = (34, 13)
MIN_PICTURE_MINUTES = 1.0  # a picture is a whole-window PNG: no more than one a minute


UsageError = shots.UsageError  # one kind of usage error, the run root's check included


class Incident(Exception):
    """The editor hung, quit, or could not be followed: 'kind' is hang, hold (no frame while a button was held),
    crash, capture, dialog or reset (the editor refused editor.layout.reset). One that 'ends' ends the run: after a
    refused reset the map's points may name other widgets than it measured."""

    def __init__(self, kind: str, message: str, ends: bool = False):
        super().__init__(message)
        self.kind = kind
        self.ends = ends


# ---------------------------------------------------------------------------------------------------------------------
# The layout map

def load_layout(path: pathlib.Path) -> list[dict]:
    """The map's targets, checked: UsageError naming each problem."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, RecursionError) as error:  # ValueError: bad JSON, or a number past int()'s digits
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
        problems += [f"{where}: the chord {chord} is one Windows takes itself" for chord in target.get("chords", [])
                     if chord and docs_window.system_chord(chord[:-1], chord[-1])]
        problems += [f"{where}: the chord {chord} copies, cuts or pastes with the user's clipboard"
                     for chord in target.get("chords", []) if chord and clipboard_chord(chord)]
        problems += [f"{where}: the chord {chord} ends in {chord[-1]}, which presses, moves the keyboard's focus or "
                     "closes what is open" for chord in target.get("chords", [])
                     if chord and chord[-1] in CHORD_LAST_REFUSED]
        entries = target.get("items", []) + target.get("context", [])
        thens = [target.get("then")] + [entry.get("then") for entry in entries]
        problems += [f"{where}: then must be escape, not {then!r}" for then in thens if then not in (None, "escape")]
        if target.get("context"):
            problems += menu_problems(target, where)
        if "opensMenu" in target and (target.get("kind") != "rows" or target.get("context")):
            problems.append(f"{where}: opensMenu is for a rows target whose menu's items the map does not list")
    if not problems:
        # A click in a view lands anywhere in its rectangle, so none may come near what a press there opens.
        openers = [point for target in data["targets"] for point in opener_points(target)]
        for target in data["targets"]:
            if "rect" in target:
                x, y, width, height = target["rect"]
                problems += [f"target {target['name']}: its rect {target['rect']} reaches {list(point)}, which opens a "
                             "menu or a popup when pressed" for point in openers
                             if x - OPENER_REACH[0] <= point[0] < x + width + OPENER_REACH[0]
                             and y - OPENER_REACH[1] <= point[1] < y + height + OPENER_REACH[1]]
    if problems:
        raise UsageError(f"the layout map {path} is wrong: " + "; ".join(problems))
    return data["targets"]


def menu_problems(target: dict, where: str) -> list[str]:
    """A rows target's context menu gives the size of the largest menu its rows open ("menu": [width, height] right of
    and below the pointer), which holds every item the map lists, and every row has that room inside the window: there
    the menu opens below and right of the pointer, where the map measures its offsets."""
    menu = target.get("menu")
    if not isinstance(menu, list) or len(menu) != 2 \
            or not all(isinstance(size, int) and not isinstance(size, bool) and size > 0 for size in menu):
        return [f"{where}: a context menu gives its largest size, \"menu\": [width, height] in whole pixels"]
    problems = []
    for item in target["context"]:
        offset = item.get("offset") if isinstance(item, dict) else None
        if not isinstance(offset, list) or len(offset) != 2 \
                or any(isinstance(number, bool) or not isinstance(number, int) for number in offset):
            problems.append(f"{where}: a context item is {{\"label\", \"offset\": [dx, dy]}} in whole pixels")
        elif not (0 < offset[0] < menu[0] and 0 < offset[1] < menu[1]):
            problems.append(f"{where}: the item {item.get('label')} at {offset} lies outside the menu's {menu}")
    if "pitch" in target:
        rows = [row_point(target, number) for number in range(target["count"])]
        problems += [f"{where}: the row at {row} is too near the window's edge for its {menu} context menu to open "
                     "below and right of the pointer, where the map measures it" for row in rows
                     if row[0] + menu[0] > shots.WINDOW_SIZE[0] or row[1] + menu[1] > shots.WINDOW_SIZE[1]]
    return problems


def clipboard_chord(keys: list[str]) -> bool:
    """Whether a chord copies, cuts or pastes in a text field (ImGui's InputText: Ctrl+C, Ctrl+X, Ctrl+V, and Shift+
    Delete, which cuts): the user's clipboard is theirs, which is why an asset row's menu is only opened."""
    *modifiers, last = keys
    return ("ctrl" in modifiers and last in ("c", "x", "v")) or ("shift" in modifiers and last == "delete")


def opener_points(target: dict) -> list[tuple[int, int]]:
    """The points where a press opens a menu or a popup outside any open one: a menu's title, and the points of a
    target that opens a popup ("then")."""
    if target.get("kind") == "menu":
        return [tuple(target["at"])]
    return [tuple(point) for point in target.get("points", [])] if target.get("then") else []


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


def close_menus() -> list[dict]:
    """Moves to the empty menu bar, then Escape twice: a submenu, then its menu."""
    return [{"do": "move", "at": list(REST_POINT)}, key("escape"), key("escape")]


def normalise() -> list[dict]:
    """What follows every action (Soak.act) and every entry of a repeat group, so that the next finds nothing open
    (close_menus) and the default layout. editor.layout.reset puts every dock back, closes every panel the default
    layout does not show (a floating Themes panel, the Profiler) and brings each region's default tab to the front, over
    the frames ACTION_WAIT_FRAMES gives it. No list of the steps that open or move something is needed: whatever a step
    did to the docks, panels and tabs, the reset undoes. What a panel holds (expanded rows, scroll, a collapsed section,
    the selection) it does not."""
    return [*close_menus(), {"do": "request", "cmd": "editor.layout.reset", "args": {}}]


def escape_unknown() -> list[dict]:
    """What closes a popup or dialog the map does not know: two Escapes, since ImGui's first Escape may only end the
    edit of a text field it opened with (NavUpdateCancelRequest clears the active item before it closes a popup)."""
    return [wait(STEP_WAIT_FRAMES), key("escape"), key("escape")]


def enter() -> list[dict]:
    """Enter, which ends a field's edit, then what closes whatever else it may have pressed: a button the keyboard's
    focus was on, had the click missed the field."""
    return [key("enter"), *escape_unknown()]


def typed(rng: random.Random) -> list[dict]:
    return [{"do": "text", "text": rng.choice(TEXTS)}, *enter()]


def then_steps(then: str | None) -> list[dict]:
    """What follows a click that opens something (a popup, a dialog, a name's dialog): the Escapes of a level the map
    does not know. Nothing is typed into what an item opened, since the item may have been disabled (Save scene as
    during Play) and its menu still open, where Enter or a letter could reach another item."""
    return escape_unknown() if then == "escape" else []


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
        return steps  # left open: the action's normalise closes it
    item = rng.choice(items)
    if "sub" in item:
        steps += [{"do": "move", "at": item["at"]}, wait(STEP_WAIT_FRAMES), click(item["sub"])]
    else:
        steps.append(click(item["at"]))
    return steps + then_steps(item.get("then"))


def rows_steps(rng: random.Random, target: dict) -> list[dict]:
    point = row_point(target, rng.randrange(target["count"]))
    items = [item for item in target.get("context", []) if not item.get("avoid")]
    if not (items or target.get("opensMenu")) or rng.random() >= CONTEXT_CHANCE:
        return [click(point)]
    steps = [click(point, "right"), wait(STEP_WAIT_FRAMES)]
    if not items or rng.random() < ESCAPE_CHANCE:
        return steps  # left open: the action's normalise closes it
    item = rng.choice(items)
    steps.append(click([point[0] + item["offset"][0], point[1] + item["offset"][1]]))
    return steps + then_steps(item.get("then"))  # a disabled item leaves the menu open, for normalise to close


def field_steps(rng: random.Random, target: dict) -> list[dict]:
    point = rng.choice(target["points"])
    steps = [click(point), wait(STEP_WAIT_FRAMES), *typed(rng)]
    if target.get("clear"):  # a filter: emptied again, so the rows it hides come back
        steps += [wait(STEP_WAIT_FRAMES), click(point), {"do": "chord", "keys": ["ctrl", "a"]}, key("backspace"),
                  *enter()]
    return steps


def view_steps(rng: random.Random, target: dict) -> list[dict]:
    rect = target["rect"]
    point = [rng.randrange(rect[0], rect[0] + rect[2]), rng.randrange(rect[1], rect[1] + rect[3])]
    roll = rng.random()
    if roll < 0.4:
        return [click(point)]
    if roll < 0.75:
        to = in_rect(rect, [point[0] + rng.randint(-300, 300), point[1] + rng.randint(-200, 200)])
        return [{"do": "drag", "from": point, "to": to, "button": "left", "alt": True}]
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
    return [{"do": "drag", "from": target["from"], "to": rng.choice(target["to"]), "button": "left"}]


def splitter_steps(rng: random.Random, target: dict) -> list[dict]:
    x, y, axis = rng.choice(target["points"])
    reach = rng.choice((-1, 1)) * rng.randint(20, target["reach"])
    to = in_rect(WINDOW_RECT, [x + reach, y] if axis == "x" else [x, y + reach])
    return [{"do": "drag", "from": [x, y], "to": to, "button": "left"}]


def keys_steps(rng: random.Random, target: dict) -> list[dict]:
    steps = [{"do": "move", "at": target["hover"]}] if "hover" in target else []
    return steps + [{"do": "chord", "keys": list(rng.choice(target["chords"]))}]


def click_steps(rng: random.Random, target: dict) -> list[dict]:
    return [click(rng.choice(target["points"]))] + then_steps(target.get("then"))


def scrub_steps(rng: random.Random, target: dict) -> list[dict]:
    point = rng.choice(target["points"])
    to = in_rect(WINDOW_RECT, [point[0] + rng.choice((-1, 1)) * rng.randint(10, target["reach"]), point[1]])
    return [{"do": "drag", "from": point, "to": to, "button": "left"}]


STEPS = {"click": click_steps, "menu": menu_steps, "rows": rows_steps, "field": field_steps, "scrub": scrub_steps,
         "view": view_steps, "gizmo": gizmo_steps, "drag": drag_steps, "splitter": splitter_steps,
         "keys": keys_steps}


class Picker:
    """Seeded, weighted actions on the targets of the areas 'focus' names (all of them without one). Each action says
    how it was made, its seed, focus and index, so that a replay builds it again."""

    def __init__(self, targets: list[dict], seed: int, focus: list[str] | tuple = ()):
        self.focus = list(focus)
        self.targets = focused(targets, self.focus)
        if not self.targets:
            raise UsageError("no target to act on")
        self.weights = [target.get("weight", WEIGHTS[target["kind"]]) for target in self.targets]
        self.seed = seed
        self.rng = random.Random(seed)
        self.count = 0

    def next(self) -> dict:
        target = self.rng.choices(self.targets, self.weights)[0]
        made = {"by": "picker", "focus": list(self.focus), "seed": self.seed, "index": self.count}
        self.count += 1
        return {"target": target["name"], "area": target["area"], "made": made,
                "steps": STEPS[target["kind"]](self.rng, target)}


# ---------------------------------------------------------------------------------------------------------------------
# Scenarios and replays: actions the driver builds itself from names of the map, never steps as a file gives them

# A scenario's entries: the kinds, in the order an entry's kind is found, and the keys each takes.
SCENARIO_KEYS = {"click": {"click", "button", "shot", "waitFrames"}, "open": {"open", "shot", "waitFrames"},
                 "move": {"move", "shot", "waitFrames"}, "drag": {"drag", "button", "waitFrames"},
                 "text": {"text", "into", "shot", "waitFrames"}, "key": {"key", "waitFrames"},
                 "chord": {"chord", "at", "waitFrames"}, "wheel": {"wheel", "at", "waitFrames"},
                 "shot": {"shot"}, "cmd": {"cmd", "args"}, "repeat": {"repeat", "steps"},
                 "waitFrames": {"waitFrames"}}
SCENARIO_KINDS = tuple(SCENARIO_KEYS)
DRAG_STARTS = ("drag", "splitter", "scrub", "gizmo")  # the kinds of target a drag may start from
# Keys that press, or move the keyboard's focus or a list's cursor (and its scroll) in, whatever has the focus. A
# scenario gives Enter only at the end of a field's text ("text" with "into"), whose click put the focus in the field,
# and none of the others. No step of a run presses another of them, and no chord ends in one of them or in Escape
# (step_problem; the map's check for the picker's chords).
FOCUS_KEYS = ("enter", "space", "up", "down", "left", "right", "tab", "home", "end")
CHORD_LAST_REFUSED = (*FOCUS_KEYS, "escape")
MAX_INDEX_DIGITS = 6  # a name's "#n": no map has a million rows, and int() refuses a number of 4,300 digits or more
MAX_REPLAY_INDEX = 1_000_000  # a picker's actions a replay builds again to reach one: a day's run is about 100,000


def resolve(value, targets: dict, where: str, problems: list[str], end: bool = False) -> dict | None:
    """What a name of the map names: {"target", "item" (a menu's or a row's context item, else None), "row" (the row's
    point for rows, else None), "point"}. A name is "name" (its first point or row), "name#n" (its n-th), "menu:X/Item"
    or "rows/Item" ("rows#n/Item" on the n-th row); a drag target's points are its "from", or as a drag's 'end' its
    measured "to" points. A raw [x, y], a name the map lacks and an item it avoids are problems (None then): a raw point
    could land on a menu the driver did not open, or on a panel the layout moved."""
    if not isinstance(value, str):
        problems.append(f"{where}: {value!r} is no name of the layout map; a scenario names every point it reaches")
        return None
    named_part, _, label = value.partition("/")
    name, numbered, index = named_part.partition("#")
    target = targets.get(name)
    if target is None or (numbered and not (index.isascii() and index.isdigit() and len(index) <= MAX_INDEX_DIGITS)):
        problems.append(f"{where}: {value!r} names no point of the layout map")
        return None
    number = int(index) if index else 1
    if label:
        entries = [entry for entry in target.get("items", []) + target.get("context", []) if entry["label"] == label]
        if not entries:
            problems.append(f"{where}: {value!r} names no item of the layout map")
            return None
        item = entries[0]
        if item.get("avoid"):
            problems.append(f"{where}: {value!r} is an item the map avoids")
            return None
        if "offset" not in item:
            if numbered:
                problems.append(f"{where}: {value!r} numbers a menu's item, which has one place")
                return None
            return {"target": target, "item": item, "row": None, "point": list(item.get("sub", item["at"]))}
        if not 0 < number <= target["count"]:
            problems.append(f"{where}: {value!r} names no row of the layout map")
            return None
        row = row_point(target, number - 1)
        return {"target": target, "item": item, "row": row,
                "point": [row[0] + item["offset"][0], row[1] + item["offset"][1]]}
    if "pitch" in target:
        found = [row_point(target, row) for row in range(target["count"])]
    elif end and target["kind"] == "drag":
        found = target["to"]
    elif "rect" in target:  # a view: its centre, and any point of it opens nothing (the map's check)
        x, y, width, height = target["rect"]
        found = [[x + width // 2, y + height // 2]]
    else:
        found = target.get("points") or [target.get("at") or target.get("from") or target.get("center")
                                          or target.get("hover")]
    if not 0 < number <= len(found) or found[number - 1] is None:
        problems.append(f"{where}: {value!r} names no point of the layout map")
        return None
    point = list(found[number - 1][:2])  # a splitter's point carries its axis
    return {"target": target, "item": None, "row": point if "pitch" in target else None, "point": point}


def drag_end(value, targets: dict, where: str, problems: list[str]) -> list[int] | None:
    """Where a drag ends: a name, or {"target": name, "offset": [dx, dy]}. Only a drag's end takes an offset: its
    start names a point that opens nothing, so its release presses nothing."""
    offset = [0, 0]
    if isinstance(value, dict):
        offset = value.get("offset", [0, 0])
        value = value.get("target")
        if not isinstance(offset, list) or len(offset) != 2 \
                or any(isinstance(number, bool) or not isinstance(number, int) for number in offset):
            problems.append(f"{where}: an offset is [dx, dy] in whole pixels")
            return None
    found = resolve(value, targets, where, problems, end=True)
    return None if found is None else [found["point"][0] + offset[0], found["point"][1] + offset[1]]


def click_entry(entry: dict, targets: dict, where: str, problems: list[str]) -> list[dict]:
    """A click on a target's point or row, or on an item through what opens it: a menu's title (and its submenu's
    parent), or a row's context menu."""
    found = resolve(entry["click"], targets, where, problems)
    if found is None:
        return []
    target, item, button = found["target"], found["item"], entry.get("button", "left")
    shot = [{"do": "picture", "name": entry["shot"]}] if "shot" in entry else []
    after = [wait(entry.get("waitFrames", shots.DEFAULT_INPUT_WAIT_FRAMES))]
    if item is None:
        closing = then_steps(target.get("then")) if button == "left" else []
        return [click(found["point"], button), *after, *shot, *closing]
    if button != "left":
        problems.append(f"{where}: an item is clicked with the left button")
        return []
    if found["row"] is not None:  # a row's context item: a disabled one leaves the menu open, for normalise to close
        return [click(found["row"], "right"), wait(STEP_WAIT_FRAMES), click(found["point"]), *after, *shot,
                *then_steps(item.get("then"))]
    steps = [click(target["at"]), wait(STEP_WAIT_FRAMES)]
    if "sub" in item:
        steps += [{"do": "move", "at": list(item["at"])}, wait(STEP_WAIT_FRAMES)]
    steps += [click(found["point"]), *after, *shot, *then_steps(item.get("then"))]
    return steps


def open_entry(entry: dict, targets: dict, where: str, problems: list[str]) -> list[dict]:
    """Opens a menu, a submenu (named by one of its items) or a row's context menu, and clicks nothing in it."""
    found = resolve(entry["open"], targets, where, problems)
    if found is None:
        return []
    target, item = found["target"], found["item"]
    if target["kind"] == "menu" and (item is None or "sub" in item):
        steps = [click(target["at"]), wait(STEP_WAIT_FRAMES)]
        if item is not None:
            steps += [{"do": "move", "at": list(item["at"])}, wait(STEP_WAIT_FRAMES)]
    elif (target.get("context") or target.get("opensMenu")) and item is None:
        steps = [click(found["row"], "right"), wait(STEP_WAIT_FRAMES)]
    else:
        problems.append(f"{where}: open names a menu, an item of a submenu (to open the submenu) or a row with a "
                        "context menu")
        return []
    steps.append(wait(entry.get("waitFrames", shots.DEFAULT_INPUT_WAIT_FRAMES)))
    return steps + ([{"do": "picture", "name": entry["shot"]}] if "shot" in entry else [])


def other_entry(kind: str, entry: dict, targets: dict, where: str, problems: list[str]) -> list[dict]:
    """A move, a drag, a field's text, a key, a chord or a wheel turn, each at named points."""
    after = [wait(entry.get("waitFrames", shots.DEFAULT_INPUT_WAIT_FRAMES))]
    shot = [{"do": "picture", "name": entry["shot"]}] if "shot" in entry else []
    point = None
    if kind == "wheel" and "at" not in entry:
        problems.append(f"{where}: a wheel turn names where it turns, with at")
        return []
    if kind in ("move", "wheel") or (kind == "chord" and "at" in entry):
        found = resolve(entry.get("move" if kind == "move" else "at"), targets, where, problems)
        if found is None:
            return []
        if found["item"] is not None:
            problems.append(f"{where}: a {kind} names a target's point, not an item: items are reached by clicking")
            return []
        if kind == "wheel" and found["target"]["kind"] != "view":
            problems.append(f"{where}: a wheel turn goes only over a view of the map: a panel's scroll would outlast "
                            "the layout's reset")
            return []
        point = found["point"]
    if kind == "move":
        return [{"do": "move", "at": point}, *after, *shot]
    if kind == "wheel":
        return [{"do": "wheel", "at": point, "notches": entry["wheel"]}, *after]
    if kind in ("key", "chord"):
        keys = entry["chord"] if kind == "chord" else [entry["key"]]
        if isinstance(keys, list) and keys and named(keys[-1], FOCUS_KEYS):
            problems.append(f"{where}: {keys[-1]} presses or moves to whatever has the keyboard's focus, so a "
                            "scenario gives it only in a field's text (text with into)")
            return []
        if kind == "key":
            return [key(entry["key"]), *after]
        return [*([{"do": "move", "at": point}] if point else []), {"do": "chord", "keys": entry["chord"]}, *after]
    if kind == "text":
        found = resolve(entry["into"], targets, where, problems) if "into" in entry else None
        if found is None and "into" in entry:
            return []
        if found is None or found["target"]["kind"] != "field" or found["item"] is not None:
            problems.append(f"{where}: text goes only into a field of the map, which into names")
            return []
        point = found["point"]
        steps = [click(point), wait(STEP_WAIT_FRAMES), {"do": "text", "text": entry["text"]}, *enter(), *after,
                 *shot]
        if found["target"].get("clear"):  # a filter: emptied again, so the rows it hides come back
            steps += [click(point), {"do": "chord", "keys": ["ctrl", "a"]}, key("backspace"), *enter()]
        return steps
    # A drag starts at a point that opens nothing, so whatever its release lands on, it presses nothing.
    value = entry["drag"]
    if not isinstance(value, list) or len(value) != 2:
        problems.append(f"{where}: a drag is [from, to]")
        return []
    start = resolve(value[0], targets, where, problems)
    end = drag_end(value[1], targets, where, problems)
    if start is None or end is None:
        return []
    if start["item"] is not None or start["target"]["kind"] not in DRAG_STARTS:
        problems.append(f"{where}: a drag starts at a point of a {', '.join(DRAG_STARTS)} target of the map")
        return []
    steps = [{"do": "drag", "from": start["point"], "to": end, "button": entry.get("button", "left")}, *after]
    return steps


def entry_steps(entry, targets: dict, where: str, problems: list[str]) -> list[dict]:
    """One scenario entry as the steps the driver builds for it, each value checked as an action's step is
    (step_problem). A repeat group inside another is its entries over and over with normalise and ACTION_WAIT_FRAMES
    between every two, so each finds nothing open and the default layout, and no two clicks make a double click; the
    action's own normalise follows its last (Soak.act). The loaders measured how deep it nests first (nesting)."""
    kinds = [kind for kind in SCENARIO_KINDS if kind in entry] if isinstance(entry, dict) else []
    if not kinds:
        problems.append(f"{where}: an entry is an object, one of {', '.join(SCENARIO_KINDS)}")
        return []
    kind = kinds[0]
    unknown = sorted(set(entry) - SCENARIO_KEYS[kind])
    if unknown:
        problems.append(f"{where}: a {kind} entry takes {', '.join(sorted(SCENARIO_KEYS[kind]))} "
                        f"(not {', '.join(unknown)})")
        return []
    known = len(problems)
    if kind == "repeat":
        count = entry["repeat"]
        if isinstance(count, bool) or not isinstance(count, int) or not 1 <= count <= MAX_REPEAT:
            problems.append(f"{where}: repeat must be a whole number from 1 to {MAX_REPEAT}")
            return []
        if not isinstance(entry.get("steps"), list) or not entry["steps"]:
            problems.append(f"{where}: a repeat's steps are a list of entries")
            return []
        between = [*normalise(), wait(ACTION_WAIT_FRAMES)]
        once = []
        for index, inner in enumerate(entry["steps"], start=1):
            built = entry_steps(inner, targets, f"{where} step {index}", problems)
            once += (between if once and built else []) + built
        if len(problems) > known:
            return []
        if (len(once) + len(between)) * count > MAX_ACTION_STEPS:
            problems.append(f"{where}: a repeat inside another makes more than {MAX_ACTION_STEPS} steps of one action")
            return []
        return [*once, *(between + once) * (count - 1)]
    if kind == "cmd":
        steps = [{"do": "request", "cmd": entry["cmd"], "args": entry.get("args", {})}]
    elif kind == "shot":
        steps = [{"do": "picture", "name": entry["shot"]}]
    elif kind == "waitFrames":
        steps = [wait(entry["waitFrames"])]
    elif kind == "click":
        steps = click_entry(entry, targets, where, problems)
    elif kind == "open":
        steps = open_entry(entry, targets, where, problems)
    else:
        steps = other_entry(kind, entry, targets, where, problems)
    if len(problems) > known:
        return []
    found = [problem for problem in map(step_problem, steps) if problem]
    if found:
        problems.append(f"{where}: {found[0]}")
        return []
    return steps


def named(value, names) -> bool:
    """Whether 'value' is one of 'names': a string, so a list or an object is no name rather than an error."""
    return isinstance(value, str) and value in names


def step_problem(step) -> str:
    """What is wrong with one step of an action, as actions.jsonl writes it; empty when nothing is."""
    if not isinstance(step, dict) or not named(step.get("do"), STEP_KEYS):
        return f"a step is an object whose \"do\" is one of {', '.join(STEP_KEYS)}"
    do = step["do"]
    unknown = sorted(set(step) - {"do"} - STEP_KEYS[do])
    if unknown:
        return f"a {do} step takes {', '.join(sorted(STEP_KEYS[do]))} (not {', '.join(unknown)})"
    if do in ("click", "move", "wheel") and shots.window_point(step.get("at")) is None:
        return f"a {do} step's \"at\" must be [x, y] in whole pixels inside the window"
    if do == "drag" and (shots.window_point(step.get("from")) is None or shots.window_point(step.get("to")) is None):
        return "a drag's \"from\" and \"to\" must be [x, y] in whole pixels inside the window"
    if do in ("click", "move", "drag") and not named(step.get("button", "left"), docs_window.BUTTONS):
        return f"button must be one of {', '.join(docs_window.BUTTONS)}"
    if "alt" in step and (step["alt"] is not True or step.get("button") != "left"):
        return "an orbit holds Alt only with the left button"
    if do == "text":
        text = step.get("text")
        if not isinstance(text, str) or not text:
            return "text must be a string to type"
        if set(text) & set(PATH_CHARACTERS) or ".." in text:
            return f"text {text!r} could name a path ({' '.join(PATH_CHARACTERS)} or ..), which the run never types"
    if do == "key" and not named(step.get("key"), docs_window.KEYS):
        return f"key must be one of {', '.join(sorted(docs_window.KEYS))}"
    if do == "key" and step["key"] in FOCUS_KEYS and step["key"] != "enter":  # the driver's Enter ends a field's text
        return f"{step['key']} presses, or moves to, whatever has the keyboard's focus: no step of a run gives it"
    if do == "chord":
        keys = step.get("keys")
        if not isinstance(keys, list) or not keys or not named(keys[-1], docs_window.CHORD_KEYS) \
                or not all(named(name, docs_window.MODIFIERS) for name in keys[:-1]):
            return f"a chord is [modifier, ..., key] with modifiers of {', '.join(docs_window.MODIFIERS)}"
        if docs_window.system_chord(keys[:-1], keys[-1]):
            return f"{'+'.join(keys)} is a chord Windows takes itself"
        if clipboard_chord(keys):
            return f"{'+'.join(keys)} copies, cuts or pastes with the user's clipboard, which a run leaves alone"
        if keys[-1] in CHORD_LAST_REFUSED:
            return (f"{'+'.join(keys)} ends in {keys[-1]}, which presses, moves the keyboard's focus or closes what is "
                    "open: no chord of a run does")
    if do == "wheel":
        notches = step.get("notches")
        if isinstance(notches, bool) or not isinstance(notches, int) or not 0 < abs(notches) <= MAX_NOTCHES:
            return f"a wheel turn is a whole number of notches from 1 to {MAX_NOTCHES} either way"
    if do == "request":
        if not named(step.get("cmd"), ALLOWED_REQUESTS):
            return f"{step.get('cmd')!r} is no request a soak sends (it sends {', '.join(ALLOWED_REQUESTS)})"
        if not isinstance(step.get("args", {}), dict):
            return "a request's args are an object"
    if do == "picture":
        name = step.get("name")
        if not isinstance(name, str) or not shots.ID.fullmatch(name):
            return f"{name!r} is no picture name (lower-case words and digits joined by hyphens)"
    if do == "wait":
        frames = step.get("frames")
        if isinstance(frames, bool) or not isinstance(frames, int) or not 0 <= frames <= MAX_WAIT_FRAMES:
            return f"a wait is a whole number of frames from 0 to {MAX_WAIT_FRAMES}"
    return ""


def load_scenario(path: pathlib.Path, targets: list[dict]) -> tuple[list[dict], dict | None]:
    """A scenario's actions and its tail ({"minutes": M, "focus": [areas]}), built from its entries and checked
    against the map before the editor starts: an action per entry, and per repetition of a repeat group, each saying
    how it was made so that a replay builds it again. Its "vars" work as in a command file."""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError, RecursionError) as error:  # ValueError: bad JSON, or a number past int()'s digits
        raise UsageError(f"the scenario {path} cannot be read: {error}") from error
    if not isinstance(data, dict) or not isinstance(data.get("steps", []), list):
        raise UsageError(f"the scenario {path} is no object with a list of steps")
    problems: list[str] = []
    variables = data.get("vars", {})
    by_name = {target["name"]: target for target in targets}
    actions = []
    for index, entry in enumerate(data.get("steps", []), start=1):
        where = f"{path.name} step {index}"
        deep = nesting_problem(entry, where)  # before expand and entry_steps, which recurse
        if deep:
            problems.append(deep)
            continue
        entry = shots.expand(entry, variables, where, problems)
        deep = nesting_problem(entry, where)  # a variable may put a value of any depth in
        if deep:
            problems.append(deep)
            continue
        count = entry.get("repeat") if isinstance(entry, dict) else None
        if isinstance(entry, dict) and next((kind for kind in SCENARIO_KINDS if kind in entry), None) == "repeat" \
                and not isinstance(count, bool) and isinstance(count, int) and 1 <= count <= MAX_REPEAT:
            # Each repetition is an action of its own, so a stop or the run's end comes between them.
            once = {**entry, "repeat": 1}
            steps = entry_steps(once, by_name, where, problems)
            for repetition in range(1, count + 1 if steps else 1):
                actions.append({"target": f"scenario#{index}.{repetition}", "area": "scenario",
                                "made": {"by": "scenario", "entry": once}, "steps": steps})
            continue
        steps = entry_steps(entry, by_name, where, problems)
        if steps:
            actions.append({"target": f"scenario#{index}", "area": "scenario",
                            "made": {"by": "scenario", "entry": entry}, "steps": steps})
    tail = data.get("tail")
    if tail is not None:
        if not isinstance(tail, dict) or isinstance(tail.get("minutes"), bool) \
                or not isinstance(tail.get("minutes"), (int, float)) or not math.isfinite(tail["minutes"]) \
                or tail["minutes"] <= 0:
            problems.append(f"{path.name}: tail is {{\"minutes\": M, \"focus\": [areas]}} with M a number above 0")
        elif not isinstance(focus := tail.get("focus", []), list) or not all(isinstance(area, str) for area in focus):
            problems.append(f"{path.name}: a tail's focus is a list of areas")
        else:
            try:
                focused(targets, tail.get("focus", []))
            except UsageError as error:
                problems.append(f"{path.name} tail: {error}")
    if problems:
        raise UsageError(f"the scenario {path} is wrong: " + "; ".join(problems))
    return actions, tail


def nesting(value) -> tuple[int, int]:
    """How deep 'value' nests (a list or an object a level) and how deep repeat groups lie inside one another in it,
    found without recursion: an entry nested past Python's recursion limit is measured, never a RecursionError."""
    deepest, groups, stack = 0, 0, [(value, 1, 0)]
    while stack:
        item, depth, inside = stack.pop()
        if isinstance(item, dict):
            inside += "repeat" in item
            groups = max(groups, inside)
            children = item.values()
        elif isinstance(item, list):
            children = item
        else:
            continue
        deepest = max(deepest, depth)
        stack.extend((child, depth + 1, inside) for child in children)
    return deepest, groups


def nesting_problem(entry, where: str) -> str:
    """What is wrong with how deep a scenario's entry nests, before anything recurses on it; empty when nothing is."""
    depth, groups = nesting(entry)
    if groups > MAX_REPEAT_DEPTH or depth > MAX_ENTRY_DEPTH:
        return (f"{where}: an entry nests at most {MAX_REPEAT_DEPTH} repeat groups and {MAX_ENTRY_DEPTH} levels of "
                f"values (this one {groups} and {depth})")
    return ""


def rebuilt(made, targets: list[dict], pickers: dict, where: str, problems: list[str]) -> dict | None:
    """The action a record's "made" says the driver built: a scenario's entry built again, or a picker's action
    reached again from its seed and focus. None, with the problem, when it says nothing the driver builds."""
    if not isinstance(made, dict) or made.get("by") not in ("picker", "scenario"):
        problems.append(f"{where}: no \"made\" says how the driver built it, and a replay runs only actions the driver "
                        "builds again from the map, never steps as a file gives them")
        return None
    if made["by"] == "scenario":
        deep = nesting_problem(made.get("entry"), where)
        if deep:
            problems.append(deep)
            return None
        known = len(problems)
        steps = entry_steps(made.get("entry"), {target["name"]: target for target in targets}, where, problems)
        if len(problems) > known:
            return None
        return {"target": "scenario", "area": "scenario", "made": made, "steps": steps}
    focus, seed, index = made.get("focus"), made.get("seed"), made.get("index")
    if not isinstance(focus, list) or not all(isinstance(name, str) for name in focus) \
            or isinstance(seed, bool) or not isinstance(seed, int) \
            or isinstance(index, bool) or not isinstance(index, int) or not 0 <= index <= MAX_REPLAY_INDEX:
        problems.append(f"{where}: a picker's action is made of a focus (a list of areas), a whole-number seed and an "
                        f"index from 0 to {MAX_REPLAY_INDEX}")
        return None
    picker = pickers.get((seed, tuple(focus)))
    if picker is None or picker.count > index:
        try:
            picker = pickers[(seed, tuple(focus))] = Picker(targets, seed, focus)
        except UsageError as error:
            problems.append(f"{where}: {error}")
            return None
    while picker.count < index:
        picker.next()
    return picker.next()


def load_replay(path: pathlib.Path, targets: list[dict]) -> list[dict]:
    """The actions of an actions.jsonl, each built again from how it was made and the current map, with the launch it
    ran in when it says. A line whose steps differ from what the driver builds for it now is refused: the map changed
    since its run, or the line was edited."""
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
        records = [(number, json.loads(line)) for number, line in enumerate(lines, start=1) if line.strip()]
    except (OSError, ValueError, RecursionError) as error:  # ValueError: bad JSON or text, or past int()'s digits
        raise UsageError(f"--replay {path} cannot be read: {error}") from error
    problems, actions, pickers = [], [], {}
    for number, record in records:
        where = f"{path.name} line {number}"
        if not isinstance(record, dict) or not isinstance(record.get("steps"), list) \
                or not isinstance(record.get("launch", 1), int) or isinstance(record.get("launch"), bool):
            problems.append(f"{where}: a line is an action of actions.jsonl, an object with a list of steps")
            continue
        if record.get("format", 1) != ACTIONS_FORMAT:
            problems.append(f"{where}: its format is {record.get('format', 1)!r}, not {ACTIONS_FORMAT}: the driver "
                            "that wrote it ran its steps otherwise (what follows each action, or before each Escape)")
            continue
        action = rebuilt(record.get("made"), targets, pickers, where, problems)
        if action is None:
            continue
        if json.loads(json.dumps(action["steps"])) != record["steps"]:
            problems.append(f"{where}: its steps are not those the driver builds for it from the map now (the map "
                            "changed since its run, or the line was edited)")
            continue
        label = record.get("target")  # a scenario's action keeps its number, a picker's its target's name
        if action["made"]["by"] == "scenario" and isinstance(label, str):
            action["target"] = label
        actions.append({**action, "launch": record.get("launch", 1)})
    if problems:
        raise UsageError(f"--replay {path} holds actions the driver does not build: " + "; ".join(problems))
    return actions


# ---------------------------------------------------------------------------------------------------------------------
# The run

# Entities of the samples whose scripts reach outside the editor at Play, which a soak presses over and over: their
# script component is dropped from the staged copy's scenes. InputProbe (samples/feature_test) writes the clipboard.
OUTSIDE_SCRIPTS = ("InputProbe",)
SCRIPT_COMPONENT = "conjure.scripting.script_component"


def scene_entities(data, scene: pathlib.Path) -> list:
    """The entities a scene file holds as its own, in either version of the format: below "archive" before version 2,
    and at the top from version 2 on, where a scene without any may leave the list out. UsageError for a file of
    neither shape: a scene this tool cannot read is not one to pass over."""
    if isinstance(data, dict):
        archive = data.get("archive")
        if isinstance(archive, dict):
            entities = archive.get("entities")
        elif data.get("format") == "conjure.scene" and "archive" not in data:
            entities = data.get("entities", [])
        else:
            entities = None
        if isinstance(entities, list):
            return entities
    raise UsageError(f"{scene} is no scene file of a version this tool reads")


def drop_outside_scripts(project: pathlib.Path) -> list[str]:
    """Drops the script component of each entity OUTSIDE_SCRIPTS names from the scenes of the project's copy: of an
    entity the scene holds as its own, in either version of the format. What it dropped, as "scene: entity"."""
    dropped = []
    for scene in sorted((project / "assets").rglob("*.scene.json")):
        data = json.loads(scene.read_text(encoding="utf-8"))
        found = []
        for entity in scene_entities(data, scene):
            components = entity.get("components") if isinstance(entity, dict) else None
            if not isinstance(components, dict):
                continue
            name = (components.get("conjure.scene.name") or {}).get("value")
            if name in OUTSIDE_SCRIPTS and components.pop(SCRIPT_COMPONENT, None) is not None:
                found.append(f"{scene.name}: {name}")
        if found:
            scene.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
            dropped += found
    return dropped


def stage(root: pathlib.Path, source: pathlib.Path) -> tuple[pathlib.Path, list[str]]:
    """Empties the run root, writes the editor's fresh user configuration, and copies the project into it as the
    screenshot runs stage a sample (with its downloaded assets), without the scripts that reach outside the editor.
    The project's copy, and the scripts dropped (drop_outside_scripts)."""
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
    return project, drop_outside_scripts(project)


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
        # --minutes, else 60 minutes unless --stop-at gives the end alone; the earlier of the two when both are given.
        self.limits = []
        if options.minutes is not None or options.stop_at is None:
            minutes = options.minutes if options.minutes is not None else DEFAULT_MINUTES
            self.limits.append((self.started + minutes * 60, f"its {minutes:g} minutes ran out"))
        if options.stop_at is not None:
            self.limits.append((self.started + seconds_until(options.stop_at, self.wall_start),
                                f"it reached --stop-at {options.stop_at.strftime('%H:%M')}"))
        self.session = None
        self.window = 0
        self.pointer = None
        self.project = None
        self.launches = 0
        self.acted_launch = 0  # the launch the last action ran in
        self.replayed_launch = None  # the launch of the replayed run the last replayed action ran in
        self.count = 0
        self.escapes = 0  # the Escapes the dialog in front got
        self.next_escape = self.started
        self.picture_count = 0
        self.kept = collections.deque(maxlen=KEPT_ACTIONS)
        self.by_target = collections.Counter()
        self.incidents: list[dict] = []
        self.notes: list[str] = []
        self.metrics: list[dict] = []
        self.frames: list[tuple[float, float]] = []
        self.entities: int | None = None  # the live entities the last action's profiler.frame_stats counted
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
        self.kept.clear()  # an incident's evidence is this editor's actions alone
        self.window, self.escapes, self.next_escape = 0, 0, self.clock()
        self.session = shots.EditorSession(
            shots.editor_arguments(self.options.editor, self.options.run_root, self.project),
            self.options.run_root / shots.TOOL_FOLDER)
        self.window = self.capture.attach(self.session.process.pid, shots.WINDOW_SIZE, shots.EDITOR_START_SECONDS)
        self.pointer = self.capture.pointer(self.window)
        self.pointer.park()
        self.session.wait_frames(shots.SETTLE_FRAMES, WATCHDOG_SECONDS, self.check)
        idle = shots.run_scripts(self.session, self.project, self.check)
        if idle:
            raise Incident("scripts", idle, ends=True)
        self.reset()
        self.session.wait_frames(SETTLE_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)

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

    def reset(self) -> None:
        """editor.layout.reset, which puts back what the map's points name: refused, an incident that ends the run."""
        answer = self.request("editor.layout.reset", {})
        if not answer["ok"]:
            raise Incident("reset", f"the editor refused editor.layout.reset ({shots.failure(answer)}), so the map's "
                                    "points may name other widgets than it measured", ends=True)

    def stamp(self) -> str:
        return str(datetime.timedelta(seconds=int(self.elapsed())))

    # Acting --------------------------------------------------------------------------------------------------------

    def check(self) -> None:
        """The run's guard, which sends the editor nothing, since it runs inside a request's wait for its answer:
        someone's input stops the run first; a dialog window of the editor's own in front gets its Escape (dialog);
        else the pointer's guard, which takes any other window in front for someone else's."""
        self.capture.check()
        if not self.dialog():
            self.pointer.check()

    def held_check(self) -> None:
        """The guard while a button is held: a dialog of the editor's own in front is an incident, since its Escape
        cannot go while the button is down, and the incident lets go of it first."""
        self.capture.check()
        if self.capture.editor_dialog(self.window):
            raise Incident("dialog", "a dialog window of the editor's own came to the front while a button was held")
        self.pointer.check()

    def dialog(self) -> bool:
        """Whether a dialog window of the editor's own (a file dialog, a message box) is in front, the editor's to
        close: it gets Escape, noted, at most once every DIALOG_ESCAPE_SECONDS, and is an incident once
        DIALOG_ATTEMPTS Escapes went unheeded."""
        dialog = self.capture.editor_dialog(self.window)
        if not dialog:
            self.escapes = 0
            return False
        if self.clock() >= self.next_escape:
            if self.escapes >= DIALOG_ATTEMPTS:
                raise Incident("dialog", f"a dialog window of the editor's own stayed after {DIALOG_ATTEMPTS} Escapes")
            self.escapes += 1
            self.notes.append(f"{self.stamp()} a dialog window of the editor's own came to the front: Escape")
            self.capture.dismiss(dialog)
            self.next_escape = self.clock() + DIALOG_ESCAPE_SECONDS
        return True

    def settle(self) -> None:
        """Before each step: the guard, and the frames a dialog of the editor's own needs to go once it got Escape."""
        self.check()
        while self.dialog():
            self.session.wait_frames(STEP_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)

    def step(self, step: dict) -> None:
        do = step["do"]
        if do in ("click", "drag"):
            self.press(step)
        elif do == "move":
            self.pointer.move(*step["at"])
        elif do == "text":
            self.capture.type(self.window, step["text"])
        elif do == "key":
            if step["key"] == "escape":
                # A hovered submenu row opens again at once: Escape comes from the rest point, once the editor drew a
                # frame with the pointer there, since the posted key would otherwise reach it before the move.
                self.pointer.move(*REST_POINT)
                self.session.wait_frames(shots.HOVER_FRAMES, WATCHDOG_SECONDS, self.check)
            self.capture.press(self.window, step["key"])
        elif do == "chord":
            *modifiers, name = step["keys"]
            self.pointer.chord(modifiers, name)
        elif do == "wheel":
            self.pointer.move(*step["at"])
            self.session.wait_frames(1, WATCHDOG_SECONDS, self.check)
            self.pointer.wheel(step["notches"])
        elif do == "request" and step["cmd"] == "editor.layout.reset":
            self.reset()
        elif do == "request":
            self.request(step["cmd"], step.get("args", {}))
        elif do == "picture":
            self.picture(step["name"])
        else:  # wait
            self.session.wait_frames(step["frames"], WATCHDOG_SECONDS, self.check)
            return
        self.session.wait_frames(STEP_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)

    def press(self, step: dict) -> None:
        """A click or a drag as the docs runner gives one (shots.give_input), every wait bounded and guarded: the
        hover frame by WATCHDOG_SECONDS and the run's guard, the waits with the button down by HELD_WAIT_SECONDS and
        the held-button guard. For an orbit, Alt stays down through the mouse release. Even if the guard stops the
        run between the two presses, let_go releases everything the run pressed, in reverse order."""
        start = step["at"] if step["do"] == "click" else step["from"]
        self.pointer.move(*start)
        self.session.wait_frames(shots.HOVER_FRAMES, WATCHDOG_SECONDS, self.check)
        if not step.get("alt"):
            self.press_button(step)
            return
        try:
            self.pointer.press("alt")
            self.press_button(step)
            self.pointer.release("alt")
        finally:
            self.pointer.let_go()

    def press_button(self, step: dict) -> None:
        button = step.get("button", "left")
        self.pointer.press(button)
        if step["do"] == "click":
            self.hold(shots.CLICK_HOLD_FRAMES)
        else:
            (from_x, from_y), (to_x, to_y) = step["from"], step["to"]
            self.hold(shots.DRAG_HOLD_FRAMES)
            for index in range(1, shots.DRAG_STEPS + 1):
                self.pointer.move(from_x + (to_x - from_x) * index // shots.DRAG_STEPS,
                                  from_y + (to_y - from_y) * index // shots.DRAG_STEPS)
                self.hold(1)
            self.hold(shots.DRAG_HOLD_FRAMES)
        self.pointer.release(button)

    def hold(self, frames: int) -> None:
        """Frames drawn while a button is down; an incident ("hold") when they do not come within HELD_WAIT_SECONDS."""
        try:
            self.session.wait_frames(frames, shots.HELD_WAIT_SECONDS, self.held_check)
        except shots.SessionError as error:
            if "got no answer within" not in str(error):  # EditorSession.request's timeout
                raise
            raise Incident("hold", f"the editor drew no frame for {shots.HELD_WAIT_SECONDS} seconds while a button "
                                   f"was held: {error}") from error

    def act(self, action: dict) -> None:
        self.count += 1
        self.acted_launch = self.launches
        record = {"n": self.count, "at": round(self.elapsed(), 3), "launch": self.launches, "format": ACTIONS_FORMAT,
                  **action}
        self.actions_file.write(json.dumps(record) + "\n")
        self.actions_file.flush()
        self.kept.append(record)
        self.by_target[action.get("target", "?")] += 1
        for index, step in enumerate(action["steps"]):
            reason = self.stop_reason()
            if reason:  # a long action (a scenario's repeat inside a repeat) stops between its steps
                self.notes.append(f"{self.stamp()} action {self.count} stopped after {index} of its "
                                  f"{len(action['steps'])} steps: {reason}")
                return
            self.settle()
            self.step(step)
        for step in normalise():  # what an action opened, or did to the docks, panels and tabs, the next finds undone
            self.settle()
            self.step(step)
        # The watchdog: the editor must go on drawing (and the reset settles).
        self.session.wait_frames(ACTION_WAIT_FRAMES, WATCHDOG_SECONDS, self.check)
        stats = self.request("profiler.frame_stats", {})
        result = (stats.get("result") or {}) if stats["ok"] else {}
        if isinstance(result.get("cpuMs"), (int, float)):
            self.frames.append((self.elapsed(), float(result["cpuMs"])))
        count = result.get("entityCount")  # none when the answer has none, so that no row carries an older count
        self.entities = count if isinstance(count, int) and not isinstance(count, bool) and count >= 0 else None

    def next_action(self) -> dict | None:
        if self.queue:
            return self.queue.popleft()
        if self.tail is not None:  # the scenario's random tail, once its steps ran
            tail, self.tail = self.tail, None
            self.picker = Picker(self.targets, self.options.seed, tail.get("focus", []))
            self.limits.append((self.clock() + tail["minutes"] * 60,
                                f"its scenario's tail's {tail['minutes']:g} minutes ran out"))
        return self.picker.next() if self.picker is not None else None

    def stop_reason(self) -> str:
        if (self.out / STOP_FILE).exists():
            return f"the {STOP_FILE} file in the output folder stopped it"
        now = self.clock()
        return next((reason for end, reason in sorted(self.limits) if now >= end), "")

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
        if self.entities is not None:
            row["entities"] = self.entities
        self.metrics.append(row)
        self.next_metrics = self.clock() + METRICS_SECONDS

    def picture(self, reason: str) -> pathlib.Path | None:
        self.picture_count += 1  # so a repeated scenario picture keeps every file
        name = f"{self.picture_count:04d}-{int(self.elapsed()):06d}s-{reason}.png"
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
        """Keeps the evidence: every button let go first, then this editor's last actions, a picture unless the editor
        crashed or Windows takes its window for hung (a capture may wait on it), and the log's tail once it ended."""
        number = len(self.incidents) + 1
        if self.pointer is not None:
            self.pointer.let_go()
        folder = self.out / "incidents" / f"{number}-{error.kind}"
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "actions.jsonl").write_text("".join(json.dumps(record) + "\n" for record in self.kept),
                                              encoding="utf-8")
        picture = None
        if error.kind != "crash" and self.window and not self.capture.hung(self.window):
            picture = self.picture(f"incident-{number}")
        self.shut()
        log = self.out / "logs" / f"editor-{self.launches}.log"
        with contextlib.suppress(OSError):
            lines = log.read_text(encoding="utf-8", errors="replace").splitlines()[-LOG_TAIL_LINES:]
            (folder / "log-tail.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.incidents.append({"at": self.stamp(), "kind": error.kind, "message": str(error),
                               "folder": folder.relative_to(self.out).as_posix(),
                               "picture": picture.relative_to(self.out).as_posix() if picture else None})

    def ended_under_guard(self) -> bool:
        """Whether a guard's stop only saw the editor end: nobody's input came (the capture's own check passes), and
        the editor's process ended or its window went, so that another window took the front or the pointer's place."""
        if self.session is None:
            return False
        try:
            self.capture.check()
        except docs_window.Interrupted:
            return False
        if self.session.process.poll() is None:
            with contextlib.suppress(subprocess.TimeoutExpired):
                self.session.process.wait(GONE_SECONDS)
        if self.session.process.poll() is not None:
            return True
        return bool(self.window) and not self.capture.exists(self.window)  # no window yet: none went

    def guarded(self, error: docs_window.Interrupted) -> bool:
        """After a guard's stop, every button let go: whether the run ends (it goes on, as after an incident, when the
        stop only saw the editor end)."""
        if self.pointer is not None:
            self.pointer.let_go()
        if not self.ended_under_guard():
            raise error
        return self.cap(Incident("crash", f"the editor ended, which a guard saw first: {error}"))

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
            project, dropped = stage(self.options.run_root, self.options.project)
            self.project = project
            self.notes += [f"the project's copy runs without the script of {entity}, which reaches outside the editor"
                           for entity in dropped]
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
            reason = self.stop_reason()  # before any start of the editor, so a stop never waits for one
            if reason:
                self.ended = reason
                return
            if self.session is None:
                try:
                    self.launch()
                except docs_window.Interrupted as error:
                    if self.guarded(error):
                        return
                    continue
                except Incident as error:  # a dialog of the editor's own that stayed as it started
                    if self.cap(error):
                        return
                    continue
                except (shots.SessionError, docs_window.CaptureError, OSError) as error:
                    if self.cap(Incident("crash", f"the editor did not start: {error}")):
                        return
                    continue
            action = self.next_action()
            if action is None:
                self.ended = "its listed actions ran out"
                return
            launch = action.pop("launch", None)
            if launch is not None:  # a replayed action, with the launch of the run it came from
                restarted = self.replayed_launch is not None and launch != self.replayed_launch
                self.replayed_launch = launch
                if restarted and self.acted_launch == self.launches:
                    # The replayed run started its editor again here, and this one has not yet: so it does.
                    self.notes.append(f"{self.stamp()} the replayed run started its editor again here: so does this")
                    self.shut()
                    self.queue.appendleft(action)
                    continue
            try:
                self.act(action)
                if self.clock() >= self.next_metrics:
                    self.measure()
                if self.clock() >= self.next_picture:
                    self.picture("periodic")
                    self.next_picture = self.clock() + self.options.picture_minutes * 60
            except docs_window.Interrupted as error:
                if self.guarded(error):
                    return
            except Incident as error:
                if self.cap(error):
                    return
            except (shots.SessionError, docs_window.CaptureError) as error:
                if self.cap(self.classify(error)):
                    return

    def cap(self, error: Incident) -> bool:
        """Records the incident; whether the run ends, at INCIDENT_CAP or with one that ends it."""
        self.incident(error)
        if error.ends:
            self.ended = f"an incident ended it: {error}"
            return True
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
        counted = [row["entities"] for row in rows if "entities" in row]
        if counted:  # beside memory, so that a slope can be read against the scene's growth
            lines.append(f"- Live entities: start {counted[0]}, end {counted[-1]}, peak {max(counted)}")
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
    # nan compares false with every number, so a nan limit would never end the run: each must be a number.
    if options.minutes is not None and not (math.isfinite(options.minutes) and options.minutes > 0):
        raise UsageError("--minutes must be a number above 0")
    if not (math.isfinite(options.picture_minutes) and options.picture_minutes >= MIN_PICTURE_MINUTES):
        raise UsageError(f"--picture-minutes must be a number from {MIN_PICTURE_MINUTES:g} up")
    project = options.project if options.project.is_absolute() else ROOT / options.project
    if project_file.find(project) is None:
        raise UsageError(f"--project {options.project} holds no unique .cnjr file")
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
        return load_replay(options.replay, targets), None, None
    if options.scenario is not None:
        if focus:
            raise UsageError("--focus and --scenario do not go together: a scenario's tail names its own focus")
        actions, tail = load_scenario(options.scenario, targets)
        return actions, None, tail  # without a tail the run ends with the scenario's steps
    return [], Picker(targets, options.seed, focus), None


def main(argv: list[str] | None = None, capture=None, clock=time.monotonic) -> int:
    """The command line. 'capture' stands in for docs_window.WindowsCapture in the tests."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                     epilog="The Scene view orbits with Alt and the left button. No flying.")
    parser.add_argument("--editor", type=pathlib.Path, help="the conjure_editor to soak")
    parser.add_argument("--minutes", type=float, default=None,
                        help=f"how long the run lasts (default {DEFAULT_MINUTES:g}, or until --stop-at alone)")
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
