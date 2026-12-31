#!/usr/bin/env python3
"""Self-test for tools/editor_soak.py, the driver of the editor's soak runs.

Two stand-ins replace what a real run needs:
- the editor, a small script that answers each request on standard input as conjure_editor --ai-stdio does, records
  its command line and the requests it got, writes log lines, and quits or stops answering at a request when the case
  asks (once, or at every start);
- Windows' capture, an object that records what the pointer and the keyboard were given, refuses names the real one
  does not know, hands out small pictures and made-up memory counts, waits for the stand-in editor's start as the real
  one waits for its window, and can stop the run as docs_window's guards do (while a button is held too), show a
  dialog window of the editor's own, lose or hang the editor's window, or write the stop file.
A clock that moves on with every look stands in for time. The run root and the project are folders of the case, and
the case sets the Windows user name. So the map, the picker, scenarios, replays, incidents and the report are tested
on any OS without a build. Standard library only; runs in CI's Tool self-tests step.
"""

from __future__ import annotations

import contextlib
import csv
import functools
import io
import json
import os
import pathlib
import random
import re
import stat
import sys
import tempfile
import textwrap
import time
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import docs_screenshots as shots  # noqa: E402
import docs_window  # noqa: E402
import editor_soak as soak  # noqa: E402

FAKE_EDITOR = textwrap.dedent("""\
    import json, os, pathlib, sys, threading
    record = os.environ.get("FAKE_SOAK_RECORD")
    # FAKE_SOAK_QUIT_AT / FAKE_SOAK_HANG_AT: the editor quits at, or stops answering from, its n-th request; once
    # when FAKE_SOAK_ONCE names a file (made then), at every start without it. A hang ends HANG_SECONDS on, the
    # stand-in exiting: a run whose waits are bounded found it and ended this editor long before, and a wait the
    # driver failed to bound (or to guard) then ends there, so its case fails instead of the suite hanging. Longer
    # than every case's own bound (30 s at most), so that no case passes by the stand-in's exit.
    # FAKE_SOAK_REFUSE_RESET: its n-th editor.layout.reset is refused, as an editor without a layout would.
    # profiler.frame_stats counts 90 live entities and one more at each answer; FAKE_SOAK_ENTITY_COUNT (JSON) gives
    # every answer's entityCount instead, and "omit" leaves entityCount out, as an editor without it would (not an
    # empty value: Windows drops an empty variable from the environment).
    HANG_SECONDS = 45
    refuse_reset = int(os.environ.get("FAKE_SOAK_REFUSE_RESET", "0"))
    resets = stats = 0
    quit_at = int(os.environ.get("FAKE_SOAK_QUIT_AT", "0"))
    hang_at = int(os.environ.get("FAKE_SOAK_HANG_AT", "0"))
    once = os.environ.get("FAKE_SOAK_ONCE")
    armed = not (once and os.path.exists(once))
    # FAKE_SOAK_COMPILES: "forever" leaves script.compile alone without an answer, as a build that does not end would.
    endless = os.environ.get("FAKE_SOAK_COMPILES") == "forever"
    def note(entry):
        if record:
            with open(record, "a", encoding="utf-8") as file:
                file.write(json.dumps(entry) + "\\n")
    note({"arguments": sys.argv[1:], "folder": os.getcwd()})
    for logged in os.environ.get("FAKE_SOAK_LOG", "").split("|"):
        if logged:
            print(logged, file=sys.stderr, flush=True)
    count = 0
    hanging = False
    for line in sys.stdin:
        request = json.loads(line)
        count += 1
        note({"cmd": request["cmd"], "args": request["args"]})
        if armed and count in (quit_at, hang_at):
            if once:
                pathlib.Path(once).touch()
            if count == quit_at:
                sys.exit(3)
            if not hanging:  # a daemon, so the stand-in still ends with its input as it did
                ending = threading.Timer(HANG_SECONDS, os._exit, (5,))
                ending.daemon = True
                ending.start()
            hanging = True
        if hanging:
            continue
        if request["cmd"] == "editor.layout.reset":
            resets += 1
            if resets == refuse_reset:
                error = {"code": "NOT_AVAILABLE", "message": "no layout to reset"}
                print(json.dumps({"id": request["id"], "ok": False, "error": error}), flush=True)
                continue
        if request["cmd"] == "script.compile" and endless:
            continue
        result = {}
        if request["cmd"] == "script.reload":
            result = {"classes": int(os.environ.get("FAKE_SOAK_CLASSES", "1"))}
        if request["cmd"] == "profiler.frame_stats":
            stats += 1
            result = {"cpuMs": 4.0 + count % 3, "entityCount": 90 + stats}
            if "FAKE_SOAK_ENTITY_COUNT" in os.environ:
                given = os.environ["FAKE_SOAK_ENTITY_COUNT"]
                result.pop("entityCount")
                if given != "omit":
                    result["entityCount"] = json.loads(given)
        print(json.dumps({"event": "command.executed", "seq": count, "frame": 1, "data": {}}), flush=True)
        print(json.dumps({"id": request["id"], "ok": True, "result": result}), flush=True)
        if request["cmd"] == "editor.quit":
            break
    """)

MB = 2 ** 20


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


class FakeClock:
    """Seconds that move on by 'step' with every look."""

    def __init__(self, step: float = 1.0):
        self.now = 1000.0
        self.step = step

    def __call__(self) -> float:
        self.now += self.step
        return self.now


class FakePointer:
    """The pointer's stand-in: what it is given goes to the capture's 'given', a let-go included."""

    def __init__(self, capture: FakeCapture):
        self.capture = capture
        self.held = []

    def check(self) -> None:
        self.capture.check()
        self.capture.pointer_checks += 1
        if self.capture.trip_held == "ctrl+c" and self.held:
            raise KeyboardInterrupt
        if self.capture.trip_held and self.held:
            raise docs_window.Interrupted("the pointer was moved: the run stopped and released it")
        if self.capture.pointer_checks == self.capture.front_trip_at:
            raise docs_window.Interrupted("another window came to the front: the run stopped and released the pointer")

    def park(self) -> None:
        self.capture.given.append(("park",))

    def count_under_dialog(self) -> None:
        if self.capture.editor_dialog("window"):
            self.capture.under_dialog += 1

    def move(self, x: int, y: int) -> None:
        self.check()
        self.count_under_dialog()
        self.capture.given.append(("move", x, y))
        if self.capture.foreign_on_move and not self.capture.foreign_at:
            self.capture.foreign_at = self.capture.checks + 1

    def press(self, button: str) -> None:
        self.check()
        self.count_under_dialog()
        self.held.append(button)
        self.capture.given.append(("press", button))

    def release(self, button: str) -> None:
        self.check()
        self.held.remove(button)
        self.capture.given.append(("release", button))

    def chord(self, modifiers: list[str], key: str) -> None:
        if docs_window.system_chord(modifiers, key):
            raise docs_window.CaptureError("a chord Windows takes itself")
        if any(name not in docs_window.MODIFIERS for name in modifiers) or key not in docs_window.CHORD_KEYS:
            raise KeyError(f"{modifiers} {key}")  # the real one looks the names up
        self.check()
        self.capture.given.append(("chord", *modifiers, key))

    def wheel(self, notches: int) -> None:
        self.check()
        self.capture.given.append(("wheel", notches))

    def let_go(self) -> None:
        self.capture.let_go += len(self.held)
        self.capture.given += [("let_go", button) for button in self.held]
        self.held.clear()

    def leave(self) -> None:
        self.capture.left += 1


class FakeCapture:
    """Stands in for Windows' capture. With 'foreign_at' its n-th check stops the run as someone's input would, and
    with 'keyboard_at' as Ctrl+C would; with 'stop_at' its n-th check writes the stop file 'stop_file', and with
    'stop_on_attach' its first attach does; with 'dialog_at' a dialog of the editor's own is in front from its n-th
    check until Escape reached it 'dialog_escapes' times. 'trip_held' makes the pointer's guard trip while a button is
    held ("guard"), or Ctrl+C come then ("ctrl+c"); 'front_trip_at' makes the guard trip at its n-th check. 'gone'
    names the windows that went, 'hung' those Windows takes for hung; 'interrupt_in' names the method (attach, metrics
    or capture) that stops the run as a guard would. With 'foreign_on_move' someone's input comes right after the
    pointer's first move, and with 'foreign_after' once that many seconds passed (a case's backstop for a wait that
    would not end); a dialog of the editor's own shows once a case sets 'dialog_now', and with
    'dialog_while_held' while a button is held; 'under_dialog' counts the pointer's input given while one
    showed. Once the case sets 'record', attach waits for the stand-in editor's start record, as the real one waits
    for its window."""

    def __init__(self, foreign_at: int = 0, stop_at: int = 0, stop_file: pathlib.Path | None = None,
                 dialog_at: int = 0, dialog_escapes: int = 1, trip_held: str = "", front_trip_at: int = 0,
                 gone: tuple[str, ...] = (), hung: tuple[str, ...] = (), interrupt_in: str = "",
                 keyboard_at: int = 0, stop_on_attach: bool = False, foreign_on_move: bool = False,
                 dialog_while_held: bool = False, foreign_after: float = 0.0):
        self.foreign_at = foreign_at
        self.foreign_by = time.monotonic() + foreign_after if foreign_after else None
        self.foreign_on_move = foreign_on_move
        self.dialog_while_held = dialog_while_held
        self.dialog_now = False
        self.pictured = False
        self.made: FakePointer | None = None
        self.under_dialog = 0
        self.keyboard_at = keyboard_at
        self.stop_at = stop_at
        self.stop_file = stop_file
        self.stop_on_attach = stop_on_attach
        self.dialog_at = dialog_at
        self.dialog_escapes = dialog_escapes
        self.trip_held = trip_held
        self.front_trip_at = front_trip_at
        self.gone = gone
        self.hung_windows = hung
        self.interrupt_in = interrupt_in
        self.record: pathlib.Path | None = None
        self.checks = 0
        self.pointer_checks = 0
        self.given = []
        self.attached = 0
        self.let_go = 0
        self.left = 0
        self.dismissed = 0
        self.samples = 0

    def interrupt(self, method: str) -> None:
        if self.interrupt_in == method:
            raise docs_window.Interrupted(f"another window came to the front during {method}: the run stopped")

    def check(self) -> None:
        self.checks += 1
        if self.checks == self.stop_at:
            self.stop_file.touch()
        if self.checks == self.keyboard_at:
            raise KeyboardInterrupt
        if (self.foreign_at and self.checks >= self.foreign_at) \
                or (self.foreign_by is not None and time.monotonic() >= self.foreign_by):
            raise docs_window.Interrupted("someone used the mouse or the keyboard: the run stopped")

    def starts(self) -> int:
        with contextlib.suppress(OSError):
            return self.record.read_text(encoding="utf-8").count('"arguments"')
        return 0

    def attach(self, process_id: int, size: tuple[int, int], timeout: float) -> str:
        self.attached += 1
        if self.stop_on_attach:
            self.stop_file.touch()
        self.interrupt("attach")
        deadline = time.monotonic() + timeout
        while self.record is not None and self.starts() < self.attached:
            if time.monotonic() > deadline:
                raise docs_window.CaptureError("the stand-in editor did not start")
            time.sleep(0.01)
        return f"window-{self.attached}"

    def exists(self, window: str) -> bool:
        return window not in self.gone

    def hung(self, window: str) -> bool:
        return window in self.hung_windows

    def pointer(self, window: str) -> FakePointer:
        self.made = FakePointer(self)
        return self.made

    def type(self, window: str, text: str) -> None:
        self.given.append(("type", text))

    def press(self, window: str, key: str) -> None:
        if key not in docs_window.KEYS:
            raise KeyError(key)  # the real one looks the name up
        self.given.append(("key", key))

    def capture(self, window: str, cursor: bool = False) -> docs_window.Picture:
        self.interrupt("capture")
        self.pictured = True
        self.given.append(("picture", window))
        return docs_window.Picture(2, 2, bytes([40, 50, 60, 255]) * 4)

    def editor_dialog(self, window: str) -> str | int:
        if self.dialog_while_held and self.made is not None and self.made.held:
            return "dialog"
        come = (self.dialog_at and self.checks >= self.dialog_at) or self.dialog_now
        return "dialog" if come and self.dismissed < self.dialog_escapes else 0

    def dismiss(self, dialog: str) -> None:
        self.dismissed += 1

    def metrics(self, process_id: int) -> dict:
        self.interrupt("metrics")
        self.samples += 1
        return {"workingSetBytes": 300 * MB + self.samples * MB, "privateBytes": 200 * MB + self.samples * MB,
                "handles": 400 + self.samples, "gdiObjects": 60, "userObjects": 50}


class SoakCase(unittest.TestCase):
    """A case with a folder of its own: the stand-in editor, a project, the run root and the report folder."""

    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        base = pathlib.Path(self.folder.name)
        (base / "build").mkdir()
        self.editor = launcher(base / "build", "conjure_editor", FAKE_EDITOR)
        self.project = base / "samples" / "tiny"
        self.project.mkdir(parents=True)
        (self.project / "project.cnjr").write_text('{"name": "Tiny"}\n', encoding="utf-8")
        (self.project / "scenes").mkdir()
        (self.project / "scenes" / "main.scene.json").write_text("{}\n", encoding="utf-8")
        self.root = base / "SoakRoot"
        self.out = base / "out"
        self.record = base / "record.jsonl"
        self.environment = {"FAKE_SOAK_RECORD": str(self.record)}
        names = unittest.mock.patch.object(shots, "user_names", return_value=["tester"])
        names.start()
        self.addCleanup(names.stop)

    def quick_quit(self) -> None:
        """A hung stand-in editor's quit is waited on for a second, not the real run's minute."""
        patch = unittest.mock.patch.object(shots, "QUIT_TIMEOUT_SECONDS", 1)
        patch.start()
        self.addCleanup(patch.stop)

    def quick_hangs(self) -> None:
        """For a case whose editor stops answering: the hang is found within a second, a held button's within a
        second, and the hung editor's quit is waited on for a second (not the real run's half minute, ten seconds and
        minute). Only those cases shorten them: elsewhere a slow start of the stand-in editor is no hang."""
        for module, name, value in ((soak, "WATCHDOG_SECONDS", 1.0), (shots, "HELD_WAIT_SECONDS", 1),
                                    (shots, "QUIT_TIMEOUT_SECONDS", 1)):
            patch = unittest.mock.patch.object(module, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def arguments(self, *extra: str) -> list[str]:
        return ["--editor", str(self.editor), "--project", str(self.project), "--run-root", str(self.root),
                "--out", str(self.out), "--seed", "7", *extra]

    def run_soak(self, *extra: str, capture: FakeCapture | None = None, clock=None, **environment: str) -> int:
        self.capture = capture or FakeCapture()
        self.capture.record = self.record
        # The run's own lines (its seed, its end) are kept in self.printed, off the test's output.
        self.printed = io.StringIO()
        with unittest.mock.patch.dict(os.environ, {**self.environment, **environment}), \
                contextlib.redirect_stdout(self.printed):
            return soak.main(self.arguments(*extra), self.capture, clock or FakeClock())

    def replay(self, actions: list[dict]) -> pathlib.Path:
        """An actions.jsonl of 'actions', each line in this driver's format as a run writes it (unless it says one)."""
        path = pathlib.Path(self.folder.name) / "actions.jsonl"
        path.write_text("".join(json.dumps({"format": soak.ACTIONS_FORMAT, **action}) + "\n" for action in actions),
                        encoding="utf-8")
        return path

    def recorded(self) -> list[dict]:
        return [json.loads(line) for line in self.record.read_text(encoding="utf-8").splitlines()]

    def report(self) -> str:
        return (self.out / "report.md").read_text(encoding="utf-8")


@functools.cache
def map_targets() -> list[dict]:
    return soak.load_layout(soak.LAYOUT_FILE)


def built(entry: dict, target: str = "scenario#1") -> dict:
    """The action the driver builds for a scenario's entry, as actions.jsonl writes it (a replay builds it again)."""
    problems = []
    steps = soak.entry_steps(entry, {item["name"]: item for item in map_targets()}, "test", problems)
    if problems:
        raise AssertionError(problems)
    return {"target": target, "area": "scenario", "made": {"by": "scenario", "entry": entry}, "steps": steps}


def wait_action(frames: int = 1) -> dict:
    return built({"waitFrames": frames}, "test")


def click_action() -> dict:
    """A click on the toolbar's Play button, [984, 47]."""
    return built({"click": "toolbar:play"}, "t")


# ---------------------------------------------------------------------------------------------------------------------

class LayoutTests(unittest.TestCase):
    def setUp(self) -> None:
        self.targets = soak.load_layout(soak.LAYOUT_FILE)

    def write(self, targets: list[dict], window=(1920, 1080)) -> pathlib.Path:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = pathlib.Path(folder.name) / "layout.json"
        path.write_text(json.dumps({"window": list(window), "targets": targets}), encoding="utf-8")
        return path

    def test_the_map_names_every_area_of_the_default_layout(self) -> None:
        self.assertTrue({"toolbar", "hierarchy", "inspector", "scene-view", "assets", "console", "keys",
                         "dock:splitters", "menu:File", "menu:Window"} <= set(soak.areas(self.targets)))

    def test_the_map_names_menus_and_tabs_as_the_editor_does(self) -> None:
        # The names are literals in the editor's sources: item("Quit"), {.label = "Delete Selection"}, an object that
        # Entity creates, and the panels' table, whose order is the Window menu's.
        ui = soak.ROOT / "engine" / "src" / "editor" / "ui"
        workspace = (ui / "editor_workspace.cpp").read_text(encoding="utf-8")
        menus = "".join((ui / f"editor_workspace_{name}.cpp").read_text(encoding="utf-8")
                        for name in ("menus", "script_menus"))
        objects = (ui.parent / "core" / "commands" / "starting_objects.h").read_text(encoding="utf-8")
        labels = {*re.findall(r'\bitem\("([^"]+)"', menus), *re.findall(r'\.label = "([^"]+)"', menus),
                  *re.findall(r'starting_object\{"\w+", "([^"]+)"', objects)}
        table = re.findall(r'^ +\{[^,{}]+, "([^"]+)", (true|false), &make_panel<\w+>((?:, (?:true|false))*)\},$',
                           workspace, re.MULTILINE)
        self.assertGreater(len(table), 10)
        listed = [title for title, _, flags in table if flags != ", true, false"]
        tabs = {title for title, opens, flags in table if opens == "true" and not flags}
        for target in self.targets:
            if target["name"] == "menu:Window":
                self.assertEqual([item["label"] for item in target["items"]], [*listed, "Reset layout"])
            elif target["kind"] == "menu":
                self.assertIn(target["name"].removeprefix("menu:"), labels)
                self.assertEqual([], [item["label"] for item in target["items"]
                                      if not set(item["label"].split(" > ")) <= labels], target["name"])
            elif target["name"].startswith("dock:") and target["kind"] == "drag":
                self.assertIn(target["name"].removeprefix("dock:"), tabs)

    def test_a_wrong_map_is_refused_with_each_problem(self) -> None:
        targets = [{"name": "a", "area": "x", "kind": "click", "points": [[1920, 5]]},
                   {"name": "a", "area": "x", "kind": "poke", "points": [[5, 5]]},
                   {"name": "k", "area": "keys", "kind": "keys",
                    "chords": [["alt", "z"], ["ctrl", "nope"], ["ctrl", "escape"]]},
                   {"name": "m", "area": "menu:X", "kind": "menu", "at": [5, 5],
                    "items": [{"label": "I", "at": [5, 30], "then": "text"}]},
                   {"name": "c", "area": "keys", "kind": "keys", "chords": [["ctrl", "v"], ["shift", "delete"]]},
                   {"name": "f", "area": "keys", "kind": "keys",
                    "chords": [["shift", "tab"], ["ctrl", "end"], ["shift", "escape"], ["up"], ["ctrl", "z"]]}]
        with self.assertRaises(soak.UsageError) as raised:
            soak.load_layout(self.write(targets))
        message = str(raised.exception)
        for part in ("(1920, 5) lies outside the window", "needs a name of its own", "kind must be one of",
                     "['alt', 'z']", "['ctrl', 'nope']", "['ctrl', 'escape'] is one Windows takes itself",
                     "then must be escape, not 'text'", "['ctrl', 'v'] copies, cuts or pastes",
                     "['shift', 'delete'] copies", "the chord ['shift', 'tab'] ends in tab",
                     "the chord ['ctrl', 'end'] ends in end", "the chord ['shift', 'escape'] ends in escape",
                     "the chord ['up'] ends in up"):
            self.assertIn(part, message)
        self.assertNotIn("['ctrl', 'z']", message)

    def test_a_view_may_not_reach_what_a_press_opens(self) -> None:
        # A click lands anywhere in a view's rectangle: a menu's title or a popup's button near it would open.
        targets = [{"name": "menu:X", "area": "menu:X", "kind": "menu", "at": [300, 13], "items": []},
                   {"name": "p", "area": "x", "kind": "click", "then": "escape", "points": [[880, 590]]},
                   {"name": "v", "area": "x", "kind": "view", "rect": [270, 20, 600, 560]}]
        with self.assertRaises(soak.UsageError) as raised:
            soak.load_layout(self.write(targets))
        self.assertIn("its rect [270, 20, 600, 560] reaches [300, 13]", str(raised.exception))
        self.assertIn("reaches [880, 590]", str(raised.exception))
        targets[2]["rect"] = [270, 40, 500, 500]
        self.assertEqual(len(soak.load_layout(self.write(targets))), 3)
        # A title's box is as wide as its word: Window's runs 33 px either side of the point the map clicks.
        # Rects that touch its box (x 254 to 320, y 2 to 24) at each edge: its last column, its first, and below.
        for rect in ([318, 0, 100, 100], [155, 0, 100, 100], [319, 0, 100, 100], [254, 26, 66, 100]):
            targets = [{"name": "menu:Window", "area": "menu:Window", "kind": "menu", "at": [287, 13], "items": []},
                       {"name": "v", "area": "x", "kind": "view", "rect": rect}]
            with self.subTest(rect=rect), self.assertRaisesRegex(soak.UsageError, re.escape("reaches [287, 13]")):
                soak.load_layout(self.write(targets))

    def test_a_menu_that_is_only_opened_is_a_row_s_and_lists_no_items(self) -> None:
        for wrong in ({"kind": "click", "points": [[1, 1]]},
                      {"kind": "rows", "at": [100, 200], "pitch": 22, "count": 2, "menu": [200, 120],
                       "context": [{"label": "A", "offset": [40, 14]}]}):
            targets = [{"name": "r", "area": "x", "opensMenu": True, **wrong}]
            with self.subTest(wrong=wrong), self.assertRaisesRegex(soak.UsageError, "opensMenu is for a rows target"):
                soak.load_layout(self.write(targets))

    def test_every_row_with_a_context_menu_has_room_for_it(self) -> None:
        # The map measures a context menu's items below and right of the pointer, where ImGui opens it if it fits:
        # each rows target gives the size of the largest menu its rows open, which every row has room for. A child
        # entity's has seven items and a separator (4 + 7 * 22 + 9 + 4 px tall).
        menus = {target["name"]: target["menu"] for target in map_targets() if target.get("context")}
        self.assertEqual(set(menus), {"hierarchy:rows"})
        self.assertGreaterEqual(menus["hierarchy:rows"][1], 4 + 7 * 22 + 9 + 4)
        layout = json.loads(soak.LAYOUT_FILE.read_text(encoding="utf-8"))
        next(target for target in layout["targets"] if target["name"] == "hierarchy:rows")["menu"] = [240, 300]
        with self.assertRaisesRegex(soak.UsageError, r"hierarchy:rows\): the row at \[100, 787\] is too near"):
            soak.load_layout(self.write(layout["targets"], layout["window"]))
        targets = [{"name": "r", "area": "x", "kind": "rows", "at": [100, 940], "pitch": 22, "count": 2,
                    "menu": [200, 120], "context": [{"label": "A", "offset": [40, 14]}]}]
        with self.assertRaisesRegex(soak.UsageError, r"the row at \[100, 962\] is too near"):
            soak.load_layout(self.write(targets))
        targets[0]["count"] = 1
        self.assertEqual(len(soak.load_layout(self.write(targets))), 1)
        targets[0]["at"] = [1721, 100]  # 1721 + 200 runs past the window's 1920 columns
        with self.assertRaisesRegex(soak.UsageError, r"the row at \[1721, 100\] is too near"):
            soak.load_layout(self.write(targets))
        targets[0]["at"] = [100, 940]
        for menu, reason in ((None, "gives its largest size"), ([200], "gives its largest size"),
                             ([200, True], "gives its largest size"), ([200, 0], "gives its largest size"),
                             ([200, 1.5], "gives its largest size"), ([200, 14], "lies outside the menu's"),
                             ([40, 120], "lies outside the menu's")):
            targets[0]["menu"] = menu
            with self.subTest(menu=menu), self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                soak.load_layout(self.write(targets))
        targets[0]["menu"] = [200, 120]
        for offset in (None, [40], [40, "14"], [40, True]):
            targets[0]["context"] = [{"label": "A", "offset": offset}]
            with self.subTest(offset=offset), self.assertRaisesRegex(soak.UsageError, "a context item is"):
                soak.load_layout(self.write(targets))

    def test_a_map_measured_for_another_window_size_is_refused(self) -> None:
        with self.assertRaisesRegex(soak.UsageError, "measured for"):
            soak.load_layout(self.write([], window=(1280, 720)))

    def test_focus_keeps_the_named_areas_and_a_prefix_names_them_all(self) -> None:
        kept = soak.focused(self.targets, ["hierarchy", "menu"])
        self.assertTrue(kept)
        self.assertTrue(all(target["area"] == "hierarchy" or target["area"].startswith("menu:") for target in kept))
        self.assertEqual({target["area"] for target in soak.focused(self.targets, ["menu:Edit"])}, {"menu:Edit"})
        self.assertEqual(soak.focused(self.targets, []), self.targets)

    def test_an_unknown_focus_is_refused_naming_the_areas(self) -> None:
        with self.assertRaisesRegex(soak.UsageError, "--focus nowhere: no such area.*hierarchy"):
            soak.focused(self.targets, ["hierarchy", "nowhere"])


class PickerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.targets = soak.load_layout(soak.LAYOUT_FILE)

    def actions(self, seed: int, count: int, focus: tuple = ()) -> list[dict]:
        picker = soak.Picker(self.targets, seed, focus)
        return [picker.next() for _ in range(count)]

    def test_the_same_seed_picks_the_same_actions_and_another_seed_others(self) -> None:
        self.assertEqual(self.actions(11, 200), self.actions(11, 200))
        self.assertNotEqual(self.actions(11, 200), self.actions(12, 200))

    def test_every_kind_of_target_is_reached(self) -> None:
        picked = {action["target"] for action in self.actions(3, 4000)}
        self.assertEqual(picked, {target["name"] for target in self.targets})

    def test_avoided_items_are_never_clicked(self) -> None:
        # A menu's item is the click after its title's; a row's context item is the click after the row's right
        # click, at the item's offset from it.
        by_name = {target["name"]: target for target in self.targets}
        reached = 0
        for action in self.actions(5, 6000):
            target = by_name[action["target"]]
            clicks = [step for step in action["steps"] if step["do"] == "click"]
            if target["kind"] == "menu" and len(clicks) > 1:
                items = [item for item in target["items"] if clicks[1]["at"] in (item["at"], item.get("sub"))]
                self.assertTrue(items and not any(item.get("avoid") for item in items), clicks[1])
                reached += 1
            if target["kind"] == "rows" and clicks[0]["button"] == "right" and len(clicks) > 1:
                offset = [clicks[1]["at"][0] - clicks[0]["at"][0], clicks[1]["at"][1] - clicks[0]["at"][1]]
                items = [item for item in target["context"] if item["offset"] == offset]
                self.assertTrue(len(items) == 1 and not items[0].get("avoid"), (action["target"], offset))
                reached += 1
        self.assertGreater(reached, 500)
        avoided = {(target["name"], item["label"]) for target in self.targets
                   for item in target.get("items", []) + target.get("context", []) if item.get("avoid")}
        self.assertEqual(avoided, {("menu:File", "New project..."), ("menu:File", "Open project..."),
                                   ("menu:File", "Recent projects"), ("menu:File", "Export..."),
                                   ("menu:File", "Show Start Screen"), ("menu:File", "Quit"),
                                   ("menu:Assets", "Import..."), ("menu:Window", "Export")})

    def test_a_row_s_menu_holds_only_the_items_every_row_s_menu_has_in_the_same_place(self) -> None:
        # The scene row offers Create empty. In entity_menu.cpp a camera adds Set Game Camera to This View, and a
        # child Move to root, above Delete.
        by_name = {target["name"]: target for target in self.targets}
        self.assertEqual([entry["label"] for entry in by_name["hierarchy:rows"]["context"]],
                         ["Create", "Duplicate", "Rename", "Focus"])

    def test_an_asset_row_s_menu_is_opened_and_nothing_in_it_is_pressed(self) -> None:
        # Its items open Windows' Explorer, write the clipboard, or copy the project's files.
        actions = [action for action in self.actions(7, 6000) if action["target"] == "assets:rows"]
        clicks = [[step["button"] for step in action["steps"] if step["do"] == "click"] for action in actions]
        self.assertEqual({tuple(buttons) for buttons in clicks}, {("left",), ("right",)})

    def test_hierarchy_focus_is_on_the_fourth_row_before_move_or_delete(self) -> None:
        hierarchy = next(target for target in self.targets if target["name"] == "hierarchy:rows")
        self.assertEqual([entry["offset"] for entry in hierarchy["context"]],
                         [[47, 14], [47, 36], [47, 58], [47, 80]])

    def test_each_action_says_how_it_was_made_and_a_replay_builds_it_again(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = pathlib.Path(folder.name) / "actions.jsonl"
        for seed, focus in ((1, ()), (42, ("hierarchy", "menu"))):
            actions = self.actions(seed, 3000, focus)
            self.assertEqual([action["made"] for action in actions[:2]],
                             [{"by": "picker", "focus": list(focus), "seed": seed, "index": index} for index in (0, 1)])
            path.write_text("".join(json.dumps({"n": index + 1, "launch": 1, "format": soak.ACTIONS_FORMAT, **action})
                                    + "\n" for index, action in enumerate(actions)), encoding="utf-8")
            self.assertEqual([{**action, "launch": 1} for action in json.loads(json.dumps(actions))],
                             soak.load_replay(path, self.targets))

    def test_no_step_presses_a_focus_key_but_a_field_s_enter_nor_ends_a_chord_in_one_or_in_escape(self) -> None:
        # Literal names, so that a shorter FOCUS_KEYS fails: Tab, Home and End move a list's cursor and scroll it
        # (the kit's tree view), the others press or move the focus; a chord's Escape skips the rest point's move.
        for name in ("space", "up", "down", "left", "right", "tab", "home", "end"):
            with self.subTest(key=name):
                self.assertIn("presses, or moves to", soak.step_problem({"do": "key", "key": name}))
        for name in ("enter", "escape", "backspace", "delete"):
            with self.subTest(key=name):
                self.assertEqual(soak.step_problem({"do": "key", "key": name}), "")
        for name in ("enter", "space", "up", "down", "left", "right", "tab", "home", "end", "escape"):
            for keys in (["shift", name], [name]):
                with self.subTest(keys=keys):
                    self.assertIn(f"ends in {name}", soak.step_problem({"do": "chord", "keys": keys}))
        self.assertEqual(soak.step_problem({"do": "chord", "keys": ["ctrl", "z"]}), "")

    def test_every_step_the_picker_gives_passes_the_step_check(self) -> None:
        # Requests from ALLOWED_REQUESTS alone, no clipboard or system chord, no path typed; Enter only to end the
        # edit of a field the action clicked and typed into (or emptied), never in a menu or after an item.
        for seed in (1, 2):
            for action in self.actions(seed, 4000):
                steps = action["steps"]
                for index, step in enumerate(steps):
                    self.assertEqual(soak.step_problem(step), "", (action["target"], step))
                    if step in (soak.key("enter"), soak.key("space")):
                        self.assertIn(steps[index - 1]["do"] if index else None, ("text", "key"), action)
                        self.assertIn(steps[index - 1].get("key"), (None, "backspace"), action)
                        self.assertEqual(steps[0]["do"], "click", action)

    def test_nothing_is_typed_into_what_an_item_opened(self) -> None:
        # The item may have been disabled, its menu still open, where text or Enter could reach another item.
        by_name = {target["name"]: target for target in self.targets}
        for action in self.actions(6, 4000):
            if by_name[action["target"]]["kind"] in ("menu", "rows"):
                self.assertFalse([step for step in action["steps"] if step["do"] in ("text", "chord")
                                  or step in (soak.key("enter"), soak.key("space"))], action)
        self.assertFalse([entry for target in self.targets for entry in target.get("items", [])
                          + target.get("context", []) if entry.get("then") not in (None, "escape")])

    def test_a_row_s_context_item_and_an_orbit_leave_closing_to_normalise(self) -> None:
        # Normalise closes a context menu left open by a disabled item. Neither a menu action nor an orbit repeats
        # its Escapes. An item that opens a dialog keeps its own (then_steps).
        by_name = {target["name"]: target for target in self.targets}
        items = orbits = opened = 0
        for action in self.actions(10, 4000):
            steps = action["steps"]
            target = by_name[action["target"]]
            clicks = [step["at"] for step in steps if step["do"] == "click"]
            if target["kind"] == "rows" and len(clicks) > 1:
                item = next(item for item in target["context"]
                            if [clicks[0][0] + item["offset"][0], clicks[0][1] + item["offset"][1]] == clicks[1])
                self.assertEqual(steps, [soak.click(clicks[0], "right"), soak.wait(soak.STEP_WAIT_FRAMES),
                                         soak.click(clicks[1]), *soak.then_steps(item.get("then"))])
                items += 1
            elif target["kind"] == "rows" and steps[0].get("button") == "right":
                self.assertEqual(steps, [soak.click(clicks[0], "right"), soak.wait(soak.STEP_WAIT_FRAMES)])
                opened += 1
            if target["kind"] == "view" and any(step["do"] == "drag" for step in steps):
                self.assertEqual([step["do"] for step in steps], ["drag"])
                self.assertEqual(steps[0]["button"], "left")
                self.assertIs(steps[0]["alt"], True)
                orbits += 1
        self.assertGreater(items, 20)
        self.assertGreater(opened, 5)
        self.assertGreater(orbits, 20)

    def test_typed_text_never_holds_a_path(self) -> None:
        typed = {step["text"] for action in self.actions(9, 4000) for step in action["steps"] if step["do"] == "text"}
        self.assertTrue(typed)
        self.assertTrue(typed <= set(soak.TEXTS))
        for text in soak.TEXTS:
            self.assertFalse(set(text) & set("/\\:"), text)
            self.assertNotIn("..", text)

    def test_no_action_lists_what_it_opens_or_moves(self) -> None:
        # The run normalises after every action (Soak.act; RunTests), so no action closes or resets on its own: a
        # menu left open (ESCAPE_CHANCE), a Window item's panel, a dock tab's or a splitter's drag all end as picked.
        rest, open_menus = {"do": "move", "at": list(soak.REST_POINT)}, 0
        for action in self.actions(4, 3000):
            self.assertFalse([step for step in action["steps"] if step["do"] == "request" or step == rest],
                             action["target"])
            open_menus += action["area"].startswith("menu:") and len(action["steps"]) == 2
        self.assertGreater(open_menus, 20)  # a menu's title clicked, then left for the run's normalise to close
        self.assertEqual(soak.normalise(), [{"do": "move", "at": list(soak.REST_POINT)}, soak.key("escape"),
                                            soak.key("escape"),
                                            {"do": "request", "cmd": "editor.layout.reset", "args": {}}])

    def test_every_point_an_action_reaches_lies_in_the_window(self) -> None:
        for action in self.actions(8, 4000):
            for step in action["steps"]:
                for key in ("at", "from", "to"):
                    if key in step:
                        self.assertIsNotNone(shots.window_point(step[key]), (action["target"], step))

    def test_a_filter_typed_in_is_emptied_again(self) -> None:
        target = next(target for target in self.targets if target["name"] == "hierarchy:search")
        steps = soak.field_steps(random.Random(1), target)
        self.assertEqual(steps[-6:], [{"do": "chord", "keys": ["ctrl", "a"]}, soak.key("backspace"), *soak.enter()])

    def test_a_gizmo_drag_selects_and_frames_first(self) -> None:
        target = next(target for target in self.targets if target["kind"] == "gizmo")
        steps = soak.gizmo_steps(random.Random(2), target)
        self.assertEqual([step["do"] for step in steps], ["click", "wait", "move", "chord", "wait", "drag"])
        self.assertEqual(steps[3]["keys"], ["f"])
        self.assertEqual(steps[2]["at"], target["center"])  # F frames only with the pointer over the view


class ScenarioTests(unittest.TestCase):
    def setUp(self) -> None:
        self.targets = soak.load_layout(soak.LAYOUT_FILE)
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = pathlib.Path(folder.name) / "scenario.json"

    def load(self, data: dict):
        self.path.write_text(json.dumps(data), encoding="utf-8")
        return soak.load_scenario(self.path, self.targets)

    def test_entries_are_built_from_names_of_the_map(self) -> None:
        # Each entry's steps end where its input left the editor: the run normalises after every action.
        reset = {"do": "request", "cmd": "editor.layout.reset", "args": {}}
        actions, tail = self.load({"vars": {"name": "Rock"}, "steps": [
            {"click": "toolbar:play"},
            {"click": "toolbar:play#2", "button": "right", "waitFrames": 3},
            {"click": "menu:File/Save scene"},
            {"click": "menu:Assets/Create > Material..."},
            {"click": "hierarchy:rows#3/Rename"},
            {"click": "menu:Window/Hierarchy"},
            {"open": "menu:Assets/Create > Folder...", "shot": "create"},
            {"open": "hierarchy:rows#2"},
            {"text": "${name}", "into": "inspector:fields#2"},
            {"repeat": 2, "steps": [{"key": "escape"}, {"move": "toolbar:tools#3"}]},
            {"chord": ["ctrl", "z"], "at": "keys"},
            {"wheel": -2, "at": "scene-view:view"},
            {"drag": ["dock:Console", "dock:Console#3"]},
            {"drag": ["inspector:scrub#2", {"target": "inspector:scrub#2", "offset": [40, 0]}]},
            {"cmd": "editor.state"},
            {"shot": "after"},
            {"waitFrames": 9}], "tail": {"minutes": 1, "focus": ["hierarchy"]}})
        steps = [action["steps"] for action in actions]
        self.assertEqual(steps[0], [soak.click([984, 47]), soak.wait(5)])
        self.assertEqual(steps[1], [soak.click([1020, 47], "right"), soak.wait(3)])
        # An item through its menu's title; a submenu's through its parent's row; a context item through its row.
        self.assertEqual(steps[2], [soak.click([26, 13]), soak.wait(4), soak.click([60, 183]), soak.wait(5)])
        self.assertEqual(steps[3], [soak.click([121, 13]), soak.wait(4), {"do": "move", "at": [140, 42]},
                                    soak.wait(4), soak.click([270, 64]), soak.wait(5),
                                    *soak.escape_unknown()])  # New Material's dialog
        self.assertEqual(steps[4], [soak.click([100, 215], "right"), soak.wait(4), soak.click([147, 273]),
                                    soak.wait(5), *soak.escape_unknown()])  # Rename's name field
        self.assertEqual(steps[5], [soak.click([287, 13]), soak.wait(4), soak.click([300, 85]), soak.wait(5)])
        self.assertEqual(steps[6], [soak.click([121, 13]), soak.wait(4), {"do": "move", "at": [140, 42]},
                                    soak.wait(4), soak.wait(5), {"do": "picture", "name": "create"}])
        self.assertEqual(steps[7], [soak.click([100, 193], "right"), soak.wait(4), soak.wait(5)])
        self.assertEqual(steps[8], [soak.click([1734, 257]), soak.wait(4), {"do": "text", "text": "Rock"},
                                    *soak.enter(), soak.wait(5)])
        # A repeat group is an action per repetition, so a stop comes between them; its entries are normalised
        # between, and the run normalises after each repetition.
        once = [soak.key("escape"), soak.wait(5), *soak.normalise(), soak.wait(soak.ACTION_WAIT_FRAMES),
                {"do": "move", "at": [86, 47]}, soak.wait(5)]
        self.assertEqual(steps[9:11], [once, once])
        self.assertEqual([action["target"] for action in actions[9:11]], ["scenario#10.1", "scenario#10.2"])
        self.assertEqual(steps[11], [{"do": "move", "at": [921, 474]}, {"do": "chord", "keys": ["ctrl", "z"]},
                                     soak.wait(5)])
        self.assertEqual(steps[12], [{"do": "wheel", "at": [920, 505], "notches": -2}, soak.wait(5)])
        # A dock tab's drag ends at a measured place; the run's reset puts the panel back.
        self.assertEqual(steps[13], [{"do": "drag", "from": [1170, 834], "to": [130, 500], "button": "left"},
                                     soak.wait(5)])
        self.assertEqual(steps[14], [{"do": "drag", "from": [1806, 257], "to": [1846, 257], "button": "left"},
                                     soak.wait(5)])
        self.assertFalse([index for index, action in enumerate(steps) if reset in action and index not in (9, 10)])
        self.assertEqual(steps[15], [{"do": "request", "cmd": "editor.state", "args": {}}])
        self.assertEqual(steps[16], [{"do": "picture", "name": "after"}])
        self.assertEqual(steps[17], [soak.wait(9)])
        self.assertEqual(tail, {"minutes": 1, "focus": ["hierarchy"]})
        self.assertEqual([action["made"] for action in actions[9:11]],
                         [{"by": "scenario", "entry": {"repeat": 1, "steps": [{"key": "escape"},
                                                                               {"move": "toolbar:tools#3"}]}}] * 2)

    def test_a_row_s_context_item_is_named_on_any_row(self) -> None:
        actions, _ = self.load({"steps": [{"click": "hierarchy:rows#3/Duplicate"},
                                          {"click": "hierarchy:rows#29/Duplicate"}, {"click": "hierarchy:rows#2"}]})
        self.assertEqual([[step["at"] for step in action["steps"] if step["do"] == "click"] for action in actions],
                         [[[100, 215], [147, 251]], [[100, 787], [147, 823]], [[100, 193]]])
        with self.assertRaisesRegex(soak.UsageError, "'hierarchy:rows#30/Duplicate' names no row"):
            self.load({"steps": [{"click": "hierarchy:rows#30/Duplicate"}]})

    def test_an_asset_row_s_menu_can_be_opened_by_name(self) -> None:
        opened, _ = self.load({"steps": [{"open": "assets:rows#2", "shot": "menu"}]})
        self.assertEqual([step["at"] for step in opened[0]["steps"] if step["do"] == "click"], [[300, 952]])

    def test_the_map_check_opens_every_menu_and_clicks_no_item(self) -> None:
        actions, tail = soak.load_scenario(soak.MAP_CHECK_FILE, self.targets)
        self.assertIsNone(tail)
        titles = {tuple(target["at"]) for target in self.targets if target["kind"] == "menu"}
        items = {tuple(point) for target in self.targets for item in target.get("items", [])
                 for point in (item["at"], item.get("sub")) if point and "sub" not in item}
        steps = [step for action in actions for step in action["steps"]]
        clicked = [tuple(step["at"]) for step in steps if step["do"] == "click"]
        self.assertTrue(titles <= set(clicked))
        self.assertFalse(set(clicked) & items)
        self.assertEqual(sum(step["do"] == "click" and step["button"] == "right" for step in steps), 2)
        for action in actions:  # each opens one thing, which the run's normalise after it closes
            self.assertLessEqual(sum(step["do"] == "click" for step in action["steps"]), 1, action)
        pictures = [step["name"] for step in steps if step["do"] == "picture"]
        self.assertTrue({"menu-file", "menu-assets-create", "hierarchy-row-menu", "assets-row-menu",
                         "framed", "default-layout"} <= set(pictures))

    def test_a_wrong_scenario_is_refused_with_each_problem(self) -> None:
        with self.assertRaises(soak.UsageError) as raised:
            self.load({"steps": [{"click": "toolbar:nothing"}, {"chord": ["alt", "z"]}, {"repeat": 0, "steps": []},
                                 {"wheel": 0, "at": "scene-view:view"}, {"key": "f13"}, {"poke": 1},
                                 {"text": "${missing}"},
                                 {"waitFrames": 30, "note": 1}, {"click": "toolbar:play", "until": "x"},
                                 {"waitFrames": soak.MAX_WAIT_FRAMES + 1}, {"waitFrames": "x"},
                                 {"shot": "../up"}, {"text": "C:/Users", "into": "hierarchy:search"},
                                 {"chord": ["ctrl", "escape"]},
                                 {"repeat": soak.MAX_REPEAT + 1, "steps": [{"key": "escape"}]},
                                 {"repeat": 2, "steps": {"key": "escape"}}, {"chord": ["ctrl", "c"]},
                                 {"chord": ["ctrl", "x"]}, {"chord": ["ctrl", "v"], "at": "keys"},
                                 {"cmd": "project.open", "args": {"path": "x"}}, {"key": ["enter"]},
                                 {"chord": [["ctrl"], "z"]}, {"cmd": ["editor.state"]}, {"click": "toolbar:play#"},
                                 {"click": "menu:File#2/Save scene"}, {"click": "toolbar:play#\u00b2"},
                                 {"wheel": 2}],
                       "tail": {"minutes": 1, "focus": ["nowhere"]}})
        message = str(raised.exception)
        for part in ("step 1: 'toolbar:nothing' names no point", "step 2: a chord is [modifier",
                     "step 3: repeat must be",
                     "step 4: a wheel turn is", "step 5: key must be one of", "step 6: an entry is an object, one of",
                     "step 7: no variable missing", "step 8: a waitFrames entry takes waitFrames (not note)",
                     "step 9: a click entry takes button, click, shot, waitFrames (not until)",
                     "step 10: a wait is a whole number of frames", "step 11: a wait is a whole number",
                     "step 12: '../up' is no picture name", "step 13: text 'C:/Users' could name a path",
                     "step 14: ctrl+escape is a chord Windows takes",
                     f"step 15: repeat must be a whole number from 1 to {soak.MAX_REPEAT}",
                     "step 16: a repeat's steps are a list of entries",
                     "step 17: ctrl+c copies, cuts or pastes with the user's clipboard",
                     "step 18: ctrl+x copies, cuts or pastes", "step 19: ctrl+v copies, cuts or pastes",
                     "step 20: 'project.open' is no request a soak sends", "step 21: key must be one of",
                     "step 22: a chord is [modifier", "step 23: ['editor.state'] is no request",
                     "step 24: 'toolbar:play#' names no point", "step 25: 'menu:File#2/Save scene' numbers a menu's",
                     "step 26: 'toolbar:play#\u00b2' names no point", "step 27: a wheel turn names where it turns",
                     "tail: --focus nowhere"):
            self.assertIn(part, message)

    def test_a_scenario_reaches_only_what_it_names_and_the_driver_opens(self) -> None:
        # The fix checks' sequences: raw points the map's title boxes, a hovered submenu row or a moved panel turn
        # into an item the map avoids; keys that press whatever has the keyboard's focus; text where it may land.
        raw = "is no name of the layout map; a scenario names every point it reaches"
        focus = "presses or moves to whatever has the keyboard's focus"
        cases = {"named": ([{"click": "menu:File/Quit"}], "'menu:File/Quit' is an item the map avoids"),
                 "named context item": ([{"click": "menu:File/Show Start Screen"}], "is an item the map avoids"),
                 "named, Window's Export": ([{"click": "menu:Window/Export"}], "is an item the map avoids"),
                 "A1 a title's edge, then a point": ([{"click": [316, 13]}, {"click": [300, 305]}], raw),
                 "A2 Assets' edge, then Import": ([{"click": [148, 13]}, {"click": [140, 42]}], raw),
                 "C1 New project, text, Enter": ([{"click": "menu:File"}, {"text": "Soak"}, {"key": "enter"}],
                                                 "text goes only into a field of the map, which into names"),
                 "C1 Enter": ([{"key": "enter"}], focus),
                 "A8 arrows then Enter": ([{"repeat": 11, "steps": [{"key": "down"}]}], focus),
                 "Space": ([{"key": "space"}], focus),
                 "a chord ending in Space": ([{"chord": ["ctrl", "space"]}], focus),
                 "a chord ending in Enter": ([{"chord": ["shift", "enter"], "at": "keys"}], focus),
                 "S1 a hovered submenu row": ([{"move": [140, 42]}], raw),
                 "S1b an offset from an item": (
                     [{"move": {"target": "menu:Assets/Create > Folder...", "offset": [-130, 0]}}], raw),
                 "a move to an item": ([{"move": "menu:Assets/Create > Folder..."}],
                                       "a move names a target's point, not an item"),
                 "B1 a splitter by its point": ([{"drag": [[600, 819], [600, 300]]}], raw),
                 "a drag from a title": ([{"drag": ["menu:File", "toolbar:play"]}], "a drag starts at a point of a"),
                 "a drag from a row": ([{"drag": ["hierarchy:rows#2", "toolbar:play"]}],
                                       "a drag starts at a point of a"),
                 "a drag from a popup's button": ([{"drag": ["inspector:popups", "toolbar:play"]}],
                                                  "a drag starts at a point of a"),
                 "an offset at a drag's start": ([{"drag": [{"target": "dock:Console", "offset": [0, 5]}, "keys"]}],
                                                 raw),
                 "text into a menu's item": ([{"text": "x", "into": "menu:File/Save scene as..."}],
                                             "text goes only into a field of the map"),
                 "text into a button": ([{"text": "x", "into": "toolbar:play"}], "text goes only into a field"),
                 "an item with the right button": ([{"click": "menu:File/Save scene", "button": "right"}],
                                                   "an item is clicked with the left button"),
                 "open a point": ([{"open": "toolbar:play"}], "open names a menu, an item of a submenu"),
                 "open an item": ([{"open": "menu:File/Save scene"}], "open names a menu, an item of a submenu"),
                 "an offset in a click": ([{"click": {"target": "menu:File/Save scene", "offset": [2, -1]}}], raw)}
        for name, (steps, reason) in cases.items():
            with self.subTest(name), self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                self.load({"steps": steps})

    def test_a_repeat_group_normalises_between_its_entries_and_no_entry_lists_what_it_opens(self) -> None:
        # The fix checks' named sequences are safe as built, with no list of what opens or moves something: each
        # entry of a group finds the editor normalised (B1's Duplicate after the splitter's drag, B3's after Window's
        # Hierarchy, a row's point after the Themes panel and after a tab brought forward), and the run normalises
        # after the group's last.
        entries = [{"click": "menu:Window/Themes"}, {"click": "hierarchy:rows#3/Duplicate"},
                   {"drag": ["dock:splitters#3", {"target": "dock:splitters#3", "offset": [0, -500]}]},
                   {"click": "hierarchy:rows#20/Duplicate"}, {"click": "menu:Window/Hierarchy"},
                   {"click": "scene-view:tabs#2"}, {"click": "inspector:fields"},
                   {"drag": ["scene-view:gizmo", "inspector:fields"], "button": "right"}, {"open": "menu:File"},
                   {"key": "escape"}, {"move": "menu:File"}]
        alone = [built(entry)["steps"] for entry in entries]
        between = [*soak.normalise(), soak.wait(soak.ACTION_WAIT_FRAMES)]
        self.assertEqual(built({"repeat": 1, "steps": entries})["steps"],
                         [step for index, steps in enumerate(alone) for step in (between if index else []) + steps])
        reset = {"do": "request", "cmd": "editor.layout.reset", "args": {}}
        for entry, steps in zip(entries, alone):
            with self.subTest(entry=entry):
                self.assertNotIn(reset, steps)
                self.assertNotEqual(steps[-len(soak.close_menus()):], soak.close_menus())
        twice = built({"repeat": 1, "steps": [{"repeat": 2, "steps": [{"click": "toolbar:play"}]}]})["steps"]
        self.assertEqual(twice, [soak.click([984, 47]), soak.wait(5), *between, soak.click([984, 47]), soak.wait(5)])

    def test_no_entry_presses_moves_the_focus_or_scrolls_a_panel(self) -> None:
        # Literal names, so that a shorter FOCUS_KEYS fails: each as a key and as a chord's last key, with "at" and
        # without. Escape ends no chord (only a lone Escape comes from the rest point), and a wheel turns only over a
        # view: a panel's scroll, like a list's cursor, would outlast the layout's reset.
        focus = "presses or moves to whatever has the keyboard's focus"
        for name in ("enter", "space", "up", "down", "left", "right", "tab", "home", "end"):
            for entry in ({"key": name}, {"chord": ["shift", name]}, {"chord": ["ctrl", name], "at": "keys"}):
                with self.subTest(entry=entry), self.assertRaisesRegex(soak.UsageError, re.escape(focus)):
                    self.load({"steps": [entry]})
        for chord, reason in ((["shift", "escape"], "shift+escape ends in escape, which presses"),
                              (["ctrl", "shift", "escape"], "ctrl+shift+escape is a chord Windows takes itself")):
            for entry in ({"chord": chord}, {"chord": chord, "at": "keys"}):
                with self.subTest(entry=entry), self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                    self.load({"steps": [entry]})
        for at in ("inspector:fields", "inspector:fields#1", "hierarchy:rows#29", "assets:rows", "scene-view:tabs#2",
                   "keys", "toolbar:play"):
            with self.subTest(at=at), self.assertRaisesRegex(soak.UsageError, "a wheel turn goes only over a view"):
                self.load({"steps": [{"wheel": -10, "at": at}]})
        self.assertEqual(self.load({"steps": [{"wheel": -10, "at": "scene-view:view"}]})[0][0]["steps"],
                         [{"do": "wheel", "at": [920, 505], "notches": -10}, soak.wait(5)])

    def test_an_entry_nested_too_deep_is_refused_not_a_crash(self) -> None:
        # About 500 repeat groups load as JSON but would end the driver with a RecursionError in what recurses on an
        # entry (expand, entry_steps): the depth is measured first, without recursion. Literal bounds, so that a
        # larger constant fails: 10 groups, and 24 levels, the deepest entry (a drag to an offset point) in 10 groups.
        def nested(count: int, inner: str = '{"waitFrames": 1}') -> str:
            return '{"repeat": 1, "steps": [' * count + inner + "]}" * count
        reason = "an entry nests at most 10 repeat groups and 24 levels of values"
        for count in (11, 500):
            with self.subTest(count=count):
                self.path.write_text('{"steps": [' + nested(count) + "]}", encoding="utf-8")
                with self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                    soak.load_scenario(self.path, self.targets)
                self.path.write_text('{"format": %d, "made": {"by": "scenario", "entry": %s}, "steps": []}\n'
                                     % (soak.ACTIONS_FORMAT, nested(count)), encoding="utf-8")
                with self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                    soak.load_replay(self.path, self.targets)
        drag = '{"drag": ["inspector:scrub#2", {"target": "inspector:scrub#2", "offset": [40, 0]}]}'
        self.path.write_text('{"steps": [' + nested(10, drag) + "]}", encoding="utf-8")
        self.assertEqual(len(soak.load_scenario(self.path, self.targets)[0]), 1)
        # Values nested past 24 levels (an entry and 24 lists is 25), in the entry or put there by a variable.
        for levels in (24, 500):
            deep = "[" * levels + "]" * levels
            for text in ('{"steps": [{"click": ' + deep + "}]}",
                         '{"vars": {"deep": ' + deep + '}, "steps": [{"click": "${deep}"}]}'):
                with self.subTest(levels=levels, text=text[:40]):
                    self.path.write_text(text, encoding="utf-8")
                    with self.assertRaisesRegex(soak.UsageError, re.escape(f"{reason} (this one 0 and {levels + 1})")):
                        soak.load_scenario(self.path, self.targets)

    def test_a_tail_s_focus_is_a_list_of_areas(self) -> None:
        for focus in (None, 0, False, "hierarchy", [1], ["hierarchy", None], {"a": 1}):
            with self.subTest(focus=focus), \
                    self.assertRaisesRegex(soak.UsageError, "a tail's focus is a list of areas"):
                self.load({"steps": [], "tail": {"minutes": 1, "focus": focus}})
        self.assertEqual(self.load({"steps": [], "tail": {"minutes": 1, "focus": []}})[1], {"minutes": 1, "focus": []})

    def test_a_file_past_what_json_reads_is_refused_as_unreadable(self) -> None:
        # Python refuses an integer of 4,300 digits or more (ValueError) and nests only so deep (RecursionError).
        for name, text in (("digits", '{"steps": [{"waitFrames": ' + "9" * 5000 + "}]}"),
                           ("depth", "[" * 100000 + "]" * 100000)):
            with self.subTest(name):
                self.path.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(soak.UsageError, "cannot be read"):
                    soak.load_scenario(self.path, self.targets)
                with self.assertRaisesRegex(soak.UsageError, "cannot be read"):
                    soak.load_layout(self.path)
                with self.assertRaisesRegex(soak.UsageError, "cannot be read"):
                    soak.load_replay(self.path, self.targets)
        with self.assertRaisesRegex(soak.UsageError, "names no point"):
            self.load({"steps": [{"click": "hierarchy:rows#" + "1" * 5000}]})
        with self.assertRaisesRegex(soak.UsageError, "names no point"):
            self.load({"steps": [{"click": "hierarchy:rows#0000003"}]})


class OptionTests(SoakCase):
    def refused(self, *extra: str, arguments: list[str] | None = None) -> str:
        # Options accepted by mistake start a run that may never end on its own (--minutes nan): the guard's 40th
        # look stops it as someone's input would, so the case fails at once rather than hanging.
        with unittest.mock.patch("sys.stderr") as stderr:
            code = soak.main(arguments or self.arguments(*extra), FakeCapture(foreign_at=40), FakeClock())
        self.assertEqual(code, 2)
        return "".join(call.args[0] for call in stderr.write.call_args_list)

    def test_a_run_root_in_the_repository_is_refused(self) -> None:
        arguments = self.arguments()
        arguments[arguments.index("--run-root") + 1] = str(shots.ROOT / "build" / "soak-root")
        self.assertIn("holds or lies in", self.refused(arguments=arguments))

    def test_a_run_root_in_the_project_is_refused(self) -> None:
        arguments = self.arguments()
        arguments[arguments.index("--run-root") + 1] = str(self.project / "root")
        self.assertIn("holds or lies in", self.refused(arguments=arguments))

    def test_a_report_folder_in_the_run_root_is_refused(self) -> None:
        arguments = self.arguments()
        arguments[arguments.index("--out") + 1] = str(self.root / "out")
        self.assertIn("overlap", self.refused(arguments=arguments))

    def test_a_report_folder_that_holds_something_is_refused(self) -> None:
        self.out.mkdir()
        (self.out / "old.txt").write_text("x", encoding="utf-8")
        self.assertIn("is not empty", self.refused())

    def test_options_that_do_not_go_together_are_refused(self) -> None:
        replay = self.replay([wait_action()])
        self.assertIn("without --focus", self.refused("--replay", str(replay), "--focus", "hierarchy"))
        scenario = pathlib.Path(self.folder.name) / "s.json"
        scenario.write_text('{"steps": []}', encoding="utf-8")
        self.assertIn("do not go together", self.refused("--scenario", str(scenario), "--focus", "hierarchy"))

    def test_an_unknown_focus_is_refused_before_the_editor_starts(self) -> None:
        self.assertIn("no such area", self.refused("--focus", "hierarchy,nowhere"))
        self.assertFalse(self.record.exists())

    def test_a_folder_without_a_project_is_refused(self) -> None:
        (self.project / "project.cnjr").unlink()
        self.assertIn("holds no unique .cnjr file", self.refused())

    def test_a_replay_file_with_a_line_that_is_no_action_is_refused(self) -> None:
        path = pathlib.Path(self.folder.name) / "bad.jsonl"
        for text in ('[1, 2]\n', '{"steps": {"do": "poke"}}\n', '{"steps": [], "launch": true}\n'):
            path.write_text(text, encoding="utf-8")
            self.assertIn("a line is an action of actions.jsonl", self.refused("--replay", str(path)))

    def test_a_replay_runs_only_actions_the_driver_builds_again(self) -> None:
        click = click_action()
        picked = soak.Picker(map_targets(), 7).next()
        other = {**picked, "made": {**picked["made"], "seed": 8}}
        self.assertNotEqual(soak.Picker(map_targets(), 8).next()["steps"], picked["steps"])
        quit_steps = [soak.click([26, 13]), soak.click([40, 267])]
        cases = {"no made": ({"target": "t", "area": "a", "steps": quit_steps}, "no \"made\" says how the driver"),
                 "made by hand": ({**click, "made": {"by": "hand"}}, "no \"made\" says how the driver"),
                 "steps edited": ({**click, "steps": quit_steps}, "its steps are not those the driver builds"),
                 "a step added": ({**click, "steps": click["steps"] + quit_steps}, "its steps are not those"),
                 "another seed's steps": (other, "its steps are not those the driver builds"),
                 "a point moved": ({**picked, "steps": [{**picked["steps"][0], "at": [40, 267]}, *picked["steps"][1:]]},
                                   "its steps are not those the driver builds"),
                 "an avoided item": ({**click, "made": {"by": "scenario", "entry": {"click": "menu:File/Quit"}}},
                                     "is an item the map avoids"),
                 "a raw point": ({**click, "made": {"by": "scenario", "entry": {"click": [316, 13]}}},
                                 "a scenario names every point it reaches"),
                 "Enter": ({**click, "made": {"by": "scenario", "entry": {"key": "enter"}}},
                           "whatever has the keyboard's focus"),
                 "a cut": ({**click, "made": {"by": "scenario", "entry": {"chord": ["ctrl", "x"]}}},
                           "ctrl+x copies, cuts or pastes"),
                 "a request off the list": ({**click, "made": {"by": "scenario", "entry": {"cmd": "project.open"}}},
                                            "no request a soak sends"),
                 "a picker's index below 0": ({**picked, "made": {**picked["made"], "index": -1}},
                                              "a picker's action is made of"),
                 "a picker's index past the bound": (
                     {**picked, "made": {**picked["made"], "index": soak.MAX_REPLAY_INDEX + 1}},
                     "a picker's action is made of"),
                 "a picker's focus nowhere": ({**picked, "made": {**picked["made"], "focus": ["nowhere"]}},
                                              "--focus nowhere: no such area")}
        self.assertEqual(picked["steps"][0], soak.click([100, 259]))  # what "a point moved" moves
        # Lines an older driver wrote ran their steps otherwise (close_menus alone after each action, no frame before
        # an Escape): format 1, which a line without "format" is.
        old = dict(click)
        for name, line, reason in (("format 1", {**old, "format": 1}, "its format is 1, not 2"),
                                   ("format '2'", {**old, "format": "2"}, "its format is '2', not 2")):
            with self.subTest(name):
                self.assertIn(reason, self.refused("--replay", str(self.replay([line]))))
        unmarked = pathlib.Path(self.folder.name) / "unmarked.jsonl"
        unmarked.write_text(json.dumps(old) + "\n", encoding="utf-8")
        self.assertIn("its format is 1, not 2", self.refused("--replay", str(unmarked)))
        # Two steps of one picker line swapped: the same steps, in another order.
        picker = soak.Picker(map_targets(), 7)
        mixed = next(action for action in (picker.next() for _ in range(200))
                     if len(action["steps"]) > 2 and action["steps"][0] != action["steps"][2])
        swapped = {**mixed, "steps": [mixed["steps"][2], mixed["steps"][1], mixed["steps"][0], *mixed["steps"][3:]]}
        lines = [*(soak.Picker(map_targets(), 7).next() for _ in range(mixed["made"]["index"])), swapped]
        self.assertIn("its steps are not those the driver builds", self.refused("--replay", str(self.replay(lines))))
        for name, (line, reason) in cases.items():
            with self.subTest(name):
                self.assertIn(reason, self.refused("--replay", str(self.replay([line]))))
        # A line replayed under a map measured since: one point of its target moved, its steps are refused.
        layout = json.loads(soak.LAYOUT_FILE.read_text(encoding="utf-8"))
        rows = next(target for target in layout["targets"] if target["name"] == "hierarchy:rows")
        rows["at"] = [rows["at"][0] + 1, rows["at"][1]]
        moved = pathlib.Path(self.folder.name) / "moved.json"
        moved.write_text(json.dumps(layout), encoding="utf-8")
        self.assertIn("its steps are not those the driver builds",
                      self.refused(arguments=[*self.arguments("--replay", str(self.replay([picked]))), "--layout",
                                              str(moved)]))
        self.assertFalse(self.record.exists())

    def test_minutes_that_are_no_number_above_0_or_pictures_too_often_are_refused(self) -> None:
        # nan compares false with every number: --minutes nan would never end the run.
        for minutes in ("0", "-1", "nan", "inf"):
            with self.subTest(minutes):
                self.assertIn("--minutes must be a number above 0", self.refused("--minutes", minutes))
        for minutes in ("0", "-1", "0.5", "nan", "inf"):
            with self.subTest(picture=minutes):
                self.assertIn(f"--picture-minutes must be a number from {soak.MIN_PICTURE_MINUTES:g} up",
                              self.refused("--picture-minutes", minutes))
        scenario = pathlib.Path(self.folder.name) / "s.json"
        scenario.write_text('{"steps": [], "tail": {"minutes": NaN}}', encoding="utf-8")
        self.assertIn("with M a number above 0", self.refused("--scenario", str(scenario)))


class RunTests(SoakCase):
    def test_replaying_an_orbit_holds_alt_for_only_the_left_drag(self) -> None:
        picker = soak.Picker(map_targets(), 10, ["scene-view"])
        action = next(item for item in (picker.next() for _ in range(100))
                      if item["target"] == "scene-view:view" and item["steps"][0]["do"] == "drag")
        step, = action["steps"]
        self.assertIs(step["alt"], True)
        self.assertEqual(step["button"], "left")
        self.assertEqual(soak.step_problem(step), "")
        self.assertTrue(soak.step_problem({**step, "button": "right"}))
        self.assertTrue(soak.step_problem({**step, "alt": "ctrl"}))
        self.assertEqual(self.run_soak("--replay", str(self.replay([action]))), 0)
        given = self.capture.given
        first = given.index(("press", "alt"))
        last = given.index(("release", "alt"))
        self.assertEqual(given[first - 1], ("move", *step["from"]))
        self.assertEqual(given[first + 1], ("press", "left"))
        self.assertEqual(given[last - 2:last], [("move", *step["to"]), ("release", "left")])
        self.assertEqual(self.capture.let_go, 0)

    def test_an_interrupted_orbit_releases_alt_even_when_the_mouse_press_did_not_go(self) -> None:
        options = unittest.mock.Mock(minutes=1, stop_at=None, picture_minutes=1)
        for before_left in (True, False):
            with self.subTest(before_left=before_left):
                capture = FakeCapture(trip_held="ctrl+c" if before_left else "")
                run = soak.Soak(options, capture, [], None, None, map_targets(), self.out)
                self.addCleanup(run.actions_file.close)
                run.pointer = capture.pointer("window")
                run.session = unittest.mock.Mock()
                run.session.wait_frames.side_effect = [None, KeyboardInterrupt]
                with self.assertRaises(KeyboardInterrupt):
                    run.press({"do": "drag", "from": [400, 300], "to": [420, 300], "button": "left", "alt": True})
                self.assertEqual(run.pointer.held, [])
                self.assertEqual(capture.given.count(("let_go", "alt")), 1)
                self.assertEqual(capture.given.count(("let_go", "left")), 0 if before_left else 1)

    def test_a_replay_gives_its_steps_to_the_editor_and_writes_the_report(self) -> None:
        actions = [built({"click": "toolbar:play"}, "t"), built({"chord": ["ctrl", "z"], "at": "keys"}, "t"),
                   built({"repeat": 1, "steps": [{"wheel": 2, "at": "scene-view:view"},
                                                 {"text": "Rock", "into": "hierarchy:search"},
                                                 {"drag": ["scene-view:gizmo",
                                                           {"target": "scene-view:gizmo", "offset": [100, 0]}],
                                                  "button": "right"}]}, "u")]
        code = self.run_soak("--replay", str(self.replay(actions)))
        self.assertEqual(code, 0)
        given = self.capture.given
        self.assertEqual(given[:4], [("park",), ("move", 984, 47), ("press", "left"), ("release", "left")])
        self.assertIn(("chord", "ctrl", "z"), given)
        self.assertIn(("wheel", 2), given)
        self.assertIn(("type", "Rock"), given)
        self.assertIn(("key", "enter"), given)
        self.assertIn(("press", "right"), given)
        logged = [json.loads(line) for line in (self.out / "actions.jsonl").read_text(encoding="utf-8").splitlines()]
        self.assertEqual([{key: entry[key] for key in ("target", "area", "made", "steps")} for entry in logged],
                         actions)
        self.assertEqual([entry["format"] for entry in logged], [soak.ACTIONS_FORMAT] * len(actions))
        self.assertEqual(len(soak.load_replay(self.out / "actions.jsonl", map_targets())), len(actions))
        self.assertEqual({entry["launch"] for entry in logged}, {1})
        report = self.report()
        self.assertIn("seed: 7", report)
        self.assertIn("3 action(s) in 1 launch(es); its listed actions ran out", report)
        self.assertIn("| t | 2 |", report)
        self.assertIn("## Incidents\n\nNone.", report)
        self.assertIn("its listed actions ran out; 3 actions, 0 incident(s)", self.printed.getvalue())

    def test_the_editor_works_on_the_run_root_s_copy_and_the_project_is_left_as_it_was(self) -> None:
        before = sorted(path.relative_to(self.project).as_posix() for path in self.project.rglob("*"))
        self.run_soak("--replay", str(self.replay([wait_action()])))
        start = self.recorded()[0]
        project = start["arguments"][start["arguments"].index("--project") + 1]
        self.assertEqual(pathlib.Path(project), self.root.absolute() / "tiny")
        self.assertEqual(pathlib.Path(start["folder"]), self.root.absolute() / shots.TOOL_FOLDER)
        self.assertEqual(sorted(path.relative_to(self.project).as_posix() for path in self.project.rglob("*")), before)
        self.assertFalse(self.root.exists())  # emptied and removed when the run ended

    def test_every_launch_resets_the_layout_and_ends_by_quitting_without_saving(self) -> None:
        self.run_soak("--replay", str(self.replay([wait_action()])))
        commands = [entry for entry in self.recorded() if "cmd" in entry]
        self.assertIn({"cmd": "editor.layout.reset", "args": {}}, commands[:3])
        self.assertEqual(commands[-1], {"cmd": "editor.quit", "args": {"discard": True}})

    def test_a_refused_reset_is_an_incident_that_ends_the_run(self) -> None:
        # At the launch (the 1st reset) and after the first action (the 2nd, its normalise): either way the map's points
        # may name other widgets, so the run ends there, its editor started once and no later action run.
        for refused, acted in ((1, 0), (2, 1)):
            with self.subTest(refused=refused):
                self.setUp()
                capture = FakeCapture()
                code = self.run_soak("--replay", str(self.replay([click_action(), wait_action(), wait_action()])),
                                     capture=capture, FAKE_SOAK_REFUSE_RESET=str(refused))
                self.assertEqual(code, 1)
                report = self.report()
                self.assertIn("an incident ended it: the editor refused editor.layout.reset (NOT_AVAILABLE: no layout "
                              "to reset)", report)
                self.assertIn("-reset", report)
                self.assertEqual(capture.attached, 1)
                lines = (self.out / "actions.jsonl").read_text(encoding="utf-8").splitlines()
                self.assertEqual(len(lines), acted)

    def test_a_random_run_ends_at_its_time(self) -> None:
        code = self.run_soak("--minutes", "1", "--focus", "keys,toolbar")
        self.assertEqual(code, 0)
        self.assertIn("its 1 minutes ran out", self.report())
        targets = {json.loads(line)["target"] for line in (self.out / "actions.jsonl").read_text().splitlines()}
        self.assertTrue(targets <= {"keys", "toolbar:tools", "toolbar:snap", "toolbar:play", "toolbar:layout"})

    def test_the_stop_file_ends_the_run_with_its_report(self) -> None:
        capture = FakeCapture(stop_at=30, stop_file=self.out / soak.STOP_FILE)
        code = self.run_soak("--minutes", "600", capture=capture)
        self.assertEqual(code, 0)
        self.assertIn("the STOP file in the output folder stopped it", self.report())

    def test_someone_s_input_stops_the_run_lets_go_and_still_writes_the_report(self) -> None:
        capture = FakeCapture(foreign_at=25)
        code = self.run_soak("--minutes", "600", capture=capture)
        self.assertEqual(code, 1)
        self.assertIn("a guard stopped it: someone used the mouse or the keyboard", self.report())
        self.assertEqual(capture.left, 1)
        self.assertEqual(self.recorded()[-1]["cmd"], "editor.quit")
        self.assertFalse(self.root.exists())

    def test_the_stop_file_is_seen_before_the_editor_starts_again(self) -> None:
        # The first editor quits as it starts, after the stop file came: no second one starts.
        capture = FakeCapture(stop_on_attach=True, stop_file=self.out / soak.STOP_FILE)
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 3)), capture=capture, FAKE_SOAK_QUIT_AT="2")
        self.assertEqual(code, 1)
        self.assertEqual(capture.attached, 1)
        self.assertIn("the STOP file in the output folder stopped it", self.report())

    def test_stop_at_ends_the_run_before_its_minutes(self) -> None:
        # The stop file comes late, so a run --stop-at fails to end fails the case instead of running on.
        backstop = FakeCapture(stop_at=3000, stop_file=self.out / soak.STOP_FILE)
        with unittest.mock.patch.object(soak, "seconds_until", return_value=120.0):
            code = self.run_soak("--minutes", "600", "--focus", "keys", "--stop-at", "06:00", capture=backstop)
        self.assertEqual(code, 0)
        self.assertIn("it reached --stop-at 06:00", self.report())

    def test_stop_at_alone_is_the_run_s_only_end(self) -> None:
        # Without --minutes the default hour does not end a run that --stop-at ends two hours on.
        backstop = FakeCapture(stop_at=3000, stop_file=self.out / soak.STOP_FILE)
        with unittest.mock.patch.object(soak, "seconds_until", return_value=7200.0):
            code = self.run_soak("--focus", "keys", "--stop-at", "06:00", capture=backstop, clock=FakeClock(30.0))
        self.assertEqual(code, 0)
        self.assertIn("it reached --stop-at 06:00", self.report())
        self.assertNotIn("minutes ran out", self.report())

    def test_ctrl_c_stops_the_run_and_still_writes_the_report(self) -> None:
        capture = FakeCapture(keyboard_at=25)
        code = self.run_soak("--minutes", "600", capture=capture)
        self.assertEqual(code, 1)
        self.assertIn("Ctrl+C stopped it", self.report())
        self.assertFalse(self.root.exists())

    def test_a_guard_s_stop_in_the_start_the_counts_or_a_picture_stops_the_run(self) -> None:
        # Interrupted is a CaptureError: each place that takes a CaptureError for an incident lets it through.
        for method, arguments in (("attach", ()), ("metrics", ()), ("capture", ("--picture-minutes", "1"))):
            with self.subTest(method):
                self.out = pathlib.Path(self.folder.name) / f"out-{method}"
                self.record = pathlib.Path(self.folder.name) / f"record-{method}.jsonl"  # attach waits for its own
                self.environment["FAKE_SOAK_RECORD"] = str(self.record)
                capture = FakeCapture(interrupt_in=method)
                code = self.run_soak("--minutes", "600", "--focus", "keys", *arguments, capture=capture)
                self.assertEqual(code, 1)
                self.assertIn(f"a guard stopped it: another window came to the front during {method}", self.report())
                self.assertEqual(capture.attached, 1)
                self.assertFalse(self.root.exists())

    def test_a_guard_s_stop_while_a_button_is_held_lets_go_and_nothing_presses_after(self) -> None:
        capture = FakeCapture(trip_held="guard")
        click = click_action()
        held = []  # the buttons held as the run looks whether the editor ended, which waits up to GONE_SECONDS
        real = soak.Soak.ended_under_guard

        def ended_under_guard(run) -> bool:
            held.append(list(run.pointer.held))
            return real(run)
        with unittest.mock.patch.object(soak.Soak, "ended_under_guard", ended_under_guard):
            code = self.run_soak("--replay", str(self.replay([click, click])), capture=capture)
        self.assertEqual(held, [[]])
        self.assertEqual(code, 1)
        self.assertIn("a guard stopped it: the pointer was moved", self.report())
        self.assertEqual(capture.let_go, 1)
        given = capture.given
        self.assertEqual(given.count(("press", "left")), 1)
        self.assertGreater(given.index(("let_go", "left")), given.index(("press", "left")))

    def test_ctrl_c_while_a_button_is_held_lets_go(self) -> None:
        capture = FakeCapture(trip_held="ctrl+c")
        click = click_action()
        code = self.run_soak("--replay", str(self.replay([click])), capture=capture)
        self.assertEqual(code, 1)
        self.assertIn("Ctrl+C stopped it", self.report())
        self.assertEqual(capture.let_go, 1)

    def test_an_editor_s_end_a_guard_saw_first_is_a_crash_and_the_run_goes_on(self) -> None:
        capture = FakeCapture(front_trip_at=6, gone=("window-1",))
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 3)), capture=capture)
        self.assertEqual(code, 1)
        self.assertEqual(capture.attached, 2)
        self.assertIn("crash: the editor ended, which a guard saw first: another window came to the front",
                      self.report())
        self.assertIn("its listed actions ran out", self.report())
        self.assertFalse(list((self.out / "pictures").glob("*incident-*")))  # no picture of a crashed editor

    def test_someone_s_input_as_the_editor_ends_is_a_guard_s_stop_not_a_crash(self) -> None:
        # The user who took over must not be met by a new editor grabbing the pointer again.
        capture = FakeCapture(foreign_at=1, gone=("window-1",))
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 3)), capture=capture)
        self.assertEqual(code, 1)
        self.assertEqual(capture.attached, 1)
        self.assertIn("a guard stopped it: someone used the mouse or the keyboard", self.report())
        self.assertIn("## Incidents\n\nNone.", self.report())

    def test_a_quit_editor_is_an_incident_and_starts_again(self) -> None:
        once = pathlib.Path(self.folder.name) / "once"
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 3)), FAKE_SOAK_QUIT_AT="5",
                             FAKE_SOAK_ONCE=str(once))
        self.assertEqual(code, 1)
        self.assertEqual(self.capture.attached, 2)
        report = self.report()
        self.assertIn("1. 0:", report)
        self.assertIn("crash: the editor quit (exit code", report)
        evidence = self.out / "incidents" / "1-crash"
        self.assertTrue((evidence / "actions.jsonl").read_text(encoding="utf-8"))
        self.assertFalse(list((self.out / "pictures").glob("*incident-*")))  # its window may still show: no picture
        self.assertTrue((self.out / "logs" / "editor-1.log").is_file())
        self.assertTrue((self.out / "logs" / "editor-2.log").is_file())

    def test_an_editor_that_stops_answering_is_a_hang_with_a_picture(self) -> None:
        self.quick_hangs()
        once = pathlib.Path(self.folder.name) / "once"
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 2)), FAKE_SOAK_HANG_AT="5",
                             FAKE_SOAK_ONCE=str(once))
        self.assertEqual(code, 1)
        self.assertIn("hang: request", self.report())
        self.assertTrue(list((self.out / "pictures").glob("*incident-1.png")))
        self.assertTrue((self.out / "incidents" / "1-hang" / "log-tail.txt").is_file())

    def test_a_window_windows_takes_for_hung_gets_no_picture(self) -> None:
        self.quick_hangs()
        once = pathlib.Path(self.folder.name) / "once"
        capture = FakeCapture(hung=("window-1",))
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 2)), capture=capture,
                             FAKE_SOAK_HANG_AT="5", FAKE_SOAK_ONCE=str(once))
        self.assertEqual(code, 1)
        self.assertIn("hang: request", self.report())
        self.assertFalse(list((self.out / "pictures").glob("*incident-1.png")))

    def test_no_frame_while_a_button_is_held_is_an_incident_that_lets_go_first(self) -> None:
        # Requests 1 to 3 start the editor; the click's hover frame is the 4th, its held frames the 5th. The held
        # frames' bound is a second here and the watchdog's a minute, so the incident must come from the first.
        self.quick_quit()
        for module, name, value in ((shots, "HELD_WAIT_SECONDS", 1), (soak, "WATCHDOG_SECONDS", 60.0)):
            patch = unittest.mock.patch.object(module, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        once = pathlib.Path(self.folder.name) / "once"
        click = click_action()
        started = time.monotonic()
        code = self.run_soak("--replay", str(self.replay([click, wait_action()])), FAKE_SOAK_HANG_AT="5",
                             FAKE_SOAK_ONCE=str(once))
        self.assertLess(time.monotonic() - started, 30)
        self.assertEqual(code, 1)
        self.assertIn("hold: the editor drew no frame for 1 seconds while a button was held", self.report())
        given = self.capture.given
        self.assertLess(given.index(("let_go", "left")), given.index(("picture", "window-1")))
        self.assertEqual(self.capture.attached, 2)

    def test_the_hover_frame_s_wait_is_guarded_and_bounded(self) -> None:
        # The editor stops answering at the hover frame (its 4th request) and someone moves the mouse then: the run
        # stops at once, not after the watchdog's minute nor a request's default wait.
        self.quick_quit()
        patch = unittest.mock.patch.object(soak, "WATCHDOG_SECONDS", 60.0)
        patch.start()
        self.addCleanup(patch.stop)
        capture = FakeCapture(foreign_on_move=True)
        click = click_action()
        started = time.monotonic()
        code = self.run_soak("--replay", str(self.replay([click])), capture=capture, FAKE_SOAK_HANG_AT="4")
        self.assertLess(time.monotonic() - started, 30)
        self.assertEqual(code, 1)
        self.assertIn("a guard stopped it: someone used the mouse", self.report())
        self.assertNotIn(("press", "left"), capture.given)
        # The guard ended the hover's wait in the editor it hung in: no crash, no second start (the stand-in's own
        # exit at HANG_SECONDS would make one).
        self.assertEqual(capture.attached, 1)
        self.assertIn("## Incidents\n\nNone.", self.report())

    def test_the_rest_frame_s_wait_is_guarded(self) -> None:
        # The same before an Escape: the editor stops answering at the frame drawn with the pointer at the rest point
        # (its 4th request), and the move there was someone's: the run stops at once, before the Escape.
        self.quick_quit()
        patch = unittest.mock.patch.object(soak, "WATCHDOG_SECONDS", 60.0)
        patch.start()
        self.addCleanup(patch.stop)
        capture = FakeCapture(foreign_on_move=True)
        started = time.monotonic()
        code = self.run_soak("--replay", str(self.replay([built({"key": "escape"}, "t")])), capture=capture,
                             FAKE_SOAK_HANG_AT="4")
        self.assertLess(time.monotonic() - started, 30)
        self.assertEqual(code, 1)
        self.assertIn("a guard stopped it: someone used the mouse", self.report())
        self.assertNotIn(("key", "escape"), capture.given)
        self.assertEqual(capture.attached, 1)
        self.assertIn("## Incidents\n\nNone.", self.report())

    def test_the_hover_frame_s_wait_ends_at_the_watchdog(self) -> None:
        # The editor stops answering at the hover frame (its 4th request) and nobody touches the mouse: the wait ends
        # after WATCHDOG_SECONDS as a hang, not after the held frames' bound (a minute here). Someone's input after 20
        # seconds is the case's backstop: a wait without its bound fails the case instead of hanging it.
        self.quick_quit()
        for module, name, value in ((soak, "WATCHDOG_SECONDS", 1.0), (shots, "HELD_WAIT_SECONDS", 60)):
            patch = unittest.mock.patch.object(module, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        once = pathlib.Path(self.folder.name) / "once"
        capture = FakeCapture(foreign_after=20.0)
        started = time.monotonic()
        code = self.run_soak("--replay", str(self.replay([click_action()])), capture=capture, FAKE_SOAK_HANG_AT="4",
                             FAKE_SOAK_ONCE=str(once))
        self.assertLess(time.monotonic() - started, 15)
        self.assertEqual(code, 1)
        self.assertIn("hang: request", self.report())
        self.assertNotIn(("press", "left"), capture.given)

    def test_every_action_ends_normalised_and_every_escape_comes_a_frame_after_the_rest_point(self) -> None:
        # A scenario opens File, floats the Themes panel and brings a tab forward, then its tail runs: every action,
        # a scenario's and the picker's, ends with the rest point, two Escapes and the layout's reset, which gets at
        # least the editor's 8 frames of tab settling before the next action. The editor draws a frame with the
        # pointer at the rest point before every Escape, since a posted key reaches it before a move it has not yet
        # seen: the timeline holds the inputs and the requests in the order the driver gave them.
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        scenario.write_text(json.dumps({"steps": [{"open": "menu:File"}, {"click": "menu:Window/Themes"},
                                                  {"click": "scene-view:tabs#2"}],
                                        "tail": {"minutes": 1, "focus": ["scene-view", "toolbar", "menu"]}}),
                            encoding="utf-8")
        capture = FakeCapture()
        requested = shots.EditorSession.request

        def request(session, payload: dict, *arguments, **options) -> dict:
            capture.given.append(("request", payload["cmd"], payload["args"].get("frames")))
            return requested(session, payload, *arguments, **options)
        portions = []
        acted = soak.Soak.act

        def act(run, action: dict) -> None:
            start = len(run.capture.given)
            acted(run, action)
            portions.append(run.capture.given[start:])
        with unittest.mock.patch.object(soak.Soak, "act", act), \
                unittest.mock.patch.object(shots.EditorSession, "request", request):
            code = self.run_soak("--scenario", str(scenario), capture=capture)
        self.assertEqual(code, 0)
        rest, escape = ("move", *soak.REST_POINT), ("key", "escape")
        self.assertGreater(len(portions), 5)
        for portion in portions:
            inputs = [index for index, entry in enumerate(portion) if entry[0] != "request"]
            resets = [index for index, entry in enumerate(portion) if entry[:2] == ("request", "editor.layout.reset")]
            self.assertEqual([portion[index] for index in inputs[-4:]], [rest, escape, rest, escape], portion)
            self.assertEqual(len(resets), 1, portion)
            self.assertGreater(resets[0], inputs[-1], portion)
            settled = sum(entry[2] for entry in portion[resets[0]:] if entry[1] == "editor.wait_frames")
            self.assertGreaterEqual(settled, max(8, soak.ACTION_WAIT_FRAMES), portion)
        given = capture.given
        escapes = [index for index, entry in enumerate(given) if entry == escape]
        self.assertGreater(len(escapes), 2 * len(portions))
        for index in escapes:
            self.assertEqual(given[index - 2], rest, given[index - 3:index + 1])
            self.assertEqual(given[index - 1][:2], ("request", "editor.wait_frames"), given[index - 3:index + 1])
            self.assertGreaterEqual(given[index - 1][2], 1)

    def test_a_dialog_of_the_editor_s_own_goes_before_the_next_step(self) -> None:
        # It comes right before the click (at the click's look for a stop: the second after the picture, the first
        # being before the wait that spaces the group's entries) and needs two Escapes, DIALOG_ESCAPE_SECONDS apart:
        # the click waits until it went.
        capture = FakeCapture(dialog_escapes=2)
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        steps = [{"repeat": 1, "steps": [{"shot": "before"}, {"click": "toolbar:play"}]}]
        scenario.write_text(json.dumps({"steps": steps}), encoding="utf-8")
        real = soak.Soak.stop_reason

        looks = []

        def stop_reason(run) -> str:
            looks.extend([1] if capture.pictured else [])
            capture.dialog_now = capture.dialog_now or len(looks) == 2
            return real(run)
        with unittest.mock.patch.object(soak.Soak, "stop_reason", stop_reason):
            code = self.run_soak("--scenario", str(scenario), capture=capture)
        self.assertEqual(code, 0)
        self.assertEqual(capture.dismissed, 2)
        self.assertIn(("press", "left"), capture.given)
        self.assertEqual(capture.under_dialog, 0)

    def test_a_dialog_while_a_button_is_held_is_an_incident_that_lets_go(self) -> None:
        capture = FakeCapture(dialog_while_held=True)
        click = click_action()
        code = self.run_soak("--replay", str(self.replay([click])), capture=capture)
        self.assertEqual(code, 1)
        self.assertIn("dialog: a dialog window of the editor's own came to the front while a button was held",
                      self.report())
        self.assertEqual(capture.let_go, 1)

    def test_pictures_taken_in_the_same_second_keep_both_files(self) -> None:
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        scenario.write_text(json.dumps({"steps": [{"shot": "same"}, {"shot": "same"}]}), encoding="utf-8")
        code = self.run_soak("--scenario", str(scenario), clock=FakeClock(0.0))
        self.assertEqual(code, 0)
        names = sorted(path.name for path in (self.out / "pictures").glob("*same.png"))
        self.assertEqual([name[:5] for name in names], ["0001-", "0002-"])

    def test_a_long_action_stops_between_its_steps(self) -> None:
        # A repeat inside a repeat is one action of many steps (its 200 waits, normalised and ACTION_WAIT_FRAMES
        # apart): the stop file is looked for before each of them.
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        steps = [{"repeat": 1, "steps": [{"repeat": 200, "steps": [{"waitFrames": 1}]}]}]
        count = len(built(steps[0])["steps"])
        self.assertEqual(count, 200 + 199 * (len(soak.normalise()) + 1))
        scenario.write_text(json.dumps({"steps": steps}), encoding="utf-8")
        capture = FakeCapture(stop_at=20, stop_file=self.out / soak.STOP_FILE)
        code = self.run_soak("--scenario", str(scenario), capture=capture)
        self.assertEqual(code, 0)
        report = self.report()
        self.assertIn("the STOP file in the output folder stopped it", report)
        self.assertRegex(report, rf"action 1 stopped after \d+ of its {count} steps")
        waits = [entry for entry in self.recorded() if entry.get("cmd") == "editor.wait_frames"
                 and entry["args"].get("frames") == 1]
        self.assertLess(len(waits), 100)

    def test_incidents_end_the_run_at_the_cap(self) -> None:
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 20)), FAKE_SOAK_QUIT_AT="4")
        self.assertEqual(code, 1)
        self.assertEqual(len(list((self.out / "incidents").iterdir())), soak.INCIDENT_CAP)
        self.assertIn(f"too many incidents ({soak.INCIDENT_CAP})", self.report())
        # Each incident keeps its own editor's actions: the one each started editor ran, of its launch.
        for number in range(1, soak.INCIDENT_CAP + 1):
            kept = (self.out / "incidents" / f"{number}-crash" / "actions.jsonl").read_text(encoding="utf-8")
            self.assertEqual([json.loads(line)["launch"] for line in kept.splitlines()], [number])

    def test_a_replay_starts_the_editor_again_where_its_run_did(self) -> None:
        actions = [{**wait_action(), "launch": 1}, {**wait_action(), "launch": 1}, {**wait_action(), "launch": 2}]
        code = self.run_soak("--replay", str(self.replay(actions)))
        self.assertEqual(code, 0)
        self.assertEqual(self.capture.attached, 2)
        logged = [json.loads(line) for line in (self.out / "actions.jsonl").read_text(encoding="utf-8").splitlines()]
        self.assertEqual([entry["launch"] for entry in logged], [1, 1, 2])
        self.assertIn("the replayed run started its editor again here", self.report())

    def test_a_dialog_of_the_editor_s_own_gets_escape_and_a_note(self) -> None:
        capture = FakeCapture(dialog_at=12, dialog_escapes=1)
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 4)), capture=capture)
        self.assertEqual(code, 0)
        self.assertEqual(capture.dismissed, 1)
        self.assertIn("a dialog window of the editor's own came to the front: Escape", self.report())

    def test_the_guard_sends_nothing_while_a_request_waits_for_its_answer(self) -> None:
        # A request sent from the guard, which runs inside another request's wait, could read and drop that one's
        # answer (EditorSession.request keeps only its own).
        nested, waiting = [], []
        real = shots.EditorSession.request

        def request(session, message: dict, *arguments, **options) -> dict:
            if waiting:
                nested.append((waiting[-1], message["cmd"]))
            waiting.append(message["cmd"])
            try:
                return real(session, message, *arguments, **options)
            finally:
                waiting.pop()
        capture = FakeCapture(dialog_at=12, dialog_escapes=2)
        with unittest.mock.patch.object(shots.EditorSession, "request", request):
            code = self.run_soak("--replay", str(self.replay([wait_action()] * 4)), capture=capture)
        self.assertEqual(code, 0)
        self.assertEqual(capture.dismissed, 2)
        self.assertEqual(nested, [])

    def test_a_dialog_that_stays_is_an_incident(self) -> None:
        capture = FakeCapture(dialog_at=12, dialog_escapes=soak.DIALOG_ATTEMPTS + 1)
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 4)), capture=capture)
        self.assertEqual(code, 1)
        self.assertIn(f"dialog: a dialog window of the editor's own stayed after {soak.DIALOG_ATTEMPTS}", self.report())

    def test_metrics_frames_and_pictures_are_kept_and_summed_up(self) -> None:
        log = "10:00:00.000 [WARN ] [editor] slow|10:00:00.001 [ERROR] [assets] broken|10:00:00.002 [INFO ] [x] y"
        code = self.run_soak("--minutes", "3", "--focus", "keys", "--picture-minutes", "1", FAKE_SOAK_LOG=log)
        self.assertEqual(code, 0)
        with (self.out / "metrics.csv").open(encoding="utf-8") as file:
            rows = list(csv.DictReader(file))
        self.assertGreater(len(rows), 3)
        self.assertEqual(list(rows[0])[0], "seconds")
        self.assertEqual(rows[-1]["errors"], "1")
        frames = (self.out / "frames.csv").read_text(encoding="utf-8").splitlines()
        self.assertEqual(frames[0], "seconds,cpuMs")
        self.assertGreater(len(frames), 3)
        # Each row's live entities are the last action's profiler.frame_stats': one answer after each action, the
        # stand-in counting 91 at the first.
        self.assertEqual([int(row["entities"]) for row in rows], [90 + int(row["actions"]) for row in rows])
        report = self.report()
        self.assertIn("- Private bytes: start 201 MB", report)
        self.assertRegex(report, r"Private bytes slope over the last launch: \+[0-9.]+ MB/h \(FLAGGED")
        self.assertIn(f"- Live entities: start {rows[0]['entities']}, end {rows[-1]['entities']}, peak "
                      f"{rows[-1]['entities']}", report)
        self.assertIn("- Handles: start 401", report)
        self.assertIn("| 0-10 |", report)
        self.assertIn("- Warnings: 1; errors: 1", report)
        self.assertIn("[ERROR] [assets] broken", report)
        self.assertTrue(list((self.out / "pictures").glob("*periodic.png")))

    def test_a_live_entity_count_that_is_no_count_is_left_out(self) -> None:
        for value in ("true", "-1", '"5"', "2.5", "null", "omit"):
            with self.subTest(entityCount=value):
                self.setUp()
                code = self.run_soak("--replay", str(self.replay([wait_action()] * 2)), FAKE_SOAK_ENTITY_COUNT=value)
                self.assertEqual(code, 0)
                with (self.out / "metrics.csv").open(encoding="utf-8") as file:
                    rows = list(csv.DictReader(file))
                self.assertTrue(rows)
                self.assertNotIn("entities", rows[0])
                self.assertNotIn("Live entities", self.report())
        self.setUp()
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 2)), FAKE_SOAK_ENTITY_COUNT="0")
        self.assertEqual(code, 0)
        self.assertIn("- Live entities: start 0, end 0, peak 0", self.report())

    def test_a_scenario_runs_its_steps_then_its_tail(self) -> None:
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        steps = [{"click": "toolbar:play"}, {"repeat": 2, "steps": [{"shot": "played"}]}]
        scenario.write_text(json.dumps({"steps": steps, "tail": {"minutes": 1, "focus": ["keys"]}}), encoding="utf-8")
        code = self.run_soak("--scenario", str(scenario))
        self.assertEqual(code, 0)
        logged = [json.loads(line) for line in (self.out / "actions.jsonl").read_text(encoding="utf-8").splitlines()]
        self.assertEqual([entry["target"] for entry in logged[:3]], ["scenario#1", "scenario#2.1", "scenario#2.2"])
        self.assertGreater(len(logged), 3)
        self.assertEqual({entry["target"] for entry in logged[3:]}, {"keys"})
        self.assertEqual(len(list((self.out / "pictures").glob("*played.png"))), 2)  # a picture per repetition
        self.assertIn("its scenario's tail's 1 minutes ran out", self.report())

    def test_a_scenario_without_a_tail_ends_with_its_steps(self) -> None:
        scenario = pathlib.Path(self.folder.name) / "scenario.json"
        scenario.write_text(json.dumps({"steps": [{"key": "escape"}]}), encoding="utf-8")
        self.assertEqual(self.run_soak("--scenario", str(scenario)), 0)
        self.assertIn("1 action(s) in 1 launch(es); its listed actions ran out", self.report())

    def test_the_project_s_copy_runs_without_the_scripts_that_reach_outside_the_editor(self) -> None:
        scene = self.project / "assets" / "scenes" / "main.scene.json"
        scene.parent.mkdir(parents=True)
        text = json.dumps({"archive": {"entities": [probe_entity("InputProbe"), probe_entity("Mover")]}})
        scene.write_text(text, encoding="utf-8")
        code = self.run_soak("--replay", str(self.replay([wait_action()])))
        self.assertEqual(code, 0)
        self.assertIn("runs without the script of main.scene.json: InputProbe", self.report())
        self.assertEqual(scene.read_text(encoding="utf-8"), text)  # the project itself is left as it was

    def write_script(self) -> None:
        for folder in ("scripts", "assets"):
            (self.project / folder).mkdir(exist_ok=True)
            (self.project / folder / "Game.cs").write_text("class Game {}", encoding="utf-8")

    def test_the_project_s_scripts_are_compiled_and_loaded_at_every_launch(self) -> None:
        self.write_script()
        self.assertEqual(self.run_soak("--replay", str(self.replay([wait_action()]))), 0)
        sent = [json.loads(line).get("cmd") for line in self.record.read_text(encoding="utf-8").splitlines()]
        self.assertEqual(sent[1:5], ["editor.wait_frames", "script.compile", "script.reload", "editor.layout.reset"])

    def test_a_project_whose_scripts_are_never_loaded_ends_the_run_after_a_limit(self) -> None:
        # Nothing is clicked and nothing plays before the editor says the scripts are loaded.
        self.write_script()
        with unittest.mock.patch.object(shots, "COMPILE_TIMEOUT_SECONDS", 1):
            code = self.run_soak("--replay", str(self.replay([wait_action()])), FAKE_SOAK_COMPILES="forever")
        self.assertEqual(code, 1)
        self.assertIn("the scripts of tiny do not run: they were not loaded within 1 seconds", self.report())
        sent = [json.loads(line).get("cmd") for line in self.record.read_text(encoding="utf-8").splitlines()]
        self.assertEqual(sent[1:], ["editor.wait_frames", "script.compile", "editor.quit"])

    def test_a_project_whose_scripts_do_not_run_ends_the_run(self) -> None:
        self.write_script()
        self.assertEqual(self.run_soak("--replay", str(self.replay([wait_action()])), FAKE_SOAK_CLASSES="0"), 1)
        self.assertIn("the scripts of tiny do not run: script.reload loaded no class", self.report())

    def test_a_project_that_cannot_be_staged_is_reported(self) -> None:
        (self.project / shots.DOWNLOADED_ASSETS_FILE).write_text(
            json.dumps({"assets": [{"source": "a.glb", "destination": "a.glb", "meta": "a.glb.meta"}]}),
            encoding="utf-8")
        with unittest.mock.patch.dict(os.environ, {shots.DOWNLOADED_ROOT_VARIABLE: self.folder.name}):
            code = self.run_soak("--replay", str(self.replay([wait_action()])))
        self.assertEqual(code, 1)
        self.assertIn("staging: tiny needs the downloaded a.glb", self.report())
        self.assertFalse(self.record.exists())


def probe_entity(name: str) -> dict:
    return {"components": {"conjure.scene.name": {"value": name},
                           soak.SCRIPT_COMPONENT: {"scripts": [{"class": "", "hash": 1, "fields": {}}]}}}


class StageTests(unittest.TestCase):
    def test_only_the_scripts_of_the_named_entities_are_dropped(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        project = pathlib.Path(folder.name)
        scenes = project / "assets" / "scenes"
        scenes.mkdir(parents=True)
        (scenes / "a.scene.json").write_text(json.dumps({"archive": {"entities": [
            probe_entity("InputProbe"), probe_entity("Mover"), {"components": {}}]}}), encoding="utf-8")
        untouched = json.dumps({"archive": {"entities": [probe_entity("Mover")]}})
        (scenes / "b.scene.json").write_text(untouched, encoding="utf-8")
        self.assertEqual(soak.drop_outside_scripts(project), ["a.scene.json: InputProbe"])
        entities = json.loads((scenes / "a.scene.json").read_text(encoding="utf-8"))["archive"]["entities"]
        self.assertNotIn(soak.SCRIPT_COMPONENT, entities[0]["components"])
        self.assertEqual(entities[0]["components"]["conjure.scene.name"], {"value": "InputProbe"})
        self.assertIn(soak.SCRIPT_COMPONENT, entities[1]["components"])
        self.assertEqual((scenes / "b.scene.json").read_text(encoding="utf-8"), untouched)
        self.assertEqual(soak.drop_outside_scripts(project / "none"), [])

    def test_a_scene_that_names_its_parts_is_read_too(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        project = pathlib.Path(folder.name)
        scenes = project / "assets" / "scenes"
        scenes.mkdir(parents=True)
        probe = dict(probe_entity("InputProbe"), guid="11111111-0000-4000-8000-000000000001")
        mover = dict(probe_entity("Mover"), guid="11111111-0000-4000-8000-000000000002")
        (scenes / "a.scene.json").write_text(json.dumps({
            "format": "conjure.scene", "version": 2, "name": "a", "entities": [probe, mover],
            "instances": [{"guid": "11111111-0000-4000-8000-000000000003", "prefab": "x", "name": "InputProbe"}],
        }), encoding="utf-8")
        copies_only = json.dumps({"format": "conjure.scene", "version": 2, "name": "b", "instances": []})
        (scenes / "b.scene.json").write_text(copies_only, encoding="utf-8")
        self.assertEqual(soak.drop_outside_scripts(project), ["a.scene.json: InputProbe"])
        data = json.loads((scenes / "a.scene.json").read_text(encoding="utf-8"))
        self.assertNotIn(soak.SCRIPT_COMPONENT, data["entities"][0]["components"])
        self.assertEqual(data["entities"][0]["guid"], probe["guid"])
        self.assertIn(soak.SCRIPT_COMPONENT, data["entities"][1]["components"])
        self.assertEqual(len(data["instances"]), 1)
        self.assertEqual((scenes / "b.scene.json").read_text(encoding="utf-8"), copies_only)

    def test_a_scene_file_of_neither_shape_is_an_error(self) -> None:
        for text in ('[1, {"archive": 2}]', '{"format": "conjure.prefab", "version": 2, "entities": []}',
                     '{"archive": {"entities": 3}}', '{"format": "conjure.scene", "entities": {}}'):
            with self.subTest(text=text):
                folder = tempfile.TemporaryDirectory()
                self.addCleanup(folder.cleanup)
                project = pathlib.Path(folder.name)
                scenes = project / "assets" / "scenes"
                scenes.mkdir(parents=True)
                (scenes / "c.scene.json").write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(soak.UsageError, "c.scene.json is no scene file"):
                    soak.drop_outside_scripts(project)
                self.assertEqual((scenes / "c.scene.json").read_text(encoding="utf-8"), text)

    def test_the_feature_test_sample_s_clipboard_probe_is_one_of_them(self) -> None:
        scene = shots.ROOT / "samples" / "feature_test" / "assets" / "scenes" / "feature_test.scene.json"
        names = [entity["components"].get("conjure.scene.name", {}).get("value")
                 for entity in soak.scene_entities(json.loads(scene.read_text(encoding="utf-8")), scene)
                 if soak.SCRIPT_COMPONENT in entity["components"]]
        self.assertIn("InputProbe", names)
        self.assertIn("InputProbe", soak.OUTSIDE_SCRIPTS)


class SumTests(unittest.TestCase):
    def test_the_log_counter_reads_whole_lines_as_they_come(self) -> None:
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        log = pathlib.Path(folder.name) / "editor.log"
        counter = soak.LogCounter()
        log.write_bytes(b"1 [WARN ] [a] one\n2 [ERROR] [b] two\n3 [ERR")
        counter.read(log)
        self.assertEqual((counter.warnings, counter.errors), (1, 1))
        with log.open("ab") as file:
            file.write(b"OR] [c] \xc3\xa6 three\n4 [FATAL] [d] four\n5 [INFO ] [e] five\n")
        counter.read(log)
        self.assertEqual((counter.warnings, counter.errors), (1, 3))
        self.assertEqual(counter.first_errors[1], "3 [ERROR] [c] æ three")
        counter.restart()
        log.write_bytes(b"1 [WARN ] [a] again\n")
        counter.read(log)
        self.assertEqual((counter.warnings, counter.errors), (2, 3))

    def test_the_slope_is_the_least_squares_line_per_hour(self) -> None:
        self.assertAlmostEqual(soak.slope_per_hour([(0, 100), (1800, 110), (3600, 120)]), 20.0)
        self.assertIsNone(soak.slope_per_hour([(5, 1), (5, 2)]))

    def test_percentiles_pick_from_the_sorted_values(self) -> None:
        values = [float(value) for value in range(1, 101)]
        self.assertEqual(soak.percentile(values, 0.5), 51.0)
        self.assertEqual(soak.percentile(values, 0.99), 100.0)
        self.assertEqual(soak.percentile([3.0], 0.95), 3.0)

    def test_stop_at_is_the_next_time_the_clock_shows(self) -> None:
        import datetime
        now = datetime.datetime(2026, 12, 15, 22, 30)
        self.assertEqual(soak.seconds_until(datetime.time(23, 0), now), 1800)
        self.assertEqual(soak.seconds_until(datetime.time(6, 0), now), 7.5 * 3600)


if __name__ == "__main__":
    unittest.main()
