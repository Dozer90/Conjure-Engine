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
    import json, os, pathlib, sys
    record = os.environ.get("FAKE_SOAK_RECORD")
    # FAKE_SOAK_QUIT_AT / FAKE_SOAK_HANG_AT: the editor quits at, or stops answering from, its n-th request; once
    # when FAKE_SOAK_ONCE names a file (made then), at every start without it.
    quit_at = int(os.environ.get("FAKE_SOAK_QUIT_AT", "0"))
    hang_at = int(os.environ.get("FAKE_SOAK_HANG_AT", "0"))
    once = os.environ.get("FAKE_SOAK_ONCE")
    armed = not (once and os.path.exists(once))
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
            hanging = True
        if hanging:
            continue
        result = {"cpuMs": 4.0 + count % 3} if request["cmd"] == "profiler.frame_stats" else {}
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

    def move(self, x: int, y: int) -> None:
        self.check()
        self.capture.given.append(("move", x, y))

    def press(self, button: str) -> None:
        self.check()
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
    or capture) that stops the run as a guard would. Once the case sets 'record', attach waits for the stand-in
    editor's start record, as the real one waits for its window."""

    def __init__(self, foreign_at: int = 0, stop_at: int = 0, stop_file: pathlib.Path | None = None,
                 dialog_at: int = 0, dialog_escapes: int = 1, trip_held: str = "", front_trip_at: int = 0,
                 gone: tuple[str, ...] = (), hung: tuple[str, ...] = (), interrupt_in: str = "",
                 keyboard_at: int = 0, stop_on_attach: bool = False):
        self.foreign_at = foreign_at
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
        if self.foreign_at and self.checks >= self.foreign_at:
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
        return FakePointer(self)

    def type(self, window: str, text: str) -> None:
        self.given.append(("type", text))

    def press(self, window: str, key: str) -> None:
        if key not in docs_window.KEYS:
            raise KeyError(key)  # the real one looks the name up
        self.given.append(("key", key))

    def capture(self, window: str, cursor: bool = False) -> docs_window.Picture:
        self.interrupt("capture")
        self.given.append(("picture", window))
        return docs_window.Picture(2, 2, bytes([40, 50, 60, 255]) * 4)

    def editor_dialog(self, window: str) -> str | int:
        showing = self.dialog_at and self.checks >= self.dialog_at and self.dismissed < self.dialog_escapes
        return "dialog" if showing else 0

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
        (self.project / "project.json").write_text('{"name": "Tiny"}\n', encoding="utf-8")
        (self.project / "scenes").mkdir()
        (self.project / "scenes" / "main.scene.json").write_text("{}\n", encoding="utf-8")
        self.root = base / "SoakRoot"
        self.out = base / "out"
        self.record = base / "record.jsonl"
        self.environment = {"FAKE_SOAK_RECORD": str(self.record)}
        names = unittest.mock.patch.object(shots, "user_names", return_value=["tester"])
        names.start()
        self.addCleanup(names.stop)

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
        path = pathlib.Path(self.folder.name) / "actions.jsonl"
        path.write_text("".join(json.dumps(action) + "\n" for action in actions), encoding="utf-8")
        return path

    def recorded(self) -> list[dict]:
        return [json.loads(line) for line in self.record.read_text(encoding="utf-8").splitlines()]

    def report(self) -> str:
        return (self.out / "report.md").read_text(encoding="utf-8")


def wait_action(frames: int = 1) -> dict:
    return {"target": "test", "area": "test", "steps": [{"do": "wait", "frames": frames}]}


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

    def test_a_wrong_map_is_refused_with_each_problem(self) -> None:
        targets = [{"name": "a", "area": "x", "kind": "click", "points": [[1920, 5]]},
                   {"name": "a", "area": "x", "kind": "poke", "points": [[5, 5]]},
                   {"name": "k", "area": "keys", "kind": "keys",
                    "chords": [["alt", "z"], ["ctrl", "nope"], ["ctrl", "escape"]]},
                   {"name": "m", "area": "menu:X", "kind": "menu", "at": [5, 5],
                    "items": [{"label": "I", "at": [5, 30], "then": "enter"}]}]
        with self.assertRaises(soak.UsageError) as raised:
            soak.load_layout(self.write(targets))
        message = str(raised.exception)
        for part in ("(1920, 5) lies outside the window", "needs a name of its own", "kind must be one of",
                     "['alt', 'z']", "['ctrl', 'nope']", "['ctrl', 'escape'] is one Windows takes itself",
                     "then must be escape or text, not 'enter'"):
            self.assertIn(part, message)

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

    def actions(self, seed: int, count: int, targets: list[dict] | None = None) -> list[dict]:
        picker = soak.Picker(targets or self.targets, seed)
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
                                   ("menu:File", "Quit"), ("menu:Assets", "Import..."), ("menu:Window", "Export"),
                                   ("assets:rows", "Copy UUID"), ("assets:rows", "Copy UUID (scene and prefab rows)")})

    def test_a_row_s_menu_holds_only_the_items_every_row_s_menu_has_in_the_same_place(self) -> None:
        # hierarchy_panel.cpp: Create child alone on the scene's row, Move to root above Delete on a child's;
        # asset_browser_panel.cpp: Open scene or Instantiate before Copy UUID on a scene's or a prefab's row.
        by_name = {target["name"]: target for target in self.targets}
        self.assertEqual([entry["label"] for entry in by_name["hierarchy:rows"]["context"]],
                         ["Create child", "Duplicate", "Rename", "Disable", "Focus"])
        assets = by_name["assets:rows"]["context"]
        self.assertEqual([entry["label"] for entry in assets if not entry.get("avoid")], ["Reimport"])
        self.assertEqual([entry["offset"][1] for entry in assets if entry.get("avoid")], [37, 59])

    def test_the_picker_s_own_actions_pass_the_check_of_scenarios_and_replays(self) -> None:
        for seed in (1, 2):
            actions = self.actions(seed, 3000)
            self.assertEqual(soak.check_actions(actions, self.targets, [str(n) for n in range(len(actions))]), [])

    def test_typed_text_never_holds_a_path(self) -> None:
        typed = {step["text"] for action in self.actions(9, 4000) for step in action["steps"] if step["do"] == "text"}
        self.assertTrue(typed)
        self.assertTrue(typed <= set(soak.TEXTS))
        for text in soak.TEXTS:
            self.assertFalse(set(text) & set("/\\:"), text)
            self.assertNotIn("..", text)

    def test_a_layout_change_is_followed_by_a_reset(self) -> None:
        by_name = {target["name"]: target for target in self.targets}
        resets = items = 0
        for action in self.actions(4, 3000):
            steps = action["steps"]
            target = by_name[action["target"]]
            clicks = [step["at"] for step in steps if step["do"] == "click"]
            # A menu's item is the click after its title's, a submenu's its last click.
            chosen = [item for item in target.get("items", []) if len(clicks) > 1
                      and clicks[-1] in (item["at"], item.get("sub"))]
            layout = target["kind"] in ("drag", "splitter") or any(item.get("layout") for item in chosen)
            items += any(item.get("layout") for item in chosen)
            reset = steps[-1] == {"do": "request", "cmd": "editor.layout.reset", "args": {}}
            self.assertEqual(reset, layout, (action["target"], chosen))
            resets += reset
        self.assertGreater(items, 10)
        self.assertGreater(resets, 20)

    def test_every_point_an_action_reaches_lies_in_the_window(self) -> None:
        for action in self.actions(8, 4000):
            for step in action["steps"]:
                for key in ("at", "from", "to"):
                    if key in step:
                        self.assertIsNotNone(shots.window_point(step[key]), (action["target"], step))

    def test_a_filter_typed_in_is_emptied_again(self) -> None:
        target = next(target for target in self.targets if target["name"] == "hierarchy:search")
        steps = soak.field_steps(random.Random(1), target)
        self.assertEqual(steps[-3:], [{"do": "chord", "keys": ["ctrl", "a"]}, soak.key("backspace"), soak.key("enter")])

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

    def test_steps_name_targets_of_the_map(self) -> None:
        actions, tail = self.load({"vars": {"name": "Rock"}, "steps": [
            {"click": "toolbar:play"},
            {"click": "toolbar:play#2", "button": "right", "waitFrames": 3},
            {"click": {"target": "menu:File/Save scene", "offset": [2, -1]}},
            {"drag": ["hierarchy:search", [700, 400]]},
            {"text": "${name}"},
            {"repeat": 2, "steps": [{"key": "escape"}]},
            {"chord": ["ctrl", "z"]},
            {"wheel": -2, "at": "scene-view:tabs#2"},
            {"cmd": "editor.state"},
            {"shot": "after"},
            {"waitFrames": 9}], "tail": {"minutes": 1, "focus": ["hierarchy"]}})
        steps = [action["steps"] for action in actions]
        self.assertEqual(steps[0], [{"do": "click", "at": [990, 47], "button": "left"}, soak.wait(5)])
        self.assertEqual(steps[1], [{"do": "click", "at": [1026, 47], "button": "right"}, soak.wait(3)])
        self.assertEqual(steps[2][0]["at"], [62, 160])
        self.assertEqual(steps[3][0], {"do": "drag", "from": [130, 118], "to": [700, 400], "button": "left"})
        self.assertEqual(steps[4][0], {"do": "text", "text": "Rock"})
        # A repeat group is an action per repetition, so a stop comes between them.
        self.assertEqual(steps[5], [soak.key("escape"), soak.wait(5)])
        self.assertEqual(steps[6], [soak.key("escape"), soak.wait(5)])
        self.assertEqual([action["target"] for action in actions[5:7]], ["scenario#6.1", "scenario#6.2"])
        self.assertEqual(steps[7], [{"do": "chord", "keys": ["ctrl", "z"]}])
        self.assertEqual(steps[8], [{"do": "wheel", "at": [383, 81], "notches": -2}])
        self.assertEqual(steps[9], [{"do": "request", "cmd": "editor.state", "args": {}}])
        self.assertEqual(steps[10], [{"do": "picture", "name": "after"}])
        self.assertEqual(steps[11], [soak.wait(9)])
        self.assertEqual(tail, {"minutes": 1, "focus": ["hierarchy"]})

    def test_a_row_s_context_item_is_named_on_any_row(self) -> None:
        actions, _ = self.load({"steps": [{"click": "hierarchy:rows#3", "button": "right"},
                                          {"click": "hierarchy:rows#3/Duplicate"}, {"click": "hierarchy:rows#2"}]})
        self.assertEqual([action["steps"][0]["at"] for action in actions], [[100, 215], [147, 251], [100, 193]])

    def test_the_map_check_opens_every_menu_and_clicks_no_item(self) -> None:
        actions, tail = soak.load_scenario(soak.MAP_CHECK_FILE, self.targets)
        self.assertIsNone(tail)
        steps = [step for action in actions for step in action["steps"]]
        clicked = {tuple(step["at"]) for step in steps if step["do"] == "click"}
        titles = {tuple(target["at"]) for target in self.targets if target["kind"] == "menu"}
        self.assertTrue(titles <= clicked)
        self.assertEqual(sum(step["do"] == "click" and step["button"] == "right" for step in steps), 2)
        # Whatever it opens, a menu's title or a right click, Escape closes before the next click: no item is clicked.
        opened = False
        for step in steps:
            if step["do"] == "click":
                self.assertFalse(opened, step)
                opened = tuple(step["at"]) in titles or step["button"] == "right"
            elif step == soak.key("escape"):
                opened = False
        pictures = [step["name"] for action in actions for step in action["steps"] if step["do"] == "picture"]
        self.assertIn("hierarchy-row-menu", pictures)
        self.assertIn("assets-row-menu", pictures)

    def test_a_wrong_scenario_is_refused_with_each_problem(self) -> None:
        with self.assertRaises(soak.UsageError) as raised:
            self.load({"steps": [{"click": "toolbar:nothing"}, {"chord": ["alt", "z"]}, {"repeat": 0, "steps": []},
                                 {"wheel": 0, "at": [5, 5]}, {"key": "f13"}, {"poke": 1}, {"text": "${missing}"},
                                 {"waitFrames": 30, "note": 1}, {"click": [5, 5], "until": "command.executed"},
                                 {"waitFrames": soak.MAX_WAIT_FRAMES + 1}, {"waitFrames": "x"},
                                 {"shot": "../up"}, {"text": "C:/Users"}, {"chord": ["ctrl", "escape"]},
                                 {"repeat": soak.MAX_REPEAT + 1, "steps": [{"key": "escape"}]},
                                 {"repeat": 2, "steps": {"key": "escape"}}],
                       "tail": {"minutes": 1, "focus": ["nowhere"]}})
        message = str(raised.exception)
        for part in ("step 1: 'toolbar:nothing' names no point", "step 2: a chord is [modifier",
                     "step 3: repeat must be",
                     "step 4: a wheel turn is", "step 5: key must be one of", "step 6: a step is one of",
                     "step 7: no variable missing", "step 8: a waitFrames step takes waitFrames (not note)",
                     "step 9: until is the docs runner's", "step 10: a wait is a whole number of frames",
                     "step 11: a wait is a whole number", "step 12: '../up' is no picture name",
                     "step 13: text 'C:/Users' could name a path", "step 14: ctrl+escape is a chord Windows takes",
                     f"step 15: repeat must be a whole number from 1 to {soak.MAX_REPEAT}",
                     "step 16: a repeat's steps are a list of steps", "tail: --focus nowhere"):
            self.assertIn(part, message)

    def test_a_scenario_reaches_no_item_the_map_avoids(self) -> None:
        cases = {"named": ([{"click": "menu:File/Quit"}], "'menu:File/Quit' is an item the map avoids"),
                 "named context item": ([{"click": "assets:rows#2/Copy UUID"}], "is an item the map avoids"),
                 "menu item by its point": ([{"click": "menu:File"}, {"click": [40, 267]}],
                                            "reaches Quit, an item the map avoids, in the open menu:File"),
                 "after a move to another title": ([{"click": "menu:Edit"}, {"move": "menu:Window"},
                                                    {"click": [300, 283]}], "reaches Export"),
                 "hovered for its submenu": ([{"click": "menu:File"}, {"move": [60, 86]}], "reaches Recent projects"),
                 "context item by its offset": ([{"click": [300, 922], "button": "right"}, {"click": [345, 959]}],
                                                "clicks Copy UUID, an item the map avoids, in assets:rows's"),
                 "other context item place": ([{"click": [300, 952], "button": "right"}, {"click": [345, 1011]}],
                                              "clicks Copy UUID (scene and prefab rows)"),
                 "enter in an open menu": ([{"click": "menu:File"}, {"key": "enter"}], "(not key)"),
                 "request in an open menu": ([{"click": "menu:File"}, {"cmd": "editor.state"}], "(not request)"),
                 "a menu with no room below": ([{"click": [300, 1000], "button": "right"}], "too near the window's"),
                 "request off the list": ([{"cmd": "project.open", "args": {"path": "x"}}],
                                          "'project.open' is no request a soak sends"),
                 "export": ([{"cmd": "asset.export"}], "'asset.export' is no request")}
        for name, (steps, reason) in cases.items():
            with self.subTest(name), self.assertRaisesRegex(soak.UsageError, re.escape(reason)):
                self.load({"steps": steps})
        # The same points with the menus closed, or after Escape, are other places of the editor.
        actions, _ = self.load({"steps": [{"click": [40, 267]}, {"click": "menu:File"}, {"key": "escape"},
                                          {"click": [60, 86]}, {"click": [300, 922], "button": "right"},
                                          {"key": "escape"}, {"click": [345, 959]}]})
        self.assertEqual(len(actions), 7)


class OptionTests(SoakCase):
    def refused(self, *extra: str, arguments: list[str] | None = None) -> str:
        with unittest.mock.patch("sys.stderr") as stderr:
            code = soak.main(arguments or self.arguments(*extra), FakeCapture(), FakeClock())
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
        (self.project / "project.json").unlink()
        self.assertIn("holds no project.json", self.refused())

    def test_a_replay_file_with_a_line_that_is_no_action_is_refused(self) -> None:
        path = pathlib.Path(self.folder.name) / "bad.jsonl"
        for text in ('{"steps": []}\n[1, 2]\n', '{"steps": [{"do": "poke"}]}\n', '{"steps": [], "launch": true}\n'):
            path.write_text(text, encoding="utf-8")
            self.assertIn("no action", self.refused("--replay", str(path)))

    def test_a_replay_is_checked_as_strictly_as_a_scenario_before_the_editor_starts(self) -> None:
        def action(*steps: dict) -> dict:
            return {"target": "t", "area": "a", "steps": list(steps)}
        cases = {"a chord with no such modifier": (action({"do": "chord", "keys": ["alt", "f4"]}), "a chord is"),
                 "Ctrl+Esc": (action({"do": "chord", "keys": ["ctrl", "escape"]}), "a chord Windows takes itself"),
                 "a key with no name": (action(soak.key("f13")), "key must be one of"),
                 "a point outside the window": (action({"do": "click", "at": [99999, -5], "button": "left"}),
                                                "inside the window"),
                 "a button with no name": (action({"do": "click", "at": [5, 5], "button": "x1"}), "button must be"),
                 "frames that are no number": (action({"do": "wait", "frames": "x"}), "a wait is a whole number"),
                 "a request off the list": (action({"do": "request", "cmd": "project.open", "args": {}}),
                                            "no request a soak sends"),
                 "a click on Quit": (action({"do": "click", "at": [26, 13], "button": "left"},
                                            {"do": "click", "at": [40, 267], "button": "left"}), "reaches Quit"),
                 "a picture name that is a path": (action({"do": "picture", "name": "../../x"}), "no picture name"),
                 "text that is a path": (action({"do": "text", "text": "..\\up"}), "could name a path"),
                 "a key no step takes": (action({"do": "wait", "frames": 1, "until": "x"}), "takes frames"),
                 "a name that is a list": (action({"do": "key", "key": ["enter"]}), "key must be one of"),
                 "a step kind that is a list": (action({"do": ["click"]}), "a step is an object whose"),
                 "a chord of lists": (action({"do": "chord", "keys": [["ctrl"], "z"]}), "a chord is")}
        for name, (line, reason) in cases.items():
            with self.subTest(name):
                self.assertIn(reason, self.refused("--replay", str(self.replay([line]))))
        self.assertFalse(self.record.exists())

    def test_pictures_at_no_interval_are_refused(self) -> None:
        for minutes in ("0", "-1"):
            self.assertIn("--picture-minutes must be above 0", self.refused("--picture-minutes", minutes))


class RunTests(SoakCase):
    def test_a_replay_gives_its_steps_to_the_editor_and_writes_the_report(self) -> None:
        actions = [{"target": "t", "area": "a", "steps": [{"do": "click", "at": [990, 47], "button": "left"}]},
                   {"target": "t", "area": "a", "steps": [{"do": "chord", "keys": ["ctrl", "z"]}]},
                   {"target": "u", "area": "a", "steps": [{"do": "wheel", "at": [900, 400], "notches": 2},
                                                          {"do": "text", "text": "Rock"}, soak.key("enter"),
                                                          {"do": "drag", "from": [300, 300], "to": [400, 300],
                                                           "button": "right"}]}]
        code = self.run_soak("--replay", str(self.replay(actions)))
        self.assertEqual(code, 0)
        given = self.capture.given
        self.assertEqual(given[:4], [("park",), ("move", 990, 47), ("press", "left"), ("release", "left")])
        self.assertIn(("chord", "ctrl", "z"), given)
        self.assertIn(("wheel", 2), given)
        self.assertIn(("type", "Rock"), given)
        self.assertIn(("key", "enter"), given)
        self.assertIn(("press", "right"), given)
        logged = [json.loads(line) for line in (self.out / "actions.jsonl").read_text(encoding="utf-8").splitlines()]
        self.assertEqual([{key: entry[key] for key in ("target", "area", "steps")} for entry in logged], actions)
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

    def test_a_random_run_ends_at_its_time(self) -> None:
        code = self.run_soak("--minutes", "1", "--focus", "keys,toolbar")
        self.assertEqual(code, 0)
        self.assertIn("its 1 minutes ran out", self.report())
        targets = {json.loads(line)["target"] for line in (self.out / "actions.jsonl").read_text().splitlines()}
        self.assertTrue(targets <= {"keys", "toolbar:tools", "toolbar:snap", "toolbar:play"})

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
        # The first editor quits at its first action, after the stop file came: no second one starts.
        capture = FakeCapture(stop_on_attach=True, stop_file=self.out / soak.STOP_FILE)
        code = self.run_soak("--replay", str(self.replay([wait_action()] * 3)), capture=capture, FAKE_SOAK_QUIT_AT="4")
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
        for method, arguments in (("attach", ()), ("metrics", ()), ("capture", ("--picture-minutes", "0.01"))):
            with self.subTest(method):
                self.out = pathlib.Path(self.folder.name) / f"out-{method}"
                capture = FakeCapture(interrupt_in=method)
                code = self.run_soak("--minutes", "600", "--focus", "keys", *arguments, capture=capture)
                self.assertEqual(code, 1)
                self.assertIn(f"a guard stopped it: another window came to the front during {method}", self.report())
                self.assertEqual(capture.attached, 1)
                self.assertFalse(self.root.exists())

    def test_a_guard_s_stop_while_a_button_is_held_lets_go_and_nothing_presses_after(self) -> None:
        capture = FakeCapture(trip_held="guard")
        click = {"target": "t", "area": "a", "steps": [{"do": "click", "at": [990, 47], "button": "left"}]}
        code = self.run_soak("--replay", str(self.replay([click, click])), capture=capture)
        self.assertEqual(code, 1)
        self.assertIn("a guard stopped it: the pointer was moved", self.report())
        self.assertEqual(capture.let_go, 1)
        given = capture.given
        self.assertEqual(given.count(("press", "left")), 1)
        self.assertGreater(given.index(("let_go", "left")), given.index(("press", "left")))

    def test_ctrl_c_while_a_button_is_held_lets_go(self) -> None:
        capture = FakeCapture(trip_held="ctrl+c")
        click = {"target": "t", "area": "a", "steps": [{"do": "click", "at": [990, 47], "button": "left"}]}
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
        # Requests 1 to 3 start the editor; the click's hover frame is the 4th, its held frames the 5th.
        self.quick_hangs()
        once = pathlib.Path(self.folder.name) / "once"
        click = {"target": "t", "area": "a", "steps": [{"do": "click", "at": [990, 47], "button": "left"}]}
        code = self.run_soak("--replay", str(self.replay([click, wait_action()])), FAKE_SOAK_HANG_AT="5",
                             FAKE_SOAK_ONCE=str(once))
        self.assertEqual(code, 1)
        self.assertIn("hold: the editor drew no frame for 1 seconds while a button was held", self.report())
        given = self.capture.given
        self.assertLess(given.index(("let_go", "left")), given.index(("picture", "window-1")))
        self.assertEqual(self.capture.attached, 2)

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
        report = self.report()
        self.assertIn("- Private bytes: start 201 MB", report)
        self.assertRegex(report, r"Private bytes slope over the last launch: \+[0-9.]+ MB/h \(FLAGGED")
        self.assertIn("- Handles: start 401", report)
        self.assertIn("| 0-10 |", report)
        self.assertIn("- Warnings: 1; errors: 1", report)
        self.assertIn("[ERROR] [assets] broken", report)
        self.assertTrue(list((self.out / "pictures").glob("*periodic.png")))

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
        (scenes / "c.scene.json").write_text('[1, {"archive": 2}]', encoding="utf-8")  # no scene's shape: passed over
        self.assertEqual(soak.drop_outside_scripts(project), [])

    def test_the_feature_test_sample_s_clipboard_probe_is_one_of_them(self) -> None:
        scene = shots.ROOT / "samples" / "feature_test" / "assets" / "scenes" / "feature_test.scene.json"
        names = [entity["components"].get("conjure.scene.name", {}).get("value")
                 for entity in json.loads(scene.read_text(encoding="utf-8"))["archive"]["entities"]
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
