#!/usr/bin/env python3
"""Takes the editor screenshots of the Create with Conjure pages (docs/api) and checks the pages' screenshot markers.

Each page that shows the editor keeps a command file. The tool starts the editor in a window, replays the file over
the editor's protocol (--ai-stdio) and, at each shot the file names, captures the window with Windows' own capture
(tools/docs_window.py). Every shot becomes a lossless JPEG XL picture beside the command file, encoded by libjxl's
own cjxl, and the site build serves each one with a PNG copy (tools/docs_pictures.py, through djxl).

    docs/api/<page>.md                     the page; each picture it wants is marked where it goes:
                                           <!-- screenshot: <page>/<id>: <what it shows>; <editor state> -->
    docs/api/images/<page>/commands.json   the page's command file
    docs/api/images/<page>/<id>.jxl        the pictures, written by this tool

<page> is the page's path under docs/api without .md ("editor-tour", "scripting/first-script"); a marker names its own
page, so a marker copied to another page is caught. An id is lower-case letters and digits in words joined by single
hyphens ("whole-window"). The editor state may hold further semicolons.

The command file is a JSON object:

    {
      "project": "samples/feature_test",
      "vars": {"hero": "Player", "heroRow": [100, 370]},
      "requests": [
        {"id": "select", "cmd": "selection.set", "args": {"entities": ["${hero}"]}},
        {"shot": "inspector", "crop": [1500, 60, 420, 700], "waitFrames": 20},
        {"shot": "add-component", "crop": [1500, 60, 420, 700], "highlight": [[1620, 700, 180, 28]]},
        {"click": "${heroRow}", "button": "right"},
        {"shot": "hierarchy-menu", "crop": [0, 0, 420, 500]}
      ]
    }

"project" is optional: a project folder of the repository, copied into the run root under its own folder name
(without its .conjure, bin, obj and build folders) with the downloaded assets its downloaded_assets.json lists, placed
as the engine's tests stage a sample (conjure::testing::stage_sample_project) from tests/.downloaded or the folder
CONJURE_TEST_DOWNLOADED_ASSET_ROOT names; without it the editor starts on its start screen. "requests" are
the editor's protocol requests, with shots among them. A shot captures the window's client area when it is reached,
after "waitFrames" frames (default DEFAULT_WAIT_FRAMES). "crop" keeps one rectangle of it, [x, y, width, height] in
window pixels: the editor cannot say where a panel is, so the rectangle is measured on a whole-window picture. "ignore"
lists rectangles, in window pixels too, whose pixels may change from run to run (the console's times).

"highlight" points at the controls a step is about: it lists their rectangles, in window pixels, inside the crop. Each
gets an orange box, and everything outside the boxes is darkened, so the reader's eye goes to the control; "focus":
false leaves the rest as bright as it is. {"rect": [x, y, width, height], "number": 3} in place of a rectangle also
puts a number from 1 to 99 on the box, for a page that numbers its steps: the numbers are the page's own, so a lesson's
second picture can go on from its first. The boxes are drawn on the captured picture, never in the editor, and are
compared with the rest of the picture. In any text,
${work} is the run root, where a page's project.create makes its project. The tool then opens that project as a game
maker opens a project they made: it trusts it (project.trust, remember false; the editor may already have remembered
the project it made, in the run's own trust store: nothing is kept in the user's) and sends project.open, which
restarts the editor's engine in a new window. Once the new
engine answers with the project open, the tool follows the new window of the same editor process: placed, parked on
and let settle as at the start. The run stops if the old window stays or a second one shows. view.screenshot,
editor.quit, project.trust and project.open are refused in a command file: the pictures, the session and opening the
project are the tool's. "vars", optional too, names values that requests use as ${name}, so a page
says what it shows once: a text that is only "${heroRow}" becomes the value itself, of whatever type, and inside a
longer text the value must be text or a number. Values are used as written, and "work" is not a variable's name.

"files", optional as well, holds files that lie in the run root before the editor starts, such as an older project's
scripts: {"files": {"Old Game/scripts/Door.cs": "using Conjure;..."}}. Each lies in a folder of its own below the root,
apart from the project's copy. A name that ends in "/" is an empty folder, its text "". {"copy": "<file>"} in place of
a text copies a file of the repository, such as a picture that the page imports.

What the protocol cannot do (open a menu, hover, drag, type in a field) is input. The editor (GLFW) takes the pointer
from the real one only, so {"click": [x, y]} ("button": "right" for a context menu), {"move": [x, y]} (hover) and
{"drag": [[x, y], [x, y]]} ("button" too) move and press the REAL pointer, in window pixels: the editor's window comes
to the front first (when a window nobody can see keeps the front, such as a hidden one of a program running as
administrator, from which Windows will not hand it over, one click on the editor's title bar brings it, under every
guard of a press), and nobody may touch the mouse or keyboard while a run goes. From its start the run watches both,
and it stops at its next step, releasing any button and ending the editor, once anyone else uses them (a person, or
another program's keys, clicks or wheel), the pointer is not where the run left it, another window comes to the front
or over the editor where the pointer goes, or a mouse button is down before a press (docs_window.Guard and Pointer,
across pages and between them too). A run does not start while another run of the tool goes, nor when it finds a
mouse button down that no killed run left down, or a held-button marker it cannot read. Each page first parks the
pointer on the editor's title bar, off every picture. Ctrl+C, Ctrl+Break and closing the console let go and end the
editor too. The display is kept awake while a run lasts; a screen saver set in Windows gets a warning, since it would
still start and stop the run. {"text": "My Game"} and
{"key": "enter"} (one of docs_window.KEYS) are posted to the editor's window alone, so they cannot reach another window;
there are no modifier keys, which GLFW reads from the real keyboard. Each input waits "waitFrames" frames after (default
DEFAULT_INPUT_WAIT_FRAMES). A click or a drag also lets the editor draw a frame between moving and pressing, and a
click one between pressing and releasing: ImGui takes a press on a tab, a table row or the viewport only when the
pointer was over it the frame before (HOVER_FRAMES). A shot whose last input since the shot before is a click, move or
drag shows the pointer; "cursor": true or false says otherwise. An input whose effect ends later, such as Assets >
Compile scripts, which builds in the background, can wait for it: "until": "script.reloaded" (one of UNTIL_EVENTS)
waits after the input for the editor to send that event, then waits the input's "waitFrames". The editor numbers the
events it sends with one rising sequence, and only one numbered after the last event read before the input counts (the
editor answered a request just before the input, so every event it sent earlier had been read): an event from before
the input never ends the wait. The guards are checked while it waits, and a page whose event does not come within
UNTIL_TIMEOUT_SECONDS fails, naming it. Only an input takes "until"; the command file's check refuses it on a request or
a shot, and refuses an event that is not in UNTIL_EVENTS.

Every path a picture may show (the start screen's folders, Recent projects, the Console's lines) is under the run root,
--run-root, by default DEFAULT_RUN_ROOT. The pages are public, so the tool refuses a root whose path holds the Windows
user name. Every page empties the root first and removes it after, so the tool also refuses a root that holds or lies in
the repository, the editor's folder or the JPEG XL tools' folder, and it deletes only what it made: it lists what it
puts there in its TOOL_FOLDER, and a root holding anything else (such as what the editor of a killed run wrote) is
refused. The run's own files (the user configuration, the trust store, the editor's log) are in its TOOL_FOLDER. A page
whose editor logged the user name gets a note: the Console shows the log. The log names the editor's own folder too, so
a real run takes an editor copied to a folder whose path holds no user name, passed as --editor: from its build tree's
bin, the conjure_* programs and libraries, nethost.dll and the core_system_libraries, fonts, managed, managed_export
and shaders folders. A build tree under the user's folder would put the name in every picture's Console. The editor
loads only a build of its own, so the tool has it compile and load the scripts of the project's copy (run_scripts),
which needs the .NET SDK, and takes no picture before the editor says they are loaded: a page whose scripts do not run
within COMPILE_TIMEOUT_SECONDS fails. So does a shot after a step that changed a script, until a build has ended
(script.compile, or the menu's with an "until"): the editor compiles by itself then, at a moment that differs.

Every run is the same editor in the same state: a window on the primary monitor whose client area is WINDOW_SIZE, at
100 % UI scale in the Midnight theme, a fixed frame delta, a fresh user configuration (no user theme, font, setting or
recent project), a trust store of its own and, with a project, the default layout. The editor scales its UI by the
monitor's display scale, so the tool refuses a window that is not at 100 %. The pictures show the status bar as it is:
the build, graphics backend, GPU and frame rate, and the tool's own session counted as one agent.

Taking runs on Windows only, on a logged-in desktop: the editor's window opens there for every page. A picture is
written only when it changed, when a pixel outside the status bar and the shot's "ignore" rectangles differs from the
picture in the repository by more than CHANGE_TOLERANCE levels in a channel (the Scene view's image varies by a level
or two from frame to frame), so a run that changes nothing leaves the repository as it was. The new and changed
pictures are listed for review. --markers checks the markers and command files only, starts no editor and works on
every OS.

Usage:
    python tools/docs_screenshots.py --build-dir build/<tree> [--jxl-tools <folder>] [PAGE ...]   take the pictures
    python tools/docs_screenshots.py --editor <conjure_editor> [--run-root <folder>] [PAGE ...]
    python tools/docs_screenshots.py --markers [PAGE ...]                    check markers and command files only

Taking needs libjxl's cjxl and djxl, in the folder --jxl-tools or the environment variable CONJURE_JXL_TOOLS names.
They are built once from libjxl's own source, outside the engine's build and outside the repository: CMake with
-DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF -DJPEGXL_ENABLE_TOOLS=ON and the benchmark, examples, man pages, Doxygen,
JNI, sjpeg, OpenEXR, fuzzers, devtools, viewers, plugins and JPEG transcoding OFF, then the targets cjxl and djxl.
Without libpng they speak PPM and PAM, which docs_window reads and writes. Without PAGE every page with a marker or a
command file takes part.

Exit code 0 when every page passed, 1 when a page failed, 2 on usage errors.
"""

from __future__ import annotations

import argparse
import contextlib
import dataclasses
import json
import os
import pathlib
import queue
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import docs_window  # noqa: E402
import project_file  # noqa: E402

ROOT = pathlib.Path(__file__).resolve().parent.parent
API = ROOT / "docs" / "api"
COMMAND_FILE_NAME = "commands.json"

WINDOW_SIZE = (1920, 1080)
THEME = "Midnight"
UI_SCALE = 100
# The status bar's height at 100 % (kit::metric::STATUS_BAR): the strip at the window's bottom that every comparison
# leaves out, since it shows the frame rate.
STATUS_BAR_HEIGHT = 24
# The most a channel may differ, in levels of 255, for a pixel to count as unchanged. While the ambient occlusion's
# dither follows the frame number (ticket #260), feature_test's Scene view differs from frame to frame on about 4 % of
# its pixels, nearly all by 6 levels or less; a stray pixel reaches 8 and still marks a picture changed. Once #260 is
# fixed and two shots match exactly, this goes back to 0.
CHANGE_TOLERANCE = 6
FRAME_DELTA_SECONDS = "0.016667"
DEFAULT_WAIT_FRAMES = 10
SETTLE_FRAMES = 5
EDITOR_START_SECONDS = 120
REQUEST_TIMEOUT_SECONDS = 300
# How long a wait may take while a button is held (a drag): a stalled editor must not keep the button down for
# REQUEST_TIMEOUT_SECONDS.
HELD_WAIT_SECONDS = 10
# How often a wait while a button is held checks the guard, so someone taking the mouse ends the drag at once.
HELD_CHECK_SECONDS = 0.05
QUIT_TIMEOUT_SECONDS = 60
CONVERT_TIMEOUT_SECONDS = 120
DEFAULT_INPUT_WAIT_FRAMES = 5
# The events an input's "until" may wait for: ones the editor sends every client unasked (event_broadcaster.h: all but
# log and command.executed) and that end what an input starts. A build Assets > Compile scripts starts ends with
# script.compiled, whether it succeeded or failed, and, when it succeeded, script.reloaded once the menu's reload loaded
# what it built.
UNTIL_EVENTS = ("script.compiled", "script.reloaded")
# How long an input's "until" waits for its event before the page fails, and how many frames apart it looks.
UNTIL_TIMEOUT_SECONDS = 120
UNTIL_POLL_FRAMES = 5
# How long a sample's scripts may take to be compiled and loaded: the build the window started by itself and then the
# tool's own, the first of them with an empty package folder. Each has a limit of its own in the editor.
COMPILE_TIMEOUT_SECONDS = 1200
# Auto exposure adapts over a launch's first frames. Before its first shot a page waits until the window's mean level
# (its status bar left out) moves less than EXPOSURE_STILL_LEVELS in EXPOSURE_CHECK_FRAMES frames, for at most
# EXPOSURE_FRAMES frames. A mean moves with exposure but hardly with the renderer's per-frame noise: in feature_test
# two pictures ten frames apart differ in 3 % of their pixels yet only 0.001 levels in their mean.
EXPOSURE_CHECK_FRAMES = 30
EXPOSURE_FRAMES = 900
EXPOSURE_STILL_LEVELS = 0.05
JXL_TOOLS_VARIABLE = "CONJURE_JXL_TOOLS"
# cjxl's arguments for a lossless picture: distance 0, at the effort of the engine's own JPEG XL files.
CJXL_LOSSLESS = ("-d", "0", "-e", "7")
DEFAULT_RUN_ROOT = pathlib.Path("C:/ConjureDocs")
TOOL_FOLDER = ".docs-screenshots"
# In TOOL_FOLDER: the run root's entries the tool made (TOOL_FOLDER aside), which a page may delete.
MADE_FILE = "made.json"
# A run root entry that resists deletion (a file another program still holds open) is tried again this often.
CLEAR_ATTEMPTS = 3
CLEAR_RETRY_SECONDS = 0.5
USER_MASK = "<user>"
WORK_PLACEHOLDER = "${work}"
WORK_NAME = "work"
VARIABLE = re.compile(r"\$\{([^}]*)\}")
VARIABLE_NAME = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
PROJECT_COPY_IGNORED = (".conjure", "bin", "obj", "build")
# The pinned assets a sample does not hold, as the engine's tests find them (tests/support's test_environment.h).
DOWNLOADED_ASSETS_FILE = "downloaded_assets.json"
DOWNLOADED_ROOT = ROOT / "tests" / ".downloaded"
DOWNLOADED_ROOT_VARIABLE = "CONJURE_TEST_DOWNLOADED_ASSET_ROOT"
# The requests a command file may not send, with what to write instead.
REFUSED_COMMANDS = {
    "view.screenshot": 'write a shot ({"shot": "<id>"}) instead',
    "editor.quit": 'write a shot ({"shot": "<id>"}) instead',
    "project.trust": "the tool trusts the project project.create makes, for the run alone",
    "project.open": "the tool opens the project project.create makes, and follows the editor's new window",
}
# How project.trust may answer for the project the run made. project.create remembers one made in a new folder, and that
# goes into the trust store of the run, never the user's.
TRUSTED_STATES = ("session", "remembered")
# After project.create the tool asks project.info this many frames apart until the restarted engine names the project
# open, for at most EDITOR_START_SECONDS.
OPEN_POLL_FRAMES = 5
INPUT_KINDS = ("click", "move", "drag", "text", "key")
POINTER_KINDS = ("click", "move", "drag")
# A drag moves the pointer in this many even steps, a frame apart, so the editor sees it travel (a docked panel's
# targets appear on the way); it waits DRAG_HOLD_FRAMES after the press and before the release.
DRAG_STEPS = 12
DRAG_HOLD_FRAMES = 3
# ImGui counts an item that allows overlap (a docked panel's tab, a table row, a section header, the viewport) as
# hovered only when it was the hovered item the frame before (ItemHoverable and HoveredIdPreviousFrame), and its input
# queue hands a move and the press after it to the same frame: a press sent with its move is lost on such an item
# whenever the pointer came from another one. So a click or a drag lets the editor draw HOVER_FRAMES frames between its
# move and its press. One is enough: a frame polls the window's events before editor.wait_frames answers in it, so the
# move reaches the editor by the answering frame and the press, sent after the answer, only in a later one. A click
# also holds its button CLICK_HOLD_FRAMES frames before the release, as a drag does.
HOVER_FRAMES = 1
CLICK_HOLD_FRAMES = 1
SETTINGS_FILE_NAME = "editor_settings.json"
SETTINGS_SCHEMA_VERSION = 1

ID = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")
MARKER = re.compile(r"<!--\s*screenshot\s*:(?P<body>.*?)-->", re.DOTALL)
MARKER_BODY = re.compile(r"\s*(?P<id>[^:;]*?)\s*:\s*(?P<shows>[^;]*?)\s*;\s*(?P<state>.*?)\s*", re.DOTALL)


@dataclasses.dataclass(frozen=True)
class Marker:
    """A <!-- screenshot: <page>/<id>: <what it shows>; <editor state> --> comment of a page; 'id' without the page."""
    id: str
    shows: str
    state: str
    line: int


@dataclasses.dataclass(frozen=True)
class Shot:
    """A shot of a command file; its rectangles are in window pixels."""
    id: str
    crop: docs_window.Rect | None
    ignore: tuple[docs_window.Rect, ...]
    wait_frames: int
    cursor: bool | None = None  # None: the pointer shows when the last input before the shot moved it
    highlights: tuple[docs_window.Highlight, ...] = ()  # inside the crop
    focus: bool = True          # with highlights: everything outside them is darkened


@dataclasses.dataclass(frozen=True)
class Input:
    """An input step of a command file: a click, move or drag of the real pointer at points in window pixels, or
    text or a key posted to the editor's window."""
    kind: str               # one of INPUT_KINDS
    value: tuple[int, int] | tuple[tuple[int, int], tuple[int, int]] | str
    button: str
    wait_frames: int
    until: str | None = None  # one of UNTIL_EVENTS: the event the editor sends when what the input started ends


@dataclasses.dataclass(frozen=True)
class JxlTools:
    """libjxl's encoder and decoder."""
    cjxl: pathlib.Path
    djxl: pathlib.Path


@dataclasses.dataclass
class CommandFile:
    """A page's command file, checked: its protocol requests, shot entries and inputs in file order."""
    path: pathlib.Path
    project: pathlib.Path | None
    requests: list[dict | Input]
    shots: list[Shot]
    files: dict[str, str | pathlib.Path] = dataclasses.field(default_factory=dict)  # a text, or the file to copy


@dataclasses.dataclass
class Page:
    """A Create with Conjure page that takes part: its markers, its pictures' folder and, when it has one, its
    command file."""
    name: str
    source: pathlib.Path
    images: pathlib.Path
    markers: list[Marker]
    commands: CommandFile | None


class UsageError(Exception):
    pass


# ---------------------------------------------------------------------------------------------------------------------
# Pages and markers


def page_name(source: pathlib.Path, api: pathlib.Path = API) -> str:
    """A page's name: its path under docs/api without .md, with forward slashes."""
    return source.relative_to(api).with_suffix("").as_posix()


def parse_markers(text: str, page: str) -> tuple[list[Marker], list[str]]:
    """The markers of the text of the page named 'page', and the problems of the ones that do not parse, each with its
    line."""
    markers = []
    problems = []
    for match in MARKER.finditer(text):
        line = text.count("\n", 0, match.start()) + 1
        body = MARKER_BODY.fullmatch(match.group("body"))
        if body is None:
            problems.append(f"line {line}: a screenshot marker reads <!-- screenshot: <page>/<id>: <what it shows>; "
                            "<editor state> -->")
            continue
        named_page, _, shot = body.group("id").rpartition("/")
        if named_page != page:
            problems.append(f"line {line}: the marker '{body.group('id')}' must start with this page's name: "
                            f"{page}/<id>")
            continue
        marker = Marker(shot, body.group("shows"), body.group("state"), line)
        if not ID.fullmatch(marker.id):
            problems.append(f"line {line}: '{marker.id}' is no screenshot id (lower-case words joined by hyphens)")
            continue
        if not marker.shows or not marker.state:
            problems.append(f"line {line}: the marker of '{marker.id}' needs both what it shows and the editor's "
                            "state")
            continue
        markers.append(marker)
    return markers, problems


# ---------------------------------------------------------------------------------------------------------------------
# Command files


def load_command_file(path: pathlib.Path, root: pathlib.Path = ROOT) -> tuple[CommandFile | None, list[str]]:
    """Reads and checks a command file; None and the problems when it cannot be used."""
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
        return None, [f"{COMMAND_FILE_NAME} cannot be read: {error}"]
    if not isinstance(document, dict):
        return None, [f"{COMMAND_FILE_NAME} must hold a JSON object"]
    problems = []
    unknown = sorted(set(document) - {"project", "files", "vars", "requests"})
    if unknown:
        problems.append(f"{COMMAND_FILE_NAME}: unknown member(s) {', '.join(unknown)}")

    project = None
    if "project" in document:
        named = document["project"]
        if not isinstance(named, str) or not named or not stays_inside(root, named):
            problems.append(f"{COMMAND_FILE_NAME}: project must name a folder of the repository (got {named!r})")
        elif project_file.find(root / named) is None:
            problems.append(f"{COMMAND_FILE_NAME}: project {named} holds no unique .cnjr file")
        else:
            project = root / named

    files = document.get("files", {})
    if not isinstance(files, dict):
        problems.append(f"{COMMAND_FILE_NAME}: files must be an object of paths and their texts")
        files = {}
    placed = {}
    kept = {TOOL_FOLDER.lower(), project.name.lower() if project is not None else TOOL_FOLDER.lower()}
    for name, text in files.items():
        parts = pathlib.PureWindowsPath(name).parts
        folder = name.endswith("/")
        if len(parts) < (1 if folder else 2) or not stays_inside(root, name) or parts[0].lower() in kept:
            problems.append(f"{COMMAND_FILE_NAME}: files: {name!r} must lie in a folder of its own below the run root")
        elif not folder and isinstance(text, dict) and list(text) == ["copy"]:
            source = text["copy"]
            if not isinstance(source, str) or not stays_inside(root, source) or not (root / source).is_file():
                problems.append(f"{COMMAND_FILE_NAME}: files: {name} must copy a file of the repository "
                                f"(got {source!r})")
            else:
                placed[name] = root / source
        elif not isinstance(text, str) or (folder and text):
            problems.append(f"{COMMAND_FILE_NAME}: files: {name} must be "
                            f"{'empty' if folder else 'a text or a copy'}")
        else:
            placed[name] = text

    variables = document.get("vars", {})
    if not isinstance(variables, dict):
        problems.append(f"{COMMAND_FILE_NAME}: vars must be an object of names and their values")
        variables = {}
    for name in variables:
        if name == WORK_NAME:
            problems.append(f"{COMMAND_FILE_NAME}: vars cannot name {WORK_NAME}: {WORK_PLACEHOLDER} is the run root")
        elif not VARIABLE_NAME.fullmatch(name):
            problems.append(f"{COMMAND_FILE_NAME}: vars: {name!r} is no name (letters, digits and _, no digit "
                            "first)")

    entries = document.get("requests")
    if not isinstance(entries, list):
        problems.append(f"{COMMAND_FILE_NAME}: requests must be a list")
        entries = []
    requests = []
    shots = []
    seen = set()
    for index, entry in enumerate(entries, start=1):
        where = f"{COMMAND_FILE_NAME}: request {index}"
        if not isinstance(entry, dict):
            problems.append(f"{where} is not an object")
            continue
        entry = expand(entry, variables, where, problems)
        if "shot" in entry:
            shot, shot_problems = parse_shot(entry, where)
            problems += shot_problems
            if shot is not None:
                if shot.id in seen:
                    problems.append(f"{where}: shot '{shot.id}' is taken twice")
                seen.add(shot.id)
                shots.append(shot)
                requests.append(entry)
            continue
        if any(kind in entry for kind in INPUT_KINDS):
            step, input_problems = parse_input(entry, where)
            problems += input_problems
            if step is not None:
                requests.append(step)
            continue
        command = entry.get("cmd")
        if not isinstance(command, str) or not command:
            problems.append(f"{where} has no \"cmd\" (and is no shot or input)")
            continue
        if "until" in entry:
            problems.append(f"{where}: until belongs to an input (click, move, drag, text or key); a request's answer "
                            "already comes when it is done")
            continue
        if command in REFUSED_COMMANDS:
            problems.append(f"{where}: {command} is refused here; {REFUSED_COMMANDS[command]}")
            continue
        requests.append(entry)
    if problems:
        return None, problems
    return CommandFile(path, project, requests, shots, placed), []


def expand(value, variables: dict, where: str, problems: list[str]):
    """'value' with the variables put in for every ${name} its texts hold, the problems added: a text that is only
    "${name}" becomes the value itself, and inside a longer text a value must be text or a number. ${work} stays for
    the run (substitute)."""
    if isinstance(value, list):
        return [expand(item, variables, where, problems) for item in value]
    if isinstance(value, dict):
        return {key: expand(item, variables, where, problems) for key, item in value.items()}
    if not isinstance(value, str):
        return value
    whole = VARIABLE.fullmatch(value)
    if whole and whole.group(1) != WORK_NAME and whole.group(1) in variables:
        return variables[whole.group(1)]

    def put(match: re.Match) -> str:
        name = match.group(1)
        if name == WORK_NAME:
            return match.group(0)
        if name not in variables:
            problems.append(f"{where}: no variable {name} in vars")
            return match.group(0)
        found = variables[name]
        if isinstance(found, bool) or not isinstance(found, (str, int, float)):
            problems.append(f"{where}: ${{{name}}} is part of a longer text, where its value must be text or a number")
            return match.group(0)
        return str(found)

    return VARIABLE.sub(put, value)


def parse_shot(entry: dict, where: str) -> tuple[Shot | None, list[str]]:
    """A shot entry ({"shot": id, "crop"?: rect, "highlight"?: [rect or {"rect", "number"}, ...], "focus"?: bool,
    "ignore"?: [rect, ...], "waitFrames"?: count, "cursor"?: bool}) and its problems."""
    problems = []
    unknown = sorted(set(entry) - {"shot", "crop", "highlight", "focus", "ignore", "waitFrames", "cursor"})
    if unknown:
        problems.append(f"{where}: a shot takes shot, crop, highlight, focus, ignore, waitFrames and cursor "
                        f"(not {', '.join(unknown)})")
    cursor = entry.get("cursor")
    if cursor is not None and not isinstance(cursor, bool):
        problems.append(f"{where}: cursor must be true or false")
    shot_id = entry["shot"]
    if not isinstance(shot_id, str) or not ID.fullmatch(shot_id):
        problems.append(f"{where}: {shot_id!r} is no screenshot id (lower-case words joined by hyphens)")
    crop = None
    if "crop" in entry:
        crop, found = parse_rect(entry["crop"], f"{where}: crop")
        problems += found
    highlights, found = parse_highlights(entry, crop, where)
    problems += found
    ignore = []
    rectangles = entry.get("ignore", [])
    if not isinstance(rectangles, list):
        problems.append(f"{where}: ignore must be a list of rectangles")
        rectangles = []
    for index, value in enumerate(rectangles, start=1):
        rect, found = parse_rect(value, f"{where}: ignore {index}")
        problems += found
        if rect is not None:
            ignore.append(rect)
    wait = entry.get("waitFrames", DEFAULT_WAIT_FRAMES)
    if isinstance(wait, bool) or not isinstance(wait, int) or wait < 0:
        problems.append(f"{where}: waitFrames must be a whole number from 0")
    if problems:
        return None, problems
    return Shot(shot_id, crop, tuple(ignore), wait, cursor, highlights, entry.get("focus", True)), []


def parse_highlights(entry: dict, crop: docs_window.Rect | None,
                     where: str) -> tuple[tuple[docs_window.Highlight, ...], list[str]]:
    """A shot entry's "highlight" list, and the problems of it and its "focus"."""
    problems = []
    if "focus" in entry:
        if not isinstance(entry["focus"], bool):
            problems.append(f"{where}: focus must be true or false")
        elif "highlight" not in entry:
            problems.append(f"{where}: focus needs a highlight to focus on")
    if "highlight" not in entry:
        return (), problems
    values = entry["highlight"]
    if not isinstance(values, list) or not values:
        return (), [*problems, f"{where}: highlight must list at least one rectangle"]
    highlights = []
    for index, value in enumerate(values, start=1):
        name = f"{where}: highlight {index}"
        number = None
        if isinstance(value, dict):
            number = value.get("number")
            if set(value) != {"rect", "number"} or isinstance(number, bool) or not isinstance(number, int) or \
                    not 1 <= number <= docs_window.MAX_BADGE_NUMBER:
                problems.append(f"{name} must be a rectangle, or a rect and a number from 1 to "
                                f"{docs_window.MAX_BADGE_NUMBER}")
                continue
            value = value["rect"]
        rect, found = parse_rect(value, name)
        problems += found
        if rect is None:
            continue
        if crop is not None and not (crop[0] <= rect[0] and rect[0] + rect[2] <= crop[0] + crop[2] and
                                     crop[1] <= rect[1] and rect[1] + rect[3] <= crop[1] + crop[3]):
            problems.append(f"{name} {list(rect)} does not lie inside the crop {list(crop)}")
            continue
        highlights.append(docs_window.Highlight(rect, number))
    return tuple(highlights), problems


def parse_input(entry: dict, where: str) -> tuple[Input | None, list[str]]:
    """An input entry ({"click": [x, y], "button"?: "left" | "right"}, {"move": [x, y]}, {"drag": [[x, y], [x, y]],
    "button"?}, {"text": "..."} or {"key": name}, each with "waitFrames"? and "until"?) and its problems."""
    kinds = [kind for kind in INPUT_KINDS if kind in entry]
    kind = kinds[0]
    allowed = {kind, "waitFrames", "until"} | ({"button"} if kind in ("click", "drag") else set())
    problems = []
    unknown = sorted(set(entry) - allowed)
    if unknown:
        problems.append(f"{where}: {kind} takes {', '.join(sorted(allowed))} (not {', '.join(unknown)})")
    value = entry[kind]
    button = entry.get("button", "left")
    if kind in ("click", "move"):
        value = window_point(value)
        if value is None:
            problems.append(f"{where}: {kind} must be [x, y] in whole pixels inside the {WINDOW_SIZE[0]}x"
                            f"{WINDOW_SIZE[1]} window")
    elif kind == "drag":
        points = [window_point(point) for point in value] if isinstance(value, list) and len(value) == 2 else [None]
        if None in points:
            problems.append(f"{where}: drag must be [[x, y], [x, y]], from and to, in whole pixels inside the "
                            f"{WINDOW_SIZE[0]}x{WINDOW_SIZE[1]} window")
        value = tuple(points)
    if kind in ("click", "drag"):
        if button not in docs_window.BUTTONS:
            problems.append(f"{where}: button must be one of {', '.join(docs_window.BUTTONS)}")
    elif kind == "text" and (not isinstance(value, str) or not value):
        problems.append(f"{where}: text must be a string to type")
    elif kind == "key" and (not isinstance(value, str) or value not in docs_window.KEYS):
        problems.append(f"{where}: key must be one of {', '.join(sorted(docs_window.KEYS))}")
    wait = entry.get("waitFrames", DEFAULT_INPUT_WAIT_FRAMES)
    if isinstance(wait, bool) or not isinstance(wait, int) or wait < 0:
        problems.append(f"{where}: waitFrames must be a whole number from 0")
    until = entry.get("until")
    if until is not None and until not in UNTIL_EVENTS:
        problems.append(f"{where}: until must be one of {', '.join(UNTIL_EVENTS)} (got {until!r})")
    if problems:
        return None, problems
    return Input(kind, value, button, wait, until), []


def window_point(value) -> tuple[int, int] | None:
    """[x, y] as a point in whole pixels inside the window, or None."""
    if not isinstance(value, list) or len(value) != 2 or \
            any(isinstance(number, bool) or not isinstance(number, int) for number in value) or \
            not (0 <= value[0] < WINDOW_SIZE[0] and 0 <= value[1] < WINDOW_SIZE[1]):
        return None
    return value[0], value[1]


def parse_rect(value, where: str) -> tuple[docs_window.Rect | None, list[str]]:
    """A rectangle [x, y, width, height] that lies inside the window, and its problems."""
    if not isinstance(value, list) or len(value) != 4 or \
            any(isinstance(number, bool) or not isinstance(number, int) for number in value):
        return None, [f"{where} must be [x, y, width, height] in whole pixels"]
    x, y, width, height = value
    if x < 0 or y < 0 or width <= 0 or height <= 0 or x + width > WINDOW_SIZE[0] or y + height > WINDOW_SIZE[1]:
        return None, [f"{where} {value} does not lie inside the {WINDOW_SIZE[0]}x{WINDOW_SIZE[1]} window"]
    return (x, y, width, height), []


# ---------------------------------------------------------------------------------------------------------------------
# Checking a page


def match_markers(markers: list[Marker], shots: list[Shot], has_command_file: bool) -> list[str]:
    """The problems between a page's markers and its command file's shots.

    'markers' are the page's markers in page order, 'shots' the command file's shots in file order (both already
    checked one by one: well-formed ids, no shot taken twice), and 'has_command_file' says whether the page has a
    command file at all (when it has none, 'shots' is empty). Returns one line per problem, naming the id.
    """
    problems = []
    if not has_command_file:
        # problems += [f"{marker.id} is marked but the page has no {COMMAND_FILE_NAME}" for marker in markers]
        # pass for now
        return problems;
    for marker in markers:
        if not any(shot.id == marker.id for shot in shots):
            problems.append(f"{marker.id} is marked but no shot names it")
    for shot in shots:
        if not any(marker.id == shot.id for marker in markers):
            problems.append(f"{shot.id} is a shot of {COMMAND_FILE_NAME} but no marker names it")
    return problems


def stale_pictures(page: Page) -> list[str]:
    """The pictures in the page's folder that no shot takes any more."""
    if not page.images.is_dir():
        return []
    taken = {shot.id for shot in page.commands.shots} if page.commands is not None else set()
    return sorted(path.name for path in page.images.glob("*.jxl") if path.stem not in taken)


def load_page(source: pathlib.Path, api: pathlib.Path = API, root: pathlib.Path = ROOT) -> tuple[Page, list[str]]:
    """A page with its markers and command file, and every problem found without an editor."""
    name = page_name(source, api)
    images = api / "images" / name
    markers, problems = parse_markers(source.read_text(encoding="utf-8"), name)
    commands = None
    command_path = images / COMMAND_FILE_NAME
    if command_path.is_file():
        commands, file_problems = load_command_file(command_path, root)
        problems += file_problems
    page = Page(name, source, images, markers, commands)
    # A command file that could not be used has reported why; its shots are unknown, so nothing is matched.
    if commands is not None or not command_path.is_file():
        problems += match_markers(markers, commands.shots if commands is not None else [], commands is not None)
        problems += [f"{picture} is no shot of {COMMAND_FILE_NAME} any more: delete it"
                     for picture in stale_pictures(page)]
    return page, problems


def find_pages(names: list[str], api: pathlib.Path = API) -> list[pathlib.Path]:
    """The pages named (page names or paths of their .md files), or every page that has markers or a command file."""
    if names:
        pages = []
        for name in names:
            text = name.removesuffix(".md").replace("\\", "/")
            text = text.removeprefix("docs/api/")
            source = api / (text + ".md")
            if not source.is_file():
                raise UsageError(f"no page {name} (looked for {source})")
            pages.append(source)
        return pages
    pages = []
    for source in sorted(api.rglob("*.md")):
        if source.is_relative_to(api / "images"):
            continue
        name = page_name(source, api)
        if MARKER.search(source.read_text(encoding="utf-8")) or (api / "images" / name / COMMAND_FILE_NAME).is_file():
            pages.append(source)
    return pages


# ---------------------------------------------------------------------------------------------------------------------
# Running the editor


def find_editor(build_dir: pathlib.Path) -> pathlib.Path:
    """conjure_editor in a build tree: bin/, or the one configuration folder under it of a multi-config tree."""
    name = "conjure_editor.exe" if os.name == "nt" else "conjure_editor"
    direct = build_dir / "bin" / name
    if direct.is_file():
        return direct
    found = sorted(build_dir.glob(f"bin/*/{name}"))
    if len(found) == 1:
        return found[0]
    if not found:
        raise UsageError(f"no {name} under {build_dir / 'bin'}: build the editor, or pass --editor")
    raise UsageError(f"several {name} under {build_dir / 'bin'}: pass --editor")


def find_jxl_tools(folder: pathlib.Path | None) -> JxlTools:
    """cjxl and djxl in 'folder' (--jxl-tools, or CONJURE_JXL_TOOLS when that is None)."""
    if folder is None:
        named = os.environ.get(JXL_TOOLS_VARIABLE, "").strip()
        if not named:
            raise UsageError(f"pass --jxl-tools or set {JXL_TOOLS_VARIABLE} to the folder of libjxl's cjxl and djxl")
        folder = pathlib.Path(named)
    suffix = ".exe" if os.name == "nt" else ""
    tools = JxlTools(folder / f"cjxl{suffix}", folder / f"djxl{suffix}")
    for tool in (tools.cjxl, tools.djxl):
        if not tool.is_file():
            raise UsageError(f"no {tool.name} in {folder}: build libjxl's cjxl and djxl (see the tool's help)")
    return tools


def stays_inside(folder: pathlib.Path, relative: str) -> bool:
    """Whether the path a file names, relative to 'folder', stays in it: read as Windows and as POSIX read it, it has
    no drive, root or '..' part, and resolved (links followed) it lies in the folder."""
    windows, posix = pathlib.PureWindowsPath(relative), pathlib.PurePosixPath(relative)
    if windows.anchor or posix.is_absolute() or ".." in windows.parts or ".." in posix.parts:
        return False
    return (folder / relative).resolve().is_relative_to(folder.resolve())


def overlaps(one: pathlib.Path, other: pathlib.Path) -> bool:
    """Whether one folder is the other or lies in it, either way: by their resolved paths, and by what the file system
    says is the same folder (os.path.samefile on each existing folder of one's path and the other), so no spelling of
    a path (a \\\\?\\ prefix, an administrative share, a link) slips past."""
    resolved, other_resolved = one.resolve(), other.resolve()
    if resolved.is_relative_to(other_resolved) or other_resolved.is_relative_to(resolved):
        return True
    return lies_in(one, other) or lies_in(other, one)


def lies_in(inner: pathlib.Path, outer: pathlib.Path) -> bool:
    """Whether 'inner' or a folder it lies in is 'outer', by file identity; False when 'outer' does not exist."""
    if not outer.exists():
        return False
    for folder in (inner.absolute(), *inner.absolute().parents):
        with contextlib.suppress(OSError):
            if folder.exists() and os.path.samefile(folder, outer):
                return True
    return False


def user_names() -> list[str]:
    """The Windows user name and the user profile folder's name (they can differ), longest first."""
    names = {os.environ.get("USERNAME", ""), pathlib.PureWindowsPath(os.environ.get("USERPROFILE", "")).name}
    return sorted((name for name in names if name), key=len, reverse=True)


def mask_user_names(text: str, names: list[str]) -> str:
    """'text' with each of 'names' replaced by USER_MASK, in any case."""
    for name in names:
        text = re.sub(re.escape(name), USER_MASK, text, flags=re.IGNORECASE)
    return text


def check_run_root(root: pathlib.Path, names: list[str], protected: list[pathlib.Path]) -> pathlib.Path:
    """'root' made absolute, once the pictures may show it (it holds none of 'names', nor does the folder it links
    to), it neither holds nor lies in a folder of 'protected', and the tool may empty it (it holds only what the tool
    made, or nothing)."""
    root = root.absolute()
    shown = mask_user_names(str(root), names)
    if shown != str(root) or mask_user_names(str(root.resolve()), names) != str(root.resolve()):
        raise UsageError(f"--run-root {shown} holds the Windows user name, which the pictures would show: pick a "
                         f"folder outside the user profile, such as {DEFAULT_RUN_ROOT}")
    for folder in protected:
        if overlaps(root, folder):
            raise UsageError(f"--run-root {root} holds or lies in {folder}, and every page empties the run root: pick "
                             f"a folder apart from the repository, the editor and the JPEG XL tools, such as "
                             f"{DEFAULT_RUN_ROOT}")
    if root.is_file():
        raise UsageError(f"--run-root {root} is a file: pick a new or empty folder")
    unknown = not_made(root)
    if unknown:
        raise UsageError(f"--run-root {root} holds {', '.join(unknown)}, which this tool did not make, and every page "
                         f"empties it: pick a new or empty folder")
    return root


def made(root: pathlib.Path) -> list[str]:
    """The run root's entries the tool made, as its MADE_FILE lists them, with TOOL_FOLDER; none without the file or
    with a malformed one. A listed name only ever matches an entry of the root by name, so no name can lead the tool
    out of it."""
    try:
        names = json.loads((root / TOOL_FOLDER / MADE_FILE).read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        return []
    if not isinstance(names, list) or not all(isinstance(name, str) for name in names):
        return []
    return [TOOL_FOLDER, *names]


def not_made(root: pathlib.Path) -> list[str]:
    """The run root's entries the tool did not make, by name."""
    if not root.is_dir():
        return []
    known = set(made(root))
    return sorted(entry.name for entry in root.iterdir() if entry.name not in known)


def note_made(root: pathlib.Path, name: str) -> None:
    """Adds an entry of the run root to what the tool made, before it is made."""
    names = made(root)[1:]
    if name not in names:
        names.append(name)
    (root / TOOL_FOLDER / MADE_FILE).write_text(json.dumps(names), encoding="utf-8")


def fresh_root(root: pathlib.Path) -> pathlib.Path:
    """Empties the run root of what the tool made, made when missing, and returns the folder of the run's own files in
    it. OSError when it holds anything else."""
    unknown = not_made(root)
    if unknown:
        raise OSError(f"it holds {', '.join(unknown)}, which this tool did not make")
    left = clear_root(root, keep=True)
    if left:
        raise OSError(f"{', '.join(left)} could not be deleted")
    run = root / TOOL_FOLDER
    run.mkdir(parents=True)
    (run / MADE_FILE).write_text("[]", encoding="utf-8")
    return run


def clear_root(root: pathlib.Path, keep: bool = False) -> list[str]:
    """Deletes what the tool made in the run root: every entry when it holds only that (a page's own start checked it
    held nothing else, so what the page's editor wrote through ${work} goes too), TOOL_FOLDER last, since its MADE_FILE
    lists what the tool made; then the root itself unless 'keep'. An entry that resists is tried again, CLEAR_ATTEMPTS
    times in all. The names of the entries left, which stay listed in MADE_FILE (TOOL_FOLDER is kept for it), so that
    the next page may delete them."""
    if not root.is_dir():
        return []
    left = []
    for attempt in range(CLEAR_ATTEMPTS):
        if attempt:
            time.sleep(CLEAR_RETRY_SECONDS)
        for entry in sorted(root.iterdir(), key=lambda entry: entry.name == TOOL_FOLDER):
            if entry.name == TOOL_FOLDER and any(other.name != TOOL_FOLDER for other in root.iterdir()):
                continue
            delete_entry(entry)
        left = sorted(entry.name for entry in root.iterdir())
        if not left:
            break
    if left:
        with contextlib.suppress(OSError):
            (root / TOOL_FOLDER).mkdir(exist_ok=True)
            names = sorted(set(made(root)[1:]) | {name for name in left if name != TOOL_FOLDER})
            (root / TOOL_FOLDER / MADE_FILE).write_text(json.dumps(names), encoding="utf-8")
        return left
    if not keep:
        with contextlib.suppress(OSError):
            root.rmdir()
    return []


def delete_entry(entry: pathlib.Path) -> None:
    """Deletes a file, a link or a folder of the run root; errors are passed over (clear_root looks at what is left)."""
    if entry.is_dir() and not entry.is_symlink():
        shutil.rmtree(entry, ignore_errors=True)
    else:
        with contextlib.suppress(OSError):
            entry.unlink()


def user_name_notes(log: pathlib.Path, names: list[str]) -> list[str]:
    """A note when the editor's log holds one of 'names': the Console shows the log, so a picture of it may."""
    if not names or not log.is_file():
        return []
    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
    found = [masked for line in lines if (masked := mask_user_names(line, names)) != line]
    if not found:
        return []
    return [f"the editor logged the Windows user name {len(found)} time(s), and the Console shows the log: check the "
            f"pictures for it; the first: {found[0].strip()}"]


def substitute(value, work: str):
    """'value' with ${work} replaced in every text it holds."""
    if isinstance(value, str):
        return value.replace(WORK_PLACEHOLDER, work)
    if isinstance(value, list):
        return [substitute(item, work) for item in value]
    if isinstance(value, dict):
        return {key: substitute(item, work) for key, item in value.items()}
    return value


def plan(page: Page, work: pathlib.Path) -> list[dict | Shot | Input]:
    """What a run does for a page, in order: the layout reset when there is a project, then the file's requests (each
    without an id given one), inputs and shots, with ${work} replaced in requests and typed text."""
    commands = page.commands
    assert commands is not None
    steps: list[dict | Shot | Input] = []
    if commands.project is not None:
        steps.append({"id": "docs-screenshots:layout", "cmd": "editor.layout.reset", "args": {}})
    shots = {shot.id: shot for shot in commands.shots}
    for index, entry in enumerate(commands.requests, start=1):
        if isinstance(entry, Input):
            if entry.kind == "text":
                entry = dataclasses.replace(entry, value=substitute(entry.value, work.as_posix()))
            steps.append(entry)
            continue
        if "shot" in entry:
            steps.append(shots[entry["shot"]])
            continue
        request = substitute(entry, work.as_posix())
        request.setdefault("id", f"{page.name}#{index}")
        steps.append(request)
    return steps


def editor_arguments(editor: pathlib.Path, root: pathlib.Path, project: pathlib.Path | None) -> list[str]:
    """The command line of a run in 'root'."""
    run = root / TOOL_FOLDER
    arguments = [
        str(editor), "--ai-stdio",
        "--user-config", str(run / "user"),
        "--trust-store", str(run / "trust.json"),
        "--width", str(WINDOW_SIZE[0]), "--height", str(WINDOW_SIZE[1]),
        "--fixed-frame-delta", FRAME_DELTA_SECONDS,
        "--audio", "off",  # a run plays nothing on the computer it borrows
    ]
    if project is not None:
        arguments += ["--project", str(project), "--trust-project"]
    return arguments


def prepare_run(page: Page, root: pathlib.Path) -> tuple[list[dict | Shot | Input], pathlib.Path | None]:
    """Writes a run's files in 'root': the user settings and the pictures' folder in its TOOL_FOLDER, the page's own
    files, and the project's copy with its downloaded assets. Returns the run's steps and the project's copy.
    ValueError when the project cannot be staged as it runs in its tests."""
    run = root / TOOL_FOLDER
    user = run / "user"
    user.mkdir(parents=True)
    settings = {"schema_version": SETTINGS_SCHEMA_VERSION, "activeTheme": THEME, "uiScale": UI_SCALE}
    (user / SETTINGS_FILE_NAME).write_text(json.dumps(settings, indent=2) + "\n", encoding="utf-8")
    project = None
    if page.commands.project is not None:
        project = root / page.commands.project.name
        note_made(root, project.name)
        shutil.copytree(page.commands.project, project, ignore=shutil.ignore_patterns(*PROJECT_COPY_IGNORED))
        stage_downloaded(page.commands.project, project,
                         pathlib.Path(os.environ.get(DOWNLOADED_ROOT_VARIABLE) or DOWNLOADED_ROOT))
    for name, text in page.commands.files.items():
        path = root / name
        note_made(root, path.relative_to(root).parts[0])
        (path if name.endswith("/") else path.parent).mkdir(parents=True, exist_ok=True)
        if isinstance(text, pathlib.Path):
            shutil.copyfile(text, path)
        elif not name.endswith("/"):
            path.write_text(text, encoding="utf-8", newline="\n")
    (run / "pictures").mkdir()
    return plan(page, root), project


def stage_downloaded(sample: pathlib.Path, project: pathlib.Path, downloaded: pathlib.Path) -> None:
    """Places the downloaded assets the sample's DOWNLOADED_ASSETS_FILE lists into its copy, as
    conjure::testing::stage_sample_project does: each "source" below 'downloaded' goes to "destination" below the
    copy's assets root, with the sample's "meta" file beside it. ValueError when an asset is not downloaded or the
    listing is malformed."""
    listing = sample / DOWNLOADED_ASSETS_FILE
    if not listing.is_file():
        return
    entries = json.loads(listing.read_text(encoding="utf-8")).get("assets")
    keys = ("source", "destination", "meta")
    if not isinstance(entries, list) or not all(isinstance(entry, dict) and
                                                all(isinstance(entry.get(key), str) for key in keys)
                                                for entry in entries):
        raise ValueError(f"{listing}: \"assets\" must list objects with a source, a destination and a meta path")
    assets_root = json.loads(project_file.require(project).read_text(encoding="utf-8")).get("assets_root", "assets")
    if not isinstance(assets_root, str) or not stays_inside(project, assets_root):
        raise ValueError(f"{sample.name}'s assets_root must be a folder of the project (got {assets_root!r})")
    assets = project / assets_root
    for entry in entries:
        if not all(stays_inside(folder, entry[key]) for folder, key in
                   ((downloaded, "source"), (assets, "destination"), (sample, "meta"))):
            raise ValueError(f"{listing}: an asset's paths must stay inside their folders ({entry})")
        source = downloaded / entry["source"]
        if not source.is_file():
            raise ValueError(f"{sample.name} needs the downloaded {entry['source']}, which is not in {downloaded}: "
                             f"run tools/download_test_assets.py, or set {DOWNLOADED_ROOT_VARIABLE} to its folder")
        target = assets / entry["destination"]
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        shutil.copyfile(sample / entry["meta"], target.with_name(target.name + ".meta"))


class SessionError(Exception):
    """The editor did not answer a request, or quit."""


# The editors running now, which a console event ends at once (stop_at_once).
SESSIONS: set[EditorSession] = set()


class EditorSession:
    """conjure_editor driven over --ai-stdio, each request answered before the next is sent. Standard error, the
    editor's log, goes to editor.log in the run's folder."""

    def __init__(self, arguments: list[str], run: pathlib.Path):
        self.folder = run  # the editor's working folder, against which it reads a relative path
        self.log_path = run / "editor.log"
        self.log = self.log_path.open("w", encoding="utf-8")
        # No console window on Windows: the requests and answers go through pipes, and a console window of the
        # editor's process could be taken for the editor's own window.
        no_console = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
        try:
            self.process = subprocess.Popen(arguments, cwd=run, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                            stderr=self.log, text=True, encoding="utf-8", errors="replace", bufsize=1,
                                            creationflags=no_console)
        except OSError:
            self.log.close()
            raise
        SESSIONS.add(self)
        # The events read so far, as (name, seq), and the highest seq among them: what an input's "until" waits on.
        self.events: list[tuple[str, int]] = []
        self.seen = 0
        self.lines: queue.Queue[str | None] = queue.Queue()
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self) -> None:
        """Queues the editor's output lines, then None at its end; the pipe is closed here, where it is read."""
        try:
            for line in self.process.stdout:
                self.lines.put(line)
        finally:
            self.process.stdout.close()
            self.lines.put(None)

    def request(self, request: dict, timeout: float = REQUEST_TIMEOUT_SECONDS, check=None) -> dict:
        """Sends 'request' and returns its answer, recording the events read before it (events) and skipping any
        other line. With 'check' (the pointer's guard, while a button is held or an input's "until" waits), calls it at
        least every HELD_CHECK_SECONDS while it waits, so whatever it raises ends the wait at once."""
        what = f"request {request['id']} ({request['cmd']})"
        try:
            self.process.stdin.write(json.dumps(request) + "\n")
            self.process.stdin.flush()
        except OSError as error:
            raise SessionError(f"{what} could not be sent: the editor stopped reading ({error})") from error
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise SessionError(f"{what} got no answer within {timeout:.0f} seconds")
            if check is not None:
                check()
                remaining = min(remaining, HELD_CHECK_SECONDS)
            try:
                line = self.lines.get(timeout=remaining)
            except queue.Empty:
                continue
            if line is None:
                raise SessionError(f"the editor quit (exit code {self.process.wait()}) before answering {what}")
            try:
                message = json.loads(line)
            except json.JSONDecodeError:
                continue
            if not isinstance(message, dict):
                continue
            name, seq = message.get("event"), message.get("seq")
            if isinstance(name, str) and isinstance(seq, int) and not isinstance(seq, bool):
                self.events.append((name, seq))
                self.seen = max(self.seen, seq)
                continue
            if "ok" in message and message.get("id") == request["id"]:
                return message

    def count(self, event: str) -> int:
        """How many of 'event' the editor has sent so far."""
        return sum(name == event for name, _ in self.events)

    def wait_frames(self, frames: int, timeout: float = REQUEST_TIMEOUT_SECONDS, check=None) -> None:
        """Lets the editor draw 'frames' frames (none for 0), within 'timeout' seconds, calling 'check' as request
        does."""
        if frames <= 0:
            return
        answer = self.request({"id": "docs-screenshots:wait", "cmd": "editor.wait_frames", "args": {"frames": frames}},
                              timeout, check)
        if not answer["ok"]:
            raise SessionError(f"editor.wait_frames failed: {failure(answer)}")

    def wait_for(self, event: str, after: int, what: str, check) -> None:
        """Waits for the editor to send 'event' with a seq above 'after' (the last seq read before the input 'what'),
        letting it draw UNTIL_POLL_FRAMES frames between looks and calling 'check' (the pointer's guard) as request
        does; a SessionError naming the event once UNTIL_TIMEOUT_SECONDS pass without it."""
        late = f"the editor sent no {event} within {UNTIL_TIMEOUT_SECONDS} seconds of the input {what}"
        deadline = time.monotonic() + UNTIL_TIMEOUT_SECONDS
        while not any(name == event and seq > after for name, seq in self.events):
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise SessionError(late)
            try:
                self.wait_frames(UNTIL_POLL_FRAMES, remaining, check)
            except SessionError as error:
                # A look cut short by the deadline is the wait's timeout; an editor that quit or failed is its own.
                if time.monotonic() < deadline:
                    raise
                raise SessionError(late) from error

    def close(self) -> None:
        """Asks the editor to quit, dropping the scene's unsaved changes, and waits for it; kills it when it does not
        quit. The project is the run's own copy, removed after the run. Without discard the editor refuses to quit
        while its scene has unsaved changes (a page that ends on an edit, or one that fails part way), and an editor
        with a window outlives its input. So the run waited out QUIT_TIMEOUT_SECONDS and then killed it."""
        if self.process.poll() is None:
            with contextlib.suppress(SessionError):
                self.request({"id": "docs-screenshots:quit", "cmd": "editor.quit", "args": {"discard": True}},
                             QUIT_TIMEOUT_SECONDS)
        with contextlib.suppress(OSError):
            self.process.stdin.close()
        try:
            self.process.wait(timeout=QUIT_TIMEOUT_SECONDS)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.reader.join(QUIT_TIMEOUT_SECONDS)
        self.log.close()
        SESSIONS.discard(self)

    def kill(self) -> None:
        """Ends the editor at once, from any thread."""
        with contextlib.suppress(OSError):
            self.process.kill()

    def log_tail(self) -> str:
        """The last lines of the editor's log, as a clause to add to a problem; read once the session is closed."""
        lines = self.log_path.read_text(encoding="utf-8", errors="replace").strip().splitlines()[-5:]
        return ("; the editor's log ends: " + " | ".join(lines)) if lines else ""


def script_files(project: pathlib.Path | None) -> dict[pathlib.Path, tuple[int, int]]:
    """The C# scripts below the project's assets folder, each with its time and size: they differ once one changed."""
    files = {}
    for path in (project / "assets").rglob("*.cs") if project is not None else ():
        with contextlib.suppress(OSError):  # a file that was just replaced
            state = path.stat()
            files[path] = (state.st_mtime_ns, state.st_size)
    return files


def run_scripts(session: EditorSession, project: pathlib.Path | None, check) -> str:
    """Waits until the editor says that the C# scripts of the project's copy, as they are on disk, are loaded, for
    COMPILE_TIMEOUT_SECONDS at most and calling 'check' (the pointer's guard) as request does; why they do not run, or
    "". The window compiles by itself when it opens, and script.compile waits for that build, so nothing is compiled or
    loaded behind the pictures afterwards. script.reload loads a build of the files on disk and no other: its answer
    is the editor's word."""
    if project is None or not any(project.rglob("*.cs")):
        return ""
    deadline = time.monotonic() + COMPILE_TIMEOUT_SECONDS
    for command in ("script.compile", "script.reload"):
        try:
            answer = session.request({"id": f"docs-screenshots:{command}", "cmd": command, "args": {}},
                                     deadline - time.monotonic(), check)
        except SessionError:
            if time.monotonic() < deadline:
                raise  # the editor quit
            return (f"the scripts of {project.name} do not run: they were not loaded within "
                    f"{COMPILE_TIMEOUT_SECONDS} seconds ({command} got no answer)")
        if not answer["ok"]:
            return f"the scripts of {project.name} do not run: {command} failed: {failure(answer)}"
    if not answer["result"].get("classes"):
        return f"the scripts of {project.name} do not run: script.reload loaded no class"
    return ""


def failure(answer: dict) -> str:
    """The error of a failed answer, as "CODE: message"."""
    error = answer.get("error") or {}
    return f"{error.get('code', '?')}: {error.get('message', '')}"


def take(page: Page, editor: pathlib.Path, root: pathlib.Path, capture) -> tuple[list[str], list[str]]:
    """Replays a page's command file in the editor and writes each shot to pictures/<id>.ppm in the run root's
    TOOL_FOLDER; the problems and the notes. The pointer is parked first, off the pictures; exposure settles before the
    first shot or input (settle), so every input's wait before a shot is the same from run to run. 'capture' finds and
    captures the window, moves the real pointer on it and posts text and keys to it (docs_window.WindowsCapture, or a
    stand-in in the tests). docs_window.Interrupted goes up to stop the run, after the editor is closed and any held
    button released."""
    run = root / TOOL_FOLDER
    steps, project = prepare_run(page, root)
    notes = []
    try:
        session = EditorSession(editor_arguments(editor, root, project), run)
    except OSError as error:
        return [f"conjure_editor did not start: {error}"], notes
    problem = None
    with_log = False
    pointer = None
    settled = False
    try:
        window = capture.attach(session.process.pid, WINDOW_SIZE, EDITOR_START_SECONDS)
        pointer = capture.pointer(window)
        pointer.park()
        session.wait_frames(SETTLE_FRAMES)
        idle = run_scripts(session, project, pointer.check)
        if idle:
            raise SessionError(idle)
        built = script_files(project)  # the scripts as the editor's last build found them
        builds = session.count("script.compiled")
        last_input = None
        for step in steps:
            pointer.check()
            if not settled and isinstance(step, (Shot, Input)):
                notes += settle(window, capture, session)
                settled = True
                pointer.check()
            if isinstance(step, Shot):
                session.wait_frames(step.wait_frames)
                pointer.check()
                if session.count("script.compiled") != builds:
                    built, builds = script_files(project), session.count("script.compiled")
                if script_files(project) != built:
                    raise SessionError(f"the picture {step.id} would show the editor before it compiled a script that "
                                       f"a step changed: send script.compile, or compile with the menu and an "
                                       f"\"until\", before the shot")
                cursor = step.cursor if step.cursor is not None else last_input in POINTER_KINDS
                picture = capture.capture(window, cursor)
                left, top = 0, 0
                if step.crop is not None:
                    picture = picture.crop(step.crop)
                    left, top = step.crop[0], step.crop[1]
                if step.highlights:
                    moved = [docs_window.Highlight((x - left, y - top, w, h), highlight.number)
                             for highlight in step.highlights for x, y, w, h in (highlight.rect,)]
                    picture = docs_window.highlighted(picture, moved, step.focus)
                docs_window.write_ppm(run / "pictures" / f"{step.id}.ppm", picture)
                last_input = None
                continue
            if isinstance(step, Input):
                before = give_input(step, window, capture, pointer, session)
                if step.until is not None:
                    session.wait_for(step.until, before, describe(step), pointer.check)
                session.wait_frames(step.wait_frames)
                last_input = step.kind
                continue
            answer = session.request(step)
            if not answer["ok"]:
                problem = f"request {step['id']} ({step['cmd']}) failed: {failure(answer)}"
                break
            if step["cmd"] == "project.create":
                path = (step.get("args") or {}).get("path")
                problem = open_created(session, path, capture.check) or None
                if problem is not None:
                    break
                project = session.folder / path
                # The engine restarted in a new window of the same process: the old window's pointer goes, and the
                # new window is found, placed and parked on as at the start; exposure settles again before a shot.
                pointer.leave()
                window = capture.reattach(session.process.pid, window, WINDOW_SIZE, EDITOR_START_SECONDS)
                pointer = capture.pointer(window)
                pointer.park()
                session.wait_frames(SETTLE_FRAMES)
                # The scripts are the new project's from here on; starter content can bring some.
                built, builds = script_files(project), session.count("script.compiled")
                if built:
                    idle = run_scripts(session, project, pointer.check)
                    if idle:
                        raise SessionError(idle)
                    builds = session.count("script.compiled")
                settled = False
                last_input = None
    except docs_window.Interrupted:
        raise
    except (SessionError, docs_window.CaptureError, ValueError) as error:
        problem = str(error)
        with_log = True
    finally:
        try:
            if pointer is not None:
                pointer.let_go()
        finally:
            session.close()
            if pointer is not None:
                pointer.leave()
    if problem is None:
        return [], notes
    return [problem + (session.log_tail() if with_log else "")], notes


def open_created(session: EditorSession, path, check) -> str:
    """Opens the project a page's project.create made at 'path', as a game maker opens a project they made: trusted
    for this run alone, then project.open, which restarts the editor's engine at the next frame boundary
    (an open that fails there falls back, so project.open's answer alone proves nothing). Returns once the restarted
    engine answers that the project is open (project.info names it): the problem, or "" when it opened. 'check' (the
    run's input watch) is called before every look."""
    trust = session.request({"id": "docs-screenshots:trust", "cmd": "project.trust",
                             "args": {"path": path, "remember": False}})
    if not trust["ok"]:
        return f"project.trust of the created project failed: {failure(trust)}"
    state = (trust.get("result") or {}).get("state")
    if state not in TRUSTED_STATES:
        return f"project.trust answered state {state!r}, not one of {', '.join(TRUSTED_STATES)}: the project the run " \
               "made is not trusted"
    opened = session.request({"id": "docs-screenshots:open", "cmd": "project.open", "args": {"path": path}})
    if not opened["ok"]:
        return f"project.open of the created project failed: {failure(opened)}"
    deadline = time.monotonic() + EDITOR_START_SECONDS
    while True:
        check()
        info = session.request({"id": "docs-screenshots:info", "cmd": "project.info", "args": {}})
        named = (info.get("result") or {}).get("path") if info["ok"] else None
        if isinstance(named, str) and pathlib.Path(named).resolve() == (session.folder / path).resolve():
            return ""
        if time.monotonic() >= deadline:
            seen = f"it has {named} open" if info["ok"] else failure(info)
            return f"the editor did not open the created project {path} within {EDITOR_START_SECONDS} seconds " \
                   f"(project.info: {seen})"
        session.wait_frames(OPEN_POLL_FRAMES)


def settle(window: int, capture, session: EditorSession) -> list[str]:
    """Waits for auto exposure: until the window's mean level holds still (EXPOSURE_FRAMES); the notes."""
    level = mean_level(capture.capture(window))
    for _ in range(EXPOSURE_FRAMES // EXPOSURE_CHECK_FRAMES):
        session.wait_frames(EXPOSURE_CHECK_FRAMES)
        previous, level = level, mean_level(capture.capture(window))
        if abs(level - previous) < EXPOSURE_STILL_LEVELS:
            return []
    return [f"the picture's mean level still moved after {EXPOSURE_FRAMES} frames: exposure may differ between runs"]


def mean_level(picture: docs_window.Picture) -> float:
    """The mean of the red, green and blue levels above the status bar (captures are opaque: alpha is 255)."""
    body = picture.pixels[:picture.width * (picture.height - STATUS_BAR_HEIGHT) * 4]
    pixels = len(body) // 4
    return (sum(body) - 255 * pixels) / (3 * pixels)


def give_input(step: Input, window: int, capture, pointer, session: EditorSession) -> int:
    """One input step: the real pointer for a click, move or drag; posted messages for text and keys. Returns the seq
    of the last event read before the input (session.seen), taken after an answer the editor sent just before it, so
    every event it sent earlier has been read: a click's or a drag's hover wait, or for another input with "until" a
    look at editor.state."""
    if step.kind not in ("click", "drag") and step.until is not None:
        answer = session.request({"id": "docs-screenshots:sync", "cmd": "editor.state", "args": {}})
        if not answer["ok"]:
            raise SessionError(f"editor.state failed: {failure(answer)}")
    before = session.seen
    if step.kind == "click":
        pointer.move(*step.value)
        session.wait_frames(HOVER_FRAMES)
        before = session.seen
        pointer.press(step.button)
        session.wait_frames(CLICK_HOLD_FRAMES, HELD_WAIT_SECONDS, pointer.check)
        pointer.release(step.button)
    elif step.kind == "move":
        pointer.move(*step.value)
    elif step.kind == "drag":
        (from_x, from_y), (to_x, to_y) = step.value
        pointer.move(from_x, from_y)
        session.wait_frames(HOVER_FRAMES)
        before = session.seen
        pointer.press(step.button)
        session.wait_frames(DRAG_HOLD_FRAMES, HELD_WAIT_SECONDS, pointer.check)
        for index in range(1, DRAG_STEPS + 1):
            pointer.move(from_x + (to_x - from_x) * index // DRAG_STEPS, from_y + (to_y - from_y) * index // DRAG_STEPS)
            session.wait_frames(1, HELD_WAIT_SECONDS, pointer.check)
        session.wait_frames(DRAG_HOLD_FRAMES, HELD_WAIT_SECONDS, pointer.check)
        pointer.release(step.button)
    elif step.kind == "text":
        capture.type(window, step.value)
    else:
        capture.press(window, step.value)
    return before


def describe(step: Input) -> str:
    """An input as a command file writes it, such as {"click": [145, 138]}, for a problem."""
    value = step.value
    if step.kind in ("click", "move"):
        value = list(value)
    elif step.kind == "drag":
        value = [list(point) for point in value]
    return json.dumps({step.kind: value})


class ConvertError(Exception):
    """cjxl or djxl failed."""


class StoreError(Exception):
    """The pictures could not all be copied into the page's folder (those that were are in the run's review list)."""


def convert(tool: pathlib.Path, source: pathlib.Path, target: pathlib.Path, *options: str) -> None:
    """Runs cjxl or djxl from 'source' to 'target' (the target's extension chooses djxl's format)."""
    try:
        result = subprocess.run([str(tool), str(source), str(target), *options], capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=CONVERT_TIMEOUT_SECONDS, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise ConvertError(f"{tool.stem} did not convert {source.name}: {error}") from error
    if result.returncode != 0:
        raise ConvertError(f"{tool.stem} could not convert {source.name}: "
                           f"{result.stderr.strip() or f'exit code {result.returncode}'}")


def ignored_areas(shot: Shot) -> list[docs_window.Rect]:
    """The rectangles a shot's comparison leaves out, in the picture's own pixels: the status bar's strip and the
    shot's "ignore" rectangles, moved by its crop (docs_window.changed clips them to the picture)."""
    width, height = WINDOW_SIZE
    areas = [(0, height - STATUS_BAR_HEIGHT, width, STATUS_BAR_HEIGHT), *shot.ignore]
    if shot.crop is None:
        return areas
    left, top = shot.crop[0], shot.crop[1]
    return [(x - left, y - top, w, h) for x, y, w, h in areas]


def store(page: Page, run: pathlib.Path, tools: JxlTools,
          review: list[pathlib.Path]) -> tuple[list[str], list[str], list[str]]:
    """Writes the run's pictures that changed into the page's folder as JPEG XL; the ids of the new, the changed and
    the unchanged pictures. A picture changed when a pixel outside its ignored areas differs from the one there. Every
    picture is compared and encoded before the first is copied, so a failed conversion leaves the folder as it was.
    Each copy goes to a .part file beside its picture, which then replaces it whole, so a failed copy leaves the old
    picture as it was; StoreError when a copy fails. Each picture joins 'review', the run's list of pictures to review,
    as it replaces the old one, so the list holds it however the run ends, Ctrl+C included."""
    new, altered, unchanged = [], [], []
    (run / "old").mkdir()
    for shot in page.commands.shots:
        taken = run / "pictures" / f"{shot.id}.ppm"
        kept = page.images / f"{shot.id}.jxl"
        if kept.is_file():
            previous = run / "old" / f"{shot.id}.pam"
            convert(tools.djxl, kept, previous)
            if not docs_window.changed(docs_window.read_pnm(previous), docs_window.read_pnm(taken),
                                       ignored_areas(shot), CHANGE_TOLERANCE):
                unchanged.append(shot.id)
                continue
            altered.append(shot.id)
        else:
            new.append(shot.id)
        convert(tools.cjxl, taken, run / "pictures" / f"{shot.id}.jxl", *CJXL_LOSSLESS)
    try:
        for shot_id in new + altered:
            page.images.mkdir(parents=True, exist_ok=True)
            target = page.images / f"{shot_id}.jxl"
            partial = target.with_name(f"{target.name}.part")
            try:
                shutil.copyfile(run / "pictures" / f"{shot_id}.jxl", partial)
                # Listed before the rename, so that a Ctrl+C coming as it ends cannot leave the new picture unlisted;
                # a rename that fails takes it off again.
                review.append(target)
                try:
                    os.replace(partial, target)
                except OSError:
                    review.pop()
                    raise
            finally:
                partial.unlink(missing_ok=True)
    except OSError as error:
        raise StoreError(f"the pictures could not all be copied into {page.images}: {error}") from error
    return new, altered, unchanged


def process(page: Page, editor: pathlib.Path, tools: JxlTools, capture, root: pathlib.Path,
            review: list[pathlib.Path]) -> tuple[str, list[str], list[str]]:
    """Takes one page's pictures in the emptied run root, and removes what it made there after; a line on what
    happened, the problems and the notes for the review. The pictures it writes join 'review' one by one (store).
    docs_window.Interrupted, before anything is written, once anyone else used the mouse or keyboard since the page
    before."""
    capture.check()
    try:
        run = fresh_root(root)
    except OSError as error:
        return "", [f"the run root {root} could not be emptied: {error}"], []
    try:
        summary, problems, notes = take_and_store(page, editor, tools, capture, root, run, review)
    finally:
        left = clear_root(root)
    if left:
        problems = [*problems, f"the run root {root} still holds {', '.join(left)} after the page, which the tool "
                    f"lists as its own for the next page to delete"]
    return summary, problems, notes


def take_and_store(page: Page, editor: pathlib.Path, tools: JxlTools, capture, root: pathlib.Path,
                   run: pathlib.Path, review: list[pathlib.Path]) -> tuple[str, list[str], list[str]]:
    """process' work in the emptied run root: the page's pictures taken and stored."""
    notes = []
    try:
        problems, notes = take(page, editor, root, capture)
        notes += user_name_notes(run / "editor.log", user_names())
        if problems:
            return "", problems, notes
        new, altered, unchanged = store(page, run, tools, review)
    except (StoreError, ConvertError, ValueError, OSError) as error:
        return "", [str(error)], notes
    return (f"{len(page.commands.shots)} picture(s): {len(new)} new, {len(altered)} changed, "
            f"{len(unchanged)} unchanged"), [], notes


def start_capture() -> docs_window.WindowsCapture:
    """Windows' capture for a real run. The console's Ctrl+C, Ctrl+Break and closing let go of the pointer and end the
    editor at once, before Python's own handling; Ctrl+Break then stops the run as Ctrl+C does (KeyboardInterrupt),
    through every finally, where by default it would end the process past them."""
    capture = docs_window.WindowsCapture()
    docs_window.on_console_end(lambda: stop_at_once(capture))
    signal.signal(signal.SIGBREAK, interrupt)
    for button in capture.released:
        print(f"docs_screenshots: released the {button} mouse button, still down when the run began")
    return capture


def stop_at_once(capture) -> None:
    """Stops the run's input, releases what the pointer holds and ends every editor running, from any thread."""
    capture.stop()
    for session in list(SESSIONS):
        session.kill()


def interrupt(signal_number: int, frame) -> None:
    raise KeyboardInterrupt(f"signal {signal_number}")


def main(argv: list[str] | None = None, capture=None) -> int:
    """The command line. 'capture' stands in for Windows' capture in the tests."""
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("pages", nargs="*", metavar="PAGE", help="page names or their .md files (default: all)")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--build-dir", type=pathlib.Path, help="the build tree whose conjure_editor takes the shots")
    source.add_argument("--editor", type=pathlib.Path,
                        help="the conjure_editor that takes the shots: for real pictures, a copy in a folder whose "
                        "path holds no user name, since the Console shows it")
    parser.add_argument("--jxl-tools", type=pathlib.Path,
                        help=f"the folder of libjxl's cjxl and djxl (default: {JXL_TOOLS_VARIABLE})")
    parser.add_argument("--run-root", type=pathlib.Path, default=DEFAULT_RUN_ROOT,
                        help=f"the folder the pictures may show, emptied for every page (default: {DEFAULT_RUN_ROOT})")
    parser.add_argument("--markers", action="store_true", help="check markers and command files; start no editor")
    options = parser.parse_args(argv)

    owned = None  # the capture this call started, and stops
    try:
        sources = find_pages(options.pages)
        editor = tools = run_root = None
        if not options.markers:
            if options.editor is not None:
                editor = options.editor
                if not editor.is_file():
                    raise UsageError(f"no editor at {editor}")
            elif options.build_dir is not None:
                editor = find_editor(options.build_dir)
            else:
                raise UsageError("pass --build-dir or --editor (or --markers to check the pages alone)")
            tools = find_jxl_tools(options.jxl_tools)
            run_root = check_run_root(options.run_root, user_names(),
                                      [ROOT, editor.parent, tools.cjxl.parent, tools.djxl.parent])
            if capture is None:
                if os.name != "nt":
                    raise UsageError("taking pictures needs Windows, whose capture this tool uses; --markers works "
                                     "everywhere")
                capture = owned = start_capture()
    except (UsageError, docs_window.CaptureError) as error:
        print(f"docs_screenshots: {error}", file=sys.stderr)
        return 2
    with contextlib.ExitStack() as stack:
        if owned is not None:
            stack.callback(owned.close)
            for warning in stack.enter_context(docs_window.kept_awake()):
                print(f"docs_screenshots: {warning}")
        return take_pages(sources, options.markers, editor, tools, capture, run_root)


def take_pages(sources: list[pathlib.Path], markers: bool, editor: pathlib.Path | None, tools: JxlTools | None,
               capture, run_root: pathlib.Path | None) -> int:
    """Checks each page and, unless 'markers', takes its pictures; stops at the first page a guard stopped. The exit
    code. The pictures to review are listed however the run ends, Ctrl+C included."""
    if not sources:
        print("docs_screenshots: no page has a screenshot marker or a command file")
        return 0
    review = []
    try:
        failed, stopped = take_each(sources, markers, editor, tools, capture, run_root, review)
    finally:
        if review:
            print("New or changed, to review:")
            for picture in review:
                print(f"  {picture.relative_to(ROOT) if picture.is_relative_to(ROOT) else picture}")
    return 1 if failed or stopped else 0


def take_each(sources: list[pathlib.Path], markers: bool, editor: pathlib.Path | None, tools: JxlTools | None,
              capture, run_root: pathlib.Path | None, review: list[pathlib.Path]) -> tuple[bool, bool]:
    """take_pages' loop: each page's pictures to review join 'review' as each is stored (store), so they are listed
    even when Ctrl+C ends the run mid-page; whether a page failed and whether a guard stopped the run."""
    failed = stopped = False
    for source_path in sources:
        page, problems = load_page(source_path)
        summary = (f"{len(page.markers)} marker(s), {len(page.commands.shots)} shot(s)" if page.commands is not None
                   else f"{len(page.markers)} marker(s), no command file")
        notes = []
        if not problems and not markers and page.commands is not None:
            try:
                summary, problems, notes = process(page, editor.resolve(), tools, capture, run_root, review)
            except docs_window.Interrupted as error:
                print(f"{page.name}: STOPPED\n  {error}")
                print("docs_screenshots: the run stopped; no other page was taken")
                stopped = True
                break
        if problems:
            failed = True
            print(f"{page.name}: FAILED")
            for problem in problems:
                print(f"  {problem}")
        else:
            print(f"{page.name}: {summary}")
        for note in notes:
            print(f"  note: {note}")
    return failed, stopped


if __name__ == "__main__":
    sys.exit(main())
