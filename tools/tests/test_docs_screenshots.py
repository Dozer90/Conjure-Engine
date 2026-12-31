#!/usr/bin/env python3
"""Self-test for tools/docs_screenshots.py, the screenshot runner of the Create with Conjure pages.

Every case builds its own docs/api tree in a temporary folder. Three stand-ins replace what a real run needs:
- the editor, a small script that answers each request on standard input as conjure_editor --ai-stdio does (an event
  first, then the answer; the events numbered with one rising seq, and an input's "until" event sent before or after
  the input as the case asks) and records its command line and the requests it got;
- Windows' capture, an object that hands out pictures of the window's size painted as the case asks, records the
  text and keys posted to the window and hands out a pointer that records its moves and presses (and can stop the
  run the way docs_window.Pointer's guards do);
- cjxl and djxl, a script that copies its input to its output, so that a ".jxl" holds the PPM written.
The run root is a folder of the case, and the case sets the Windows user name. So taking a page, taking it again, and
every way a run fails are tested on any OS without a build. Standard library only; runs in CI's Documentation step.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import pathlib
import queue
import shutil
import stat
import sys
import tempfile
import textwrap
import time
import types
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import docs_screenshots as shots  # noqa: E402
import docs_window  # noqa: E402

FAKE_EDITOR = textwrap.dedent("""\
    import json, os, pathlib, sys, time
    arguments = sys.argv[1:]
    record = os.environ.get("FAKE_EDITOR_RECORD")
    failing = os.environ.get("FAKE_EDITOR_FAIL", "")
    quitting = os.environ.get("FAKE_EDITOR_QUIT", "")
    # FAKE_EDITOR_HOLD: script.compile is answered once this file exists, as a build takes its time; "forever", never,
    # while every other request still is.
    hold = os.environ.get("FAKE_EDITOR_HOLD")
    # FAKE_EDITOR_UNSAVED: the scene has unsaved changes, so editor.quit is refused unless it saves or discards them
    # (commands_editor.cpp), and the refused editor stays up after its input ends, as one with a window does.
    unsaved = os.environ.get("FAKE_EDITOR_UNSAVED") == "1"
    refused = False
    # project.open: the project the restart ends with (FAKE_EDITOR_OPENS, "none" when the open falls back), once
    # project.info was asked FAKE_EDITOR_OPEN_LOOKS times; relative paths are read against the editor's folder.
    opens = os.environ.get("FAKE_EDITOR_OPENS")
    looks = int(os.environ.get("FAKE_EDITOR_OPEN_LOOKS", "0"))
    opened = None
    received = []
    # Events carry one rising seq, as event_broadcaster numbers them. FAKE_EDITOR_UNTIL "name:before" sends the event
    # "name" last with every request before the input (FAKE_EDITOR_INPUT_MARK, a file the stand-in capture writes when
    # it gives one), and "name:after" once, with the FAKE_EDITOR_UNTIL_LATE-th request from the input on. The record
    # keeps the index of the first request after the input ("input") and how many of those events went out ("sent").
    until, _, when = os.environ.get("FAKE_EDITOR_UNTIL", "").partition(":")
    late = int(os.environ.get("FAKE_EDITOR_UNTIL_LATE", "3"))
    mark = os.environ.get("FAKE_EDITOR_INPUT_MARK")
    # FAKE_EDITOR_FRAME_SECONDS: how long each editor.wait_frames takes, so a wait that polls does not spin.
    frame_seconds = float(os.environ.get("FAKE_EDITOR_FRAME_SECONDS", "0"))
    seq = 0
    sent = 0
    input_at = None
    # What the run root held when the editor started (the editor runs in the root's TOOL_FOLDER).
    root = sorted(os.listdir(pathlib.Path.cwd().parent))
    def save():
        if record:
            pathlib.Path(record).write_text(json.dumps({"arguments": arguments, "requests": received, "root": root,
                                                        "input": input_at, "sent": sent}), encoding="utf-8")
    save()
    for logged in os.environ.get("FAKE_EDITOR_LOG", "").split("|"):
        print(logged, file=sys.stderr, flush=True)
    for line in sys.stdin:
        request = json.loads(line)
        received.append(request)
        save()
        if request["cmd"] == quitting:
            sys.exit(4)
        if request["cmd"] == "editor.quit" and unsaved and not (request["args"].get("discard")
                                                                or request["args"].get("saveChanges")):
            refused = True
            print(json.dumps({"id": request["id"], "ok": False,
                              "error": {"code": "INVALID_ARGS", "message": "the scene has unsaved changes: pass "
                                        "saveChanges: true to save them first, or discard: true", "details": {}}}),
                  flush=True)
            continue
        seq += 1
        print(json.dumps({"event": "command.executed", "seq": seq, "frame": 1, "data": {}}), flush=True)
        marked = bool(mark) and os.path.exists(mark)
        if marked and input_at is None:
            input_at = len(received) - 1
        if until and ((when == "before" and not marked)
                      or (when == "after" and marked and len(received) - input_at == late)):
            seq += 1
            sent += 1
            print(json.dumps({"event": until, "seq": seq, "frame": 1, "data": {}}), flush=True)
        save()
        if request["cmd"] == "editor.wait_frames":
            time.sleep(frame_seconds)
        if request["cmd"] == "script.compile" and hold:
            if hold == "forever":
                continue
            given_up = time.monotonic() + 60  # so a run that failed leaves no stand-in behind
            while not os.path.exists(hold) and time.monotonic() < given_up:
                time.sleep(0.01)
        if request["cmd"] == failing:
            print(json.dumps({"id": request["id"], "ok": False,
                              "error": {"code": "INVALID_ARGS", "message": "args.x: bad", "details": {}}}), flush=True)
            continue
        result = {}
        if request["cmd"] == "script.write":
            script = pathlib.Path(arguments[arguments.index("--project") + 1], "assets", request["args"]["path"])
            script.write_text(request["args"]["source"], encoding="utf-8")
        if request["cmd"] == "project.create":
            for name in request["args"].get("starter", []):
                script = pathlib.Path(request["args"]["path"], "assets", name + ".cs")
                script.parent.mkdir(parents=True, exist_ok=True)
                script.write_text("class " + name + " {}", encoding="utf-8")
        if request["cmd"] == "script.compile":
            seq += 1
            print(json.dumps({"event": "script.compiled", "seq": seq, "frame": 1, "data": {}}), flush=True)
        if request["cmd"] == "script.reload":
            result = {"classes": int(os.environ.get("FAKE_EDITOR_CLASSES", "1"))}
        elif request["cmd"] == "project.trust":
            result = {"path": request["args"]["path"], "trusted": True,
                      "state": os.environ.get("FAKE_EDITOR_TRUST_STATE", "session")}
        elif request["cmd"] == "project.open":
            wanted = request["args"]["path"] if opens is None else opens
            opened = str(pathlib.Path(wanted).resolve()).replace(os.sep, "/") if wanted != "none" else ""
        elif request["cmd"] == "project.info":
            if looks > 0 or not opened:
                looks -= 1
                print(json.dumps({"id": request["id"], "ok": False,
                                  "error": {"code": "PROJECT_NOT_OPEN", "message": "no project is open",
                                            "details": {}}}), flush=True)
                continue
            result = {"name": "My Game", "path": opened}
        print(json.dumps({"id": request["id"], "ok": True, "result": result}), flush=True)
        if request["cmd"] == "editor.quit":
            break
    if refused:
        time.sleep(10)  # past the 5 s QUIT_TIMEOUT_SECONDS the test that sets FAKE_EDITOR_UNSAVED gives the tool
    """)

FAKE_JXL = textwrap.dedent("""\
    import os, pathlib, shutil, sys
    if os.environ.get("FAKE_JXL_FAIL") in ("1", pathlib.Path(sys.argv[1]).stem):
        print("the fake failed", file=sys.stderr)
        sys.exit(1)
    source, target = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    if target.suffix == ".jxl" and sys.argv[3:] != ["-d", "0", "-e", "7"]:
        print(f"not lossless: {sys.argv[3:]}", file=sys.stderr)
        sys.exit(2)
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    """)

# A page's text; {page} stands for its name.
PAGE = textwrap.dedent("""\
    # The editor tour

    <!-- screenshot: {page}/main-window: the whole editor; the default layout, nothing selected -->

    Some text.

    <!-- screenshot: {page}/inspector:
         the Inspector; the player selected; Midnight theme -->
    """)

INSPECTOR_CROP = [1500, 60, 420, 700]
CONSOLE_TIMES = [1500, 700, 60, 60]
COMMANDS = {
    "requests": [
        {"shot": "main-window"},
        {"id": "select", "cmd": "selection.set", "args": {"entities": ["Player"], "where": "${work}/x"}},
        {"cmd": "editor.wait_frames", "args": {"frames": 2}},
        {"click": [36, 12], "button": "right"},
        {"text": "My Game"},
        {"key": "enter", "waitFrames": 1},
        {"shot": "inspector", "crop": INSPECTOR_CROP, "ignore": [CONSOLE_TIMES], "waitFrames": 3},
    ]
}


def write_json(path: pathlib.Path, value) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


def launcher(folder: pathlib.Path, name: str, text: str) -> pathlib.Path:
    """A script and a launcher that runs it with this Python."""
    script = folder / f"{name}.py"
    script.write_text(text, encoding="utf-8")
    if os.name == "nt":
        path = folder / f"{name}.cmd"
        path.write_text(f'@"{sys.executable}" -I "{script}" %*\r\n', encoding="utf-8")
    else:
        path = folder / name
        path.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{script}" "$@"\n', encoding="utf-8")
        path.chmod(path.stat().st_mode | stat.S_IXUSR)
    return path


class AwakeApi:
    """kernel32 and user32 as docs_window.kept_awake uses them: the execution states asked for, in order, and the
    screen saver's setting, which is only read ('changed' stays empty)."""

    def __init__(self, saver: bool):
        self.calls = []
        self.saver = saver
        self.changed = []

    def SetThreadExecutionState(self, flags):  # noqa: N802
        self.calls.append(flags)
        return 0x80000000

    def SystemParametersInfoW(self, action, parameter, pointer, update):  # noqa: N802
        if action != 0x0010:  # anything but SPI_GETSCREENSAVEACTIVE would change a setting
            self.changed.append(action)
            return 0
        pointer._obj.value = int(self.saver)
        return 1


def awake_api(saver: bool = False):
    import ctypes
    fake = AwakeApi(saver)
    return types.SimpleNamespace(ctypes=ctypes, wintypes=types.SimpleNamespace(BOOL=ctypes.c_int), kernel32=fake,
                                 user32=fake)


class FakeCapture:
    """Stands in for Windows' capture: every picture is the window's size in one colour, with the status bar's strip
    in another and the rectangles of 'painted' in a third."""

    def __init__(self, body: int = 10, status: int = 0, painted: tuple = (), fail: str = "", interrupt_at: int = 0,
                 levels: tuple = (), check_interrupt_at: int = 0):
        self.body = body
        self.levels = list(levels)  # the body's level in the first captures, as exposure adapts
        self.status = status
        self.painted = painted
        self.fail = fail
        self.interrupt_at = interrupt_at
        self.check_interrupt_at = check_interrupt_at
        self.attached = None
        self.posted = []
        self.cursors = []
        self.parked = 0
        self.left = 0
        self.foreign = False  # someone used the mouse or keyboard, as the input watch would see
        self.checks = 0
        self.reattached = []  # (process, old window, size) of each reattach
        self.reattach_fail = ""
        self.mark: pathlib.Path | None = None  # the file written at each input, for the stand-in editor
        self.windows = []  # the window of each capture
        self.pointers = []  # the window of each pointer made
        self.parked_on = []  # the window of each park
        self.moved_on = []  # the window of each move

    def check(self) -> None:
        self.checks += 1
        if self.foreign:
            raise docs_window.Interrupted("someone used the mouse or the keyboard: the run stopped")

    def attach(self, process_id: int, size: tuple[int, int], timeout: float) -> str:
        if self.fail:
            raise docs_window.CaptureError(self.fail)
        self.attached = size
        self.process = process_id
        return "window"

    def reattach(self, process_id: int, old: str, size: tuple[int, int], timeout: float) -> str:
        if self.reattach_fail:
            raise docs_window.CaptureError(self.reattach_fail)
        self.reattached.append((process_id, old, size))
        return f"window-{len(self.reattached) + 1}"

    def pointer(self, window: str) -> FakePointer:
        self.pointers.append(window)
        return FakePointer(self, window)

    def given(self) -> None:
        """Tells the stand-in editor an input was given (FAKE_EDITOR_INPUT_MARK), when the case set 'mark'."""
        if self.mark is not None:
            self.mark.touch()

    def type(self, window: str, text: str) -> None:
        self.given()
        self.posted.append(("type", text))

    def press(self, window: str, key: str) -> None:
        self.given()
        self.posted.append(("press", key))

    def capture(self, window: str, cursor: bool = False) -> docs_window.Picture:
        self.cursors.append(cursor)
        self.windows.append(window)
        body = self.levels.pop(0) if self.levels else self.body
        width, height = shots.WINDOW_SIZE
        bar = height - shots.STATUS_BAR_HEIGHT
        pixels = bytearray(bytes([body, 20, 30, 255]) * (width * bar)
                           + bytes([self.status, 0, 0, 255]) * (width * shots.STATUS_BAR_HEIGHT))
        for x, y, w, h in self.painted:
            for row in range(y, y + h):
                pixels[(row * width + x) * 4:(row * width + x + w) * 4] = bytes([200, 0, 0, 255]) * w
        return docs_window.Picture(width, height, bytes(pixels))


def write_bytes(path: pathlib.Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


class FakePointer:
    """Records the pointer's moves, presses and releases in its capture's 'posted'; with 'interrupt_at', its n-th move
    or press stops the run as docs_window.Pointer's guards would, and with 'check_interrupt_at' its n-th check does.
    let_go records the release of what it held; park and leave are counted in the capture, park only before the
    pointer's first input."""

    def __init__(self, capture: FakeCapture, window: str = "window"):
        self.capture = capture
        self.window = window
        self.first = len(capture.posted)  # the inputs posted before this pointer
        self.calls = 0
        self.checks = 0
        self.held = []

    def step(self) -> None:
        self.calls += 1
        if self.calls == self.capture.interrupt_at:
            raise docs_window.Interrupted("the pointer was moved: the run stopped and released it")

    def check(self) -> None:
        self.checks += 1
        if self.checks == self.capture.check_interrupt_at:
            raise docs_window.Interrupted("another window came to the front: the run stopped and released the pointer")

    def move(self, x: int, y: int) -> None:
        self.step()
        self.capture.posted.append(("move", x, y))
        self.capture.moved_on.append(self.window)

    def press(self, button: str) -> None:
        self.step()
        self.capture.given()
        self.capture.posted.append(("down", button))
        self.held.append(button)

    def release(self, button: str) -> None:
        self.held.remove(button)
        self.capture.posted.append(("up", button))

    def let_go(self) -> None:
        while self.held:
            self.capture.posted.append(("let go", self.held.pop()))

    def park(self) -> None:
        assert len(self.capture.posted) == self.first, "the pointer is parked before its first input"
        self.capture.parked += 1
        self.capture.parked_on.append(self.window)

    def leave(self) -> None:
        self.capture.left += 1


def pages(*outcomes):
    """A stand-in for shots.process, page by page: the pictures the page stores (a list, which joins the run's review
    list as store adds them) or what it raises."""
    remaining = iter(outcomes)

    def process(page, editor, tools, capture, root, review):
        outcome = next(remaining)
        if not isinstance(outcome, list):
            raise outcome
        review.extend(outcome)
        return f"{len(outcome)} picture(s): {len(outcome)} new", [], []
    return process


class Tree:
    """A temporary repository root with docs/api, and the stand-in editor, cjxl and djxl."""

    def __init__(self, folder: pathlib.Path):
        self.root = folder / "repo"
        self.api = self.root / "docs" / "api"
        self.api.mkdir(parents=True)
        self.editor = launcher(folder, "conjure_editor", FAKE_EDITOR)
        self.tools = shots.JxlTools(launcher(folder, "cjxl", FAKE_JXL), launcher(folder, "djxl", FAKE_JXL))
        self.record = folder / "record.json"

    def page(self, name: str, text: str = PAGE, commands=None) -> pathlib.Path:
        source = self.api / f"{name}.md"
        source.parent.mkdir(parents=True, exist_ok=True)
        source.write_text(text.replace("{page}", name), encoding="utf-8")
        if commands is not None:
            write_json(self.api / "images" / name / shots.COMMAND_FILE_NAME, commands)
        return source

    def load(self, source: pathlib.Path):
        return shots.load_page(source, self.api, self.root)

    def recorded(self) -> dict:
        return json.loads(self.record.read_text(encoding="utf-8"))


class EnvironmentPatch(contextlib.AbstractContextManager):
    def __init__(self, **values: str):
        self.values = values
        self.saved = {}

    def __enter__(self):
        for key, value in self.values.items():
            self.saved[key] = os.environ.get(key)
            os.environ[key] = value
        return self

    def __exit__(self, *exc):
        for key, value in self.saved.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        return False


class TestCase(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.tree = Tree(pathlib.Path(self.folder.name))

    def tearDown(self) -> None:
        self.folder.cleanup()


class MarkerTests(unittest.TestCase):
    def test_markers_are_read_with_their_lines_across_line_breaks(self) -> None:
        markers, problems = shots.parse_markers(PAGE.replace("{page}", "guide/tour"), "guide/tour")
        self.assertEqual(problems, [])
        self.assertEqual([(marker.id, marker.line) for marker in markers], [("main-window", 3), ("inspector", 7)])
        self.assertEqual(markers[0].shows, "the whole editor")
        self.assertEqual(markers[0].state, "the default layout, nothing selected")
        self.assertEqual(markers[1].shows, "the Inspector")
        self.assertEqual(markers[1].state, "the player selected; Midnight theme")

    def test_a_marker_needs_an_id_what_it_shows_and_the_state(self) -> None:
        cases = {
            "<!-- screenshot: tour/no-state: the editor -->": "a screenshot marker reads",
            "<!-- screenshot: tour/Main_Window: x; y -->": "is no screenshot id",
            "<!-- screenshot: tour/double--hyphen: x; y -->": "is no screenshot id",
            "<!-- screenshot: tour/: x; y -->": "is no screenshot id",
            "<!-- screenshot: tour/empty: ; y -->": "needs both",
            "<!-- screenshot: tour/empty: x; -->": "needs both",
            "<!-- screenshot: main-window: x; y -->": "must start with this page's name: tour/<id>",
            "<!-- screenshot: start-here/main-window: x; y -->": "must start with this page's name",
            "<!-- screenshot: guide/tour/main-window: x; y -->": "must start with this page's name",
        }
        for text, expected in cases.items():
            with self.subTest(text=text):
                markers, problems = shots.parse_markers("# Page\n\n" + text + "\n", "tour")
                self.assertEqual(markers, [])
                self.assertEqual(len(problems), 1, problems)
                self.assertIn("line 3", problems[0])
                self.assertIn(expected, problems[0])

    def test_other_comments_are_no_markers(self) -> None:
        markers, problems = shots.parse_markers("<!-- a note -->\n<!-- screenshots are good -->\n", "tour")
        self.assertEqual((markers, problems), ([], []))


class MatchTests(unittest.TestCase):
    """The owner's rule for a page's markers and its command file's shots."""

    @staticmethod
    def marked(*ids: str) -> list[shots.Marker]:
        return [shots.Marker(shot_id, "the editor", "the default layout", line) for line, shot_id in enumerate(ids, 3)]

    @staticmethod
    def shot(*ids: str) -> list[shots.Shot]:
        return [shots.Shot(shot_id, None, (), shots.DEFAULT_WAIT_FRAMES) for shot_id in ids]

    def test_a_marker_no_shot_names_is_reported(self) -> None:
        problems = shots.match_markers(self.marked("main-window", "inspector"), self.shot("main-window"), True)
        self.assertEqual(problems, ["inspector is marked but no shot names it"])

    def test_a_shot_no_marker_names_is_reported(self) -> None:
        problems = shots.match_markers(self.marked("main-window"), self.shot("main-window", "extra"), True)
        self.assertEqual(problems, [f"extra is a shot of {shots.COMMAND_FILE_NAME} but no marker names it"])


class CommandFileTests(TestCase):
    def load(self, document) -> tuple[shots.CommandFile | None, list[str]]:
        path = self.tree.api / "images" / "page" / shots.COMMAND_FILE_NAME
        write_json(path, document)
        return shots.load_command_file(path, self.tree.root)

    def test_vars_are_put_in_with_their_own_type_or_as_text_and_work_stays(self) -> None:
        commands, problems = self.load({
            "vars": {"hero": "Helmet", "heroRow": [100, 370], "depth": 2, "scale": 1.5, "shown": "hero-menu",
                     "gizmo": [800, 300, 240, 200]},
            "requests": [
                {"id": "pick-${hero}", "cmd": "selection.set",
                 "args": {"entities": ["${hero}", "${hero}_${depth}"], "where": "${work}/x", "size": "${scale}"}},
                {"click": "${heroRow}", "button": "right"},
                {"drag": ["${heroRow}", [300, 370]]},
                {"shot": "${shown}", "waitFrames": "${depth}", "crop": "${gizmo}", "ignore": ["${gizmo}"]},
            ],
        })
        self.assertEqual(problems, [])
        self.assertEqual(commands.requests[0], {"id": "pick-Helmet", "cmd": "selection.set", "args": {
            "entities": ["Helmet", "Helmet_2"], "where": "${work}/x", "size": 1.5}})
        self.assertEqual(commands.requests[1].value, (100, 370))
        self.assertEqual(commands.requests[2].value, ((100, 370), (300, 370)))
        self.assertEqual(commands.shots, [shots.Shot("hero-menu", (800, 300, 240, 200), ((800, 300, 240, 200),), 2)])

    def test_vars_that_cannot_be_put_in_are_problems(self) -> None:
        commands, problems = self.load({
            "vars": {"row": [1, 2], "on": True, "work": "C:/x", "2nd": 1, "bad name": 1},
            "requests": [
                {"cmd": "selection.set", "args": {"entities": ["${missing}", "at ${row}", "is ${on}"]}},
                {"click": "${row}", "waitFrames": "${on}"},
            ],
        })
        self.assertIsNone(commands)
        self.assertEqual(problems, [
            f"{shots.COMMAND_FILE_NAME}: vars cannot name work: ${{work}} is the run root",
            f"{shots.COMMAND_FILE_NAME}: vars: '2nd' is no name (letters, digits and _, no digit first)",
            f"{shots.COMMAND_FILE_NAME}: vars: 'bad name' is no name (letters, digits and _, no digit first)",
            f"{shots.COMMAND_FILE_NAME}: request 1: no variable missing in vars",
            f"{shots.COMMAND_FILE_NAME}: request 1: ${{row}} is part of a longer text, where its value must be text "
            "or a number",
            f"{shots.COMMAND_FILE_NAME}: request 1: ${{on}} is part of a longer text, where its value must be text "
            "or a number",
            f"{shots.COMMAND_FILE_NAME}: request 2: waitFrames must be a whole number from 0"])
        self.assertEqual(self.load({"vars": [], "requests": []})[1],
                         [f"{shots.COMMAND_FILE_NAME}: vars must be an object of names and their values"])

    def test_a_page_s_files_lie_in_folders_of_their_own(self) -> None:
        files = {"Old Game/scripts/Door.cs": "class Door {}", "Old Game/assets/note.txt": "", "Empty Game/": ""}
        commands, problems = self.load({"files": files, "requests": []})
        self.assertEqual((problems, commands.files), ([], files))
        self.assertEqual(self.load({"requests": []})[0].files, {})
        write_json(self.tree.root / "samples" / "demo" / "demo.cnjr", {"name": "demo"})
        for name in ("Door.cs", "/", "../", "Demo/", "../out/Door.cs", "C:/out/Door.cs", "/out/Door.cs",
                     "Demo/assets/Door.cs", f"{shots.TOOL_FOLDER}/Door.cs"):
            with self.subTest(name):
                commands, problems = self.load({"project": "samples/demo", "files": {name: ""}, "requests": []})
                self.assertIsNone(commands)
                self.assertEqual(problems, [f"{shots.COMMAND_FILE_NAME}: files: {name!r} must lie in a folder of its "
                                            "own below the run root"])
        for text in (1, {"copy": "a", "too": "b"}, {}):
            self.assertEqual(self.load({"files": {"Old Game/Door.cs": text}, "requests": []})[1],
                             [f"{shots.COMMAND_FILE_NAME}: files: Old Game/Door.cs must be a text or a copy"])
        picture = self.tree.root / "samples" / "demo" / "demo.cnjr"
        commands, problems = self.load({"files": {"Art/Demo.cnjr": {"copy": "samples/demo/demo.cnjr"}},
                                        "requests": []})
        self.assertEqual((problems, commands.files), ([], {"Art/Demo.cnjr": picture}))
        for source in ("samples/demo", "samples/demo/none.jxl", "../demo.cnjr", 1):
            with self.subTest(source):
                self.assertEqual(self.load({"files": {"Art/Demo.cnjr": {"copy": source}}, "requests": []})[1],
                                 [f"{shots.COMMAND_FILE_NAME}: files: Art/Demo.cnjr must copy a file of the "
                                  f"repository (got {source!r})"])
        self.assertEqual(self.load({"files": {"Empty Game/": "text"}, "requests": []})[1],
                         [f"{shots.COMMAND_FILE_NAME}: files: Empty Game/ must be empty"])
        self.assertEqual(self.load({"files": [], "requests": []})[1],
                         [f"{shots.COMMAND_FILE_NAME}: files must be an object of paths and their texts"])

    def test_a_good_file_gives_its_requests_and_shots_in_order(self) -> None:
        commands, problems = self.load(COMMANDS)
        self.assertEqual(problems, [])
        self.assertIsNone(commands.project)
        self.assertEqual(len(commands.requests), 7)
        wait = shots.DEFAULT_INPUT_WAIT_FRAMES
        self.assertEqual(commands.requests[3:6], [shots.Input("click", (36, 12), "right", wait),
                                                  shots.Input("text", "My Game", "left", wait),
                                                  shots.Input("key", "enter", "left", 1)])
        self.assertEqual(commands.shots, [shots.Shot("main-window", None, (), shots.DEFAULT_WAIT_FRAMES),
                                          shots.Shot("inspector", tuple(INSPECTOR_CROP), (tuple(CONSOLE_TIMES),), 3)])

    def test_trusting_and_opening_a_project_are_the_tool_s(self) -> None:
        commands, problems = self.load({"requests": [
            {"cmd": "project.trust", "args": {"path": "${work}", "remember": True}},
            {"cmd": "project.open", "args": {"path": "${work}"}},
        ]})
        self.assertIsNone(commands)
        self.assertEqual(problems, [
            f"{shots.COMMAND_FILE_NAME}: request 1: project.trust is refused here; the tool trusts the project "
            "project.create makes, for the run alone",
            f"{shots.COMMAND_FILE_NAME}: request 2: project.open is refused here; the tool opens the project "
            "project.create makes, and follows the editor's new window"])

    def test_a_project_must_be_a_project_folder_of_the_repository(self) -> None:
        write_json(self.tree.root / "samples" / "demo" / "project.cnjr", {"name": "demo"})
        (self.tree.root / "samples" / "empty").mkdir(parents=True)
        commands, problems = self.load({"project": "samples/demo", "requests": []})
        self.assertEqual(problems, [])
        self.assertEqual(commands.project, self.tree.root / "samples" / "demo")
        for project, expected in (("samples/empty", "holds no unique .cnjr file"), ("../outside", "must name a folder"),
                                  ("/abs", "must name a folder"), ("", "must name a folder"), (3, "must name"),
                                  ("..\\..\\x", "must name a folder"), ("C:/x", "must name a folder"),
                                  ("C:\\x", "must name a folder"), ("C:x", "must name a folder"),
                                  ("\\x", "must name a folder"), ("samples\\..\\..\\x", "must name a folder")):
            with self.subTest(project=project):
                commands, problems = self.load({"project": project, "requests": []})
                self.assertIsNone(commands)
                self.assertTrue(any(expected in problem for problem in problems), problems)

    def test_every_malformed_entry_is_reported(self) -> None:
        commands, problems = self.load({
            "extra": 1,
            "requests": [
                5,
                {"args": {}},
                {"cmd": "editor.quit", "args": {}},
                {"cmd": "view.screenshot", "args": {"path": "x.png"}},
                {"shot": "Bad Id"},
                {"shot": "ok-one", "panel": "inspector"},
                {"shot": "ok-two", "waitFrames": -1},
                {"shot": "ok-three", "waitFrames": True},
                {"shot": "ok-four", "crop": [0, 0, 10]},
                {"shot": "ok-five", "crop": [1900, 0, 21, 10]},
                {"shot": "ok-six", "ignore": {}},
                {"shot": "ok-seven", "ignore": [[0, 0, 5, 5], [0, 0, 0, 5]]},
                {"shot": "ok-eight", "crop": [0, 0, 1.5, 4]},
                {"shot": "twice"},
                {"shot": "twice"},
                {"click": [1920, 0]},
                {"click": [1], "double": True},
                {"click": [1, 1], "button": "middle"},
                {"text": ""},
                {"key": "f5"},
                {"key": "enter", "waitFrames": -2},
                {"move": [5, 5], "button": "left"},
                {"drag": [[0, 0]]},
                {"drag": [[0, 0], [1920, 5]], "button": "middle"},
                {"shot": "ok-nine", "cursor": "yes"},
                {"key": ["enter"]},
            ],
        })
        self.assertIsNone(commands)
        expected = ["unknown member(s) extra", "request 1 is not an object", "request 2 has no \"cmd\"",
                    "request 3: editor.quit is refused", "request 4: view.screenshot is refused",
                    "request 5: 'Bad Id' is no screenshot id",
                    "request 6: a shot takes shot, crop, highlight, focus, ignore, waitFrames and cursor (not panel)",
                    "request 7: waitFrames", "request 8: waitFrames",
                    "request 9: crop must be [x, y, width, height]",
                    "request 10: crop [1900, 0, 21, 10] does not lie inside the 1920x1080 window",
                    "request 11: ignore must be a list", "request 12: ignore 2 [0, 0, 0, 5] does not lie inside",
                    "request 13: crop must be [x, y, width, height] in whole pixels",
                    "request 15: shot 'twice' is taken twice",
                    "request 16: click must be [x, y] in whole pixels inside the 1920x1080 window",
                    "request 17: click takes button, click, until, waitFrames (not double)",
                    "request 17: click must be [x, y]", "request 18: button must be one of left, right",
                    "request 19: text must be a string", "request 20: key must be one of backspace, delete",
                    "request 21: waitFrames must be a whole number",
                    "request 22: move takes move, until, waitFrames (not button)",
                    "request 23: drag must be [[x, y], [x, y]], from and to",
                    "request 24: drag must be [[x, y], [x, y]]", "request 24: button must be one of left, right",
                    "request 25: cursor must be true or false", "request 26: key must be one of"]
        self.assertEqual(len(problems), len(expected), problems)
        for problem, text in zip(problems, expected):
            self.assertIn(text, problem)

    def test_highlights_are_rectangles_in_the_crop_with_or_without_a_number(self) -> None:
        commands, problems = self.load({"vars": {"position": [1694, 246, 217, 24]}, "requests": [
            {"shot": "main-window", "highlight": ["${position}", {"rect": [0, 0, 1920, 1080], "number": 99}]},
            {"shot": "inspector", "crop": INSPECTOR_CROP, "highlight": [INSPECTOR_CROP], "focus": False}]})
        self.assertEqual(problems, [])
        whole, inspector = commands.shots
        self.assertEqual(whole.highlights, (docs_window.Highlight((1694, 246, 217, 24)),
                                            docs_window.Highlight((0, 0, 1920, 1080), 99)))
        self.assertEqual((whole.focus, inspector.focus), (True, False))
        self.assertEqual(inspector.highlights, (docs_window.Highlight(tuple(INSPECTOR_CROP)),))

        area = [left, top, width, height] = [400, 60, 300, 200]
        crop = {"shot": "inspector", "crop": area}
        for entry, expected in (
            ({**crop, "highlight": []}, "highlight must list at least one rectangle"),
            ({**crop, "highlight": {"rect": [0, 0, 5, 5]}}, "highlight must list at least one rectangle"),
            ({**crop, "highlight": [[left, top, 5, 5], [left - 1, top, 5, 5]]},
             f"highlight 2 [{left - 1}, {top}, 5, 5] does not lie inside the crop {area}"),
            ({**crop, "highlight": [[left, top + height - 4, 5, 5]]}, "does not lie inside the crop"),
            ({**crop, "highlight": [[left + width - 4, top, 5, 5]]}, "does not lie inside the crop"),
            ({**crop, "highlight": [[left, top, 5]]}, "highlight 1 must be [x, y, width, height]"),
            ({**crop, "highlight": [{"rect": [left, top, 5, 5]}]}, "highlight 1 must be a rectangle, or a rect and"),
            ({**crop, "highlight": [{"rect": [left, top, 5, 5], "number": 0}]}, "a number from 1 to 99"),
            ({**crop, "highlight": [{"rect": [left, top, 5, 5], "number": 100}]}, "a number from 1 to 99"),
            ({**crop, "highlight": [{"rect": [left, top, 5, 5], "number": True}]}, "a number from 1 to 99"),
            ({**crop, "highlight": [{"rect": [left, top, 5, 5], "number": 1, "text": "Here"}]}, "highlight 1 must be"),
            ({**crop, "highlight": [[left, top, 5, 5]], "focus": 1}, "focus must be true or false"),
            ({**crop, "focus": True}, "focus needs a highlight"),
        ):
            with self.subTest(entry=entry):
                commands, problems = self.load({"requests": [{"shot": "main-window"}, entry]})
                self.assertIsNone(commands)
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(expected, problems[0])

    def test_until_waits_on_an_input_alone_for_an_event_the_editor_sends(self) -> None:
        # The page check (--markers) refuses it, before any run: on a request or a shot, and with an unknown event.
        page, problems = self.tree.load(self.tree.page("tour", commands={"requests": [
            {"shot": "main-window"},
            {"click": [121, 13]},
            {"click": [145, 138], "until": "script.reloaded"},
            {"key": "enter", "until": "script.compiled", "waitFrames": 0},
            {"cmd": "script.compile", "args": {}, "until": "script.compiled"},
            {"shot": "inspector", "crop": INSPECTOR_CROP, "until": "script.compiled"},
            {"text": "Mover", "until": "script.built"},
            {"move": [5, 5], "until": True},
        ]}))
        self.assertIsNone(page.commands)
        expected = ["request 5: until belongs to an input (click, move, drag, text or key)",
                    "request 6: a shot takes shot, crop, highlight, focus, ignore, waitFrames and cursor (not until)",
                    "request 7: until must be one of script.compiled, script.reloaded (got 'script.built')",
                    "request 8: until must be one of script.compiled, script.reloaded (got True)"]
        self.assertEqual(len(problems), len(expected), problems)
        for problem, text in zip(problems, expected):
            self.assertIn(text, problem)

        commands, problems = self.load({"requests": [{"click": [145, 138], "until": "script.reloaded"},
                                                     {"key": "enter", "until": "script.compiled", "waitFrames": 0},
                                                     {"drag": [[1, 1], [9, 9]]}]})
        self.assertEqual(problems, [])
        self.assertEqual([step.until for step in commands.requests], ["script.reloaded", "script.compiled", None])

    def test_a_file_that_is_no_json_object_is_reported(self) -> None:
        path = self.tree.api / "images" / "page" / shots.COMMAND_FILE_NAME
        path.parent.mkdir(parents=True)
        for text, expected in (("{", "cannot be read"), ("[]", "must hold a JSON object"),
                               ('{"requests": {}}', "requests must be a list")):
            with self.subTest(text=text):
                path.write_text(text, encoding="utf-8")
                commands, problems = shots.load_command_file(path, self.tree.root)
                self.assertIsNone(commands)
                self.assertIn(expected, problems[0])


class PlanTests(TestCase):
    def test_shots_stay_in_place_and_every_request_gets_an_id(self) -> None:
        self.tree.page("tour", commands=COMMANDS)
        page, problems = self.tree.load(self.tree.api / "tour.md")
        self.assertEqual(problems, [])
        steps = shots.plan(page, pathlib.Path("/work"))
        self.assertEqual(steps[0], page.commands.shots[0])
        self.assertEqual(steps[1], {"id": "select", "cmd": "selection.set",
                                    "args": {"entities": ["Player"], "where": "/work/x"}})
        self.assertEqual(steps[2], {"id": "tour#3", "cmd": "editor.wait_frames", "args": {"frames": 2}})
        self.assertEqual(steps[3:6], page.commands.requests[3:6])
        self.assertEqual(steps[6], page.commands.shots[1])

    def test_a_project_run_resets_the_layout_first_and_opens_a_trusted_copy(self) -> None:
        project = self.tree.root / "samples" / "demo"
        write_json(project / "project.cnjr", {"name": "demo"})
        (project / ".conjure").mkdir()
        (project / ".conjure" / "ai_token").write_text("secret", encoding="utf-8")
        (project / "assets").mkdir()
        (project / "assets" / "Game.cs").write_text("class Game {}", encoding="utf-8")
        source = self.tree.page("tour", text="# Tour\n<!-- screenshot: tour/main-window: the editor; demo open -->\n",
                                commands={"project": "samples/demo", "requests": [{"shot": "main-window"}]})
        page, problems = self.tree.load(source)
        self.assertEqual(problems, [])
        root = pathlib.Path(self.folder.name) / "root"
        run = root / shots.TOOL_FOLDER
        steps, copy = shots.prepare_run(page, root)
        self.assertEqual(shots.made(root), [shots.TOOL_FOLDER, "demo"])
        self.assertEqual(steps[0], {"id": "docs-screenshots:layout", "cmd": "editor.layout.reset", "args": {}})
        self.assertEqual(copy, root / "demo")
        self.assertTrue((copy / "assets" / "Game.cs").is_file())
        self.assertFalse((copy / ".conjure").exists())
        settings = json.loads((run / "user" / shots.SETTINGS_FILE_NAME).read_text(encoding="utf-8"))
        self.assertEqual(settings, {"schema_version": 1, "activeTheme": "Midnight", "uiScale": 100})
        arguments = shots.editor_arguments(pathlib.Path("editor"), root, copy)
        self.assertEqual(arguments[:2], ["editor", "--ai-stdio"])
        self.assertNotIn("--headless", arguments)
        self.assertEqual(arguments[arguments.index("--user-config") + 1], str(run / "user"))
        self.assertEqual(arguments[arguments.index("--trust-store") + 1], str(run / "trust.json"))
        self.assertEqual(arguments[arguments.index("--width") + 1], "1920")
        self.assertEqual(arguments[arguments.index("--height") + 1], "1080")
        self.assertEqual(arguments[arguments.index("--fixed-frame-delta") + 1], shots.FRAME_DELTA_SECONDS)
        self.assertEqual(arguments[arguments.index("--audio") + 1], "off")
        self.assertEqual(arguments[-3:], ["--project", str(copy), "--trust-project"])

    def test_the_status_bar_and_the_ignored_rectangles_follow_the_crop(self) -> None:
        shot = shots.Shot("inspector", tuple(INSPECTOR_CROP), (tuple(CONSOLE_TIMES),), 3)
        self.assertEqual(shots.ignored_areas(shot), [(-1500, 1056 - 60, 1920, 24), (0, 640, 60, 60)])
        whole = shots.Shot("main-window", None, (), 0)
        self.assertEqual(shots.ignored_areas(whole), [(0, 1056, 1920, 24)])


class StagingTests(TestCase):
    """The downloaded assets a sample lists are staged into its copy, as the engine's tests stage them."""

    def sample(self, assets: list[dict]) -> tuple[pathlib.Path, pathlib.Path, pathlib.Path]:
        base = pathlib.Path(tempfile.mkdtemp(dir=self.folder.name))
        sample, copy, downloaded = base / "sample", base / "copy", base / "downloaded"
        write_json(sample / shots.DOWNLOADED_ASSETS_FILE, {"schema": 1, "assets": assets})
        (sample / "meta").mkdir()
        (sample / "meta" / "Helmet.glb.meta").write_text("helmet meta", encoding="utf-8")
        write_json(copy / "project.cnjr", {"name": "demo", "assets_root": "content"})
        (downloaded / "models").mkdir(parents=True)
        (downloaded / "models" / "Helmet.glb").write_bytes(b"glb")
        return sample, copy, downloaded

    HELMET = {"source": "models/Helmet.glb", "destination": "downloaded/Helmet.glb", "meta": "meta/Helmet.glb.meta"}

    def test_a_listed_asset_goes_below_the_assets_root_with_its_meta(self) -> None:
        sample, copy, downloaded = self.sample([self.HELMET])
        shots.stage_downloaded(sample, copy, downloaded)
        self.assertEqual((copy / "content" / "downloaded" / "Helmet.glb").read_bytes(), b"glb")
        self.assertEqual((copy / "content" / "downloaded" / "Helmet.glb.meta").read_text(encoding="utf-8"),
                         "helmet meta")

    def test_a_missing_asset_is_named_with_the_way_to_get_it(self) -> None:
        sample, copy, downloaded = self.sample([self.HELMET])
        (downloaded / "models" / "Helmet.glb").unlink()
        with self.assertRaisesRegex(ValueError, f"models/Helmet.glb.*{shots.DOWNLOADED_ROOT_VARIABLE}"):
            shots.stage_downloaded(sample, copy, downloaded)

    def test_a_path_leaving_its_folder_is_refused(self) -> None:
        for key, value in (("source", "../secret.glb"), ("destination", "../../out.glb"), ("meta", "/abs.meta"),
                           ("source", "..\\..\\secret.glb"), ("destination", "C:/out.glb"),
                           ("destination", "C:\\out.glb"), ("meta", "C:x.meta"), ("source", "\\abs.glb")):
            with self.subTest(key=key, value=value):
                sample, copy, downloaded = self.sample([{**self.HELMET, key: value}])
                with self.assertRaisesRegex(ValueError, "must stay inside"):
                    shots.stage_downloaded(sample, copy, downloaded)
                self.assertFalse((copy / "content").exists())

    def test_a_link_leading_out_of_its_folder_is_refused(self) -> None:
        sample, copy, downloaded = self.sample([{**self.HELMET, "source": "linked/Helmet.glb"}])
        outside = pathlib.Path(self.folder.name) / "outside"
        (outside / "Helmet.glb").parent.mkdir(parents=True)
        (outside / "Helmet.glb").write_bytes(b"not the pinned asset")
        try:
            (downloaded / "linked").symlink_to(outside, target_is_directory=True)
        except OSError as error:
            if os.name != "nt":
                self.skipTest(f"no folder link here: {error}")
            import _winapi  # a junction, which needs no privilege
            _winapi.CreateJunction(str(outside), str(downloaded / "linked"))
        with self.assertRaisesRegex(ValueError, "must stay inside"):
            shots.stage_downloaded(sample, copy, downloaded)

    def test_an_assets_root_leaving_the_project_is_refused(self) -> None:
        for assets_root in ("../out", "C:/out", "..\\out", 3):
            with self.subTest(assets_root=assets_root):
                sample, copy, downloaded = self.sample([self.HELMET])
                write_json(copy / "project.cnjr", {"name": "demo", "assets_root": assets_root})
                with self.assertRaisesRegex(ValueError, "assets_root must be a folder of the project"):
                    shots.stage_downloaded(sample, copy, downloaded)

    def test_a_malformed_list_is_a_problem_not_a_crash(self) -> None:
        for assets in ("models", [{"source": "models/Helmet.glb"}], [{**self.HELMET, "meta": 3}], ["x"]):
            with self.subTest(assets=assets):
                sample, copy, downloaded = self.sample(assets)
                with self.assertRaisesRegex(ValueError, "must list objects with a source, a destination and a meta"):
                    shots.stage_downloaded(sample, copy, downloaded)

    def test_a_sample_without_a_list_stages_nothing(self) -> None:
        sample, copy, downloaded = self.sample([])
        (sample / shots.DOWNLOADED_ASSETS_FILE).unlink()
        shots.stage_downloaded(sample, copy, downloaded)
        self.assertEqual(sorted(path.name for path in copy.iterdir()), ["project.cnjr"])

    def test_a_run_stages_from_the_folder_the_variable_names(self) -> None:
        sample, _, downloaded = self.sample([self.HELMET])
        project = self.tree.root / "samples" / "demo"
        shutil.copytree(sample, project)
        write_json(project / "project.cnjr", {"name": "demo", "assets_root": "content"})
        source = self.tree.page("tour", text="# Tour\n<!-- screenshot: tour/main-window: the editor; demo open -->\n",
                                commands={"project": "samples/demo", "requests": [{"shot": "main-window"}]})
        page, problems = self.tree.load(source)
        self.assertEqual(problems, [])
        with unittest.mock.patch.dict(os.environ, {shots.DOWNLOADED_ROOT_VARIABLE: str(downloaded)}):
            _, copy = shots.prepare_run(page, pathlib.Path(self.folder.name) / "root")
        self.assertTrue((copy / "content" / "downloaded" / "Helmet.glb").is_file())


class RunRootTests(TestCase):
    NAMES = ["docs.tester", "tester"]

    def test_the_user_names_are_the_account_s_and_its_profile_folder_s(self) -> None:
        with EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\docs.tester"):
            self.assertEqual(shots.user_names(), self.NAMES)
        with EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester"):
            self.assertEqual(shots.user_names(), ["tester"])

    def test_user_names_are_masked_in_any_case_longest_first(self) -> None:
        self.assertEqual(shots.mask_user_names("C:\\Users\\Docs.Tester\\x and TESTER", self.NAMES),
                         "C:\\Users\\<user>\\x and <user>")

    def test_a_root_the_pictures_may_show_and_the_tool_may_empty_is_taken(self) -> None:
        folder = pathlib.Path(self.folder.name)
        self.assertEqual(shots.check_run_root(folder / "new", self.NAMES, []), (folder / "new").absolute())
        (folder / "empty").mkdir()
        self.assertEqual(shots.check_run_root(folder / "empty", self.NAMES, []), (folder / "empty").absolute())
        (folder / "earlier" / shots.TOOL_FOLDER).mkdir(parents=True)
        write_json(folder / "earlier" / shots.TOOL_FOLDER / shots.MADE_FILE, ["feature_test"])
        (folder / "earlier" / "feature_test").mkdir()
        self.assertEqual(shots.check_run_root(folder / "earlier", self.NAMES, []), (folder / "earlier").absolute())

    def test_a_root_holding_the_user_name_or_someone_else_s_files_is_refused(self) -> None:
        folder = pathlib.Path(self.folder.name)
        with self.assertRaisesRegex(shots.UsageError, "<user>-shots holds the Windows user name"):
            shots.check_run_root(folder / "Tester-shots", self.NAMES, [])
        (folder / "full").mkdir()
        (folder / "full" / "notes.txt").write_text("mine", encoding="utf-8")
        (folder / "file").write_text("mine", encoding="utf-8")
        # The tool's folder name, with no list of what the tool made.
        (folder / "tool" / shots.TOOL_FOLDER).mkdir(parents=True)
        (folder / "listed" / shots.TOOL_FOLDER).mkdir(parents=True)
        (folder / "listed" / "x").mkdir()
        for listing in (["../x"], ["x/z"], "x", [3], ["y"]):  # never a name that matches the entry x
            write_json(folder / "listed" / shots.TOOL_FOLDER / shots.MADE_FILE, listing)
            with self.subTest(listing=listing), \
                    self.assertRaisesRegex(shots.UsageError, "which this tool did not make"):
                shots.check_run_root(folder / "listed", self.NAMES, [])
        for name, expected in (("full", "holds notes.txt, which this tool did not make"), ("file", "is a file"),
                               ("tool", f"holds {shots.TOOL_FOLDER}, which this tool did not make")):
            with self.subTest(name=name), self.assertRaisesRegex(shots.UsageError, expected):
                shots.check_run_root(folder / name, self.NAMES, [])
        self.assertTrue((folder / "full" / "notes.txt").is_file())

    def test_a_root_holding_or_lying_in_a_protected_folder_is_refused(self) -> None:
        folder = pathlib.Path(self.folder.name)
        repository = folder / "repo"
        (repository / "tools").mkdir(parents=True)
        for root in (repository, repository / "tools", repository / "new", folder, folder / "repo" / ".." / "repo"):
            with self.subTest(root=root), self.assertRaisesRegex(shots.UsageError, "holds or lies in"):
                shots.check_run_root(root, self.NAMES, [folder / "elsewhere", repository])
        self.assertEqual(shots.check_run_root(folder / "apart", self.NAMES, [repository]),
                         (folder / "apart").absolute())

    def test_a_fresh_root_holds_only_the_tool_s_folder_and_its_list(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        (root / shots.TOOL_FOLDER / "user").mkdir(parents=True)
        write_json(root / shots.TOOL_FOLDER / shots.MADE_FILE, ["feature_test"])
        (root / "feature_test").mkdir()
        run = shots.fresh_root(root)
        self.assertEqual(run, root / shots.TOOL_FOLDER)
        self.assertEqual(sorted(path.relative_to(root).as_posix() for path in root.rglob("*")),
                         [shots.TOOL_FOLDER, f"{shots.TOOL_FOLDER}/{shots.MADE_FILE}"])
        shots.note_made(root, "demo")
        shots.note_made(root, "demo")
        self.assertEqual(shots.made(root), [shots.TOOL_FOLDER, "demo"])

    def test_a_fresh_root_refuses_what_the_tool_did_not_make_and_keeps_it(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        (root / shots.TOOL_FOLDER).mkdir(parents=True)
        write_json(root / shots.TOOL_FOLDER / shots.MADE_FILE, ["feature_test"])
        (root / "feature_test").mkdir()
        (root / "notes.txt").write_text("mine", encoding="utf-8")
        with self.assertRaisesRegex(OSError, "holds notes.txt, which this tool did not make"):
            shots.fresh_root(root)
        self.assertTrue((root / "feature_test").is_dir())
        self.assertTrue((root / "notes.txt").is_file())

    def test_a_root_spelled_another_way_is_still_found_in_a_protected_folder(self) -> None:
        folder = pathlib.Path(self.folder.name).resolve()
        repository = folder / "repo"
        (repository / "tools").mkdir(parents=True)
        spellings = [repository / "tools" / ".." / "tools" / "new"]
        if os.name == "nt":
            spellings += [pathlib.Path("\\\\?\\" + str(repository / "tools")), pathlib.Path("\\\\?\\" + str(folder))]
        for root in spellings:
            with self.subTest(root=root), self.assertRaisesRegex(shots.UsageError, "holds or lies in"):
                shots.check_run_root(root, self.NAMES, [repository])

    def test_a_folder_lies_in_another_by_file_identity_on_any_folder_of_its_path(self) -> None:
        folder = pathlib.Path(self.folder.name).resolve()
        (folder / "a" / "b").mkdir(parents=True)
        (folder / "other").mkdir()
        twin = {(str(folder / "a"), str(folder / "other"))}  # as two spellings of one folder would be

        def samefile(one, other):
            return (str(one), str(other)) in twin

        with unittest.mock.patch.object(shots.os.path, "samefile", samefile):
            self.assertTrue(shots.lies_in(folder / "a" / "b" / "new", folder / "other"))
            self.assertTrue(shots.overlaps(folder / "a" / "b", folder / "other"))
            self.assertTrue(shots.overlaps(folder / "other", folder / "a" / "b"))
            self.assertFalse(shots.lies_in(folder / "other", folder / "a"))
        self.assertFalse(shots.lies_in(folder / "a", folder / "missing"))
        self.assertFalse(shots.overlaps(folder / "a", folder / "other"))

    def test_clearing_the_root_deletes_the_tool_s_folder_last(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        for name in ("z", shots.TOOL_FOLDER, "a"):
            (root / name).mkdir(parents=True)
        order = []
        delete_entry = shots.delete_entry

        def recording(entry):
            order.append(entry.name)
            delete_entry(entry)

        with unittest.mock.patch.object(shots, "delete_entry", recording):
            self.assertEqual(shots.clear_root(root), [])
        self.assertEqual(order, ["a", "z", shots.TOOL_FOLDER])
        self.assertFalse(root.exists())

    def test_what_resists_deletion_is_tried_again_then_left_listed_as_the_tool_s(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        (root / shots.TOOL_FOLDER).mkdir(parents=True)
        shots.note_made(root, "locked")
        (root / "locked").mkdir()
        (root / "locked" / "held.txt").write_text("open", encoding="utf-8")
        (root / "gone").mkdir()
        tries = []
        delete_entry = shots.delete_entry

        def resisting(entry):
            if entry.name == "locked":
                tries.append(entry.name)
                return
            delete_entry(entry)

        with unittest.mock.patch.object(shots, "delete_entry", resisting), \
                unittest.mock.patch.object(shots, "CLEAR_RETRY_SECONDS", 0.001):
            self.assertEqual(shots.clear_root(root), [shots.TOOL_FOLDER, "locked"])
        self.assertEqual(len(tries), shots.CLEAR_ATTEMPTS)
        self.assertEqual(sorted(path.name for path in root.iterdir()), [shots.TOOL_FOLDER, "locked"])
        self.assertEqual(shots.made(root), [shots.TOOL_FOLDER, "locked"])
        self.assertEqual(shots.not_made(root), [])
        self.assertEqual(shots.fresh_root(root), root / shots.TOOL_FOLDER)  # the next page deletes it
        self.assertFalse((root / "locked").exists())

    def test_an_entry_that_gives_way_on_a_second_try_is_deleted(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        (root / "slow").mkdir(parents=True)
        tries = []
        delete_entry = shots.delete_entry

        def once_resisting(entry):
            tries.append(entry.name)
            if tries.count("slow") > 1:
                delete_entry(entry)

        with unittest.mock.patch.object(shots, "delete_entry", once_resisting), \
                unittest.mock.patch.object(shots, "CLEAR_RETRY_SECONDS", 0.001):
            self.assertEqual(shots.clear_root(root), [])
        self.assertFalse(root.exists())

    def test_a_fresh_root_whose_old_entries_resist_is_refused(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        (root / shots.TOOL_FOLDER).mkdir(parents=True)
        shots.note_made(root, "locked")
        (root / "locked").mkdir()
        with unittest.mock.patch.object(shots, "delete_entry", lambda entry: None), \
                unittest.mock.patch.object(shots, "CLEAR_RETRY_SECONDS", 0.001), \
                self.assertRaisesRegex(OSError, "could not be deleted"):
            shots.fresh_root(root)

    def test_clearing_the_root_removes_it_unless_kept(self) -> None:
        root = pathlib.Path(self.folder.name) / "root"
        for keep in (True, False):
            (root / "a" / "b").mkdir(parents=True)
            (root / "c.txt").write_text("c", encoding="utf-8")
            shots.clear_root(root, keep=keep)
            with self.subTest(keep=keep):
                self.assertEqual(root.is_dir(), keep)
                self.assertEqual(list(root.glob("*")) if keep else [], [])

    def test_a_log_holding_the_user_name_gives_one_note(self) -> None:
        log = pathlib.Path(self.folder.name) / "editor.log"
        log.write_text("[info] started\n[info] fonts from C:\\Users\\Tester\\fonts\n[warn] tester\n", encoding="utf-8")
        notes = shots.user_name_notes(log, self.NAMES)
        self.assertEqual(len(notes), 1, notes)
        self.assertIn("logged the Windows user name 2 time(s)", notes[0])
        self.assertTrue(notes[0].endswith("the first: [info] fonts from C:\\Users\\<user>\\fonts"), notes[0])
        self.assertEqual(shots.user_name_notes(log, ["someone"]), [])
        self.assertEqual(shots.user_name_notes(log.with_name("missing.log"), self.NAMES), [])


class DiscoveryTests(TestCase):
    def test_pages_with_markers_or_a_command_file_take_part(self) -> None:
        marked = self.tree.page("tour")
        filed = self.tree.page("guide/first", text="# First\n", commands={"requests": []})
        self.tree.page("plain", text="# Plain\n<!-- a note -->\n")
        self.assertEqual(shots.find_pages([], self.tree.api), [filed, marked])
        self.assertEqual(shots.find_pages(["guide/first", "docs/api/tour.md"], self.tree.api), [filed, marked])
        with self.assertRaises(shots.UsageError):
            shots.find_pages(["missing"], self.tree.api)

    def test_cjxl_and_djxl_are_found_in_the_named_folder(self) -> None:
        suffix = ".exe" if os.name == "nt" else ""
        folder = pathlib.Path(self.folder.name) / "jxl"
        folder.mkdir()
        (folder / f"cjxl{suffix}").write_text("", encoding="utf-8")
        with self.assertRaisesRegex(shots.UsageError, f"no djxl{suffix} in"):
            shots.find_jxl_tools(folder)
        (folder / f"djxl{suffix}").write_text("", encoding="utf-8")
        expected = shots.JxlTools(folder / f"cjxl{suffix}", folder / f"djxl{suffix}")
        self.assertEqual(shots.find_jxl_tools(folder), expected)
        with EnvironmentPatch(**{shots.JXL_TOOLS_VARIABLE: str(folder)}):
            self.assertEqual(shots.find_jxl_tools(None), expected)
        with EnvironmentPatch(**{shots.JXL_TOOLS_VARIABLE: " "}), \
                self.assertRaisesRegex(shots.UsageError, "pass --jxl-tools or set CONJURE_JXL_TOOLS"):
            shots.find_jxl_tools(None)

    def test_the_editor_is_found_in_a_build_tree(self) -> None:
        suffix = ".exe" if os.name == "nt" else ""
        build = pathlib.Path(self.folder.name) / "build"
        with self.assertRaises(shots.UsageError):
            shots.find_editor(build)
        (build / "bin" / "Debug").mkdir(parents=True)
        editor = build / "bin" / "Debug" / f"conjure_editor{suffix}"
        editor.write_text("", encoding="utf-8")
        self.assertEqual(shots.find_editor(build), editor)
        (build / "bin" / "Release").mkdir()
        (build / "bin" / "Release" / f"conjure_editor{suffix}").write_text("", encoding="utf-8")
        with self.assertRaises(shots.UsageError):
            shots.find_editor(build)
        (build / "bin" / f"conjure_editor{suffix}").write_text("", encoding="utf-8")
        self.assertEqual(shots.find_editor(build), build / "bin" / f"conjure_editor{suffix}")


class RunTests(TestCase):
    def setUp(self) -> None:
        super().setUp()
        self.source = self.tree.page("tour", commands=COMMANDS)
        self.images = self.tree.api / "images" / "tour"
        self.root = pathlib.Path(self.folder.name) / "ConjureDocs"

    def run_page(self, capture: FakeCapture | None = None, **environment: str):
        """Takes the page; its summary, its problems and the pictures to review. The notes are kept in self.notes."""
        page, problems = self.tree.load(self.source)
        self.assertEqual(problems, [])
        environment.setdefault("USERNAME", "tester")
        environment.setdefault("USERPROFILE", "C:\\Users\\tester")
        review = []
        with EnvironmentPatch(FAKE_EDITOR_RECORD=str(self.tree.record), **environment):
            summary, problems, self.notes = shots.process(
              page, self.tree.editor, self.tree.tools, capture or FakeCapture(), self.root, review
            )
        return summary, problems, review

    def take_interrupted(self, **patches) -> str:
        """Takes the page through take_pages, with 'patches' on shots (one ending the run by KeyboardInterrupt), and
        returns what it printed."""
        load = shots.load_page
        patches.setdefault("load_page", lambda source: load(source, self.tree.api, self.tree.root))
        with contextlib.ExitStack() as stack:
            for name, value in patches.items():
                stack.enter_context(unittest.mock.patch.object(shots, name, value))
            output = stack.enter_context(contextlib.redirect_stdout(io.StringIO()))
            stack.enter_context(EnvironmentPatch(FAKE_EDITOR_RECORD=str(self.tree.record), USERNAME="tester",
                                                 USERPROFILE="C:\\Users\\tester"))
            with self.assertRaises(KeyboardInterrupt):
                shots.take_pages([self.source], False, self.tree.editor, self.tree.tools, FakeCapture(), self.root)
        return output.getvalue()

    def test_ctrl_c_while_the_pictures_are_copied_lists_those_already_in_place(self) -> None:
        copyfile = shutil.copyfile
        calls = []

        def interrupting_second(source, target, *rest, **named):
            calls.append(target)
            if len(calls) == 2:
                raise KeyboardInterrupt
            return copyfile(source, target, *rest, **named)

        with unittest.mock.patch.object(shots.shutil, "copyfile", interrupting_second):
            output = self.take_interrupted()
        self.assertEqual(len(calls), 2)
        self.assertIn(f"New or changed, to review:\n  {self.images / 'main-window.jxl'}\n", output)
        self.assertNotIn("inspector", output)

    def test_ctrl_c_after_the_pictures_are_stored_still_lists_them(self) -> None:
        clear_root = shots.clear_root
        cleared = []

        def interrupting_after_the_page(root, keep=False):
            if not keep:  # the clearing after the page (fresh_root's, before it, keeps the root)
                cleared.append(root)
                raise KeyboardInterrupt
            return clear_root(root, keep)

        output = self.take_interrupted(clear_root=interrupting_after_the_page)
        self.assertEqual(cleared, [self.root])
        self.assertIn(f"New or changed, to review:\n  {self.images / 'main-window.jxl'}\n"
                      f"  {self.images / 'inspector.jxl'}\n", output)

    def test_ctrl_c_as_a_picture_s_rename_ends_still_lists_it(self) -> None:
        replace = os.replace
        renamed = []

        def interrupting_the_first_picture(source, target):
            replace(source, target)
            if pathlib.Path(target).parent == self.images and not renamed:
                renamed.append(pathlib.Path(target))
                raise KeyboardInterrupt  # Python takes a Ctrl+C as the rename returns

        with unittest.mock.patch.object(shots.os, "replace", interrupting_the_first_picture):
            output = self.take_interrupted()
        self.assertEqual(renamed, [self.images / "main-window.jxl"])
        self.assertIn(f"New or changed, to review:\n  {self.images / 'main-window.jxl'}\n", output)
        self.assertNotIn("inspector", output)

    def picture(self, shot_id: str) -> docs_window.Picture:
        return docs_window.read_pnm(self.images / f"{shot_id}.jxl")

    def test_taking_writes_the_pictures_and_lists_them_for_review(self) -> None:
        capture = FakeCapture()
        summary, problems, review = self.run_page(capture)
        self.assertEqual(problems, [])
        self.assertEqual(summary, "2 picture(s): 2 new, 0 changed, 0 unchanged")
        self.assertEqual(review, [self.images / "main-window.jxl", self.images / "inspector.jxl"])
        self.assertEqual(self.notes, [])
        self.assertEqual(capture.attached, shots.WINDOW_SIZE)
        self.assertEqual(capture.posted, [("move", 36, 12), ("down", "right"), ("up", "right"), ("type", "My Game"),
                                          ("press", "enter")])
        # The exposure settle's two captures, then the shots: the last input before the inspector is a key.
        self.assertEqual(capture.cursors, [False] * 4)
        whole = self.picture("main-window")
        self.assertEqual((whole.width, whole.height), shots.WINDOW_SIZE)
        self.assertEqual((self.picture("inspector").width, self.picture("inspector").height), (420, 700))

    def test_the_editor_gets_the_requests_in_order_between_the_waits(self) -> None:
        self.run_page()
        record = self.tree.recorded()
        self.assertEqual(record["arguments"][0], "--ai-stdio")
        requests = record["requests"]
        self.assertEqual([request["cmd"] for request in requests],
                         ["editor.wait_frames"] * 3 + ["selection.set"] + ["editor.wait_frames"] * 7 + ["editor.quit"])
        frames = [request["args"]["frames"] for request in requests if request["cmd"] == "editor.wait_frames"]
        # The first shot waits for exposure first: the fake's pictures hold still at the first check. The click waits
        # before its press and before its release.
        self.assertEqual(frames, [shots.SETTLE_FRAMES, shots.EXPOSURE_CHECK_FRAMES, shots.DEFAULT_WAIT_FRAMES, 2,
                                  shots.HOVER_FRAMES, shots.CLICK_HOLD_FRAMES, shots.DEFAULT_INPUT_WAIT_FRAMES,
                                  shots.DEFAULT_INPUT_WAIT_FRAMES, 1, 3])
        self.assertEqual(requests[3]["args"]["where"], f"{self.root.as_posix()}/x")
        self.assertEqual(requests[4]["id"], "tour#3")

    def run_commands(self, requests: list, capture: FakeCapture):
        """Takes the page with these requests instead of COMMANDS: the same two shots, main-window and inspector."""
        self.source = self.tree.page("tour", commands={"requests": requests})
        return self.run_page(capture)

    def test_a_shot_shows_the_pointer_when_its_last_input_moved_it_unless_it_says(self) -> None:
        inspector = {"shot": "inspector", "crop": INSPECTOR_CROP}
        for requests, expected in (
            ([{"move": [5, 5]}, {"cmd": "editor.wait_frames", "args": {"frames": 1}}, {"shot": "main-window"},
              {"key": "escape"}, inspector], [True, False]),
            ([{"click": [5, 5]}, {"key": "escape"}, {"shot": "main-window"}, {"drag": [[0, 0], [9, 9]]}, inspector],
             [False, True]),
            ([{"shot": "main-window", "cursor": True}, {"click": [5, 5]}, {**inspector, "cursor": False}],
             [True, False]),
            ([{"click": [5, 5]}, {"shot": "main-window"}, inspector], [True, False]),
        ):
            with self.subTest(requests=requests):
                capture = FakeCapture()
                summary, problems, _ = self.run_commands(requests, capture)
                self.assertEqual(problems, [])
                self.assertEqual(capture.cursors, [False, False] + expected)  # the exposure settle's captures first

    def test_a_highlight_marks_its_control_in_the_cropped_picture_and_a_changed_one_retakes_it(self) -> None:
        body = (100, 20, 30, 255)  # what the stand-in captures above the status bar
        left, top = INSPECTOR_CROP[0], INSPECTOR_CROP[1]
        control = [left + 100, top + 200, 120, 24]
        shot = {"shot": "inspector", "crop": INSPECTOR_CROP, "highlight": [{"rect": control, "number": 2}]}
        summary, problems, _ = self.run_commands([{"shot": "main-window"}, shot], FakeCapture(body=100))
        self.assertEqual(problems, [])
        page, _ = self.tree.load(self.source)
        picture = docs_window.read_pnm(page.images / "inspector.jxl")
        self.assertEqual((picture.width, picture.height), tuple(INSPECTOR_CROP[2:]))
        expected = docs_window.highlighted(
          docs_window.Picture(picture.width, picture.height, bytes(body) * (len(picture.pixels) // 4)),
          [docs_window.Highlight((100, 200, 120, 24), 2)]
        )
        self.assertEqual(picture, expected)
        whole = docs_window.read_pnm(page.images / "main-window.jxl")
        self.assertEqual(whole.pixels[:4], bytes(body))  # a shot without one stays as captured

        _, problems, review = self.run_commands([{"shot": "main-window"}, shot], FakeCapture(body=100))
        self.assertEqual((problems, review), ([], []))
        moved = {**shot, "highlight": [{"rect": control, "number": 3}]}
        _, problems, review = self.run_commands([{"shot": "main-window"}, moved], FakeCapture(body=100))
        self.assertEqual((problems, [path.name for path in review]), ([], ["inspector.jxl"]))
        bright = {**shot, "focus": False}
        _, problems, review = self.run_commands([{"shot": "main-window"}, bright], FakeCapture(body=100))
        self.assertEqual((problems, [path.name for path in review]), ([], ["inspector.jxl"]))
        self.assertEqual(docs_window.read_pnm(page.images / "inspector.jxl").pixels[:4], bytes(body))

    def created(self, capture: FakeCapture, before: list | None = None, path: str = "${work}", **environment: str):
        """Takes the page whose project.create comes after 'before', then a click and the two shots."""
        requests = (before or []) + [{"id": "make", "cmd": "project.create", "args": {"path": path, "name": "My Game"}},
                                     {"click": [5, 5]}, {"shot": "main-window"}, {"shot": "inspector",
                                                                                  "crop": INSPECTOR_CROP}]
        self.source = self.tree.page("tour", commands={"requests": requests})
        return self.run_page(capture, **environment)

    def sent(self) -> list:
        return [(request["cmd"], request["args"]) for request in self.tree.recorded()["requests"]]

    def test_a_created_project_is_trusted_for_the_session_opened_and_its_new_window_followed(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.created(capture, before=[{"move": [7, 7]}], FAKE_EDITOR_OPEN_LOOKS="2")
        self.assertEqual(problems, [])
        sent = self.sent()
        made = sent.index(("project.create", {"path": self.root.as_posix(), "name": "My Game"}))
        poll = ("editor.wait_frames", {"frames": shots.OPEN_POLL_FRAMES})
        info = ("project.info", {})
        self.assertEqual(sent[made + 1:made + 9], [
            ("project.trust", {"path": self.root.as_posix(), "remember": False}),
            ("project.open", {"path": self.root.as_posix()}),
            info, poll, info, poll, info,  # the engine names the project at the third look
            ("editor.wait_frames", {"frames": shots.SETTLE_FRAMES})])
        # The old window's pointer left; the new window was found in the same process, then placed and parked on.
        self.assertEqual(len(capture.reattached), 1)
        process, old, size = capture.reattached[0]
        self.assertEqual((old, size), ("window", shots.WINDOW_SIZE))
        self.assertEqual(process, capture.process)  # the editor process the run started, and no other
        self.assertEqual(capture.pointers, ["window", "window-2"])
        self.assertEqual((capture.parked, capture.left), (2, 2))  # the old pointer's leave, then the page's end
        self.assertEqual((capture.parked_on, capture.moved_on), (["window", "window-2"], ["window", "window-2"]))
        self.assertEqual(capture.posted, [("move", 7, 7), ("move", 5, 5), ("down", "left"), ("up", "left")])
        # The move let the exposure settle on the old window; it settles again on the new one, which every later
        # picture is of.
        self.assertEqual(capture.windows, ["window"] * 2 + ["window-2"] * 4)

    def test_a_relative_created_path_is_read_against_the_editor_s_folder(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.created(capture, path="my-game")
        self.assertEqual(problems, [])
        self.assertEqual(len(capture.reattached), 1)

    def test_a_project_the_editor_already_remembers_opens_too(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.created(capture, FAKE_EDITOR_TRUST_STATE="remembered")
        self.assertEqual(problems, [])
        self.assertEqual(len(capture.reattached), 1)
        self.assertIn(("project.open", {"path": self.root.as_posix()}), self.sent())

    def test_a_trust_or_open_that_fails_stops_the_page_before_the_window_changes(self) -> None:
        cases = (({"FAKE_EDITOR_FAIL": "project.trust"},
                  "project.trust of the created project failed: INVALID_ARGS: args.x: bad", "project.trust"),
                 ({"FAKE_EDITOR_TRUST_STATE": "untrusted"},
                  "project.trust answered state 'untrusted', not one of session, remembered: the project the run "
                  "made is not trusted", "project.trust"),
                 ({"FAKE_EDITOR_FAIL": "project.open"},
                  "project.open of the created project failed: INVALID_ARGS: args.x: bad", "project.open"))
        for environment, expected, last in cases:
            with self.subTest(expected):
                capture = FakeCapture()
                summary, problems, _ = self.created(capture, **environment)
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(expected, problems[0])
                commands = [command for command, _ in self.sent()]
                self.assertEqual(commands[commands.index("project.create") + 1:], [
                    "project.trust", "project.open"][:["project.trust", "project.open"].index(last) + 1]
                    + ["editor.quit"])
                self.assertEqual((capture.reattached, capture.pointers, capture.posted), ([], ["window"], []))

    def test_an_open_the_editor_does_not_carry_out_stops_the_page_in_time(self) -> None:
        for environment, seen in (({"FAKE_EDITOR_OPENS": "none"}, "PROJECT_NOT_OPEN: no project is open"),
                                  ({"FAKE_EDITOR_OPENS": "elsewhere"}, "it has ")):
            with self.subTest(seen), unittest.mock.patch.object(shots, "EDITOR_START_SECONDS", 0.3):
                capture = FakeCapture()
                summary, problems, _ = self.created(capture, **environment)
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(f"the editor did not open the created project {self.root.as_posix()} within 0.3 "
                              f"seconds (project.info: {seen}", problems[0])
                self.assertEqual(capture.reattached, [])
                self.assertGreater(self.sent().count(("project.info", {})), 1)

    def test_the_old_window_staying_or_a_second_one_stops_the_page(self) -> None:
        capture = FakeCapture()
        capture.reattach_fail = "the editor's window from before project.open is still there"
        summary, problems, _ = self.created(capture)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("the editor's window from before project.open is still there", problems[0])
        self.assertEqual((capture.pointers, capture.posted, capture.left), (["window"], [], 2))
        self.assertEqual(self.sent()[-1][0], "editor.quit")

    def test_the_input_watch_is_checked_while_the_engine_restarts(self) -> None:
        record = self.tree.record

        class Restarting(FakeCapture):
            def check(self) -> None:
                # Someone's input once project.open went: no pointer guards the restart, the input watch does.
                requests = json.loads(record.read_text(encoding="utf-8"))["requests"] if record.exists() else []
                self.foreign = self.foreign or any(request["cmd"] == "project.open" for request in requests)
                super().check()

        capture = Restarting()
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
            self.created(capture)
        commands = [command for command, _ in self.sent()]
        self.assertEqual(commands[commands.index("project.create") + 1:], ["project.trust", "project.open",
                                                                            "editor.quit"])
        self.assertEqual(capture.reattached, [])

    def exposure_waits(self) -> int:
        """The exposure checks of the last run: its waits of EXPOSURE_CHECK_FRAMES frames, which no other wait of
        these cases lasts."""
        requests = self.tree.recorded()["requests"]
        return sum(1 for request in requests if request["args"].get("frames") == shots.EXPOSURE_CHECK_FRAMES)

    def test_the_first_shot_waits_until_the_mean_level_holds_still(self) -> None:
        # Red goes 0, 80, 81, 81 (green and blue stay): the mean moves 26.7 levels, then 0.33, then holds.
        capture = FakeCapture(body=81, levels=(0, 80))
        summary, problems, _ = self.run_page(capture)
        self.assertEqual(problems, [])
        self.assertEqual(self.notes, [])
        self.assertEqual(self.exposure_waits(), 3)
        self.assertEqual(capture.cursors, [False] * (4 + 2))

    def test_the_mean_level_leaves_the_status_bar_out(self) -> None:
        self.assertAlmostEqual(shots.mean_level(FakeCapture(body=40, status=250).capture("window")), (40 + 20 + 30) / 3)

    def test_a_level_that_never_holds_still_stops_waiting_with_a_note(self) -> None:
        checks = shots.EXPOSURE_FRAMES // shots.EXPOSURE_CHECK_FRAMES
        capture = FakeCapture(levels=tuple(9 * (index % 2) for index in range(checks + 1)))  # red flips 0, 9, 0...
        summary, problems, _ = self.run_page(capture)
        self.assertEqual(problems, [])
        self.assertEqual(self.exposure_waits(), shots.EXPOSURE_FRAMES // shots.EXPOSURE_CHECK_FRAMES)
        self.assertEqual(self.notes, [f"the picture's mean level still moved after {shots.EXPOSURE_FRAMES} frames: "
                                      "exposure may differ between runs"])
        self.assertEqual(summary, "2 picture(s): 2 new, 0 changed, 0 unchanged")

    def test_a_drag_presses_travels_a_frame_a_step_and_releases(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.run_commands([{"drag": [[100, 50], [220, 290]], "button": "right"},
                                                  {"shot": "main-window"}, {"shot": "inspector",
                                                                            "crop": INSPECTOR_CROP}], capture)
        self.assertEqual(problems, [])
        moves = [entry for entry in capture.posted if entry[0] == "move"]
        self.assertEqual(capture.posted[:2], [("move", 100, 50), ("down", "right")])
        self.assertEqual(capture.posted[-1], ("up", "right"))
        self.assertEqual(len(moves), 1 + shots.DRAG_STEPS)
        self.assertEqual(moves[-1], ("move", 220, 290))
        self.assertEqual(moves[shots.DRAG_STEPS // 2], ("move", 160, 170))
        frames = [request["args"]["frames"] for request in self.tree.recorded()["requests"]
                  if request["cmd"] == "editor.wait_frames"]
        # The exposure settle comes first, before the first input; the drag lets a frame pass before its press.
        self.assertEqual(frames[1:5 + shots.DRAG_STEPS],
                         [shots.EXPOSURE_CHECK_FRAMES, shots.HOVER_FRAMES, shots.DRAG_HOLD_FRAMES]
                         + [1] * shots.DRAG_STEPS + [shots.DRAG_HOLD_FRAMES])

    def recorded_waits(self, requests: list, capture: FakeCapture) -> list:
        """Takes the page with these requests and returns each frame wait as (frames, timeout, check, buttons held
        then), the buttons counted from the inputs the capture saw before the wait."""
        waits = []
        wait_frames = shots.EditorSession.wait_frames

        def recording(session, frames, timeout=shots.REQUEST_TIMEOUT_SECONDS, check=None):
            held = sum({"down": 1, "up": -1, "let go": -1}.get(entry[0], 0) for entry in capture.posted)
            waits.append((frames, timeout, check, held))
            return wait_frames(session, frames, timeout, check)

        with unittest.mock.patch.object(shots.EditorSession, "wait_frames", recording):
            summary, problems, _ = self.run_commands(requests, capture)
        self.assertEqual(problems, [])
        return waits

    def test_waits_while_a_button_is_held_are_short_and_check_the_guard(self) -> None:
        waits = self.recorded_waits([{"click": [5, 5]}, {"drag": [[100, 50], [220, 290]]}, {"shot": "main-window"},
                                     {"shot": "inspector", "crop": INSPECTOR_CROP}], FakeCapture())
        held = [(frames, timeout) for frames, timeout, _, buttons in waits if buttons]
        self.assertEqual(held, [(shots.CLICK_HOLD_FRAMES, shots.HELD_WAIT_SECONDS),
                                (shots.DRAG_HOLD_FRAMES, shots.HELD_WAIT_SECONDS)]
                         + [(1, shots.HELD_WAIT_SECONDS)] * shots.DRAG_STEPS
                         + [(shots.DRAG_HOLD_FRAMES, shots.HELD_WAIT_SECONDS)])
        held_checks = [check for _, _, check, buttons in waits if buttons]
        self.assertTrue(all(getattr(check, "__func__", None) is FakePointer.check for check in held_checks),
                        held_checks)
        # The rest hold nothing, the waits before a press among them: they take the usual time and no guard.
        others = [(timeout, check) for _, timeout, check, buttons in waits if not buttons]
        self.assertEqual(others, [(shots.REQUEST_TIMEOUT_SECONDS, None)] * len(others))
        self.assertEqual(len(others), 2 + 2 * 2 + 2)  # the settles, each input's hover and after-wait, the shots

    def test_the_editor_sees_the_pointer_a_frame_before_each_press_and_a_press_before_its_release(self) -> None:
        # A stand-in for the editor's frames: each wait lets it draw that many, so inputs with no wait between them
        # reach it in the same frame. ImGui takes a press on a tab, a table row or the viewport only when the pointer
        # was over it the frame before, so a press must come a frame after the move to its point, and a release a
        # frame after its press.
        capture = FakeCapture()
        waits = []
        wait_frames = shots.EditorSession.wait_frames

        def drawing(session, frames, timeout=shots.REQUEST_TIMEOUT_SECONDS, check=None):
            waits.append((len(capture.posted), frames))
            return wait_frames(session, frames, timeout, check)

        with unittest.mock.patch.object(shots.EditorSession, "wait_frames", drawing):
            summary, problems, _ = self.run_commands([
                {"click": [5, 5], "waitFrames": 0}, {"click": [40, 5], "button": "right", "waitFrames": 0},
                {"drag": [[100, 50], [220, 290]], "waitFrames": 0}, {"click": [9, 9]}, {"shot": "main-window"},
                {"shot": "inspector", "crop": INSPECTOR_CROP}], capture)
        self.assertEqual(problems, [])
        frame_of = [sum(frames for at, frames in waits if at <= index) for index in range(len(capture.posted))]
        pointer = [(entry, frame_of[index]) for index, entry in enumerate(capture.posted)]
        presses = [index for index, (entry, _) in enumerate(pointer) if entry[0] == "down"]
        self.assertEqual([pointer[index][0] for index in presses],
                         [("down", "left"), ("down", "right"), ("down", "left"), ("down", "left")])
        for index in presses:
            (move, moved), (press, pressed) = pointer[index - 1], pointer[index]
            release, released = next((entry, frame) for entry, frame in pointer[index:] if entry[0] == "up")
            self.assertEqual((move[0], release[1]), ("move", press[1]))
            self.assertGreater(pressed, moved, f"{press} reaches the editor in the frame of {move}")
            self.assertGreater(released, pressed, f"{release} reaches the editor in the frame of {press}")

    def session_waiting(self, *lines: str) -> shots.EditorSession:
        """An editor session whose editor sends 'lines' and then nothing more."""
        session = shots.EditorSession.__new__(shots.EditorSession)
        session.process = types.SimpleNamespace(stdin=io.StringIO())
        session.lines = queue.Queue()
        for line in lines:
            session.lines.put(line)
        return session

    def test_a_held_wait_checks_the_guard_in_short_slices_and_stops_at_once(self) -> None:
        checks = []

        def check() -> None:
            checks.append(time.monotonic())
            if len(checks) == 4:
                raise docs_window.Interrupted("someone used the mouse or the keyboard: the run stopped")

        session = self.session_waiting()
        started = time.monotonic()
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse"):
            session.wait_frames(5, shots.HELD_WAIT_SECONDS, check)
        self.assertLess(time.monotonic() - started, 1.0)
        self.assertLessEqual(shots.HELD_CHECK_SECONDS, 0.05)
        gaps = [later - earlier for earlier, later in zip(checks, checks[1:])]
        self.assertTrue(all(gap < 0.3 for gap in gaps), gaps)

    def test_a_held_wait_still_takes_the_answer_and_checks_between_lines(self) -> None:
        checks = []
        session = self.session_waiting('{"event": "frame"}\n',
                                       '{"id": "docs-screenshots:wait", "ok": true, "result": {}}\n')
        session.wait_frames(5, shots.HELD_WAIT_SECONDS, lambda: checks.append(1))
        self.assertEqual(len(checks), 2)
        self.assertIn('"cmd": "editor.wait_frames"', session.process.stdin.getvalue())

    def test_a_wait_without_a_check_waits_whole(self) -> None:
        session = self.session_waiting()
        gets = []
        get = session.lines.get

        def recording(timeout):
            gets.append(timeout)
            return get(timeout=0.001)

        session.lines.get = recording
        with self.assertRaisesRegex(shots.SessionError, "got no answer within 1 seconds"):
            session.wait_frames(5, 1)
        self.assertGreater(gets[0], shots.HELD_CHECK_SECONDS)

    def test_exposure_settles_before_the_first_input_and_the_pointer_is_parked_first(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.run_commands([{"move": [5, 5]}, {"shot": "main-window"},
                                                  {"shot": "inspector", "crop": INSPECTOR_CROP}], capture)
        self.assertEqual(problems, [])
        self.assertEqual((capture.parked, capture.left), (1, 1))
        frames = [request["args"]["frames"] for request in self.tree.recorded()["requests"]
                  if request["cmd"] == "editor.wait_frames"]
        self.assertEqual(frames[:3],
                         [shots.SETTLE_FRAMES, shots.EXPOSURE_CHECK_FRAMES, shots.DEFAULT_INPUT_WAIT_FRAMES])
        self.assertEqual(shots.SESSIONS, set())

    def test_an_interrupted_page_lets_go_closes_the_editor_and_stops(self) -> None:
        capture = FakeCapture(interrupt_at=4)  # the drag's third move, with the button held
        page, problems = self.tree.load(self.tree.page("tour", commands={"requests": [
            {"drag": [[100, 50], [220, 290]]}, {"shot": "main-window"},
            {"shot": "inspector", "crop": INSPECTOR_CROP}]}))
        with EnvironmentPatch(FAKE_EDITOR_RECORD=str(self.tree.record), USERNAME="tester",
                              USERPROFILE="C:\\Users\\tester"):
            with self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
                shots.process(page, self.tree.editor, self.tree.tools, capture, self.root, [])
        self.assertEqual(capture.posted[-1], ("let go", "left"))
        self.assertEqual((capture.parked, capture.left), (1, 1))
        self.assertEqual(self.tree.recorded()["requests"][-1]["cmd"], "editor.quit")
        self.assertFalse(self.root.exists())
        self.assertFalse((self.images / "main-window.jxl").exists())

    def test_the_guards_are_checked_before_every_step_and_every_capture(self) -> None:
        requests = [{"shot": "main-window"}, {"key": "escape"}, {"shot": "inspector", "crop": INSPECTOR_CROP}]
        # Check 1 comes before the exposure settle, 2 right after it, 3 before the first shot's capture, 4 before the
        # key.
        for at, captured in ((1, 0), (2, 2), (3, 2), (4, 3)):
            with self.subTest(at=at):
                capture = FakeCapture(check_interrupt_at=at)
                page, problems = self.tree.load(self.tree.page("tour", commands={"requests": requests}))
                with EnvironmentPatch(FAKE_EDITOR_RECORD=str(self.tree.record), USERNAME="tester",
                                      USERPROFILE="C:\\Users\\tester"), \
                        self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
                    shots.process(page, self.tree.editor, self.tree.tools, capture, self.root, [])
                self.assertEqual(len(capture.cursors), captured)
                self.assertEqual(capture.posted, [])
                self.assertEqual(self.tree.recorded()["requests"][-1]["cmd"], "editor.quit")

    def run_until(self, given: dict, capture: FakeCapture | None = None, **environment: str):
        """Takes a page whose one input, 'given', waits "until" its event, with frames that take a little time; its
        problems and what the stand-in editor recorded."""
        self.source = self.tree.page("tour", commands={"requests": [
            {"shot": "main-window"}, given, {"shot": "inspector", "crop": INSPECTOR_CROP}]})
        capture = capture or FakeCapture()
        capture.mark = pathlib.Path(self.folder.name) / "input-given"
        capture.mark.unlink(missing_ok=True)
        summary, problems, review = self.run_page(capture, FAKE_EDITOR_INPUT_MARK=str(capture.mark),
                                                  FAKE_EDITOR_FRAME_SECONDS="0.02", **environment)
        return problems, self.tree.recorded()

    def test_an_input_with_until_waits_for_its_event_after_the_input_then_its_frames(self) -> None:
        poll = shots.UNTIL_POLL_FRAMES
        for given, event, before, frames in (
                # A key or text has no request right before it, so the tool asks editor.state first: every event sent
                # before the input has been read when it is posted. The event comes with the third request after it.
                ({"key": "enter", "until": "script.reloaded", "waitFrames": 7}, "script.reloaded",
                 ("editor.state", None), [poll, poll, poll, 7]),
                # A click's hover wait is that request; its hold wait is the first after the press.
                ({"click": [145, 138], "until": "script.compiled", "waitFrames": 7}, "script.compiled",
                 ("editor.wait_frames", shots.HOVER_FRAMES), [shots.CLICK_HOLD_FRAMES, poll, poll, 7])):
            with self.subTest(given=given):
                problems, recorded = self.run_until(given, FAKE_EDITOR_UNTIL=f"{event}:after")
                self.assertEqual(problems, [])
                self.assertEqual(recorded["sent"], 1)
                requests = recorded["requests"]
                last = requests[recorded["input"] - 1]
                self.assertEqual((last["cmd"], last["args"].get("frames")), before)
                after = [request["args"]["frames"] for request in requests[recorded["input"]:]
                         if request["cmd"] == "editor.wait_frames"]
                self.assertEqual(after[:4], frames)
                self.assertTrue((self.images / "inspector.jxl").is_file())

    def test_an_until_event_that_never_comes_fails_the_page_naming_it_and_the_timeout(self) -> None:
        with unittest.mock.patch.object(shots, "UNTIL_TIMEOUT_SECONDS", 2):
            started = time.monotonic()
            problems, recorded = self.run_until({"key": "enter", "until": "script.reloaded"})
        self.assertLess(time.monotonic() - started, 30)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn('the editor sent no script.reloaded within 2 seconds of the input {"key": "enter"}', problems[0])
        self.assertEqual(recorded["sent"], 0)
        self.assertEqual(recorded["requests"][-1]["cmd"], "editor.quit")
        self.assertFalse((self.images / "main-window.jxl").exists())

    def test_an_until_event_sent_before_the_input_does_not_end_the_wait(self) -> None:
        # The editor sends script.reloaded with every request before the key, the last event before its editor.state
        # answer, and never after: only a seq above the last one read before the input counts.
        with unittest.mock.patch.object(shots, "UNTIL_TIMEOUT_SECONDS", 2):
            problems, recorded = self.run_until({"key": "enter", "until": "script.reloaded"},
                                                FAKE_EDITOR_UNTIL="script.reloaded:before")
        self.assertEqual(recorded["requests"][recorded["input"] - 1]["cmd"], "editor.state")
        self.assertEqual(recorded["sent"], recorded["input"])
        self.assertEqual(len(problems), 1, problems)
        self.assertIn('the editor sent no script.reloaded within 2 seconds of the input {"key": "enter"}', problems[0])
        self.assertFalse((self.images / "main-window.jxl").exists())

    def test_the_guards_are_checked_while_an_until_waits(self) -> None:
        capture = FakeCapture()
        made = capture.pointer

        def pointer(window: str) -> FakePointer:
            # This pointer's guard stops the run once the key is posted, as someone touching the mouse would.
            given = made(window)
            check = given.check

            def guarded() -> None:
                check()
                if ("press", "enter") in capture.posted:
                    raise docs_window.Interrupted("someone used the mouse or the keyboard: the run stopped")
            given.check = guarded
            return given
        capture.pointer = pointer
        # The wait checks the guard while it looks: without that, the event that never comes would end the page with
        # a problem after UNTIL_TIMEOUT_SECONDS instead.
        with unittest.mock.patch.object(shots, "UNTIL_TIMEOUT_SECONDS", 30), \
                self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse"):
            started = time.monotonic()
            self.run_until({"key": "enter", "until": "script.reloaded"}, capture)
        self.assertLess(time.monotonic() - started, 20)
        self.assertEqual(self.tree.recorded()["requests"][-1]["cmd"], "editor.quit")

    def test_typed_text_gets_the_run_root_for_work(self) -> None:
        capture = FakeCapture()
        summary, problems, _ = self.run_commands([{"text": "${work}/My Game"}, {"shot": "main-window"},
                                                  {"shot": "inspector", "crop": INSPECTOR_CROP}], capture)
        self.assertEqual(problems, [])
        self.assertEqual(capture.posted, [("type", f"{self.root.as_posix()}/My Game")])

    def test_the_run_root_is_emptied_of_what_the_tool_made_first_and_removed_after(self) -> None:
        (self.root / shots.TOOL_FOLDER / "pictures").mkdir(parents=True)
        (self.root / shots.TOOL_FOLDER / "pictures" / "main-window.png").write_bytes(b"from an earlier run")
        write_json(self.root / shots.TOOL_FOLDER / shots.MADE_FILE, ["My Game"])
        (self.root / "My Game").mkdir()
        summary, problems, review = self.run_page()
        self.assertEqual(problems, [])
        self.assertEqual(self.tree.recorded()["root"], [shots.TOOL_FOLDER])
        self.assertFalse(self.root.exists())

    def test_a_run_root_holding_what_the_tool_did_not_make_is_left_alone(self) -> None:
        (self.root / shots.TOOL_FOLDER).mkdir(parents=True)
        write_json(self.root / shots.TOOL_FOLDER / shots.MADE_FILE, [])
        (self.root / "notes.txt").write_text("mine", encoding="utf-8")
        summary, problems, review = self.run_page()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("holds notes.txt, which this tool did not make", problems[0])
        self.assertEqual((self.root / "notes.txt").read_text(encoding="utf-8"), "mine")
        self.assertFalse(self.tree.record.exists())  # no editor started

    def test_what_the_editor_wrote_in_the_run_root_goes_with_the_page(self) -> None:
        project = self.tree.root / "samples" / "demo"
        write_json(project / "project.cnjr", {"name": "demo"})
        self.source = self.tree.page("tour", commands={"project": "samples/demo", "requests": [
            {"shot": "main-window"}, {"shot": "inspector", "crop": INSPECTOR_CROP}]})
        made = []
        take = shots.take

        def writing(page, editor, root, capture):
            made.extend(shots.made(root))
            (root / "My Game").mkdir()  # as the editor would through ${work}
            return take(page, editor, root, capture)

        with unittest.mock.patch.object(shots, "take", writing):
            summary, problems, review = self.run_page()
        self.assertEqual(problems, [])
        self.assertEqual(made, [shots.TOOL_FOLDER])  # the project's copy is noted when it is made, below take
        self.assertFalse(self.root.exists())

    def test_a_logged_user_name_gives_the_page_a_note(self) -> None:
        summary, problems, review = self.run_page(FAKE_EDITOR_LOG="[info] started|[info] shaders in C:\\Users\\TESTER")
        self.assertEqual(problems, [])
        self.assertEqual(len(self.notes), 1, self.notes)
        self.assertIn("logged the Windows user name 1 time(s)", self.notes[0])
        self.assertTrue(self.notes[0].endswith("shaders in C:\\Users\\<user>"), self.notes[0])

    def test_a_second_run_with_the_same_pixels_changes_nothing(self) -> None:
        self.run_page()
        written = (self.images / "main-window.jxl").stat().st_mtime_ns
        summary, problems, review = self.run_page()
        self.assertEqual((summary, problems, review), ("2 picture(s): 0 new, 0 changed, 2 unchanged", [], []))
        self.assertEqual((self.images / "main-window.jxl").stat().st_mtime_ns, written)

    def test_a_change_within_the_tolerance_keeps_the_stored_pictures(self) -> None:
        self.run_page()
        before = (self.images / "main-window.jxl").read_bytes()
        written = (self.images / "main-window.jxl").stat().st_mtime_ns
        summary, problems, review = self.run_page(FakeCapture(body=10 + shots.CHANGE_TOLERANCE))
        self.assertEqual((summary, problems, review), ("2 picture(s): 0 new, 0 changed, 2 unchanged", [], []))
        self.assertEqual((self.images / "main-window.jxl").read_bytes(), before)
        self.assertEqual((self.images / "main-window.jxl").stat().st_mtime_ns, written)

    def test_the_status_bar_may_change(self) -> None:
        self.run_page()
        before = (self.images / "main-window.jxl").read_bytes()
        summary, problems, review = self.run_page(FakeCapture(status=99))
        self.assertEqual((summary, problems, review), ("2 picture(s): 0 new, 0 changed, 2 unchanged", [], []))
        self.assertEqual((self.images / "main-window.jxl").read_bytes(), before)

    def test_a_shot_s_ignored_rectangles_may_change_and_no_other_shot_s(self) -> None:
        self.run_page()
        before = (self.images / "main-window.jxl").read_bytes()
        summary, problems, review = self.run_page(FakeCapture(painted=(tuple(CONSOLE_TIMES),)))
        self.assertEqual((problems, review), ([], [self.images / "main-window.jxl"]))
        self.assertEqual(summary, "2 picture(s): 0 new, 1 changed, 1 unchanged")
        self.assertNotEqual((self.images / "main-window.jxl").read_bytes(), before)

    def test_a_changed_picture_is_written_and_listed(self) -> None:
        self.run_page()
        body = 10 + shots.CHANGE_TOLERANCE + 1
        summary, problems, review = self.run_page(FakeCapture(body=body))
        self.assertEqual(summary, "2 picture(s): 0 new, 2 changed, 0 unchanged")
        self.assertEqual(self.picture("inspector").pixels[:4], bytes([body, 20, 30, 255]))
        self.assertEqual(len(review), 2)

    def test_a_failed_request_is_named_with_its_error(self) -> None:
        summary, problems, review = self.run_page(FAKE_EDITOR_FAIL="selection.set")
        self.assertEqual(problems, ["request select (selection.set) failed: INVALID_ARGS: args.x: bad"])
        self.assertEqual(list(self.images.glob("*.jxl")), [])
        self.assertEqual(self.tree.recorded()["requests"][-1]["cmd"], "editor.quit")

    def test_an_editor_that_quits_is_named(self) -> None:
        summary, problems, review = self.run_page(FAKE_EDITOR_QUIT="selection.set")
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("the editor quit (exit code 4) before answering request select (selection.set)", problems[0])
        self.assertEqual(list(self.images.glob("*.jxl")), [])

    def test_a_window_that_cannot_be_captured_is_named(self) -> None:
        summary, problems, review = self.run_page(FakeCapture(fail="the editor's window is at 150 % display scale"))
        self.assertEqual(len(problems), 1, problems)
        self.assertTrue(problems[0].startswith("the editor's window is at 150 % display scale"), problems)
        self.assertEqual(self.tree.recorded()["requests"], [
            {"id": "docs-screenshots:quit", "cmd": "editor.quit", "args": {"discard": True}}])

    def test_an_editor_with_unsaved_changes_quits_and_is_not_left_to_time_out(self) -> None:
        # A page that ends on an edit, or fails part way, leaves the scene unsaved. A plain editor.quit was refused and
        # the run then waited QUIT_TIMEOUT_SECONDS for an editor that stays up, before killing it.
        kill = shots.subprocess.Popen.kill
        with unittest.mock.patch.object(shots, "QUIT_TIMEOUT_SECONDS", 5), \
                unittest.mock.patch.object(shots.subprocess.Popen, "kill", autospec=True, side_effect=kill) as killed:
            summary, problems, review = self.run_page(FAKE_EDITOR_UNSAVED="1")
        self.assertEqual(self.tree.recorded()["requests"][-1],
                         {"id": "docs-screenshots:quit", "cmd": "editor.quit", "args": {"discard": True}})
        self.assertEqual(killed.call_count, 0, "the editor was killed after waiting out its quit")
        self.assertEqual(problems, [])

    def run_scripted(self, capture: FakeCapture | None = None, between: tuple = (), **environment: str):
        """Takes a page of a sample with a script, its two shots with the steps 'between' them; its problems and the
        requests sent."""
        project = self.tree.root / "samples" / "demo"
        write_json(project / "project.cnjr", {"name": "demo"})
        for folder in ("scripts", "assets"):
            (project / folder).mkdir()
            (project / folder / "Game.cs").write_text("class Game {}", encoding="utf-8")
        self.source = self.tree.page("tour", commands={"project": "samples/demo", "requests": [
            {"shot": "main-window"}, *between, {"shot": "inspector", "crop": INSPECTOR_CROP}]})
        _, problems, _ = self.run_page(capture, **environment)
        return problems, [request["cmd"] for request in self.tree.recorded()["requests"]]

    def test_a_sample_s_scripts_are_compiled_and_loaded_before_the_first_step(self) -> None:
        # The editor loads no assembly but its own build, so without this the pictures would show no script running.
        problems, sent = self.run_scripted()
        self.assertEqual(problems, [])
        self.assertEqual(sent[:4], ["editor.wait_frames", "script.compile", "script.reload", "editor.layout.reset"])

    def test_no_picture_is_taken_before_the_editor_says_the_scripts_are_loaded(self) -> None:
        # The build goes on until the tool has looked at the pointer's guard a few times: it is waiting then.
        built = pathlib.Path(self.folder.name) / "built"
        record = self.tree.record

        class WaitingPointer(FakePointer):
            def check(self) -> None:
                super().check()
                try:
                    requests = json.loads(record.read_text(encoding="utf-8"))["requests"]
                except (OSError, ValueError):
                    return  # the stand-in is writing it: the next look reads it
                if requests and requests[-1]["cmd"] == "script.compile":
                    self.capture.waited += 1
                    if self.capture.waited == 3:
                        built.touch()

        class BuildingCapture(FakeCapture):
            waited = 0
            sent_before_pictures = None

            def pointer(self, window: str) -> FakePointer:
                return WaitingPointer(self, window)

            def capture(self, window: str, cursor: bool = False) -> docs_window.Picture:
                if self.sent_before_pictures is None:
                    requests = json.loads(record.read_text(encoding="utf-8"))["requests"]
                    self.sent_before_pictures = [request["cmd"] for request in requests]
                return super().capture(window, cursor)

        capture = BuildingCapture()
        with unittest.mock.patch.object(shots, "COMPILE_TIMEOUT_SECONDS", 30):
            problems, _ = self.run_scripted(capture, FAKE_EDITOR_HOLD=str(built))
        self.assertEqual(problems, [])
        self.assertGreaterEqual(capture.waited, 3)
        self.assertIn("script.reload", capture.sent_before_pictures)

    def test_no_picture_is_taken_of_a_changed_script_before_a_build_ended(self) -> None:
        # The editor compiles by itself once a script has changed, so what it shows until then depends on the moment.
        write = {"cmd": "script.write", "args": {"path": "Game.cs", "source": "class Game { int mSpeed; }"}}
        problems, _ = self.run_scripted(between=(write,))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("the picture inspector would show the editor before it compiled a script that a step changed",
                      problems[0])
        shutil.rmtree(self.tree.root / "samples" / "demo")
        problems, _ = self.run_scripted(between=(write, {"cmd": "script.compile"}))
        self.assertEqual(problems, [])

    def test_a_page_s_files_are_there_when_the_editor_starts_and_gone_after(self) -> None:
        door = self.root / "Old Game" / "scripts" / "Door.cs"

        root = self.root

        class Looking(FakeCapture):
            text = None
            empty = None
            copy = None

            def attach(self, *arguments):
                self.text = door.read_text(encoding="utf-8")
                self.empty = list((root / "Empty Game").iterdir())
                self.copy = (root / "Art" / "Raw.bin").read_bytes()
                return super().attach(*arguments)

        (self.tree.root / "raw.bin").write_bytes(b"\xff\r\n\x00")
        capture = Looking()
        self.source = self.tree.page("tour", commands={
            "files": {"Old Game/scripts/Door.cs": "class Door {}\n", "Empty Game/": "",
                      "Art/Raw.bin": {"copy": "raw.bin"}},
            "requests": [{"shot": "main-window"}, {"shot": "inspector", "crop": INSPECTOR_CROP}]})
        self.assertEqual(self.run_page(capture)[1], [])
        self.assertEqual((capture.text, capture.empty), ("class Door {}\n", []))
        self.assertEqual(capture.copy, b"\xff\r\n\x00")
        self.assertFalse(self.root.exists())

    def test_a_picture_after_project_create_counts_the_new_project_s_scripts(self) -> None:
        # The sample had a script and the new project has none, which is no change a build has to end for.
        def make(**more):
            return {"cmd": "project.create", "args": {"path": "${work}", "name": "My Game", **more}}

        problems, sent = self.run_scripted(between=(make(),))
        self.assertEqual(problems, [])
        self.assertEqual(sent.count("script.compile"), 1)  # the sample's own, before the first step
        # Scripts the new project starts with are loaded before its first picture, as the sample's are.
        shutil.rmtree(self.tree.root / "samples" / "demo")
        problems, sent = self.run_scripted(between=(make(starter=["Spin"]),))
        self.assertEqual(problems, [])
        self.assertEqual([command for command in sent[sent.index("project.open"):] if command.startswith("script.")],
                         ["script.compile", "script.reload"])

    def test_scripts_that_are_never_loaded_fail_the_page_after_a_limit(self) -> None:
        capture = FakeCapture()
        with unittest.mock.patch.object(shots, "COMPILE_TIMEOUT_SECONDS", 1):
            problems, sent = self.run_scripted(capture, FAKE_EDITOR_HOLD="forever")
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("the scripts of demo do not run: they were not loaded within 1 seconds "
                      "(script.compile got no answer)", problems[0])
        self.assertEqual(capture.windows, [])
        self.assertNotIn("editor.layout.reset", sent)

    def test_a_page_whose_scripts_do_not_run_fails(self) -> None:
        for environment, why in (({"FAKE_EDITOR_FAIL": "script.compile"}, "script.compile failed: INVALID_ARGS"),
                                 ({"FAKE_EDITOR_FAIL": "script.reload"}, "script.reload failed: INVALID_ARGS"),
                                 ({"FAKE_EDITOR_CLASSES": "0"}, "script.reload loaded no class")):
            with self.subTest(why=why):
                shutil.rmtree(self.tree.root / "samples" / "demo", ignore_errors=True)
                problems, sent = self.run_scripted(**environment)
                self.assertEqual(len(problems), 1, problems)
                self.assertIn(f"the scripts of demo do not run: {why}", problems[0])
                self.assertNotIn("editor.layout.reset", sent)
                self.assertEqual(list(self.images.glob("*.jxl")), [])

    def test_a_page_without_scripts_compiles_nothing(self) -> None:
        self.assertEqual(self.run_page()[1], [])
        self.assertNotIn("script.compile", [request["cmd"] for request in self.tree.recorded()["requests"]])

    def test_a_page_whose_sample_lacks_a_downloaded_asset_fails_before_the_editor_starts(self) -> None:
        project = self.tree.root / "samples" / "demo"
        write_json(project / "project.cnjr", {"name": "demo"})
        write_json(project / shots.DOWNLOADED_ASSETS_FILE, {"schema": 1, "assets": [
            {"source": "models/Helmet.glb", "destination": "downloaded/Helmet.glb", "meta": "meta/Helmet.glb.meta"}]})
        self.source = self.tree.page("tour", commands={"project": "samples/demo", "requests": [
            {"shot": "main-window"}, {"shot": "inspector", "crop": INSPECTOR_CROP}]})
        downloaded = pathlib.Path(self.folder.name) / "downloaded"
        downloaded.mkdir()
        summary, problems, review = self.run_page(**{shots.DOWNLOADED_ROOT_VARIABLE: str(downloaded)})
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("models/Helmet.glb", problems[0])
        self.assertFalse(self.tree.record.exists())  # no editor started
        self.assertFalse(self.root.exists())

    def test_someone_s_input_since_the_page_before_stops_the_run_before_the_page_writes_anything(self) -> None:
        capture = FakeCapture()
        capture.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
            self.run_page(capture)
        self.assertEqual(capture.checks, 1)
        self.assertFalse(self.root.exists())
        self.assertFalse(self.tree.record.exists())  # no editor started

    def test_a_failed_copy_still_lists_the_pictures_already_copied(self) -> None:
        copyfile = shutil.copyfile
        calls = []

        def failing_second(source, target, *rest, **named):
            calls.append(target)
            if len(calls) == 2:
                raise OSError("the disk is full")
            return copyfile(source, target, *rest, **named)

        with unittest.mock.patch.object(shots.shutil, "copyfile", failing_second):
            summary, problems, review = self.run_page()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("could not all be copied", problems[0])
        self.assertIn("the disk is full", problems[0])
        self.assertEqual(review, [self.images / "main-window.jxl"])
        self.assertTrue((self.images / "main-window.jxl").is_file())
        self.assertFalse((self.images / "inspector.jxl").exists())

    def test_a_failed_rename_leaves_the_picture_off_the_review_list(self) -> None:
        replace = os.replace
        calls = []

        def failing_second(source, target):
            if pathlib.Path(target).parent == self.images:
                calls.append(pathlib.Path(target))
                if len(calls) == 2:
                    raise PermissionError("the picture is open elsewhere")
            return replace(source, target)

        with unittest.mock.patch.object(shots.os, "replace", failing_second):
            summary, problems, review = self.run_page()
        self.assertIn("the picture is open elsewhere", problems[0])
        self.assertEqual(review, [self.images / "main-window.jxl"])
        self.assertFalse((self.images / "inspector.jxl").exists())

    def test_a_failed_copy_leaves_the_old_picture_whole(self) -> None:
        self.assertEqual(self.run_page(FakeCapture(body=10))[1], [])
        old = (self.images / "inspector.jxl").read_bytes()
        copyfile = shutil.copyfile
        calls = []

        def truncating_second(source, target, *rest, **named):
            calls.append(pathlib.Path(target))
            if len(calls) == 2:
                pathlib.Path(target).write_bytes(b"half a picture")  # as a copy cut short would leave it
                raise OSError("the disk is full")
            return copyfile(source, target, *rest, **named)

        with unittest.mock.patch.object(shots.shutil, "copyfile", truncating_second):
            summary, problems, review = self.run_page(FakeCapture(body=90))
        self.assertIn("the disk is full", problems[0])
        self.assertEqual(review, [self.images / "main-window.jxl"])
        self.assertEqual((self.images / "inspector.jxl").read_bytes(), old)
        self.assertEqual(sorted(path.name for path in self.images.iterdir()),
                         ["commands.json", "inspector.jxl", "main-window.jxl"])
        self.assertTrue(all(target.name.endswith(".jxl.part") for target in calls), calls)

    def test_a_page_whose_run_root_keeps_something_fails_and_keeps_its_pictures_listed(self) -> None:
        delete_entry = shots.delete_entry

        def resisting(entry):
            if entry.name != "My Game":
                delete_entry(entry)

        take = shots.take

        def writing(page, editor, root, capture):
            (root / "My Game").mkdir()  # as the editor would through ${work}
            return take(page, editor, root, capture)

        with unittest.mock.patch.object(shots, "delete_entry", resisting), \
                unittest.mock.patch.object(shots, "CLEAR_RETRY_SECONDS", 0.001), \
                unittest.mock.patch.object(shots, "take", writing):
            summary, problems, review = self.run_page()
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(f"still holds {shots.TOOL_FOLDER}, My Game after the page", problems[0])
        self.assertEqual(review, [self.images / "main-window.jxl", self.images / "inspector.jxl"])
        self.assertEqual(shots.made(self.root), [shots.TOOL_FOLDER, "My Game"])
        self.assertEqual(self.run_page()[1], [])  # the next page deletes it
        self.assertFalse(self.root.exists())

    def test_a_failed_conversion_is_named(self) -> None:
        summary, problems, review = self.run_page(FAKE_JXL_FAIL="1")
        self.assertEqual(problems, ["cjxl could not convert main-window.ppm: the fake failed"])
        self.assertEqual(list(self.images.glob("*.jxl")), [])

    def test_a_failed_conversion_after_a_good_one_stores_neither(self) -> None:
        summary, problems, review = self.run_page(FAKE_JXL_FAIL="inspector")
        self.assertEqual(problems, ["cjxl could not convert inspector.ppm: the fake failed"])
        self.assertEqual(review, [])
        self.assertEqual(list(self.images.glob("*.jxl")), [])

    def test_a_picture_no_shot_takes_is_reported(self) -> None:
        self.run_page()
        (self.images / "old.jxl").write_bytes(b"old")
        page, problems = self.tree.load(self.source)
        self.assertEqual(problems, ["old.jxl is no shot of commands.json any more: delete it"])


class MainTests(TestCase):
    def test_usage_errors_exit_with_2(self) -> None:
        missing = pathlib.Path(self.folder.name) / "missing"
        name = "conjure_editor.exe" if os.name == "nt" else "conjure_editor"
        alone = pathlib.Path(self.folder.name) / "alone" / name
        alone.parent.mkdir()
        alone.write_text("", encoding="utf-8")
        cases = {
            "pass --build-dir or --editor (or --markers to check the pages alone)": [],
            "no editor at": ["--editor", str(missing)],
            "no page": ["no-such-page"],
            "pass --jxl-tools or set": ["--editor", str(alone)],
        }
        jxl = pathlib.Path(self.folder.name) / "jxl"
        jxl.mkdir()
        cases["no cjxl"] = ["--editor", str(alone), "--jxl-tools", str(jxl)]
        unset = EnvironmentPatch(**{shots.JXL_TOOLS_VARIABLE: ""})
        for expected, arguments in cases.items():
            with self.subTest(arguments=arguments), contextlib.redirect_stderr(io.StringIO()) as error, \
                    contextlib.redirect_stdout(io.StringIO()), unset:
                self.assertEqual(shots.main(arguments, capture=FakeCapture()), 2)
                self.assertIn("docs_screenshots:", error.getvalue())
                self.assertIn(expected, error.getvalue())
        for name in ("cjxl", "djxl"):
            (jxl / (name + (".exe" if os.name == "nt" else ""))).write_text("", encoding="utf-8")
        full = pathlib.Path(self.folder.name) / "full"
        full.mkdir()
        (full / "notes.txt").write_text("mine", encoding="utf-8")
        user = EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester")
        for root, expected in ((pathlib.Path(self.folder.name) / "tester", "holds the Windows user name"),
                               (full, "holds notes.txt, which this tool did not make"),
                               (alone.parent / "root", "holds or lies in"), (jxl, "holds or lies in"),
                               (shots.ROOT / "build" / "docs-root", "holds or lies in")):
            with self.subTest(root=root), contextlib.redirect_stderr(io.StringIO()) as error, \
                    contextlib.redirect_stdout(io.StringIO()), user:
                arguments = ["--editor", str(alone), "--jxl-tools", str(jxl), "--run-root", str(root)]
                self.assertEqual(shots.main(arguments, FakeCapture()), 2)
                self.assertIn(expected, error.getvalue())

    def test_a_stopped_page_ends_the_run_before_the_next_page(self) -> None:
        editor = pathlib.Path(self.folder.name) / "editor" / "conjure_editor.exe"
        editor.parent.mkdir()
        editor.write_text("", encoding="utf-8")
        jxl = pathlib.Path(self.folder.name) / "jxl"
        jxl.mkdir()
        for name in ("cjxl", "djxl"):
            (jxl / (name + (".exe" if os.name == "nt" else ""))).write_text("", encoding="utf-8")
        tree = Tree(pathlib.Path(self.folder.name) / "tree")
        first, second, third = (tree.page(name, commands=COMMANDS) for name in ("first", "second", "third"))
        written = pathlib.Path(self.folder.name) / "first-shot.jxl"
        load = shots.load_page
        load_from_tree = lambda source: load(source, tree.api, tree.root)  # noqa: E731
        stopped = docs_window.Interrupted("the pointer was moved: the run stopped and released it")
        arguments = ["--editor", str(editor), "--jxl-tools", str(jxl),
                     "--run-root", str(pathlib.Path(self.folder.name) / "ConjureDocs")]
        with unittest.mock.patch.object(shots, "find_pages", return_value=[first, second, third]), \
                unittest.mock.patch.object(shots, "load_page", side_effect=load_from_tree), \
                unittest.mock.patch.object(shots, "process", side_effect=pages([written], stopped)) as process, \
                contextlib.redirect_stdout(io.StringIO()) as output, \
                EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester"):
            self.assertEqual(shots.main(arguments, FakeCapture()), 1)
        self.assertEqual(process.call_count, 2)
        self.assertIn("second: STOPPED\n  the pointer was moved", output.getvalue())
        self.assertIn("no other page was taken", output.getvalue())
        self.assertNotIn("third", output.getvalue())
        self.assertIn(f"New or changed, to review:\n  {written}", output.getvalue())


    def test_ctrl_c_still_lists_the_pictures_taken_to_review(self) -> None:
        tree = Tree(pathlib.Path(self.folder.name) / "tree")
        first, second = (tree.page(name, commands=COMMANDS) for name in ("first", "second"))
        written = pathlib.Path(self.folder.name) / "first-shot.jxl"
        load = shots.load_page
        with unittest.mock.patch.object(shots, "load_page",
                                        side_effect=lambda source: load(source, tree.api, tree.root)), \
                unittest.mock.patch.object(shots, "process", side_effect=pages([written], KeyboardInterrupt)), \
                contextlib.redirect_stdout(io.StringIO()) as output, \
                self.assertRaises(KeyboardInterrupt):
            shots.take_pages([first, second], False, pathlib.Path("editor"), None, FakeCapture(),
                             pathlib.Path(self.folder.name) / "ConjureDocs")
        self.assertIn(f"New or changed, to review:\n  {written}", output.getvalue())

    def real_run_arguments(self) -> list[str]:
        editor = pathlib.Path(self.folder.name) / "editor" / "conjure_editor.exe"
        editor.parent.mkdir(exist_ok=True)
        editor.write_text("", encoding="utf-8")
        jxl = pathlib.Path(self.folder.name) / "jxl"
        jxl.mkdir(exist_ok=True)
        for name in ("cjxl", "djxl"):
            (jxl / (name + (".exe" if os.name == "nt" else ""))).write_text("", encoding="utf-8")
        return ["--editor", str(editor), "--jxl-tools", str(jxl),
                "--run-root", str(pathlib.Path(self.folder.name) / "ConjureDocs")]

    def test_a_real_run_is_kept_awake_and_its_capture_closed_however_it_ends(self) -> None:
        awake, cleared = 0x80000000 | 0x00000001 | 0x00000002, 0x80000000
        arguments = self.real_run_arguments()
        tree = Tree(pathlib.Path(self.folder.name) / "tree")
        page = tree.page("first", commands=COMMANDS)
        load = shots.load_page
        stopped = docs_window.Interrupted("the pointer was moved: the run stopped and released it")
        for ending in ("taken", "interrupted", "Ctrl+C"):
            with self.subTest(ending=ending):
                started, api = unittest.mock.Mock(), awake_api()
                take_pages = {"taken": unittest.mock.Mock(return_value=0), "interrupted": shots.take_pages,
                              "Ctrl+C": unittest.mock.Mock(side_effect=KeyboardInterrupt)}[ending]
                with unittest.mock.patch.object(shots, "start_capture", return_value=started), \
                        unittest.mock.patch.object(shots.os, "name", "nt"), \
                        unittest.mock.patch.object(shots.docs_window, "win32", return_value=api), \
                        unittest.mock.patch.object(shots, "take_pages", take_pages), \
                        unittest.mock.patch.object(shots, "find_pages", return_value=[page]), \
                        unittest.mock.patch.object(shots, "load_page",
                                                   side_effect=lambda source: load(source, tree.api, tree.root)), \
                        unittest.mock.patch.object(shots, "process", side_effect=stopped), \
                        contextlib.redirect_stdout(io.StringIO()) as output, \
                        EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester"):
                    if ending == "Ctrl+C":
                        with self.assertRaises(KeyboardInterrupt):
                            shots.main(arguments)
                    else:
                        self.assertEqual(shots.main(arguments), {"taken": 0, "interrupted": 1}[ending])
                self.assertEqual(api.kernel32.calls, [awake, cleared])
                started.close.assert_called_once_with()
                if ending == "interrupted":
                    self.assertIn("first: STOPPED", output.getvalue())

    def test_a_screen_saver_set_in_windows_is_warned_of_and_left_as_it_is(self) -> None:
        api = awake_api(saver=True)
        with unittest.mock.patch.object(shots, "start_capture", return_value=unittest.mock.Mock()), \
                unittest.mock.patch.object(shots.os, "name", "nt"), \
                unittest.mock.patch.object(shots.docs_window, "win32", return_value=api), \
                unittest.mock.patch.object(shots, "take_pages", return_value=0), \
                contextlib.redirect_stdout(io.StringIO()) as output, \
                EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester"):
            self.assertEqual(shots.main(self.real_run_arguments()), 0)
        self.assertIn("docs_screenshots: a screen saver is set", output.getvalue())
        self.assertEqual(api.user32.changed, [])

    def test_a_capture_that_cannot_start_ends_the_run_untaken(self) -> None:
        failure = docs_window.CaptureError("the mouse and keyboard cannot be watched: SetWindowsHookExW failed")
        with unittest.mock.patch.object(shots, "start_capture", side_effect=failure), \
                unittest.mock.patch.object(shots.os, "name", "nt"), \
                unittest.mock.patch.object(shots, "take_pages") as take_pages, \
                contextlib.redirect_stderr(io.StringIO()) as errors, \
                EnvironmentPatch(USERNAME="tester", USERPROFILE="C:\\Users\\tester"):
            self.assertEqual(shots.main(self.real_run_arguments()), 2)
        take_pages.assert_not_called()
        self.assertIn("cannot be watched", errors.getvalue())

    @unittest.skipUnless(os.name == "nt", "Ctrl+Break (SIGBREAK) is Windows'")
    def test_a_real_run_s_capture_takes_ctrl_break_and_the_console_s_events(self) -> None:
        capture = unittest.mock.Mock(released=["left"])
        with unittest.mock.patch.object(shots.docs_window, "WindowsCapture", return_value=capture), \
                unittest.mock.patch.object(shots.docs_window, "on_console_end") as on_end, \
                unittest.mock.patch.object(shots.signal, "signal") as handled, \
                contextlib.redirect_stdout(io.StringIO()) as output:
            self.assertIs(shots.start_capture(), capture)
        handled.assert_called_once_with(shots.signal.SIGBREAK, shots.interrupt)
        on_end.call_args.args[0]()
        capture.stop.assert_called_once_with()
        self.assertIn("released the left mouse button", output.getvalue())

    def test_a_console_event_lets_go_and_ends_every_editor_at_once(self) -> None:
        capture = unittest.mock.Mock()
        run = pathlib.Path(self.folder.name) / "run"
        run.mkdir()
        session = shots.EditorSession([str(self.tree.editor)], run)
        try:
            self.assertIn(session, shots.SESSIONS)
            shots.stop_at_once(capture)
            capture.stop.assert_called_once_with()
            session.process.wait(timeout=30)
        finally:
            session.close()
        self.assertNotIn(session, shots.SESSIONS)
        with self.assertRaises(KeyboardInterrupt):
            shots.interrupt(21, None)


if __name__ == "__main__":
    unittest.main()
