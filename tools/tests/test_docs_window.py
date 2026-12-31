#!/usr/bin/env python3
"""Self-test for tools/docs_window.py, the pictures of the docs screenshot runner.

The PPM and PAM files of cjxl and djxl are written and read, the PNG writer's rows are checked, the comparison is
checked with and without ignored rectangles, the highlights' boxes, numbers and darkened rest are checked pixel by
pixel, the messages of posted input are checked against a stand-in for user32,
the real pointer's and the run's guards against a stand-in desktop, and the SendInput entries, the input watch's
ledger, the hook procedures (with the structures a run uses, their layout checked), the held-button marker (its run's
process and the last input it saw), the buttons read, the title bar's point, the kept-awake request and the drawn
cursor's place against stand-ins for user32 and kernel32. Finding, placing and capturing a window, the editor taking
the input, Windows putting the pointer on the pixel asked and Windows calling the low-level hooks need a real Windows
desktop: the first run of tools/docs_screenshots.py proves them, not this test. Standard library only; runs in CI's
Documentation step.
"""

from __future__ import annotations

import contextlib
import ctypes
import io
import json
import os
import pathlib
import queue
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
import unittest.mock
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import docs_window  # noqa: E402

WIDTH, HEIGHT = 5, 5
# A picture whose bytes differ from pixel to pixel and row to row, so that every filter predicts something.
PIXELS = bytes((x * 53 + y * 31 + channel * 17 + x * y * 7) & 0xFF
               for y in range(HEIGHT) for x in range(WIDTH) for channel in range(4))
PICTURE = docs_window.Picture(WIDTH, HEIGHT, PIXELS)


# The same picture, opaque, as every capture is: PPM keeps no alpha.
OPAQUE = docs_window.Picture(WIDTH, HEIGHT,
                             bytes(value if index % 4 != 3 else 255 for index, value in enumerate(PIXELS)))


def rgb(picture: docs_window.Picture) -> bytes:
    return bytes(value for index, value in enumerate(picture.pixels) if index % 4 != 3)


def pam(width: int, height: int, depth: int, body: bytes, maximum: int = 255, extra: str = "") -> bytes:
    tuple_type = {3: "RGB", 4: "RGB_ALPHA"}.get(depth, "GRAYSCALE")
    return (f"P7\nWIDTH {width}\nHEIGHT {height}\nDEPTH {depth}\nMAXVAL {maximum}\n{extra}TUPLTYPE {tuple_type}\n"
            "ENDHDR\n").encode("ascii") + body


class PictureFileTests(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.path = pathlib.Path(self.folder.name) / "picture"

    def tearDown(self) -> None:
        self.folder.cleanup()

    def test_a_written_ppm_reads_back_opaque(self) -> None:
        docs_window.write_ppm(self.path, PICTURE)
        self.assertTrue(self.path.read_bytes().startswith(b"P6\n5 5\n255\n"))
        self.assertEqual(docs_window.read_pnm(self.path), OPAQUE)

    def test_djxl_s_pam_files_are_read_with_or_without_alpha(self) -> None:
        self.path.write_bytes(pam(WIDTH, HEIGHT, 4, PIXELS))
        self.assertEqual(docs_window.read_pnm(self.path), PICTURE)
        self.path.write_bytes(pam(WIDTH, HEIGHT, 3, rgb(PICTURE), extra="# made by a test\n"))
        self.assertEqual(docs_window.read_pnm(self.path), OPAQUE)

    def test_a_ppm_header_may_hold_a_comment(self) -> None:
        self.path.write_bytes(b"P6\n# by a test\n5 5\n255\n" + rgb(PICTURE))
        self.assertEqual(docs_window.read_pnm(self.path), OPAQUE)

    def test_other_files_are_refused(self) -> None:
        cases = {
            b"GIF89a": "is no binary PPM or PAM file",
            b"P6\n5 x\n255\n": "no readable PPM header",
            pam(WIDTH, HEIGHT, 4, PIXELS, maximum=65535): "not 8-bit RGB or RGBA",
            pam(WIDTH, HEIGHT, 1, bytes(WIDTH * HEIGHT)): "not 8-bit RGB or RGBA",
            pam(WIDTH, HEIGHT, 4, PIXELS[:-4]): "bytes of pixels",
            b"P7\nHEIGHT 5\nDEPTH 4\nMAXVAL 255\nENDHDR\n": "no readable PAM header",
        }
        for data, expected in cases.items():
            with self.subTest(expected=expected):
                self.path.write_bytes(data)
                with self.assertRaisesRegex(ValueError, expected):
                    docs_window.read_pnm(self.path)

    def test_a_png_holds_the_rows_unfiltered(self) -> None:
        docs_window.write_png(self.path, PICTURE)
        data = self.path.read_bytes()
        self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(struct.unpack(">IIBBBBB", data[16:29]), (WIDTH, HEIGHT, 8, 6, 0, 0, 0))
        length = struct.unpack(">I", data[33:37])[0]
        rows = zlib.decompress(data[41:41 + length])
        stride = WIDTH * 4
        self.assertEqual(rows, b"".join(b"\x00" + PIXELS[row * stride:(row + 1) * stride] for row in range(HEIGHT)))


# The scan codes Windows 11 gives for the keys of KEYS, measured: the same for MAPVK_VK_TO_VSC (0) and, without the
# 0xE0 prefix the dedicated keys might be expected to get, for MAPVK_VK_TO_VSC_EX (4).
MEASURED_SCAN_CODES = {0x0D: 0x1C, 0x1B: 0x01, 0x09: 0x0F, 0x08: 0x0E, 0x2E: 0x53, 0x20: 0x39, 0x25: 0x4B, 0x26: 0x48,
                       0x27: 0x4D, 0x28: 0x50, 0x24: 0x47, 0x23: 0x4F}
# The scan codes of the chords' keys and of left Alt for an orbit.
CHORD_SCAN_CODES = {**MEASURED_SCAN_CODES, 0xA2: 0x1D, 0xA0: 0x2A, 0xA4: 0x38, 0x5A: 0x2C, 0x59: 0x15, 0x74: 0x3F}


def plain(width: int, height: int, level: int = 200) -> docs_window.Picture:
    return docs_window.Picture(width, height, bytes((level, level, level, 255)) * (width * height))


class HighlightTests(unittest.TestCase):
    DARK = 200 * docs_window.FOCUS_BRIGHTNESS // 100
    ORANGE = docs_window.HIGHLIGHT_COLOUR

    def pixel(self, picture: docs_window.Picture, x: int, y: int) -> tuple[int, ...]:
        at = (y * picture.width + x) * 4
        self.assertEqual(picture.pixels[at + 3], 255)
        return tuple(picture.pixels[at:at + 3])

    def test_the_control_keeps_its_pixels_inside_a_box_and_the_rest_is_darkened(self) -> None:
        # A control whose every pixel differs, so that a pixel moved or changed inside the box shows.
        picture = docs_window.Picture(120, 90, bytes(value for y in range(90) for x in range(120)
                                                     for value in (x * 2, y * 2, (x + y) % 256, 255)))
        marked = docs_window.highlighted(picture, [docs_window.Highlight((40, 30, 50, 25))])
        self.assertEqual((marked.width, marked.height), (120, 90))
        for y in range(90):
            for x in range(120):
                before, after = self.pixel(picture, x, y), self.pixel(marked, x, y)
                if 40 <= x < 90 and 30 <= y < 55:
                    self.assertEqual(after, before, (x, y))
                elif not (34 <= x < 96 and 24 <= y < 61):
                    self.assertEqual(after, tuple(value * docs_window.FOCUS_BRIGHTNESS // 100 for value in before),
                                     (x, y))
        # The line's middle lies HIGHLIGHT_OUTSET outside the control, on every side.
        for x, y in ((65, 26), (65, 57), (36, 42), (92, 42)):
            self.assertEqual(self.pixel(marked, x, y), self.ORANGE)

    def test_without_focus_only_the_box_is_drawn(self) -> None:
        marked = docs_window.highlighted(plain(120, 90), [docs_window.Highlight((40, 30, 50, 25))], focus=False)
        self.assertEqual(self.pixel(marked, 5, 5), (200, 200, 200))
        self.assertEqual(self.pixel(marked, 65, 26), self.ORANGE)
        self.assertEqual(docs_window.highlighted(PICTURE, []), PICTURE)

    def test_overlapping_boxes_both_keep_their_line_and_their_inside(self) -> None:
        marked = docs_window.highlighted(plain(160, 120), [docs_window.Highlight((20, 20, 80, 60)),
                                                           docs_window.Highlight((60, 50, 80, 60))])
        self.assertEqual(self.pixel(marked, 80, 46), self.ORANGE)   # the second box's top line, inside the first
        self.assertEqual(self.pixel(marked, 102, 60), self.ORANGE)  # the first box's right line, inside the second
        self.assertEqual(self.pixel(marked, 40, 40), (200, 200, 200))
        self.assertEqual(self.pixel(marked, 120, 90), (200, 200, 200))
        self.assertEqual(self.pixel(marked, 130, 30), (self.DARK,) * 3)

    def test_a_box_at_the_edge_stays_inside_the_picture(self) -> None:
        marked = docs_window.highlighted(plain(60, 40), [docs_window.Highlight((0, 0, 60, 40))])
        for x, y in ((30, 1), (30, 38), (1, 20), (58, 20)):
            self.assertEqual(self.pixel(marked, x, y), self.ORANGE)
        self.assertEqual(self.pixel(marked, 30, 20), (200, 200, 200))

    def badge(self, picture: docs_window.Picture, number: int | None, rect: tuple) -> set[tuple[int, int]]:
        """The pixels that the number adds to the box alone."""
        without = docs_window.highlighted(picture, [docs_window.Highlight(rect)])
        marked = docs_window.highlighted(picture, [docs_window.Highlight(rect, number)])
        return {(x, y) for y in range(picture.height) for x in range(picture.width)
                if self.pixel(without, x, y) != self.pixel(marked, x, y)}

    def test_a_number_sits_at_the_top_left_corner_or_below_when_the_picture_ends_above(self) -> None:
        # Its middle lies at the corner of the box's line, BADGE_OUTSET further out, and is moved inside the picture.
        for rect, middle in (((60, 50, 60, 30), (54, 44)), ((60, 2, 60, 30), (54, 38)), ((0, 50, 60, 30), (11, 44)),
                             ((60, 0, 60, 120), (54, 11))):
            with self.subTest(rect=rect):
                added = self.badge(plain(160, 120), 3, rect)
                left, right = min(x for x, _ in added), max(x for x, _ in added)
                top, bottom = min(y for _, y in added), max(y for _, y in added)
                self.assertAlmostEqual((left + right + 1) / 2, middle[0], delta=1)
                self.assertAlmostEqual((top + bottom + 1) / 2, middle[1], delta=1)
                self.assertLessEqual(max(right - left, bottom - top), 24)

    def test_every_digit_looks_different(self) -> None:
        def ink(number: int) -> frozenset:
            marked = docs_window.highlighted(plain(120, 90), [docs_window.Highlight((40, 30, 50, 25), number)])
            return frozenset((x, y) for y in range(12, 38) for x in range(22, 48)
                             if sum(self.pixel(marked, x, y)) < 150)

        seen = {number: ink(number) for number in range(1, docs_window.MAX_BADGE_NUMBER + 1)}
        self.assertEqual(len(set(seen.values())), docs_window.MAX_BADGE_NUMBER)
        self.assertTrue(all(len(pixels) > 10 for pixels in seen.values()))

    def test_a_rectangle_outside_the_picture_and_an_impossible_number_are_refused(self) -> None:
        for rect in ((100, 10, 30, 10), (-1, 0, 5, 5), (0, 0, 0, 5), (0, 85, 5, 10)):
            with self.subTest(rect=rect), self.assertRaisesRegex(ValueError, "does not lie inside a 120x90 picture"):
                docs_window.highlighted(plain(120, 90), [docs_window.Highlight(rect)])
        for number in (0, 100):
            with self.subTest(number=number), self.assertRaisesRegex(ValueError, "number is 1 to 99"):
                docs_window.highlighted(plain(120, 90), [docs_window.Highlight((0, 0, 5, 5), number)])


class FakeUser32:
    """Records posted messages; MapVirtualKeyW answers as Windows 11 does (MEASURED_SCAN_CODES)."""

    def __init__(self, fail: bool = False):
        self.posted = []
        self.fail = fail

    def PostMessageW(self, window, message, wparam, lparam):  # noqa: N802 (Windows' name)
        self.posted.append((window, message, wparam, lparam))
        return 0 if self.fail else 1

    def MapVirtualKeyW(self, code, kind):  # noqa: N802
        assert kind in (0, 4), kind
        return MEASURED_SCAN_CODES[code]


def fake_api(fail: bool = False):
    return types.SimpleNamespace(user32=FakeUser32(fail), ctypes=types.SimpleNamespace(get_last_error=lambda: 1400))


class InputTests(unittest.TestCase):
    def test_text_comes_as_utf_16_units(self) -> None:
        api = fake_api()
        docs_window.post_text(api, 7, "Aé😀")
        self.assertEqual([wparam for _, _, wparam, _ in api.user32.posted], [0x41, 0xE9, 0xD83D, 0xDE00])
        self.assertTrue(all(message == 0x0102 for _, message, _, _ in api.user32.posted))

    def test_a_key_carries_its_scan_code_and_the_extended_flag(self) -> None:
        api = fake_api()
        docs_window.post_key(api, 7, docs_window.KEYS["up"])
        docs_window.post_key(api, 7, docs_window.KEYS["enter"])
        up_pressed = 1 | (0x48 << 16) | (1 << 24)
        enter_pressed = 1 | (0x1C << 16)
        released = (1 << 30) | (1 << 31)
        self.assertEqual(api.user32.posted, [(7, 0x0100, 0x26, up_pressed), (7, 0x0101, 0x26, up_pressed | released),
                                             (7, 0x0100, 0x0D, enter_pressed),
                                             (7, 0x0101, 0x0D, enter_pressed | released)])

    def test_the_dedicated_keys_carry_the_extended_flag_and_the_others_do_not(self) -> None:
        # Without the flag GLFW reads End as the keypad's 1, Home as its 7, the arrows as 4, 8, 6 and 2 and Delete as
        # its point, which a text field ignores: the night run's End left the Assets filter's caret where it was.
        dedicated = {"end", "home", "left", "up", "right", "down", "delete"}
        for name, virtual_key in docs_window.KEYS.items():
            with self.subTest(key=name):
                api = fake_api()
                docs_window.post_key(api, 7, virtual_key)
                (_, down, _, pressed), (_, up, _, released) = api.user32.posted
                self.assertEqual((down, up), (0x0100, 0x0101))
                self.assertEqual((pressed >> 16) & 0xFF, MEASURED_SCAN_CODES[virtual_key])
                self.assertEqual(bool(pressed & (1 << 24)), name in dedicated)
                self.assertEqual(released, pressed | (1 << 30) | (1 << 31))

    def test_a_message_that_cannot_be_posted_is_an_error(self) -> None:
        with self.assertRaisesRegex(docs_window.CaptureError, "could not be posted.*error 1400"):
            docs_window.post_text(fake_api(fail=True), 7, "a")


class FakeDesk:
    """A desktop for Pointer and Guard: the editor is window 7, its 100x50 client area at screen (1000, 200), its title
    bar's point at (1025, 185); window 8 is a dialog of the editor's process. Another window, 3, is in front until the
    editor is brought there. The pointer goes where it is moved unless 'stuck'. 'actions' holds what reached the
    desktop; a case moves 'pointer', 'front' or 'under' (the window at every point), sets 'foreign' or holds
    'physical' buttons down to act as the user or another program. 'lock' and 'stopped' are WindowsDesk's. 'marks'
    holds what reached the held-button marker, which cannot be written while 'unmarkable'; 'blind' keeps the watch from
    seeing the run's input. 'hidden' names the windows nobody can see, with why; window 5 is a window of another
    program, 'program' (its name and elevation), and 'fronted_by_click' makes a press on the title bar's point bring
    the editor to the front. 'said' holds the lines for the run's log; 'move_refused' makes Windows refuse moves.
    'taken' is the pointer hidden and held by the editor."""

    PROCESSES = {3: 300, 4: 400, 5: 500, 7: 700, 8: 700}
    TITLE = (1025, 185)

    def __init__(self):
        self.front = 3
        self.under = 7
        self.pointer = (5, 5)
        self.stuck = False
        self.comes_to_front = True
        self.foreign = False
        self.physical = set()  # buttons the user holds down
        self.pressed = set()  # buttons the run holds down
        self.refused = set()  # the buttons whose presses and releases Windows refuses
        self.actions = []
        self.lock = threading.Lock()
        self.stopped = False
        self.marks = []
        self.unmarkable = False
        self.blind = False
        self.pressed_at = []
        self.hidden = {}
        self.program = ("USBLCD.exe", True)
        self.fronted_by_click = False
        self.said = []
        self.move_refused = False
        self.taken = False

    def holds_pointer(self, window: int) -> bool:
        return self.taken

    def nudge(self, dx: int, dy: int) -> None:
        self.actions.append(("nudge", dx, dy))

    def take(self) -> None:
        """The editor takes the pointer: hidden, at the middle of its client area."""
        self.taken = True
        self.pointer = (1050, 225)

    def give_back(self, point: tuple[int, int]) -> None:
        self.taken = False
        self.pointer = point

    def client_size(self, window: int) -> tuple[int, int]:
        return 100, 50

    def interruption(self) -> str:
        if self.stopped:
            return "a console event (Ctrl+C, Ctrl+Break or closing the console)"
        return "someone used the mouse or the keyboard" if self.foreign else ""

    def foreground(self) -> int:
        return self.front

    def settled_foreground(self) -> int:
        return self.front

    def same_process(self, one: int, other: int) -> bool:
        return self.PROCESSES.get(one, 0) == self.PROCESSES.get(other, -1)

    def bring_to_front(self, window: int) -> None:
        if self.comes_to_front:
            self.actions.append(("front", window))
            self.front = window

    def reaches_front(self, window: int) -> bool:
        return self.front == window

    def unseen(self, window: int) -> str:
        return self.hidden.get(window, "")

    def program_of(self, window: int) -> tuple[str, bool | None]:
        return self.program

    def say(self, line: str) -> None:
        self.said.append(line)

    def cursor(self) -> tuple[int, int]:
        return self.pointer

    def to_screen(self, window: int, x: int, y: int) -> tuple[int, int]:
        return 1000 + x, 200 + y

    def title_point(self, window: int) -> tuple[int, int]:
        return self.TITLE

    def window_at(self, point: tuple[int, int]) -> int:
        return self.under

    def buttons_down(self) -> set[str]:
        return self.physical | self.pressed

    def move(self, point: tuple[int, int]) -> None:
        if self.move_refused:
            raise docs_window.Refused("Windows refused the pointer input (error 5): the run stopped")
        self.actions.append(("move", point))
        if not self.stuck:
            self.pointer = point

    def mark_press(self, button: str) -> None:
        if self.unmarkable:
            raise docs_window.CaptureError("the held-button marker held.json cannot be written: access denied")
        self.marks.append(("mark", button))

    def unmark(self, button: str) -> None:
        self.marks.append(("unmark", button))

    def press(self, button: str, point: tuple[int, int]) -> int:
        reason = self.interruption()
        if reason:
            raise docs_window.Interrupted(f"{reason}: the run stopped and released the pointer")
        if button in self.refused:
            raise docs_window.Refused("Windows refused the pointer input (error 5): the run stopped")
        self.actions.append((button, True))
        self.pressed_at.append(point)
        self.pressed.add(button)
        if self.fronted_by_click and point == self.TITLE:
            self.front = 7
        return 0

    def release(self, button: str) -> None:
        try:
            if button in self.refused:
                raise docs_window.Refused("Windows refused the pointer input (error 5): the run stopped")
            self.actions.append((button, False))
            self.pressed.discard(button)
        finally:
            self.unmark(button)

    def confirm(self, seen: int) -> None:
        if self.blind:
            raise docs_window.Interrupted("the input watch did not see the run's own input, so it would not see the "
                                          "user's either: the run stopped")

    def chord(self, modifiers: list[int], key: int) -> int:
        reason = self.interruption()
        if reason:
            raise docs_window.Interrupted(f"{reason}: the run stopped and released the pointer")
        self.actions.append(("chord", modifiers, key))
        return 0

    def wheel(self, notches: int) -> None:
        self.actions.append(("wheel", notches))


class PointerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.desk = FakeDesk()
        self.guard = docs_window.Guard(self.desk)
        self.pointer = docs_window.Pointer(self.desk, 7, self.guard)

    def test_a_click_brings_the_editor_to_the_front_then_moves_presses_and_releases(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.pointer.release("left")
        self.pointer.move(99, 49)
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220)), ("left", True), ("left", False),
                                             ("move", (1099, 249))])

    def test_a_point_outside_the_client_area_is_refused_before_anything_moves(self) -> None:
        for x, y in ((100, 0), (0, 50), (-1, 0), (0, -1)):
            with self.subTest(point=(x, y)), \
                    self.assertRaisesRegex(docs_window.CaptureError, "outside the editor's 100x50 client area"):
                self.pointer.move(x, y)
        self.assertEqual(self.desk.actions, [])

    def test_an_editor_that_does_not_come_to_the_front_stops_the_run_untouched(self) -> None:
        self.desk.comes_to_front = False
        with self.assertRaisesRegex(docs_window.Interrupted, "could not be brought to the front"):
            self.pointer.move(1, 1)
        self.assertEqual(self.desk.actions, [])

    def hidden_front(self, **settings) -> docs_window.Pointer:
        """A page's pointer while window 5, another program's that nobody can see, holds the front, which Windows will
        not hand to the editor, as when the run began with it in front."""
        self.desk = FakeDesk()
        self.desk.front, self.desk.comes_to_front, self.desk.fronted_by_click = 5, False, True
        self.desk.hidden = {5: "it has no client area"}
        for name, value in settings.items():
            setattr(self.desk, name, value)
        self.guard = docs_window.Guard(self.desk)
        return docs_window.Pointer(self.desk, 7, self.guard)

    def test_a_hidden_window_in_front_is_clicked_past_once_on_the_editor_s_title_bar(self) -> None:
        pointer = self.hidden_front()
        pointer.park()
        title = FakeDesk.TITLE
        self.assertEqual(self.desk.actions, [("move", title), ("left", True), ("left", False), ("move", title)])
        self.assertEqual(self.desk.pressed_at, [title])
        self.assertEqual(self.desk.marks, [("mark", "left"), ("unmark", "left")])
        self.assertEqual((pointer.held, self.desk.front, pointer.fronted), ([], 7, True))
        self.assertEqual(self.desk.said, ["a window of USBLCD.exe that nobody can see (it has no client area; running "
                                          "elevated) holds the front: one click on the editor's title bar brings the "
                                          "editor there"])
        with self.assertRaisesRegex(docs_window.CaptureError, "before the pointer was moved"):
            pointer.press("left")  # the click put the pointer on the title bar, which is still no move onto the editor
        pointer.move(10, 20)
        pointer.park()
        self.assertEqual(self.desk.actions[4:], [("move", (1010, 220)), ("move", title)])  # no second click

    def test_the_log_says_whether_the_hidden_window_s_program_runs_elevated(self) -> None:
        for elevated, state in ((True, "running elevated"), (False, "not elevated"), (None, "elevation unknown")):
            with self.subTest(elevated=elevated):
                pointer = self.hidden_front(program=("tray.exe", elevated), hidden={5: "it lies off every monitor"})
                pointer.park()
                self.assertIn(f"a window of tray.exe that nobody can see (it lies off every monitor; {state})",
                              self.desk.said[0])

    def test_only_a_hidden_window_of_another_program_is_clicked_past(self) -> None:
        for name, front, hidden in (("a window anyone can see", 5, {}), ("the editor's own hidden dialog", 8,
                                                                         {8: "it has no client area"}),
                                    ("no window", 0, {0: "it has no client area"})):  # as Windows measures none
            with self.subTest(name):
                pointer = self.hidden_front(front=front, hidden=hidden)
                with self.assertRaisesRegex(docs_window.Interrupted, "^the editor's window could not be brought to "
                                            "the front: the run stopped$"):
                    pointer.park()
                self.assertEqual((self.desk.actions, self.desk.marks, self.desk.said), ([], [], []))

    def test_a_click_windows_refuses_holds_nothing_and_names_the_program_alone(self) -> None:
        for name, settings in (("the press", {"refused": {"left"}}), ("the move", {"move_refused": True})):
            with self.subTest(name):
                pointer = self.hidden_front(**settings)
                with self.assertRaisesRegex(docs_window.Interrupted, "^Windows refused the click on the editor's title "
                                            "bar while a hidden window of USBLCD.exe held the front: the run "
                                            "stopped$") as caught:
                    pointer.park()
                self.assertIsInstance(caught.exception.__cause__, docs_window.Refused)
                self.assertNotIsInstance(caught.exception, docs_window.Refused)
                self.assertEqual(pointer.held, [])
                before = list(self.desk.actions)
                pointer.let_go()
                self.assertEqual(self.desk.actions, before)  # no release: nothing was pressed
                self.assertNotIn(("left", False), self.desk.actions)
                self.assertNotIn(("left", True), self.desk.actions)
                self.assertEqual(self.desk.marks, [("mark", "left"), ("unmark", "left")] if name == "the press" else [])

    def test_an_editor_not_in_front_after_the_click_stops_the_run_without_another(self) -> None:
        pointer = self.hidden_front(fronted_by_click=False)
        with self.assertRaisesRegex(docs_window.Interrupted, "^the editor did not come to the front after one click on "
                                    "its title bar \\(a hidden window of USBLCD.exe held it\\): the run stopped$"):
            pointer.park()
        title = FakeDesk.TITLE
        self.assertEqual(self.desk.actions, [("move", title), ("left", True), ("left", False)])
        self.assertFalse(pointer.fronted)
        with self.assertRaisesRegex(docs_window.Interrupted, "did not come to the front"):
            pointer.park()  # a later step tries once more, never twice in one go
        self.assertEqual(self.desk.actions.count(("left", True)), 2)

    def test_the_click_keeps_every_guard_of_a_press(self) -> None:
        cases = (("someone's input", {"foreign": True}, docs_window.Interrupted, "someone used the mouse", []),
                 ("a button held", {"physical": {"middle"}}, docs_window.Interrupted, "a mouse button is held down",
                  [("move", FakeDesk.TITLE)]),
                 ("another window over the title bar", {"under": 4}, docs_window.Interrupted,
                  "another window lies over the editor", []),
                 ("the marker", {"unmarkable": True}, docs_window.CaptureError, "cannot be written",
                  [("move", FakeDesk.TITLE)]),
                 ("a pointer moved", {"stuck": True}, docs_window.Interrupted, "did not stay where it was put",
                  [("move", FakeDesk.TITLE)]))
        for name, settings, error, message, actions in cases:
            with self.subTest(name):
                pointer = self.hidden_front(**settings)
                with self.assertRaisesRegex(error, message):
                    pointer.park()
                self.assertEqual((self.desk.actions, pointer.held), (actions, []))

    def test_a_click_the_watch_does_not_see_stops_the_run_and_is_let_go(self) -> None:
        pointer = self.hidden_front(blind=True)
        with self.assertRaisesRegex(docs_window.Interrupted, "the input watch did not see the run's own input"):
            pointer.park()
        self.assertEqual(pointer.held, ["left"])  # Windows took the press
        pointer.let_go()
        self.assertEqual(self.desk.actions[-1], ("left", False))

    def test_a_pointer_the_user_moved_stops_every_next_step(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.pointer = (1011, 220)
        for name, step in (("move", lambda: self.pointer.move(30, 30)), ("press", lambda: self.pointer.press("right")),
                           ("release", lambda: self.pointer.release("left")), ("check", self.pointer.check),
                           ("park", self.pointer.park)):
            with self.subTest(step=name), self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220)), ("left", True)])

    def test_a_drag_goes_on_while_the_editor_holds_the_pointer(self) -> None:
        # A press on a number field, or the right button in the Scene view, hides the pointer and keeps it at the
        # middle.
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.take()
        self.pointer.check()
        self.pointer.move(30, 25)
        self.pointer.move(25, 20)
        self.pointer.release("left")
        self.pointer.check()  # the editor gives it back at its next frame
        self.desk.give_back((1010, 220))
        self.pointer.check()
        self.pointer.move(40, 30)
        self.assertEqual(self.desk.actions[1:], [("move", (1010, 220)), ("left", True), ("nudge", 20, 5),
                                                 ("nudge", -5, -5), ("left", False), ("move", (1040, 230))])

    def test_a_press_without_a_hold_moves_to_points(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.pointer.move(30, 25)
        self.assertEqual(self.desk.actions[-1], ("move", (1030, 225)))

    def test_the_user_s_mouse_stops_a_drag_whose_pointer_the_editor_holds(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.take()
        self.desk.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
            self.pointer.check()

    def test_a_pointer_hidden_without_a_press_of_the_run_counts_as_moved(self) -> None:
        self.pointer.move(10, 20)
        self.desk.take()
        with self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
            self.pointer.check()

    def test_the_next_step_waits_until_the_editor_gave_the_pointer_back(self) -> None:
        for name, step in (("move", lambda: self.pointer.move(40, 30)), ("press", lambda: self.pointer.press("left"))):
            with self.subTest(step=name):
                self.setUp()
                self.pointer.move(10, 20)
                self.pointer.press("right")
                self.desk.take()
                self.pointer.release("right")
                looks = []

                def cursor() -> tuple[int, int]:
                    looks.append(len(self.desk.actions))
                    if len(looks) == 6:
                        self.desk.give_back((1010, 220))
                    return self.desk.pointer

                self.desk.cursor = cursor
                before = len(self.desk.actions)
                step()
                self.assertGreaterEqual(looks.count(before), 6)  # nothing went while the editor held it
                self.assertNotIn("nudge", [action[0] for action in self.desk.actions])
                self.assertFalse(self.guard.lent and name == "move")

    def test_an_editor_that_keeps_the_pointer_after_the_button_came_up_stops_the_run(self) -> None:
        now = [100.0]
        self.guard.clock = lambda: now[0]
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.take()
        now[0] += 60.0  # a long drag is no reason
        self.pointer.check()
        self.pointer.release("left")
        self.pointer.check()
        now[0] += docs_window.GIVE_BACK_SECONDS - 0.01
        self.pointer.check()
        now[0] += 0.02
        for step in (self.pointer.check, lambda: self.pointer.move(40, 30)):
            with self.subTest(step=step), \
                    self.assertRaisesRegex(docs_window.Interrupted, "still held the pointer 1 s after the button"):
                step()

    def test_a_pointer_given_back_elsewhere_counts_as_moved(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.take()
        self.pointer.release("left")
        self.desk.give_back((1050, 225))
        with self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
            self.pointer.check()

    def test_a_pointer_given_back_between_two_looks_is_where_it_was_put(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.pointer = (1050, 225)
        self.desk.holds_pointer = lambda window: self.desk.give_back((1010, 220))
        self.pointer.check()

    def test_another_window_in_front_stops_every_next_step(self) -> None:
        self.pointer.move(10, 20)
        for front in (3, 8, 0):  # once the editor was in front, not even its own dialog or none may take its place
            self.desk.front = front
            for step in (lambda: self.pointer.move(30, 30), lambda: self.pointer.press("left"), self.pointer.check):
                with self.subTest(front=front, step=step), \
                        self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
                    step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220))])

    def test_someone_s_input_stops_every_next_step(self) -> None:
        self.pointer.move(10, 20)
        self.desk.foreign = True
        for step in (lambda: self.pointer.move(30, 30), lambda: self.pointer.press("left"), self.pointer.check,
                     self.pointer.park):
            with self.subTest(step=step), \
                    self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220))])

    def test_a_button_held_down_stops_a_press_unpressed(self) -> None:
        self.pointer.move(10, 20)
        self.desk.physical = {"middle"}
        with self.assertRaisesRegex(docs_window.Interrupted, "a mouse button is held down"):
            self.pointer.press("left")
        self.desk.physical = set()
        self.pointer.press("left")
        self.pointer.press("right")  # what the run holds itself does not count
        self.assertEqual(self.desk.actions[1:], [("move", (1010, 220)), ("left", True), ("right", True)])

    def test_a_press_over_another_window_stops_the_run_unpressed(self) -> None:
        self.pointer.move(10, 20)
        self.desk.under = 4  # another program's window over the editor at the pointer
        with self.assertRaisesRegex(docs_window.Interrupted, "another window lies under the pointer"):
            self.pointer.press("left")
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220))])

    def test_a_pointer_that_does_not_stay_where_it_was_put_stops_the_run(self) -> None:
        self.desk.stuck = True
        with self.assertRaisesRegex(docs_window.Interrupted, "did not stay where it was put"):
            self.pointer.move(10, 20)

    def test_park_brings_the_editor_to_the_front_and_puts_the_pointer_on_its_title_bar(self) -> None:
        self.pointer.park()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1025, 185))])
        self.assertEqual(self.guard.placed, (1025, 185))
        with self.assertRaisesRegex(docs_window.CaptureError, "before the pointer was moved"):
            self.pointer.press("left")  # parking is no move onto the editor

    def test_before_the_editor_comes_to_the_front_only_the_run_s_windows_or_none_may_be(self) -> None:
        for front, allowed in ((3, True), (0, True), (8, True), (7, True), (4, False)):
            with self.subTest(front=front):
                desk = FakeDesk()
                pointer = docs_window.Pointer(desk, 7, docs_window.Guard(desk))
                desk.front = front
                if allowed:
                    pointer.move(1, 1)
                    self.assertEqual(desk.actions[-1], ("move", (1001, 201)))
                else:
                    with self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
                        pointer.move(1, 1)
                    self.assertEqual(desk.actions, [])

    def test_the_guard_holds_across_pages(self) -> None:
        self.pointer.move(10, 20)
        self.desk.front = 4  # the page's editor closed, and Windows put window 4 in front
        self.pointer.leave()
        second = docs_window.Pointer(self.desk, 9, self.guard)
        second.check()  # as the run left it
        self.desk.pointer = (0, 0)  # the user moved the pointer between the pages
        for step in (second.park, lambda: second.move(1, 1), second.check):
            with self.subTest(step=step), self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
                step()
        self.desk.pointer = (1010, 220)
        self.desk.front = 3  # the user brought another window to the front between the pages
        with self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
            second.park()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220))])

    def test_the_guard_starts_from_the_desktop_as_the_run_found_it(self) -> None:
        self.desk.pointer = (6, 5)  # moved before the first page touched anything
        with self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
            self.pointer.park()
        self.assertEqual(self.desk.actions, [])

    def test_let_go_releases_what_a_stopped_drag_held_once(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("right")
        self.desk.pointer = (0, 0)
        with self.assertRaises(docs_window.Interrupted):
            self.pointer.move(20, 20)
        self.pointer.let_go()
        self.pointer.let_go()
        self.assertEqual(self.desk.actions[-2:], [("right", True), ("right", False)])

    def test_a_refused_release_is_tried_again_by_let_go(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.refused = {"left"}
        with self.assertRaises(docs_window.Interrupted):
            self.pointer.release("left")
        self.desk.refused = set()
        self.pointer.let_go()
        self.assertEqual(self.desk.actions[-2:], [("left", True), ("left", False)])

    def test_a_press_refused_before_it_went_holds_nothing_and_is_never_released(self) -> None:
        cases = (("someone's input", lambda desk: setattr(desk, "foreign", True), docs_window.Interrupted,
                  "someone used the mouse or the keyboard"),
                 ("a stopped run", lambda desk: setattr(desk, "stopped", True), docs_window.Interrupted,
                  "^a console event"),
                 ("Windows refusing the press", lambda desk: desk.refused.add("left"), docs_window.Interrupted,
                  "Windows refused"),
                 ("the marker", None, docs_window.CaptureError, "cannot be written"))
        for name, change, error, message in cases:
            with self.subTest(name):
                desk = FakeDesk()
                pointer = docs_window.Pointer(desk, 7, docs_window.Guard(desk))
                pointer.move(10, 20)
                if change is None:
                    desk.unmarkable = True
                else:  # the change comes after the press's last check, just before its sending
                    window_at = desk.window_at
                    desk.window_at = lambda point, change=change, desk=desk, window_at=window_at: (
                        window_at(point), change(desk))[0]
                with self.assertRaisesRegex(error, message):
                    pointer.press("left")
                self.assertEqual(pointer.held, [])
                desk.foreign = desk.stopped = False
                desk.refused = set()
                pointer.let_go()
                self.assertEqual(desk.actions, [("front", 7), ("move", (1010, 220))])
                self.assertEqual(desk.marks, [] if change is None else [("mark", "left"), ("unmark", "left")])

    def test_the_marker_is_written_before_the_press_s_last_checks_and_the_press_goes_where_they_found_it(self) -> None:
        order = []
        for name in ("mark_press", "cursor", "buttons_down", "window_at", "press"):
            method = getattr(self.desk, name)
            setattr(self.desk, name, lambda *arguments, method=method, name=name: (order.append(name),
                                                                                    method(*arguments))[1])
        self.pointer.move(10, 20)
        order.clear()
        self.pointer.press("left")
        self.assertEqual(order[0], "mark_press")
        self.assertEqual(order[-2:], ["window_at", "press"])
        self.assertIn("cursor", order[1:-2])
        self.assertEqual(self.desk.pressed_at, [(1010, 220)])
        self.assertEqual(self.desk.marks, [("mark", "left")])

    def test_a_press_the_watch_did_not_see_went_so_let_go_releases_it(self) -> None:
        self.pointer.move(10, 20)
        self.desk.blind = True
        with self.assertRaisesRegex(docs_window.Interrupted, "did not see the run's own input"):
            self.pointer.press("left")
        self.assertEqual(self.pointer.held, ["left"])
        self.pointer.let_go()
        self.assertEqual(self.desk.actions[-2:], [("left", True), ("left", False)])
        self.assertEqual(self.desk.marks, [("mark", "left"), ("unmark", "left")])

    def test_let_go_tries_every_button_when_one_is_refused(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.pointer.press("right")
        self.desk.refused = {"right"}
        self.pointer.let_go()
        self.assertEqual(self.desk.actions[-1], ("left", False))
        self.assertEqual(self.pointer.held, [])

    def test_a_press_before_the_first_move_is_refused_and_a_check_passes(self) -> None:
        self.pointer.check()
        with self.assertRaisesRegex(docs_window.CaptureError, "before the pointer was moved"):
            self.pointer.press("left")
        self.assertEqual(self.desk.actions, [])

    def test_a_move_or_park_onto_another_program_s_window_stops_the_run_unmoved(self) -> None:
        self.desk.under = 4  # a topmost window of another program over the editor where the pointer would go
        for step in (lambda: self.pointer.move(10, 20), self.pointer.park):
            with self.subTest(step=step), self.assertRaisesRegex(
                    docs_window.Interrupted, "another window lies over the editor where the pointer would go"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7)])
        self.assertEqual(self.guard.placed, (5, 5))

    def test_a_stopped_run_sends_nothing_more_and_its_held_button_is_released(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        capture = docs_window.WindowsCapture.__new__(docs_window.WindowsCapture)  # a run's capture on the fake desk
        capture.desk, capture.live = self.desk, self.pointer
        capture.stop()
        self.assertEqual(self.desk.actions[-1], ("left", False))
        for step in (lambda: self.pointer.move(30, 30), lambda: self.pointer.press("right"),
                     lambda: self.pointer.release("left"), self.pointer.check, capture.check):
            with self.subTest(step=step), self.assertRaisesRegex(docs_window.Interrupted, "^a console event"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220)), ("left", True), ("left", False)])

    def test_a_release_of_a_button_let_go_already_sends_nothing(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.pointer.let_go()
        self.pointer.release("left")
        self.assertEqual(self.desk.actions[-2:], [("left", True), ("left", False)])

    def test_a_console_handler_s_stop_never_comes_between_a_press_and_its_sending(self) -> None:
        self.race(lambda capture: capture.stop)
        self.assertTrue(self.desk.stopped)

    def test_another_thread_s_let_go_never_comes_between_a_press_and_its_sending(self) -> None:
        self.race(lambda capture: self.pointer.let_go)
        self.assertFalse(self.desk.stopped)

    def race(self, stopper) -> None:
        """Presses on one thread, and while the press is being sent, calls stopper(capture) on another."""
        entered, proceed = threading.Event(), threading.Event()
        press = self.desk.press

        def slow_press(name: str, point: tuple[int, int]) -> int:
            entered.set()
            proceed.wait(10)  # the press is being sent
            return press(name, point)

        self.desk.press = slow_press
        self.pointer.move(10, 20)
        capture = docs_window.WindowsCapture.__new__(docs_window.WindowsCapture)
        capture.desk, capture.live = self.desk, self.pointer
        pressing = threading.Thread(target=self.pointer.press, args=("left",))
        pressing.start()
        self.assertTrue(entered.wait(10))
        stopping = threading.Thread(target=stopper(capture))
        stopping.start()
        stopping.join(0.2)
        self.assertTrue(stopping.is_alive())  # it waits for the press to be sent
        self.assertNotIn(("left", False), self.desk.actions)
        proceed.set()
        pressing.join(10)
        stopping.join(10)
        self.assertEqual(self.desk.actions[-2:], [("left", True), ("left", False)])
        self.assertEqual((self.pointer.held, self.desk.pressed), ([], set()))


class Point:
    def __init__(self, x: int = 0, y: int = 0):
        self.x, self.y = x, y


class FakeInputType(type):
    def __mul__(cls, count: int):
        """As a ctypes array type: called, the inputs of one SendInput call."""
        return lambda: [cls() for _ in range(count)]


class FakeInput(metaclass=FakeInputType):
    def __init__(self):
        self.type = None
        self.mi = types.SimpleNamespace(dx=0, dy=0, mouseData=0, dwFlags=0, dwExtraInfo=0)
        self.ki = types.SimpleNamespace(wVk=0, wScan=0, dwFlags=0, dwExtraInfo=0)


class Rect:
    def __init__(self):
        self.left = self.top = self.right = self.bottom = 0


class Dword:
    def __init__(self, value: int = 0):
        self.value = value


class FakeDesktop32:
    """user32 as WindowsDesk and draw_cursor use it. The virtual screen spans 3840x1080 from (-1920, 0), and SendInput
    puts the pointer where Windows would, 'off' pixels away, or leaves it unless it 'lands'; it inserts all of a call's
    inputs, or the first 'sent' of them; the input watch's ledger sees each inserted input unless it is 'blind'. Window
    7 lies under every point, as child 70; its client area, 100x50, starts at screen (1000, 200) below a title bar from
    y 'top'. The foreground, window 3, belongs to thread 40 of
    process 300, and window 7 to thread 41 of process 700, as does window 8. 'down' holds the virtual-key codes of
    the buttons down."""

    def __init__(self, swapped: bool = False, sent: int | None = None, lands: bool = True, late: int = 0,
                 off: tuple[int, int] = (0, 0), blind: bool = False, top: int = 169):
        self.swapped = swapped
        self.sent = sent
        self.lands = lands
        self.late = late  # how many reads of the pointer pass before a sent move lands
        self.off = off
        self.blind = blind
        self.top = top
        self.watch = docs_window.InputLedger()
        self.down = set()
        self.last_error = 5
        self.tick = 1000  # when Windows last took input: each inserted input, the run's own too, moves it on
        self.no_last_input = False
        self.pending = None
        self.cursor = (0, 0)
        self.front = 3
        self.calls = []
        self.window_rects = {}
        self.client_rects = {}
        self.gone = set()
        self.closing = set()  # windows gone between the measure of their client area and that of the whole window
        self.entries = []  # every SendInput entry, as sent
        self.errors = []  # the last error each SendInput call leaves, in turn (else last_error stays)

    def MapVirtualKeyW(self, code, kind):  # noqa: N802
        assert kind == 0, kind
        return CHORD_SCAN_CODES[code]

    def GetSystemMetrics(self, index):  # noqa: N802 (Windows' names, here and below)
        return {76: -1920, 77: 0, 78: 3840, 79: 1080, 23: int(self.swapped)}[index]

    def SendInput(self, count, entries, size):  # noqa: N802
        assert len(entries) == count and size == 40
        if self.errors:
            self.last_error = self.errors.pop(0)
        inserted = count if self.sent is None else min(self.sent, count)
        for entry in entries:
            self.entries.append(entry)
            if entry.type == 1:  # INPUT_KEYBOARD
                self.calls.append(("key", count, entry.ki.wVk, entry.ki.wScan, entry.ki.dwFlags, entry.ki.dwExtraInfo))
                continue
            self.calls.append(("send", count, entry.type, entry.mi.dx, entry.mi.dy, entry.mi.dwFlags,
                               entry.mi.dwExtraInfo))
        for entry in entries[:inserted]:
            self.tick += 1
            if entry.type == 1:
                if not self.blind:
                    self.watch.saw_key(True, entry.ki.dwExtraInfo)
                continue
            if not self.blind:
                message = docs_window.WM_MOUSEMOVE if entry.mi.dwFlags & 0x0001 else 0x0201
                self.watch.saw_mouse(message, True, entry.mi.dwExtraInfo)
            if entry.mi.dwFlags & 0x8000 and self.lands:
                self.pending = [(-1920 + entry.mi.dx * 3840 // 65536 + self.off[0],
                                 entry.mi.dy * 1080 // 65536 + self.off[1]), self.late]
        return inserted

    def GetLastInputInfo(self, info):  # noqa: N802
        if self.no_last_input:
            return 0
        info.dwTime = self.tick
        return 1

    def GetAsyncKeyState(self, key):  # noqa: N802
        return -32768 if key in self.down else 0

    def GetCursorPos(self, point):  # noqa: N802
        if self.pending is not None:
            if self.pending[1] == 0:
                self.cursor, self.pending = self.pending[0], None
            else:
                self.pending[1] -= 1
        point.x, point.y = self.cursor
        return 1

    def SetCursorPos(self, x, y):  # noqa: N802
        self.calls.append(("set", x, y))
        self.cursor = (x, y)
        return 1

    def GetForegroundWindow(self):  # noqa: N802
        return self.front

    def GetWindowThreadProcessId(self, window, process):  # noqa: N802
        if process is not None:
            process.value = {3: 300, 5: 500, 7: 700, 8: 700}[window]
        return {3: 40, 5: 50, 7: 41, 8: 41}[window]

    def GetWindowRect(self, window, rect):  # noqa: N802
        if window in self.gone or window in self.closing:
            return 0
        rect.left, rect.top, rect.right, rect.bottom = self.window_rects.get(window, (992, self.top, 1108, 258))
        return 1

    def GetClientRect(self, window, rect):  # noqa: N802
        if window in self.gone:
            return 0
        rect.left, rect.top, rect.right, rect.bottom = self.client_rects.get(window, (0, 0, 100, 50))
        return 1

    def MonitorFromRect(self, rect, flags):  # noqa: N802
        assert flags == 0  # MONITOR_DEFAULTTONULL: no monitor when none holds a part of it
        left, top, right, bottom = -1920, 0, 1920, 1080  # the two monitors
        return int(rect.left < right and rect.right > left and rect.top < bottom and rect.bottom > top)

    def AttachThreadInput(self, own, other, attach):  # noqa: N802
        self.calls.append(("attach", own, other, attach))
        return 1

    def BringWindowToTop(self, window):  # noqa: N802
        self.calls.append(("top", window))
        return 1

    def SetForegroundWindow(self, window):  # noqa: N802
        self.calls.append(("front", window))
        self.front = window
        return 1

    def WindowFromPoint(self, point):  # noqa: N802
        self.calls.append(("at", point.x, point.y))
        return 70

    def GetAncestor(self, window, kind):  # noqa: N802
        return {(70, 2): 7}[(window, kind)]

    def ClientToScreen(self, window, point):  # noqa: N802
        point.x += 1000
        point.y += 200
        return 1

    def GetCursorInfo(self, info):  # noqa: N802
        info.flags, info.hCursor, info.ptScreenPos = self.cursor_shown, 55, Point(1300, 600)
        return 1

    def GetIconInfo(self, cursor, icon):  # noqa: N802
        icon.xHotspot, icon.yHotspot, icon.hbmMask, icon.hbmColor = 6, 2, 61, 62
        return 1

    def DrawIconEx(self, memory, x, y, cursor, width, height, step, brush, flags):  # noqa: N802
        self.calls.append(("draw", memory, x, y, cursor, flags))
        return 1


class FakeKernel32:
    """kernel32 and advapi32 as WindowsDesk uses them. The run lock is a named mutex: 'wait' is what
    WaitForSingleObject answers (0: taken; 0x80: taken, its last holder having ended without letting go; 0x102: another
    run holds it), 'no_mutex' makes CreateMutexW fail, and 'lock_calls' records the lock's calls in order. For
    program_of, process 500 is 'image' (None: Windows will not name it), elevated as 'elevated' says (None: Windows
    will not say); 'closed' holds the process and token handles closed."""

    MUTEX = 61

    def __init__(self, user32: FakeDesktop32):
        self.user32 = user32
        self.wait = 0
        self.no_mutex = False
        self.lock_calls = []
        self.image = "C:\\Program Files (x86)\\Vendor\\USBLCD.exe"
        self.elevated = True
        # GetTickCount reads the clock this many milliseconds past Windows' last input, one entry a read (the last one
        # stays); 'on_clock' runs at each read, before it.
        self.clock = [31]
        self.on_clock = None
        self.opens = True
        self.token = True
        self.closed = []

    def GetCurrentThreadId(self):  # noqa: N802 (Windows' names, here and below)
        return 9

    def GetTickCount(self):  # noqa: N802
        if self.on_clock is not None:
            self.on_clock()
        ahead = self.clock.pop(0) if len(self.clock) > 1 else self.clock[0]
        return (self.user32.tick + ahead) & 0xFFFFFFFF

    def CreateMutexW(self, attributes, owned, name):  # noqa: N802
        self.lock_calls.append(("create", attributes, owned, name))
        if self.no_mutex:
            self.user32.last_error = 5
            return 0
        return self.MUTEX

    def WaitForSingleObject(self, handle, milliseconds):  # noqa: N802
        self.lock_calls.append(("wait", handle, milliseconds))
        return self.wait

    def ReleaseMutex(self, handle):  # noqa: N802
        self.lock_calls.append(("release", handle))
        return 1

    def CloseHandle(self, handle):  # noqa: N802
        value = getattr(handle, "value", handle)  # a HANDLE object, as ctypes passes one, or a number
        if value == self.MUTEX:
            self.lock_calls.append(("close", value))
        else:
            self.closed.append(value)
        return 1

    def OpenProcess(self, access, inherit, process):  # noqa: N802
        assert (access, inherit) == (0x1000, False)
        return 5000 + process if self.opens else 0

    def QueryFullProcessImageNameW(self, handle, flags, image, size):  # noqa: N802
        assert (handle, flags, size.value) == (5500, 0, 32768)
        if self.image is None:
            return 0
        image.value = self.image
        return 1

    def OpenProcessToken(self, handle, access, token):  # noqa: N802
        assert (handle, access) == (5500, 0x0008)
        token.value = 77
        return int(self.token)

    def GetTokenInformation(self, token, kind, value, size, returned):  # noqa: N802
        assert (token.value, kind, size) == (77, 20, 4)
        if self.elevated is None:
            return 0
        value.value = int(self.elevated)
        return 1


class LateLedger(docs_window.InputLedger):
    """A ledger fed as the input watch's thread feeds it: the hook calls Windows gave the watch wait in 'waiting' until
    the run asks whether it caught up, which runs them first; 'answers' False leaves the question unanswered. 'asked'
    holds each question's deadline."""

    def __init__(self):
        super().__init__()
        self.waiting = []
        self.answers = True
        self.asked = []

    def caught_up(self, deadline: float) -> bool:
        self.asked.append(deadline)
        if not self.answers:
            return False
        while self.waiting:
            self.waiting.pop(0)()
        return True


class Buffer:
    def __init__(self, size):
        self.size = size
        self.value = ""


def desktop_api(**options):
    user32 = FakeDesktop32(**options)
    user32.cursor_shown = 1
    deleted = []
    kernel32 = FakeKernel32(user32)
    return types.SimpleNamespace(
        user32=user32, kernel32=kernel32, advapi32=kernel32,
        gdi32=types.SimpleNamespace(DeleteObject=deleted.append, deleted=deleted),
        ctypes=types.SimpleNamespace(byref=lambda value: value, sizeof=lambda value: 40,
                                     get_last_error=lambda: user32.last_error, create_unicode_buffer=Buffer),
        wintypes=types.SimpleNamespace(POINT=Point, RECT=Rect, DWORD=Dword, HANDLE=Dword), INPUT=FakeInput,
        LASTINPUTINFO=lambda: types.SimpleNamespace(cbSize=0, dwTime=0),
        CURSORINFO=lambda: types.SimpleNamespace(cbSize=0, flags=0, hCursor=None, ptScreenPos=Point()),
        ICONINFO=lambda: types.SimpleNamespace(xHotspot=0, yHotspot=0, hbmMask=None, hbmColor=None))


# How far past docs_window's OWN_INPUT_WAIT_SECONDS deadline a stall sleeps. time.monotonic on Windows moves in steps of
# the system timer (about 15.6 ms before Python 3.13), so a sleep 10 ms past the deadline can read as short of it; one
# well over a step past it ends past it wherever in their steps the deadline's read and the next fall.
PAST_DEADLINE_SECONDS = 0.05


class DesktopTests(unittest.TestCase):
    def setUp(self) -> None:
        self.marker = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory())) / "held.json"

    def desk_of(self, api) -> docs_window.WindowsDesk:
        return docs_window.WindowsDesk(api, api.user32.watch, self.marker)

    def write_record(self, buttons: list, last_input: int | None = 1000) -> str:
        """A marker as a run of this tool wrote it; its text."""
        text = json.dumps({"input": last_input, "buttons": buttons})
        self.marker.write_text(text, encoding="utf-8")
        return text

    def own_record(self, buttons: list, last_input: int | None) -> dict:
        return {"input": last_input, "buttons": buttons}

    LOCK_TAKEN = [("create", None, False, docs_window.RUN_LOCK_NAME), ("wait", FakeKernel32.MUTEX, 0)]
    LOCK_LET_GO = [("release", FakeKernel32.MUTEX), ("close", FakeKernel32.MUTEX)]

    def test_every_pixel_of_a_screen_has_a_normalised_coordinate_that_maps_back_to_it(self) -> None:
        for origin, size in ((0, 1080), (0, 1920), (-1920, 3840), (-2560, 7680), (0, 65536)):
            with self.subTest(origin=origin, size=size):
                for pixel in range(origin, origin + size):
                    coordinate = docs_window.absolute(pixel, origin, size)
                    self.assertTrue(0 <= coordinate <= 65535)
                    self.assertEqual(origin + coordinate * size // 65536, pixel)

    def test_a_move_is_one_absolute_send_input_on_the_virtual_screen(self) -> None:
        api = desktop_api()
        self.desk_of(api).move((-5, 1079))
        x, y = docs_window.absolute(-5, -1920, 3840), docs_window.absolute(1079, 0, 1080)
        self.assertEqual(api.user32.calls, [("send", 1, 0, x, y, 0x0001 | 0x4000 | 0x8000, docs_window.RUN_TAG)])
        self.assertEqual(api.user32.cursor, (-5, 1079))

    def test_a_window_holds_a_pointer_that_is_hidden_inside_its_client_area(self) -> None:
        # The client area of window 7 is 100x50 from (1000, 200).
        for flags, cursor, x, y, held in ((0, 55, 1050, 225, True), (1, None, 1050, 225, True),
                                          (1, 55, 1050, 225, False),
                                          (0, 55, 1000, 200, True), (0, 55, 1099, 249, True), (0, 55, 999, 225, False),
                                          (0, 55, 1100, 225, False), (0, 55, 1050, 199, False),
                                          (0, 55, 1050, 250, False)):
            with self.subTest(flags=flags, cursor=cursor, x=x, y=y):
                api = desktop_api()

                def info_of(info, flags=flags, cursor=cursor, x=x, y=y) -> int:
                    info.flags, info.hCursor, info.ptScreenPos = flags, cursor, Point(x, y)
                    return 1

                api.user32.GetCursorInfo = info_of
                self.assertEqual(self.desk_of(api).holds_pointer(7), held)

    def test_a_pointer_windows_cannot_tell_about_is_not_held(self) -> None:
        api = desktop_api()
        api.user32.GetCursorInfo = lambda info: 0
        self.assertFalse(self.desk_of(api).holds_pointer(7))

    def test_a_nudge_is_one_relative_send_input_nothing_waits_for(self) -> None:
        api = desktop_api(lands=False)
        self.desk_of(api).nudge(-7, 3)
        self.assertEqual(api.user32.calls, [("send", 1, 0, -7, 3, 0x0001, docs_window.RUN_TAG)])

    def test_a_nudge_of_no_distance_sends_nothing(self) -> None:
        api = desktop_api()
        self.desk_of(api).nudge(0, 0)
        self.assertEqual(api.user32.calls, [])

    def test_a_nudge_after_someone_s_input_is_not_sent(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        api.user32.watch.saw_mouse(docs_window.WM_MOUSEMOVE, False, 0)
        with self.assertRaisesRegex(docs_window.Interrupted, "used the mouse"):
            desk.nudge(1, 1)
        self.assertEqual(api.user32.calls, [])

    def test_a_move_that_lands_late_is_waited_for_and_not_put_right(self) -> None:
        api = desktop_api(late=5)
        self.desk_of(api).move((300, 40))
        self.assertEqual([call[0] for call in api.user32.calls], ["send"])
        self.assertEqual(api.user32.cursor, (300, 40))

    def test_a_move_that_lands_a_pixel_off_is_put_right(self) -> None:
        for off in ((1, 0), (0, -1), (1, 1)):
            with self.subTest(off=off):
                api = desktop_api(off=off)
                self.desk_of(api).move((300, 40))
                self.assertEqual(api.user32.calls[-1], ("set", 300, 40))
                self.assertEqual(api.user32.cursor, (300, 40))

    def test_a_move_that_lands_farther_stops_the_run_where_it_is(self) -> None:
        for options in ({"off": (2, 0)}, {"off": (0, -40)}, {"lands": False}):
            with self.subTest(options=options):
                api = desktop_api(**options)
                with self.assertRaisesRegex(docs_window.Interrupted, "someone moved it"):
                    self.desk_of(api).move((300, 40))
                self.assertNotIn("set", [call[0] for call in api.user32.calls])

    def test_every_input_carries_the_run_s_tag_and_the_watch_counts_it(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.move((300, 40))
        desk.confirm(desk.press("left", (300, 40)))
        desk.release("left")
        self.assertEqual([call[6] for call in api.user32.calls], [docs_window.RUN_TAG] * 4)
        self.assertEqual(api.user32.watch.ours, 4)

    def test_a_press_goes_with_a_move_to_its_point_in_one_send_input_call(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        seen = desk.press("left", (-5, 1079))
        x, y = docs_window.absolute(-5, -1920, 3840), docs_window.absolute(1079, 0, 1080)
        self.assertEqual(api.user32.calls, [("send", 2, 0, x, y, 0x0001 | 0x4000 | 0x8000, docs_window.RUN_TAG),
                                            ("send", 2, 0, 0, 0, 0x0002, docs_window.RUN_TAG)])
        self.assertEqual((seen, api.user32.watch.ours), (0, 2))
        desk.confirm(seen)

    def test_a_press_windows_takes_only_in_part_did_not_go(self) -> None:
        with self.assertRaisesRegex(docs_window.Interrupted, "refused the pointer input"):
            self.desk_of(desktop_api(sent=1)).press("left", (300, 40))  # the move went, the press did not

    def test_after_someone_s_input_no_move_or_press_goes_but_a_release_does(self) -> None:
        api = desktop_api()
        api.user32.watch.foreign = True
        desk = self.desk_of(api)
        for step in (lambda: desk.move((300, 40)), lambda: desk.press("left", (300, 40))):
            with self.subTest(step=step), \
                    self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
                step()
        self.assertEqual(api.user32.calls, [])
        desk.release("left")
        self.assertEqual([call[5] for call in api.user32.calls], [0x0004])

    def test_after_a_console_event_no_move_or_press_goes_but_a_release_does(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.stopped = True
        for step in (lambda: desk.move((300, 40)), lambda: desk.press("left", (300, 40))):
            with self.subTest(step=step), self.assertRaisesRegex(docs_window.Interrupted, "^a console event"):
                step()
        self.assertEqual(api.user32.calls, [])
        desk.release("left")
        self.assertEqual([call[5] for call in api.user32.calls], [0x0004])

    def test_after_the_input_watch_stopped_no_move_or_press_goes_but_a_release_does(self) -> None:
        api = desktop_api()
        api.user32.watch.alive = lambda: False
        desk = self.desk_of(api)
        for step in (lambda: desk.move((300, 40)), lambda: desk.press("left", (300, 40))):
            with self.subTest(step=step), \
                    self.assertRaisesRegex(docs_window.Interrupted, "^the input watch stopped, so the run would not"):
                step()
        self.assertEqual(api.user32.calls, [])
        desk.release("left")
        self.assertEqual([call[5] for call in api.user32.calls], [0x0004])

    def test_input_the_watch_does_not_see_stops_the_run_but_a_release_goes(self) -> None:
        api = desktop_api(blind=True)
        desk = self.desk_of(api)
        with unittest.mock.patch.object(docs_window, "WATCH_SECONDS", 0.05):
            for step in (lambda: desk.move((300, 40)), lambda: desk.confirm(desk.press("left", (300, 40)))):
                with self.subTest(step=step), \
                        self.assertRaisesRegex(docs_window.Interrupted, "did not see the run's own input"):
                    step()
            desk.release("left")

    def test_the_ledger_counts_the_run_s_input_and_leaves_another_program_s_moves_to_the_guard(self) -> None:
        ledger = docs_window.InputLedger()
        ledger.saw_mouse(docs_window.WM_MOUSEMOVE, True, docs_window.RUN_TAG)
        ledger.saw_mouse(0x0201, True, docs_window.RUN_TAG)  # the run's own press
        ledger.saw_key(True, docs_window.RUN_TAG)
        ledger.saw_mouse(docs_window.WM_MOUSEMOVE, True, 0)  # another program's move: the guard sees the pointer move
        self.assertEqual((ledger.foreign, ledger.ours), (False, 3))

    def test_the_run_s_tag_is_this_process_s_so_another_run_s_input_is_someone_s(self) -> None:
        self.assertEqual(docs_window.RUN_TAG, 0x434E4A44 ^ os.getpid())
        self.assertLess(docs_window.RUN_TAG, 2 ** 32)  # all the hooks get of dwExtraInfo
        for name, tag in (("another run of this tool", 0x434E4A44 ^ (os.getpid() + 4)),
                          ("a run of an older version, whose tag had no process", 0x434E4A44)):
            for message in (0x0201, 0x0202, 0x020A):  # a press, a release, the wheel
                with self.subTest(name, message=message):
                    ledger = docs_window.InputLedger()
                    ledger.saw_mouse(message, True, tag)
                    self.assertEqual((ledger.foreign, ledger.ours), (True, 0))
            with self.subTest(name, input="key"):
                ledger = docs_window.InputLedger()
                ledger.saw_key(True, tag)
                self.assertEqual((ledger.foreign, ledger.ours), (True, 0))
            with self.subTest(name, input="move"):  # its move is left to the guard, which sees the pointer go
                ledger = docs_window.InputLedger()
                ledger.saw_mouse(docs_window.WM_MOUSEMOVE, True, tag)
                self.assertEqual((ledger.foreign, ledger.ours), (False, 0))

    def test_the_ledger_takes_every_other_input_as_someone_s(self) -> None:
        for name, see in (("a person's move, whatever it carries",
                           lambda ledger: ledger.saw_mouse(docs_window.WM_MOUSEMOVE, False, docs_window.RUN_TAG)),
                          ("a person's key", lambda ledger: ledger.saw_key(False, 0)),
                          ("another program's key", lambda ledger: ledger.saw_key(True, 0)),
                          ("another program's wheel", lambda ledger: ledger.saw_mouse(0x020A, True, 0)),
                          ("another program's sideways wheel", lambda ledger: ledger.saw_mouse(0x020E, True, 0)),
                          ("another program's press", lambda ledger: ledger.saw_mouse(0x0201, True, 0)),
                          ("another program's release", lambda ledger: ledger.saw_mouse(0x0205, True, 0)),
                          ("another program's side button", lambda ledger: ledger.saw_mouse(0x020B, True, 0))):
            with self.subTest(name):
                ledger = docs_window.InputLedger()
                see(ledger)
                self.assertEqual((ledger.foreign, ledger.ours), (True, 0))

    def test_the_buttons_down_are_read_by_their_meaning(self) -> None:
        for swapped, down, expected in ((False, {0x01, 0x04}, {"left", "middle"}),
                                        (True, {0x01, 0x05}, {"right", "x1"}), (False, set(), set())):
            with self.subTest(swapped=swapped, down=down):
                api = desktop_api(swapped=swapped)
                api.user32.down = down
                self.assertEqual(self.desk_of(api).buttons_down(), expected)

    def test_a_killed_orbit_releases_the_mouse_before_alt_and_never_releases_the_users_alt(self) -> None:
        api = desktop_api()
        api.user32.down = {0xA4}
        with self.assertRaisesRegex(docs_window.CaptureError, "Alt is already down"):
            self.desk_of(api).release_stale()
        self.assertEqual(api.user32.calls, [])
        self.write_record(["alt", "left"])
        api.user32.down.add(0x01)
        self.assertEqual(self.desk_of(api).release_stale(), ["left", "alt"])
        self.assertEqual(api.user32.calls[0][5], 0x0004)
        self.assertEqual(api.user32.calls[1:], [("key", 1, 0xA4, 0x38, 2, docs_window.RUN_TAG)])

    def test_buttons_a_killed_run_left_down_are_released_when_a_run_begins(self) -> None:
        api = desktop_api(blind=True)  # a release goes whatever the watch sees
        api.user32.down = {0x01, 0x02}
        self.write_record(["left", "right", "middle"])  # middle is no longer down
        self.assertEqual(self.desk_of(api).release_stale(), ["left", "right"])
        self.assertEqual([call[5] for call in api.user32.calls], [0x0004, 0x0010])
        # Claimed, with no time yet: the releases are the run's input, but no watched input of it vouches.
        self.assertEqual(json.loads(self.marker.read_text(encoding="utf-8")), self.own_record([], None))

    def test_input_after_a_killed_run_s_marker_leaves_its_buttons_to_someone(self) -> None:
        for name, options in (("input came after it", {"last_input": 999}),
                              ("it saw no input time", {"last_input": None})):
            with self.subTest(name):
                api = desktop_api()
                api.user32.down = {0x01}
                written = self.write_record(["left"], **options)
                with self.assertRaisesRegex(docs_window.CaptureError, "someone holds them, so the run did not start "
                                            r"\(a killed run's marker names them, but input came after it\)"):
                    self.desk_of(api).release_stale()
                self.assertEqual(api.user32.calls, [])
                self.assertEqual(self.marker.read_text(encoding="utf-8"), written)
                api.user32.down = set()  # once the user lets go, the run starts
                self.assertEqual(self.desk_of(api).release_stale(), [])
                self.assertEqual(self.desk_of(api).record(), self.own_record([], None))

    def test_a_marker_vouches_for_nothing_when_windows_gives_no_last_input(self) -> None:
        api = desktop_api()
        api.user32.no_last_input = True
        api.user32.down = {0x01}
        self.write_record(["left"], last_input=None)
        with self.assertRaisesRegex(docs_window.CaptureError, "someone holds them"):
            self.desk_of(api).release_stale()
        self.assertEqual(api.user32.calls, [])
        api.user32.down = set()
        desk = self.desk_of(api)
        desk.release_stale()
        self.assertEqual(json.loads(self.marker.read_text(encoding="utf-8")), self.own_record([], None))
        desk.mark_press("left")  # the run's own press, seen by the watch, still has no time to vouch with
        desk.confirm(desk.press("left", (300, 40)))
        self.assertEqual((desk.own_input, desk.record()), (None, self.own_record(["left"], None)))

    def test_a_run_holds_the_run_lock_from_its_start_to_its_end(self) -> None:
        for name, wait in (("free", 0), ("left by a run that ended holding it", 0x80)):
            with self.subTest(name):
                api = desktop_api(blind=True)
                api.kernel32.wait = wait
                api.user32.down = {0x01}
                self.write_record(["left"])
                desk = self.desk_of(api)
                self.assertEqual(desk.release_stale(), ["left"])
                self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN)
                self.assertEqual(desk.run_lock, FakeKernel32.MUTEX)
                desk.give_up_run()
                self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)
                self.assertFalse(self.marker.exists())
                desk.give_up_run()  # once only
                self.assertEqual(len(api.kernel32.lock_calls), 4)

    def test_a_run_lock_another_run_holds_stops_the_run_before_it_starts(self) -> None:
        for name, setup, message in (
                ("another run holds it", lambda kernel32: setattr(kernel32, "wait", 0x102),
                 "another run of this tool holds the run lock .*, so the run did not start"),
                ("the wait fails", lambda kernel32: setattr(kernel32, "wait", 0xFFFFFFFF),
                 r"cannot be taken \(wait result 0xffffffff"),
                ("Windows will not make it", lambda kernel32: setattr(kernel32, "no_mutex", True),
                 r"cannot be made \(Windows error 5\)")):
            for down in (set(), {0x01}):
                with self.subTest(name, down=down):
                    api = desktop_api()
                    setup(api.kernel32)
                    api.user32.down = down
                    written = self.write_record(["left"])
                    desk = self.desk_of(api)
                    with self.assertRaisesRegex(docs_window.CaptureError, message):
                        desk.release_stale()
                    self.assertEqual(api.user32.calls, [])
                    self.assertEqual(self.marker.read_text(encoding="utf-8"), written)
                    self.assertIsNone(desk.run_lock)
                    made = [] if api.kernel32.no_mutex else [("close", FakeKernel32.MUTEX)]
                    self.assertEqual(api.kernel32.lock_calls[2:], made)  # closed, never released: it was not held
                    desk.give_up_run()  # the run's end touches neither the marker nor a lock it does not hold
                    self.assertEqual(self.marker.read_text(encoding="utf-8"), written)
                    self.assertEqual(api.kernel32.lock_calls[2:], made)

    def test_a_marker_that_cannot_be_read_stops_the_run_and_lets_go_of_the_lock(self) -> None:
        good = {"input": 3, "buttons": ["left"]}
        cases = (("an older marker", {"process": 1, "created": 2, **good}), ("an older list", ["left"]),
                 ("another key", {**good, "extra": 1}), ("a missing key", {"buttons": ["left"]}),
                 ("a true time", {**good, "input": True}), ("a text time", {**good, "input": "3"}),
                 ("an unknown button", {**good, "buttons": ["thumb"]}),
                 ("a button as a number", {**good, "buttons": [1]}),
                 ("buttons as text", {**good, "buttons": "left"}),
                 ("buttons as a map", {**good, "buttons": {"left": True}}))
        texts = [(name, json.dumps(record).encode()) for name, record in cases]
        texts += [("half a marker", b'{"input": 3, "butt'), ("not text", b"\xff\xfe\x00")]
        for name, data in texts:
            for down in (set(), {0x01}):
                with self.subTest(name, down=down):
                    api = desktop_api()
                    api.user32.down = down
                    self.marker.write_bytes(data)
                    desk = self.desk_of(api)
                    with self.assertRaises(ValueError):
                        desk.record()
                    with self.assertRaisesRegex(docs_window.CaptureError, "the held-button marker .* cannot be read "
                                                r"\(.*\): it may name a button a run left down, so the run did not "
                                                "start; once no mouse button is held, delete it"):
                        desk.release_stale()
                    self.assertEqual(api.user32.calls, [])
                    self.assertEqual(self.marker.read_bytes(), data)
                    self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)
        self.marker.write_text(json.dumps({**good, "input": None}), encoding="utf-8")
        self.assertEqual(self.desk_of(desktop_api()).record(), {**good, "input": None})
        self.marker.write_text(json.dumps(good), encoding="utf-8")
        self.assertEqual(self.desk_of(desktop_api()).marked(), {"left"})
        self.marker.unlink()
        self.assertIsNone(self.desk_of(desktop_api()).record())

    def test_a_marker_that_cannot_be_opened_counts_as_unreadable(self) -> None:
        self.marker.mkdir()  # reading a folder fails with an OSError other than "not found"
        api = desktop_api()
        with self.assertRaisesRegex(docs_window.CaptureError, "cannot be read"):
            self.desk_of(api).release_stale()
        self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)

    def test_the_marker_is_replaced_whole(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.release_stale()
        partial = self.marker.with_name(f"{self.marker.name}.part")
        desk.mark_press("left")
        self.assertEqual(desk.record(), self.own_record(["left"], None))
        self.assertFalse(partial.exists())
        written = self.marker.read_text(encoding="utf-8")
        replace = os.replace
        seen = []

        def refusing(source, target):
            seen.append((pathlib.Path(source).read_text(encoding="utf-8"), pathlib.Path(target)))
            raise PermissionError("the marker is open elsewhere")

        with unittest.mock.patch.object(docs_window.os, "replace", refusing), \
                self.assertRaisesRegex(docs_window.CaptureError, "cannot be written: the marker is open elsewhere"):
            desk.mark_press("right")
        self.assertEqual(seen, [(json.dumps(self.own_record(["left", "right"], None)), self.marker)])
        self.assertEqual(self.marker.read_text(encoding="utf-8"), written)  # the old marker, whole
        self.assertFalse(partial.exists())
        self.assertIs(os.replace, replace)

    def test_a_marker_that_cannot_be_claimed_stops_the_run_before_it_starts(self) -> None:
        api = desktop_api()
        desk = docs_window.WindowsDesk(api, api.user32.watch, self.marker.parent / "missing" / "held.json")
        with self.assertRaisesRegex(docs_window.CaptureError, "the held-button marker .* cannot be written"):
            desk.release_stale()
        self.assertEqual(api.user32.calls, [])
        self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)
        self.assertIsNone(desk.run_lock)

    def test_the_marker_names_the_run_its_buttons_and_the_last_input_after_the_run_s_own(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.mark_press("left")
        self.assertEqual(desk.record(), self.own_record(["left"], None))  # no input of the run's yet
        desk.confirm(desk.press("left", (300, 40)))  # the move and the press: Windows' last input is now 1002
        self.assertEqual(desk.record(), self.own_record(["left"], 1002))
        desk.move((310, 40))  # a drag's move
        self.assertEqual(desk.record(), self.own_record(["left"], 1003))
        desk.release("left")  # sent unconfirmed: the marker keeps the time of the run's last confirmed input
        self.assertEqual(desk.record(), self.own_record([], 1003))
        desk.move((320, 40))  # nothing held: the marker stays as it was
        self.assertEqual(desk.record(), self.own_record([], 1003))
        self.assertEqual((api.user32.tick, desk.own_input), (1005, 1005))
        desk.mark_press("right")  # a later press's mark carries the last confirmed time, not one read now
        api.user32.tick += 7
        desk.mark_press("middle")
        self.assertEqual(desk.record(), self.own_record(["middle", "right"], 1005))

    def test_someone_s_input_between_the_mark_and_the_press_is_never_vouched_for(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.move((300, 40))  # the run's own move: 1001, watched
        api.user32.down = {0x01}
        api.user32.tick += 1  # the owner presses the left button: 1002, which the watch sees as someone's
        api.user32.watch.saw_mouse(0x0201, False, 0)
        desk.mark_press("left")  # the run marks before its checks, which then stop it
        self.assertEqual(desk.record(), self.own_record(["left"], 1001))
        # Killed here, before its finally: the next run finds the owner's press after the marker's time.
        later = desktop_api()
        later.user32.tick, later.user32.down = 1002, {0x01}
        written = self.marker.read_text(encoding="utf-8")
        with self.assertRaisesRegex(docs_window.CaptureError, "input came after it"):
            self.desk_of(later).release_stale()
        self.assertEqual((later.user32.calls, self.marker.read_text(encoding="utf-8")), ([], written))

    def test_someone_s_press_in_the_tick_of_the_run_s_input_is_never_vouched_for(self) -> None:
        # Windows' input times move in timer steps: the owner's press within the step of the run's move carries the
        # move's time, and the watch may see it only after the run read that time.
        api = desktop_api()
        desk = self.desk_of(api)
        api.kernel32.clock = [0, 16, 31]  # the clock is still in the move's step when the run reads its time
        reads = []

        def owner_presses():
            api.kernel32.on_clock = None
            api.user32.down = {0x01}
            api.user32.watch.saw_mouse(0x0201, False, 0)  # the time stays 1001, the move's

        def at_the_second_read():
            reads.append(api.user32.tick)
            if len(reads) == 2:  # the press comes while the run waits, after its first read of the clock
                owner_presses()

        api.kernel32.on_clock = at_the_second_read
        desk.move((300, 40))
        if api.kernel32.on_clock is not None:  # a run that stops reading early: the press comes as its confirm ends
            owner_presses()
        self.assertEqual((api.user32.tick, desk.own_input), (1001, None))
        desk.mark_press("left")  # the run marks before its checks, which then stop it
        self.assertEqual(desk.record(), self.own_record(["left"], None))
        # Killed here, before its finally: the next run finds the owner's press at the marker's time.
        later = desktop_api()
        later.user32.tick, later.user32.down = 1001, {0x01}
        written = self.marker.read_text(encoding="utf-8")
        with self.assertRaisesRegex(docs_window.CaptureError, "someone holds them"):
            self.desk_of(later).release_stale()
        self.assertEqual((later.user32.calls, self.marker.read_text(encoding="utf-8")), ([], written))

    def test_the_run_s_input_time_is_its_own_once_the_clock_is_past_its_timer_step(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        reads = []
        api.kernel32.clock = [0, 16, 31]
        api.kernel32.on_clock = lambda: reads.append(api.user32.tick)
        with unittest.mock.patch.object(docs_window, "OWN_INPUT_WAIT_SECONDS", 1.0):  # room for a loaded machine
            desk.move((300, 40))
        self.assertEqual((reads, desk.own_input), ([1001, 1001, 1001], 1001))

    def test_a_clock_that_does_not_get_past_the_run_s_input_leaves_its_time_unvouched(self) -> None:
        for name, clock in (("never far enough", [19]), ("behind the input", [-1])):
            with self.subTest(name):
                api = desktop_api()
                api.kernel32.clock = clock
                desk = self.desk_of(api)
                began = time.monotonic()
                desk.move((300, 40))
                self.assertGreaterEqual(time.monotonic() - began, docs_window.OWN_INPUT_WAIT_SECONDS)
                self.assertIsNone(desk.own_input)
        api = desktop_api()
        api.user32.tick = 0xFFFFFFF0  # Windows' times wrap every 49.7 days
        desk = self.desk_of(api)
        desk.move((300, 40))  # the clock reads 0x10, 31 ms past the move's 0xFFFFFFF1
        self.assertEqual(desk.own_input, 0xFFFFFFF1)

    def test_input_the_watch_missed_while_the_clock_moved_on_leaves_the_run_s_time_unvouched(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)

        def input_unseen():
            api.kernel32.on_clock = None
            api.user32.tick += 1

        api.kernel32.on_clock = input_unseen
        desk.move((300, 40))
        self.assertEqual((api.user32.tick, desk.own_input, api.user32.watch.foreign), (1002, None, False))

    def test_input_as_a_run_reads_the_buttons_down_stops_it_before_it_starts(self) -> None:
        api = desktop_api()
        api.user32.down = {0x01}
        written = self.write_record(["left"])  # it vouches for the left button at Windows' time, 1000
        keys = api.user32.GetAsyncKeyState

        def someone_presses(key):
            api.user32.tick = 1001  # someone's press, as the run reads the buttons
            return keys(key)

        api.user32.GetAsyncKeyState = someone_presses
        with self.assertRaisesRegex(docs_window.CaptureError, "used the mouse or the keyboard as the run began"):
            self.desk_of(api).release_stale()
        self.assertEqual((api.user32.calls, self.marker.read_text(encoding="utf-8")), ([], written))
        self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)

    def test_input_the_watch_sees_as_a_run_reads_the_buttons_down_stops_it_before_it_starts(self) -> None:
        api = desktop_api()
        api.user32.down = {0x01}
        written = self.write_record(["left"])  # it vouches for the left button at Windows' time, 1000
        keys = api.user32.GetAsyncKeyState

        def someone_presses(key):
            api.user32.watch.saw_mouse(0x0201, False, 0)  # seen by the watch, its time not yet Windows' last
            return keys(key)

        api.user32.GetAsyncKeyState = someone_presses
        with self.assertRaisesRegex(docs_window.CaptureError, "used the mouse or the keyboard as the run began"):
            self.desk_of(api).release_stale()
        self.assertEqual((api.user32.calls, self.marker.read_text(encoding="utf-8")), ([], written))

    def test_two_threads_write_the_marker_one_at_a_time(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.mark_press("left")
        replace = os.replace
        other = []

        def renaming(source, target):
            if not other:  # the run's write, at its rename: a console handler's write starts
                other.append(threading.Thread(target=desk.write_marker))
                other[0].start()
                other[0].join(0.2)
                self.assertTrue(other[0].is_alive())  # its write waits for this one to end
                desk.held_names.discard("left")  # what it writes is the state once it may write
            replace(source, target)

        with unittest.mock.patch.object(docs_window.os, "replace", renaming):
            desk.mark_press("right")
            other[0].join(5)
        self.assertFalse(other[0].is_alive())
        self.assertEqual(desk.record(), self.own_record(["right"], None))  # the later write, whole
        self.assertEqual(sorted(path.name for path in self.marker.parent.iterdir()), ["held.json"])

    def test_a_marker_write_that_waits_too_long_for_another_fails_as_one_that_cannot_be_written(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.marker_lock.acquire()  # a write that does not end, or a lock a Ctrl+C left taken
        try:
            with unittest.mock.patch.object(docs_window, "MARKER_LOCK_SECONDS", 0.05):
                with self.assertRaisesRegex(docs_window.CaptureError,
                                            "cannot be written: another write of the marker did not end"):
                    desk.mark_press("left")
                desk.unmark("left")  # passed over, as a marker that cannot be written is
        finally:
            desk.marker_lock.release()
        self.assertFalse(self.marker.exists())
        desk.mark_press("left")  # once the lock is free, the marker is written again
        self.assertEqual(desk.record(), self.own_record(["left"], None))

    def test_a_press_whose_hook_call_comes_late_is_never_vouched_for(self) -> None:
        # A stall (an antivirus scan, paging, a slow hook before the watch's) lets the run go on with the clock already
        # past its margin, while the owner's press in the move's timer step still waits for the watch's thread, and
        # Windows has not set the button's state yet.
        api = desktop_api()
        api.user32.watch = ledger = LateLedger()
        desk = self.desk_of(api)

        def owner_presses():
            api.kernel32.on_clock = None
            ledger.waiting.append(lambda: ledger.saw_mouse(0x0201, False, 0))

        api.kernel32.on_clock = owner_presses
        desk.move((300, 40))
        self.assertEqual((api.user32.tick, desk.own_input, ledger.foreign, len(ledger.asked)), (1001, None, True, 1))

    def test_a_question_the_watch_does_not_answer_vouches_for_nothing(self) -> None:
        api = desktop_api()
        api.user32.watch = ledger = LateLedger()
        ledger.answers = False
        desk = self.desk_of(api)
        desk.move((300, 40))
        self.assertEqual((desk.own_input, len(ledger.asked)), (None, 1))
        ledger.answers = True
        desk.move((310, 40))
        self.assertEqual(desk.own_input, 1002)

    def test_the_watch_is_asked_by_the_deadline_the_time_is_waited_for_by(self) -> None:
        api = desktop_api()
        api.user32.watch = ledger = LateLedger()
        desk = self.desk_of(api)

        def short_stall():
            api.kernel32.on_clock = None
            time.sleep(0.2)  # well within the deadline

        api.kernel32.on_clock = short_stall
        with unittest.mock.patch.object(docs_window, "OWN_INPUT_WAIT_SECONDS", 1.0):  # room for a loaded machine
            began = time.monotonic()
            desk.move((300, 40))
        self.assertEqual(desk.own_input, 1001)
        self.assertLessEqual(ledger.asked[0], began + 1.0 + 0.1)  # a deadline taken anew would be 0.2 s later
        self.assertGreater(ledger.asked[0], time.monotonic())

    def test_a_button_down_the_run_does_not_hold_vouches_for_nothing(self) -> None:
        for name, held, down, expected in (("nothing held", [], {0x01}, None),
                                           ("another button", ["left"], {0x01, 0x02}, None),
                                           ("the held button", ["left"], {0x01}, 1001),
                                           ("none down", ["left"], set(), 1001)):
            with self.subTest(name):
                api = desktop_api()
                desk = self.desk_of(api)
                for button in held:
                    desk.mark_press(button)
                api.user32.down = down
                desk.move((300, 40))
                self.assertEqual(desk.own_input, expected)

    def test_a_stall_past_the_deadline_vouches_for_nothing_however_far_the_clock_got(self) -> None:
        api = desktop_api()
        api.user32.watch = ledger = LateLedger()
        desk = self.desk_of(api)

        def stall():
            api.kernel32.on_clock = None
            time.sleep(docs_window.OWN_INPUT_WAIT_SECONDS + PAST_DEADLINE_SECONDS)

        api.kernel32.on_clock = stall  # the clock then reads 31 ms past the move
        desk.move((300, 40))
        self.assertEqual((desk.own_input, ledger.asked), (None, []))

    def test_the_deadline_counts_from_before_the_time_is_read(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        read = api.user32.GetLastInputInfo

        def stalled(info):
            api.user32.GetLastInputInfo = read
            time.sleep(docs_window.OWN_INPUT_WAIT_SECONDS + PAST_DEADLINE_SECONDS)
            return read(info)

        api.user32.GetLastInputInfo = stalled
        desk.move((300, 40))
        self.assertIs(api.user32.GetLastInputInfo, read)  # the stall came in the confirm's read
        self.assertIsNone(desk.own_input)

    def test_the_run_s_input_after_someone_s_vouches_for_nothing(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        desk.move((300, 40))
        self.assertEqual(desk.own_input, 1001)
        api.user32.watch.saw_key(False, 0)  # someone's key; the run would stop at its next check
        desk.mark("left", True)
        seen = api.user32.watch.ours
        desk.insert([desk.move_input((310, 40))])  # an input already on its way
        desk.confirm(seen)
        self.assertIsNone(desk.own_input)
        self.assertEqual(desk.record(), self.own_record(["left"], None))

    def test_a_button_down_that_no_run_left_down_stops_the_run_before_it_starts(self) -> None:
        for marked, down in ((None, {0x01}), (["left"], {0x01, 0x04}), (["left"], {0x02}), ([], {0x01})):
            with self.subTest(marked=marked, down=down):
                api = desktop_api()
                api.user32.down = down
                self.marker.unlink(missing_ok=True)
                if marked is not None:
                    self.write_record(marked)
                with self.assertRaisesRegex(docs_window.CaptureError, "and no run left them down: someone holds"):
                    self.desk_of(api).release_stale()
                self.assertEqual(api.user32.calls, [])
                self.assertEqual(api.kernel32.lock_calls, self.LOCK_TAKEN + self.LOCK_LET_GO)

    def test_the_marker_names_a_button_from_before_its_press_until_its_release(self) -> None:
        api = desktop_api()
        desk = self.desk_of(api)
        sent = api.user32.SendInput

        def sending(count, entry, size):
            names.append(desk.marked())
            return sent(count, entry, size)

        names = []
        api.user32.SendInput = sending
        desk.mark_press("right")
        desk.press("right", (300, 40))
        desk.mark_press("left")
        desk.press("left", (300, 40))
        desk.release("right")
        self.assertEqual(names, [{"right"}, {"left", "right"}, {"left", "right"}])
        self.assertEqual(desk.marked(), {"left"})
        api.user32.sent = 0  # a refused release still drops the name
        with self.assertRaises(docs_window.Interrupted):
            desk.release("left")
        self.assertEqual(desk.marked(), set())
        desk.mark_press("left")
        desk.unmark("left")
        self.assertEqual(desk.marked(), set())

    def test_a_marker_that_cannot_be_written_refuses_the_press_and_never_the_release(self) -> None:
        api = desktop_api()
        desk = docs_window.WindowsDesk(api, api.user32.watch, self.marker.parent / "missing" / "held.json")
        with self.assertRaisesRegex(docs_window.CaptureError, "the held-button marker .* cannot be written"):
            desk.mark_press("left")
        desk.unmark("left")  # passed over
        desk.release("left")  # a release goes whatever the marker
        self.assertEqual([call[5] for call in api.user32.calls], [0x0004])

    def test_a_press_refused_on_the_real_desk_sends_no_release_ever(self) -> None:
        def broken_marker(desk, api):
            desk.marker = self.marker.parent / "missing" / "held.json"

        cases = (("someone's input", lambda desk, api: setattr(api.user32.watch, "foreign", True), "someone used"),
                 ("a stopped run", lambda desk, api: setattr(desk, "stopped", True), "^a console event"),
                 ("a stopped watch", lambda desk, api: setattr(api.user32.watch, "alive", lambda: False),
                  "^the input watch stopped"),
                 ("Windows refusing the press", lambda desk, api: setattr(api.user32, "sent", 0), "Windows refused"),
                 ("the marker", broken_marker, "cannot be written"))
        for name, refuse, message in cases:
            with self.subTest(name):
                api = desktop_api()
                desk = self.desk_of(api)
                pointer = docs_window.Pointer(desk, 7, docs_window.Guard(desk))
                pointer.move(10, 20)
                if name == "the marker":
                    refuse(desk, api)
                else:
                    window_at = desk.window_at
                    desk.window_at = lambda point: (window_at(point), refuse(desk, api))[0]  # just before the press
                with self.assertRaisesRegex(docs_window.CaptureError, message):
                    pointer.press("left")
                api.user32.sent = None
                pointer.let_go()
                flags = [call[5] for call in api.user32.calls if call[0] == "send"]
                self.assertNotIn(0x0004, flags)
                self.assertEqual(pointer.held, [])
                self.assertEqual(desk.marked(), set())

    def test_the_title_bar_s_point_lies_off_the_client_area(self) -> None:
        api = desktop_api()
        self.assertEqual(self.desk_of(api).title_point(7), (1000 + 100 // 4, 169 + (200 - 169) // 2))
        with self.assertRaisesRegex(docs_window.CaptureError, "no title bar to park the pointer on"):
            self.desk_of(desktop_api(top=193)).title_point(7)

    def test_windows_of_one_process_are_told_apart_from_others(self) -> None:
        desk = self.desk_of(desktop_api())
        self.assertTrue(desk.same_process(7, 8))
        self.assertFalse(desk.same_process(3, 7))
        self.assertFalse(desk.same_process(0, 7))
        self.assertFalse(desk.same_process(0, 0))

    def test_the_settled_foreground_waits_for_windows_to_choose_one(self) -> None:
        api = desktop_api()
        fronts = [0, 0, 4]
        api.user32.GetForegroundWindow = lambda: fronts.pop(0) if len(fronts) > 1 else fronts[0]
        with unittest.mock.patch.object(docs_window, "FRONT_INTERVAL_SECONDS", 0.001):
            self.assertEqual(self.desk_of(api).settled_foreground(), 4)

    def test_buttons_press_the_physical_button_that_means_them(self) -> None:
        for swapped, expected in ((False, [0x0002, 0x0004, 0x0008, 0x0010]), (True, [0x0008, 0x0010, 0x0002, 0x0004])):
            with self.subTest(swapped=swapped):
                api = desktop_api(swapped=swapped)
                desk = self.desk_of(api)
                for button in ("left", "right"):
                    desk.press(button, (300, 40))
                    desk.release(button)
                self.assertEqual([call[5] for call in api.user32.calls if not call[5] & 0x8000], expected)

    def test_input_windows_refuses_stops_the_run(self) -> None:
        with self.assertRaisesRegex(docs_window.Interrupted,
                                    "refused the pointer input \\(error 5\\): the run stopped"):
            self.desk_of(desktop_api(sent=0)).press("left", (300, 40))

    def test_the_editor_comes_to_the_front_through_the_foreground_s_input_queue(self) -> None:
        api = desktop_api()
        self.desk_of(api).bring_to_front(7)
        self.assertEqual(api.user32.calls,
                         [("attach", 9, 40, True), ("top", 7), ("front", 7), ("attach", 9, 40, False)])

    def test_a_window_without_a_client_area_or_off_every_monitor_is_unseen(self) -> None:
        cases = (("an ordinary window", {}, {}, set(), ""),
                 ("no client area", {5: (0, 0, 0, 0)}, {5: (-100, -100, -100, -100)}, set(), "it has no client area"),
                 ("no height", {5: (0, 0, 300, 0)}, {}, set(), "it has no client area"),
                 ("no width", {5: (0, 0, 0, 300)}, {}, set(), "it has no client area"),
                 ("off every monitor", {}, {5: (-32000, -32000, -31800, -31900)}, set(), "it lies off every monitor"),
                 ("right of the monitors", {}, {5: (1920, 0, 2100, 200)}, set(), "it lies off every monitor"),
                 ("a sliver on a monitor", {}, {5: (1919, 0, 2100, 200)}, set(), ""),
                 ("gone", {}, {}, {5}, "it has no client area"))
        for name, clients, windows, gone, expected in cases:
            with self.subTest(name):
                api = desktop_api()
                api.user32.client_rects, api.user32.window_rects, api.user32.gone = clients, windows, gone
                self.assertEqual(self.desk_of(api).unseen(5), expected)
        api = desktop_api()
        api.user32.closing = {5}
        self.assertEqual(self.desk_of(api).unseen(5), "it has no client area")  # gone between the two measures

    def test_a_window_s_program_is_named_by_its_file_alone_with_its_elevation(self) -> None:
        for name, settings, expected in (
                ("elevated", {}, ("USBLCD.exe", True)), ("not elevated", {"elevated": False}, ("USBLCD.exe", False)),
                ("elevation unknown", {"elevated": None}, ("USBLCD.exe", None)),
                ("no token", {"token": False}, ("USBLCD.exe", None)),
                ("no name", {"image": None}, ("an unnamed program", True)),
                ("an empty name", {"image": ""}, ("an unnamed program", True)),
                ("a forward-slash path", {"image": "D:/tools/tray.exe"}, ("tray.exe", True)),
                ("not opened", {"opens": False}, ("an unnamed program", None))):
            with self.subTest(name):
                api = desktop_api()
                for key, value in settings.items():
                    setattr(api.kernel32, key, value)
                self.assertEqual(self.desk_of(api).program_of(5), expected)
                closed = [] if not api.kernel32.opens else [5500] if not api.kernel32.token else [77, 5500]
                self.assertEqual(api.kernel32.closed, closed)

    def test_the_run_s_log_lines_are_printed_at_once(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()) as output:
            self.desk_of(desktop_api()).say("a line")
        self.assertEqual(output.getvalue(), "docs_screenshots: a line\n")

    def test_the_editor_reaching_the_front_is_waited_for(self) -> None:
        api = desktop_api()
        fronts = [5, 5, 7]
        api.user32.GetForegroundWindow = lambda: fronts.pop(0) if len(fronts) > 1 else fronts[0]
        with unittest.mock.patch.object(docs_window, "FRONT_INTERVAL_SECONDS", 0.001):
            self.assertTrue(self.desk_of(api).reaches_front(7))
        api.user32.GetForegroundWindow = lambda: 5
        with unittest.mock.patch.object(docs_window, "FRONT_SECONDS", 0.01), \
                unittest.mock.patch.object(docs_window, "FRONT_INTERVAL_SECONDS", 0.001):
            self.assertFalse(self.desk_of(api).reaches_front(7))

    def test_a_refused_input_is_told_apart_from_other_stops(self) -> None:
        with self.assertRaises(docs_window.Refused):
            self.desk_of(desktop_api(sent=0)).press("left", (300, 40))
        with self.assertRaises(docs_window.Refused):
            self.desk_of(desktop_api(sent=0)).move((300, 40))

    def test_the_window_under_a_point_is_its_top_level_window(self) -> None:
        api = desktop_api()
        self.assertEqual(self.desk_of(api).window_at((1010, 220)), 7)
        self.assertEqual(api.user32.calls, [("at", 1010, 220)])

    def test_the_cursor_is_drawn_with_its_hot_spot_on_the_pointer(self) -> None:
        api = desktop_api()
        docs_window.draw_cursor(api, 90, 7)
        self.assertEqual(api.user32.calls, [("draw", 90, 1300 - 1000 - 6, 600 - 200 - 2, 55, 0x3)])
        self.assertEqual(sorted(api.gdi32.deleted), [61, 62])

    def test_a_hidden_cursor_is_not_drawn(self) -> None:
        api = desktop_api()
        api.user32.cursor_shown = 0
        docs_window.draw_cursor(api, 90, 7)
        self.assertEqual(api.user32.calls, [])


class StoppableLedger(docs_window.InputLedger):
    def __init__(self, api):
        super().__init__()
        self.stopped = False

    def stop(self) -> None:
        self.stopped = True


class CaptureTests(unittest.TestCase):
    def setUp(self) -> None:
        self.marker = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory())) / "held.json"

    def capture(self, api) -> docs_window.WindowsCapture:
        with unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                unittest.mock.patch.object(docs_window, "InputWatch", StoppableLedger):
            return docs_window.WindowsCapture(self.marker)

    def test_one_capture_serves_a_run_whose_pages_share_its_guard(self) -> None:
        api = desktop_api()
        api.user32.down = {0x02}  # the right button, left down by a killed run
        self.marker.write_text(json.dumps({"input": 1000, "buttons": ["right"]}), encoding="utf-8")
        capture = self.capture(api)
        self.assertEqual(capture.released, ["right"])
        first, second = capture.pointer(7), capture.pointer(8)
        self.assertIs(first.guard, capture.guard)
        self.assertIs(second.guard, capture.guard)
        self.assertIs(capture.live, second)
        self.assertIs(capture.desk.watch, capture.watch)
        self.assertEqual(capture.desk.marker, self.marker)
        capture.check()
        capture.watch.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard: the run stopped"):
            capture.check()
        capture.watch.foreign = False
        capture.watch.alive = lambda: False  # the hooks' thread ended
        with self.assertRaisesRegex(docs_window.Interrupted, "^the input watch stopped, so the run would not see"):
            capture.check()
        self.assertEqual(json.loads(self.marker.read_text(encoding="utf-8")), {"input": None, "buttons": []})  # claimed
        self.assertEqual(capture.desk.run_lock, FakeKernel32.MUTEX)
        capture.close()
        self.assertTrue(capture.watch.stopped)
        self.assertFalse(self.marker.exists())
        self.assertEqual(api.kernel32.lock_calls[-2:], [("release", FakeKernel32.MUTEX), ("close", FakeKernel32.MUTEX)])

    def test_a_capture_that_cannot_start_holds_no_lock(self) -> None:
        api = desktop_api()
        api.user32.down = {0x01}  # someone holds the left button
        with self.assertRaisesRegex(docs_window.CaptureError, "someone holds them"):
            self.capture(api)
        self.assertEqual(api.kernel32.lock_calls[-2:], [("release", FakeKernel32.MUTEX), ("close", FakeKernel32.MUTEX)])

    def test_close_keeps_a_marker_that_names_a_held_button_and_still_lets_go_of_the_lock(self) -> None:
        api = desktop_api()
        capture = self.capture(api)
        capture.desk.mark_press("left")  # a button still marked: a press whose release never came
        capture.close()
        self.assertEqual(json.loads(self.marker.read_text(encoding="utf-8")), {"input": None, "buttons": ["left"]})
        self.assertEqual(api.kernel32.lock_calls[-2:], [("release", FakeKernel32.MUTEX), ("close", FakeKernel32.MUTEX)])
        self.assertIsNone(capture.desk.run_lock)

    def test_the_window_search_of_attach_checks_the_run_s_input(self) -> None:
        api = desktop_api()
        capture = self.capture(api)
        api.user32.GetDpiForWindow = lambda window: docs_window.UNSCALED_DPI
        with unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                unittest.mock.patch.object(docs_window, "find_window", return_value=7) as find_window, \
                unittest.mock.patch.object(docs_window, "place"):
            self.assertEqual(capture.attach(1234, (100, 50), 30), 7)
        find_window.assert_called_once_with(api, 1234, 30, capture.check)

    def test_attach_places_the_window_at_full_scale_or_stops(self) -> None:
        api = desktop_api()
        capture = self.capture(api)
        for dpi, problem in ((docs_window.UNSCALED_DPI, ""), (144, "the editor's window is at 150 % display scale")):
            with self.subTest(dpi=dpi), unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                    unittest.mock.patch.object(docs_window, "find_window", return_value=7), \
                    unittest.mock.patch.object(docs_window, "place") as place:
                api.user32.GetDpiForWindow = lambda window: dpi
                if problem:
                    with self.assertRaisesRegex(docs_window.CaptureError, problem):
                        capture.attach(1234, (100, 50), 30)
                else:
                    self.assertEqual(capture.attach(1234, (100, 50), 30), 7)
                place.assert_called_once_with(api, 7, (100, 50))

    def reattach(self, old_there: bool, windows: list[int]):
        """reattach from window 3 with the search finding 'windows'; the result or the CaptureError, the search's
        calls and the placings."""
        api = desktop_api()
        capture = self.capture(api)
        api.user32.IsWindow = lambda window: int(old_there and window == 3)
        with unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                unittest.mock.patch.object(docs_window, "find_windows", return_value=windows) as search, \
                unittest.mock.patch.object(docs_window, "placed", side_effect=lambda api, window, size: window) as put:
            try:
                outcome = capture.reattach(1234, 3, (100, 50), 30)
            except docs_window.CaptureError as error:
                outcome = error
        return outcome, search.call_args_list, put.call_args_list, (api, capture)

    def test_reattach_follows_the_one_new_window_of_the_editor_s_process(self) -> None:
        outcome, searches, placings, (api, capture) = self.reattach(False, [9])
        self.assertEqual(outcome, 9)
        self.assertEqual(searches, [unittest.mock.call(api, 1234, 30, capture.check)])  # its process, watched
        self.assertEqual(placings, [unittest.mock.call(api, 9, (100, 50))])

    def test_reattach_stops_while_the_old_window_stays_or_two_windows_show(self) -> None:
        for old_there, windows, problem, searched in (
                (True, [9], "the editor's window from before project.open is still there", False),
                (False, [9, 10], "the editor shows 2 windows after project.open: the run follows one", True)):
            with self.subTest(problem):
                outcome, searches, placings, _ = self.reattach(old_there, windows)
                self.assertIsInstance(outcome, docs_window.CaptureError)
                self.assertIn(problem, str(outcome))
                self.assertEqual((bool(searches), placings), (searched, []))

    def test_a_button_someone_holds_stops_the_run_before_it_starts_and_unwatched(self) -> None:
        api = desktop_api()
        api.user32.down = {0x01}
        watches = []

        def watch(api):
            watches.append(StoppableLedger(api))
            return watches[-1]

        with unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                unittest.mock.patch.object(docs_window, "InputWatch", watch), \
                self.assertRaisesRegex(docs_window.CaptureError, "someone holds them, so the run did not start"):
            docs_window.WindowsCapture(self.marker)
        self.assertTrue(watches[0].stopped)
        self.assertEqual(api.user32.calls, [])


class Msg(ctypes.Structure):
    _fields_ = [("hwnd", ctypes.c_void_p), ("message", ctypes.c_uint), ("wParam", ctypes.c_size_t),
                ("lParam", ctypes.c_ssize_t)]


class ChordAndWheelTests(unittest.TestCase):
    """The soak driver's keys with modifiers and wheel turns: SendInput entries against the stand-in desktop, and the
    guards of Pointer against the stand-in desk."""

    def setUp(self) -> None:
        self.marker = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory())) / "held.json"
        self.api = desktop_api()
        self.desk = docs_window.WindowsDesk(self.api, self.api.user32.watch, self.marker)
        self.fake = FakeDesk()
        self.pointer = docs_window.Pointer(self.fake, 7, docs_window.Guard(self.fake))

    def test_orbit_alt_is_tagged_marked_and_released_even_when_the_watch_stops_the_run(self) -> None:
        self.desk.mark_press("alt")
        seen = self.desk.press("alt", (300, 40))
        self.desk.confirm(seen)
        self.assertEqual(self.desk.marked(), {"alt"})
        self.api.user32.watch.saw_key(False, 0)
        with self.assertRaises(docs_window.Interrupted):
            self.desk.press("left", (300, 40))
        self.desk.release("alt")
        tag = docs_window.RUN_TAG
        self.assertEqual(self.api.user32.calls, [("key", 1, 0xA4, 0x38, 0, tag), ("key", 1, 0xA4, 0x38, 2, tag)])
        self.assertEqual(self.desk.marked(), set())

    def test_a_chord_is_one_call_of_tagged_presses_then_releases_in_reverse(self) -> None:
        seen = self.desk.chord([0xA2], 0x5A)
        tag = docs_window.RUN_TAG
        self.assertEqual(self.api.user32.calls, [("key", 4, 0xA2, 0x1D, 0, tag), ("key", 4, 0x5A, 0x2C, 0, tag),
                                                 ("key", 4, 0x5A, 0x2C, 2, tag), ("key", 4, 0xA2, 0x1D, 2, tag)])
        self.assertEqual((seen, self.api.user32.watch.ours), (0, 4))
        self.desk.confirm(seen)

    def test_a_chord_s_dedicated_key_carries_the_extended_flag(self) -> None:
        self.desk.chord([0xA0], docs_window.KEYS["delete"])
        self.assertEqual([call[4] for call in self.api.user32.calls], [0, 1, 3, 2])

    def test_a_chord_windows_takes_in_part_lets_up_what_it_pressed_and_stops(self) -> None:
        for sent, released in ((1, [0xA2]), (2, [0x5A, 0xA2]), (3, [0xA2])):
            with self.subTest(sent=sent):
                api = desktop_api(sent=sent)
                api.user32.errors = [5, 87]  # the refusal's error, then the release attempt's
                desk = docs_window.WindowsDesk(api, api.user32.watch, self.marker)
                with self.assertRaisesRegex(docs_window.Refused, r"refused the keyboard input \(error 5\)"):
                    desk.chord([0xA2], 0x5A)
                again = [(call[2], call[4]) for call in api.user32.calls[4:]]
                self.assertEqual(again, [(code, 2) for code in released])

    def test_no_chord_goes_once_the_run_may_not_touch_the_desktop(self) -> None:
        self.api.user32.watch.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
            self.desk.chord([0xA2], 0x5A)
        self.assertEqual(self.api.user32.calls, [])

    def test_a_wheel_turn_is_one_tagged_input_with_its_notches(self) -> None:
        self.desk.wheel(-2)
        self.assertEqual(self.api.user32.calls, [("send", 1, 0, 0, 0, 0x0800, docs_window.RUN_TAG)])
        self.assertEqual(self.api.user32.entries[0].mi.mouseData, (-240) & 0xFFFFFFFF)
        self.assertEqual(self.api.user32.watch.ours, 1)

    def test_the_chord_keys_name_letters_digits_and_function_keys(self) -> None:
        keys = docs_window.CHORD_KEYS
        self.assertEqual((keys["z"], keys["y"], keys["s"], keys["5"], keys["f5"], keys["f12"]),
                         (0x5A, 0x59, 0x53, 0x35, 0x74, 0x7B))
        self.assertTrue(all(keys[name] == code for name, code in docs_window.KEYS.items()))
        self.assertEqual(set(docs_window.MODIFIERS), {"ctrl", "shift"})

    def test_a_chord_brings_the_editor_to_the_front_and_goes_as_one(self) -> None:
        self.pointer.chord(["ctrl", "shift"], "z")
        self.assertEqual(self.fake.actions, [("front", 7), ("chord", [0xA2, 0xA0], 0x5A)])

    def test_a_chord_never_goes_while_another_window_is_in_front(self) -> None:
        self.pointer.chord(["ctrl"], "y")
        self.fake.front = 3
        with self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
            self.pointer.chord(["ctrl"], "z")
        self.assertEqual([action[0] for action in self.fake.actions], ["front", "chord"])

    def test_a_chord_after_someone_s_input_does_not_go(self) -> None:
        self.fake.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse"):
            self.pointer.chord(["ctrl"], "z")
        self.assertEqual(self.fake.actions, [])

    def test_a_chord_windows_takes_itself_never_goes(self) -> None:
        for modifiers in (["ctrl"], ["ctrl", "shift"], ["shift", "ctrl"]):
            with self.subTest(modifiers=modifiers):
                with self.assertRaisesRegex(docs_window.CaptureError, "a chord Windows takes itself"):
                    self.pointer.chord(modifiers, "escape")
        self.assertEqual(self.fake.actions, [])
        self.assertTrue(docs_window.system_chord(["ctrl"], "escape"))
        self.assertFalse(docs_window.system_chord(["shift"], "escape"))
        self.assertFalse(docs_window.system_chord([], "escape"))
        self.pointer.chord(["shift"], "escape")
        self.assertEqual(self.fake.actions[-1], ("chord", [0xA0], 0x1B))

    def test_no_wheel_turn_goes_once_someone_used_the_desktop(self) -> None:
        self.pointer.move(10, 10)
        self.fake.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse"):
            self.pointer.wheel(1)
        self.fake.foreign = False
        self.fake.pointer = (1, 1)  # someone moved the pointer
        with self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
            self.pointer.wheel(1)
        self.assertNotIn("wheel", [action[0] for action in self.fake.actions])

    def test_a_wheel_turn_goes_only_while_the_watch_sees_the_run(self) -> None:
        self.api.user32.watch.foreign = True
        with self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse or the keyboard"):
            self.desk.wheel(1)
        self.assertEqual(self.api.user32.calls, [])
        api = desktop_api(blind=True)
        desk = docs_window.WindowsDesk(api, api.user32.watch, self.marker)
        with self.assertRaisesRegex(docs_window.Interrupted, "did not see the run's own input"):
            desk.wheel(1)

    def test_a_dialog_gets_escape_and_nothing_else(self) -> None:
        api = fake_api()
        capture = object.__new__(docs_window.WindowsCapture)
        with unittest.mock.patch.object(docs_window, "win32", return_value=api):
            capture.dismiss(9)
        self.assertEqual([(window, message, wparam) for window, message, wparam, _ in api.user32.posted],
                         [(9, docs_window.WM_KEYDOWN, 0x1B), (9, docs_window.WM_KEYUP, 0x1B)])

    def test_the_editor_s_window_is_asked_whether_it_is_there_and_whether_it_hangs(self) -> None:
        user32 = types.SimpleNamespace(IsWindow=lambda window: window == 7, IsHungAppWindow=lambda window: window == 8)
        capture = object.__new__(docs_window.WindowsCapture)
        with unittest.mock.patch.object(docs_window, "win32", return_value=types.SimpleNamespace(user32=user32)):
            self.assertEqual((capture.exists(7), capture.exists(6), capture.hung(8), capture.hung(7)),
                             (True, False, True, False))

    def test_a_wheel_turn_needs_the_pointer_on_the_editor_s_window(self) -> None:
        with self.assertRaisesRegex(docs_window.CaptureError, "before the pointer was moved"):
            self.pointer.wheel(1)
        self.pointer.move(10, 10)
        self.pointer.wheel(3)
        self.fake.under = 5
        with self.assertRaisesRegex(docs_window.Interrupted, "another window lies under the pointer"):
            self.pointer.wheel(-1)
        self.assertEqual(self.fake.actions[-1], ("wheel", 3))

    def test_a_dialog_is_only_another_window_of_the_editor_s_process_in_front(self) -> None:
        capture = object.__new__(docs_window.WindowsCapture)
        capture.desk = self.fake
        for front, dialog in ((8, 8), (7, 0), (3, 0), (5, 0), (0, 0)):
            with self.subTest(front=front):
                self.fake.front = front
                self.assertEqual(capture.editor_dialog(7), dialog)


class FakeProcess32:
    """kernel32 and user32 as process_metrics uses them: process 700 is open as handle 70; 'unreadable' makes
    GetProcessMemoryInfo fail, 'ended' gives its exit code ('no_exit_code' makes reading it fail, with error 5),
    'counts' are the GDI and USER objects, and 'no_gui' makes GetGuiResources fail as Windows does (0, with error 87).
    'closed' holds the handles closed; 'last_error' is the thread's last error, left over from an earlier call at
    first."""

    def __init__(self):
        self.unreadable = False
        self.ended = None
        self.no_exit_code = False
        self.counts = {0: 145, 1: 61}
        self.no_gui = False
        self.closed = []
        self.last_error = 87

    def OpenProcess(self, access, inherit, process):  # noqa: N802 (Windows' names, here and below)
        assert (access, inherit) == (0x1010, False)
        return 70 if process == 700 else 0

    def GetExitCodeProcess(self, handle, code):  # noqa: N802
        assert handle == 70
        if self.no_exit_code:
            self.last_error = 5
            return 0
        code.value = 259 if self.ended is None else self.ended
        return 1

    def K32GetProcessMemoryInfo(self, handle, counters, size):  # noqa: N802
        assert handle == 70 and size == ctypes.sizeof(counters) == counters.cb
        counters.WorkingSetSize, counters.PrivateUsage = 300 << 20, 500 << 20
        return 0 if self.unreadable else 1

    def GetProcessHandleCount(self, handle, count):  # noqa: N802
        assert handle == 70
        count.value = 812
        return 1

    def GetGuiResources(self, handle, kind):  # noqa: N802
        assert handle == 70
        if self.no_gui:
            self.last_error = 87
            return 0
        return self.counts[kind]

    def CloseHandle(self, handle):  # noqa: N802
        self.closed.append(handle)
        return 1


class ProcessMetricsTests(unittest.TestCase):
    def api(self) -> types.SimpleNamespace:
        system = FakeProcess32()
        counters = docs_window.structures().PROCESS_MEMORY_COUNTERS_EX
        return types.SimpleNamespace(
            kernel32=system, user32=system, PROCESS_MEMORY_COUNTERS_EX=counters,
            wintypes=types.SimpleNamespace(DWORD=Dword),
            ctypes=types.SimpleNamespace(byref=lambda value: value, sizeof=ctypes.sizeof,
                                         get_last_error=lambda: system.last_error,
                                         set_last_error=lambda value: setattr(system, "last_error", value)))

    def test_the_memory_and_handle_counts_of_the_process(self) -> None:
        api = self.api()
        self.assertEqual(docs_window.process_metrics(api, 700),
                         {"workingSetBytes": 300 << 20, "privateBytes": 500 << 20, "handles": 812, "gdiObjects": 145,
                          "userObjects": 61})
        self.assertEqual(api.kernel32.closed, [70])

    def test_a_process_that_cannot_be_opened_or_read_is_an_error(self) -> None:
        api = self.api()
        with self.assertRaisesRegex(docs_window.CaptureError, "process 701 cannot be opened"):
            docs_window.process_metrics(api, 701)
        api.kernel32.unreadable = True
        with self.assertRaisesRegex(docs_window.CaptureError, "process 700 cannot be read"):
            docs_window.process_metrics(api, 700)
        self.assertEqual(api.kernel32.closed, [70])

    def test_a_process_that_ended_is_an_error_though_its_handle_still_reads(self) -> None:
        api = self.api()
        api.kernel32.ended = 3
        with self.assertRaisesRegex(docs_window.CaptureError, r"process 700 has ended \(exit code 3\)"):
            docs_window.process_metrics(api, 700)
        self.assertEqual(api.kernel32.closed, [70])

    def test_an_exit_code_windows_cannot_read_is_an_error_of_its_own(self) -> None:
        api = self.api()
        api.kernel32.no_exit_code = True
        with self.assertRaisesRegex(docs_window.CaptureError, r"process 700 cannot be read \(error 5\)"):
            docs_window.process_metrics(api, 700)
        self.assertEqual(api.kernel32.closed, [70])

    def test_no_gui_objects_is_a_count_whatever_error_an_earlier_call_left(self) -> None:
        api = self.api()
        api.kernel32.counts = {0: 0, 1: 0}
        metrics = docs_window.process_metrics(api, 700)
        self.assertEqual((metrics["gdiObjects"], metrics["userObjects"]), (0, 0))

    def test_gui_objects_windows_cannot_count_are_an_error_not_none(self) -> None:
        api = self.api()
        api.kernel32.no_gui = True
        with self.assertRaisesRegex(docs_window.CaptureError, r"GUI objects cannot be read \(error 87\)"):
            docs_window.process_metrics(api, 700)


class StructureTests(unittest.TestCase):
    """The structures the run hands Windows and Windows hands the hooks, as a run builds them: their layout is what
    user32 reads and writes (64-bit Windows; a 32-bit Python lays them out for 32-bit Windows)."""

    def setUp(self) -> None:
        self.kinds = docs_window.structures()
        self.pointer = ctypes.sizeof(ctypes.c_void_p)  # ULONG_PTR's size: 8 on 64-bit Windows

    def layout(self, kind) -> dict:
        """Each field's offset and size, as user32 reads them."""
        return {name: (getattr(kind, name).offset, getattr(kind, name).size) for name, _ in kind._fields_}

    def test_the_input_sendinput_takes(self) -> None:
        wide, p = self.pointer == 8, self.pointer
        mouse, key = (32, 24) if wide else (24, 16)
        self.assertEqual(ctypes.sizeof(self.kinds.INPUT), 40 if wide else 28)
        self.assertEqual(self.layout(self.kinds.INPUT), {"type": (0, 4), "u": (p, mouse)})
        self.assertEqual(self.layout(self.kinds.INPUT._U), {"mi": (0, mouse), "ki": (0, key), "hi": (0, 8)})
        self.assertEqual(self.layout(self.kinds.MOUSEINPUT),
                         {"dx": (0, 4), "dy": (4, 4), "mouseData": (8, 4), "dwFlags": (12, 4), "time": (16, 4),
                          "dwExtraInfo": (24 if wide else 20, p)})
        self.assertEqual(self.layout(self.kinds.KEYBDINPUT),
                         {"wVk": (0, 2), "wScan": (2, 2), "dwFlags": (4, 4), "time": (8, 4),
                          "dwExtraInfo": (16 if wide else 12, p)})
        self.assertEqual((ctypes.sizeof(self.kinds.MOUSEINPUT), ctypes.sizeof(self.kinds.KEYBDINPUT)), (mouse, key))
        entry = self.kinds.INPUT()
        entry.mi.dwExtraInfo = docs_window.RUN_TAG
        self.assertEqual(entry.mi.dwExtraInfo, docs_window.RUN_TAG)

    def test_the_hooks_structures(self) -> None:
        wide, p = self.pointer == 8, self.pointer
        self.assertEqual(ctypes.sizeof(self.kinds.MSLLHOOKSTRUCT), 32 if wide else 24)
        self.assertEqual(self.layout(self.kinds.MSLLHOOKSTRUCT),
                         {"pt": (0, 8), "mouseData": (8, 4), "flags": (12, 4), "time": (16, 4),
                          "dwExtraInfo": (24 if wide else 20, p)})
        self.assertEqual(self.layout(self.kinds.POINT), {"x": (0, 4), "y": (4, 4)})
        self.assertEqual(ctypes.sizeof(self.kinds.KBDLLHOOKSTRUCT), 24 if wide else 20)
        self.assertEqual(self.layout(self.kinds.KBDLLHOOKSTRUCT),
                         {"vkCode": (0, 4), "scanCode": (4, 4), "flags": (8, 4), "time": (12, 4),
                          "dwExtraInfo": (16, p)})
        self.assertEqual((ctypes.sizeof(self.kinds.LASTINPUTINFO), self.layout(self.kinds.LASTINPUTINFO)),
                         (8, {"cbSize": (0, 4), "dwTime": (4, 4)}))

    def test_the_memory_counters_getprocessmemoryinfo_fills(self) -> None:
        p = self.pointer  # SIZE_T's size
        kind = self.kinds.PROCESS_MEMORY_COUNTERS_EX
        self.assertEqual(ctypes.sizeof(kind), 8 + 9 * p)
        self.assertEqual({name: offset for name, (offset, _) in self.layout(kind).items()},
                         {"cb": 0, "PageFaultCount": 4, "PeakWorkingSetSize": 8, "WorkingSetSize": 8 + p,
                          "QuotaPeakPagedPoolUsage": 8 + 2 * p, "QuotaPagedPoolUsage": 8 + 3 * p,
                          "QuotaPeakNonPagedPoolUsage": 8 + 4 * p, "QuotaNonPagedPoolUsage": 8 + 5 * p,
                          "PagefileUsage": 8 + 6 * p, "PeakPagefileUsage": 8 + 7 * p, "PrivateUsage": 8 + 8 * p})

    def test_the_hook_procedure_s_type(self) -> None:
        procedure = self.kinds.HOOKPROC
        self.assertEqual(procedure._restype_, ctypes.c_ssize_t)  # LRESULT
        self.assertEqual(procedure._argtypes_, (ctypes.c_int, ctypes.c_size_t, ctypes.c_ssize_t))  # code, WPARAM...
        self.assertEqual(ctypes.sizeof(ctypes.c_size_t), ctypes.sizeof(ctypes.c_void_p))  # ...and LPARAM: pointers
        if hasattr(ctypes, "WINFUNCTYPE"):  # Windows calls hook procedures as stdcall
            self.assertEqual(procedure._flags_, ctypes.WINFUNCTYPE(ctypes.c_ssize_t)._flags_)
            self.assertNotEqual(procedure._flags_, ctypes.CFUNCTYPE(ctypes.c_ssize_t)._flags_)

    def test_the_structures_are_built_once(self) -> None:
        self.assertIs(docs_window.structures(), self.kinds)
        self.assertIs(docs_window.structures().INPUT, self.kinds.INPUT)


class HookUser32:
    """user32 as InputWatch uses it: the hook procedures it sets are kept by kind (14 mouse, 13 keyboard) and called by
    the case; the kinds in 'failing' cannot be set. The message loop is the thread's queue: PostThreadMessageW posts to
    it ('posts' records each post; 'refuse_posts' refuses them), and GetMessageW runs the hook calls 'sent' holds
    before it returns the next posted message, as Windows runs the sent messages waiting for a thread first; WM_QUIT
    ends the loop. While 'metered', each posted message but WM_QUIT waits for a turn, which 'turns' gives one by one:
    a stalled watch."""

    def __init__(self, failing: tuple = ()):
        self.failing = failing
        self.procedures = {}
        self.unhooked = []
        self.passed = []
        self.posted = queue.Queue()
        self.sent = queue.Queue()
        self.posts = []
        self.refuse_posts = False
        self.metered = False
        self.turns = threading.Semaphore(0)

    def SetWindowsHookExW(self, kind, procedure, module, thread):  # noqa: N802
        if kind in self.failing:
            return 0
        self.procedures[kind] = procedure
        return 100 + kind

    def UnhookWindowsHookEx(self, hook):  # noqa: N802
        self.unhooked.append(hook)
        return 1

    def CallNextHookEx(self, hook, code, wparam, lparam):  # noqa: N802
        self.passed.append((code, wparam))
        return 0

    def GetMessageW(self, message, window, low, high):  # noqa: N802
        try:
            kind, wparam = self.posted.get(timeout=30)
        except queue.Empty:
            return -1
        if kind != 0x0012 and self.metered and not self.turns.acquire(timeout=30):
            return -1
        while not self.sent.empty():
            self.sent.get()()
        message._obj.message, message._obj.wParam = kind, wparam
        return 0 if kind == 0x0012 else 1

    def PostThreadMessageW(self, thread, message, wparam, lparam):  # noqa: N802
        self.posts.append((thread, message, wparam, lparam))
        if self.refuse_posts:
            return 0
        self.posted.put((message, wparam))
        return 1


def hook_api(failing: tuple = (), thread_id=lambda: 41):
    kinds = docs_window.structures()
    return types.SimpleNamespace(
        ctypes=types.SimpleNamespace(cast=ctypes.cast, POINTER=ctypes.POINTER, byref=ctypes.byref,
                                     get_last_error=lambda: 1428),
        wintypes=types.SimpleNamespace(MSG=Msg), user32=HookUser32(failing),
        kernel32=types.SimpleNamespace(GetCurrentThreadId=thread_id, GetModuleHandleW=lambda name: 0),
        # the very types a run gives the hooks
        MSLLHOOKSTRUCT=kinds.MSLLHOOKSTRUCT, KBDLLHOOKSTRUCT=kinds.KBDLLHOOKSTRUCT, HOOKPROC=kinds.HOOKPROC)


class InputWatchTests(unittest.TestCase):
    """The hook procedures, called as Windows calls them, with the structures a run uses."""

    def setUp(self) -> None:
        self.api = hook_api()
        self.watch = docs_window.InputWatch(self.api)
        self.addCleanup(self.watch.stop)
        self.mouse_hook, self.key_hook = self.api.user32.procedures[14], self.api.user32.procedures[13]

    def mouse(self, message: int, flags: int, extra: int, code: int = 0) -> None:
        info = docs_window.structures().MSLLHOOKSTRUCT(flags=flags, dwExtraInfo=extra)
        info.pt.x, info.pt.y = 1, 2
        self.assertEqual(self.mouse_hook(code, message, ctypes.addressof(info)), 0)

    def key(self, flags: int, extra: int, code: int = 0) -> None:
        info = docs_window.structures().KBDLLHOOKSTRUCT(vkCode=0x41, scanCode=0x1E, flags=flags, dwExtraInfo=extra)
        self.assertEqual(self.key_hook(code, 0x0100, ctypes.addressof(info)), 0)

    def test_the_run_s_own_input_and_another_program_s_moves_are_not_someone_s(self) -> None:
        self.mouse(docs_window.WM_MOUSEMOVE, 0x01, docs_window.RUN_TAG)
        self.mouse(0x0201, 0x01, docs_window.RUN_TAG)
        self.key(0x10, docs_window.RUN_TAG)
        self.mouse(docs_window.WM_MOUSEMOVE, 0x01 | 0x02, 0)  # another program's move, from a lower integrity level
        self.assertEqual((self.watch.foreign, self.watch.ours), (False, 3))
        self.assertEqual(self.api.user32.passed, [(0, docs_window.WM_MOUSEMOVE), (0, 0x0201), (0, 0x0100),
                                                  (0, docs_window.WM_MOUSEMOVE)])

    def test_every_other_input_is_someone_s_and_still_passed_on(self) -> None:
        cases = (("a person's move", lambda: self.mouse(docs_window.WM_MOUSEMOVE, 0, 0)),
                 ("a person's move with the mouse's 0x10 flag", lambda: self.mouse(docs_window.WM_MOUSEMOVE, 0x10, 0)),
                 ("another program's wheel", lambda: self.mouse(0x020A, 0x01, 0)),
                 ("another program's press", lambda: self.mouse(0x0204, 0x01, 7)),
                 ("a person's key", lambda: self.key(0, 0)),
                 ("an extended key the run's tag cannot excuse", lambda: self.key(0x01, docs_window.RUN_TAG)),
                 ("another program's key", lambda: self.key(0x10, 0)),
                 ("an input that cannot be read", lambda: self.mouse_hook(0, docs_window.WM_MOUSEMOVE, 0)))
        for name, see in cases:
            with self.subTest(name):
                self.watch.foreign = False
                passed = len(self.api.user32.passed)
                see()
                self.assertTrue(self.watch.foreign)
                self.assertEqual(len(self.api.user32.passed), passed + 1)
        self.assertEqual(self.watch.ours, 0)

    def test_an_input_windows_says_to_pass_on_unread_is_passed_on_unread(self) -> None:
        self.mouse(0x0201, 0, 0, code=-1)
        self.key(0, 0, code=-1)
        self.assertEqual((self.watch.foreign, self.watch.ours), (False, 0))
        self.assertEqual(self.api.user32.passed, [(-1, 0x0201), (-1, 0x0100)])

    def test_the_watch_answers_once_it_ran_the_hook_calls_windows_gave_it_before(self) -> None:
        info = docs_window.structures().MSLLHOOKSTRUCT(flags=0, dwExtraInfo=0)

        def owner_presses():  # a hook call waiting for the watch's thread, which is slow to run it
            time.sleep(0.05)
            self.mouse_hook(0, 0x0201, ctypes.addressof(info))

        self.api.user32.sent.put(owner_presses)
        began = time.monotonic()
        self.assertTrue(self.watch.caught_up(began + 5))
        self.assertLess(time.monotonic() - began, 1)  # told at once, not found at the deadline
        self.assertTrue(self.watch.foreign)  # the answer came after the hook call
        self.assertEqual(self.api.user32.posts, [(41, docs_window.WM_CAUGHT_UP, 1, 0)])
        self.assertTrue(self.watch.caught_up(time.monotonic() + 5))  # the next question has the next number
        self.assertEqual(self.api.user32.posts[1], (41, docs_window.WM_CAUGHT_UP, 2, 0))

    def test_a_watch_that_does_not_answer_in_time_or_cannot_be_asked_has_not_caught_up(self) -> None:
        user32 = self.api.user32
        user32.metered = True  # the watch's thread is stalled
        began = time.monotonic()
        self.assertFalse(self.watch.caught_up(began + 0.05))
        self.assertGreaterEqual(time.monotonic() - began, 0.05)
        user32.metered = False
        user32.turns.release()
        user32.refuse_posts = True  # Windows refuses the question
        began = time.monotonic()
        self.assertFalse(self.watch.caught_up(began + 5))
        self.assertLess(time.monotonic() - began, 1)
        user32.refuse_posts = False
        self.watch.stop()
        posts = len(user32.posts)
        self.assertFalse(self.watch.caught_up(time.monotonic() + 5))  # a watch that ended is not asked
        self.assertEqual(len(user32.posts), posts)

    def test_an_earlier_question_s_late_answer_does_not_answer_a_later_one(self) -> None:
        user32 = self.api.user32
        user32.metered = True
        self.assertFalse(self.watch.caught_up(time.monotonic() + 0.05))  # question 1, not answered in time
        result = []
        asking = threading.Thread(target=lambda: result.append(self.watch.caught_up(time.monotonic() + 0.5)))
        asking.start()
        while len(user32.posts) < 2:
            time.sleep(0.001)
        user32.turns.release()  # question 1's message goes through, late
        asking.join(5)
        self.assertEqual((result, self.watch.answered), ([False], 1))
        user32.metered = False
        user32.turns.release()  # question 2's, so that the watch can stop

    def test_stopping_the_watch_unhooks_both_hooks(self) -> None:
        self.assertTrue(self.watch.alive())
        self.watch.stop()
        self.assertFalse(self.watch.thread.is_alive())
        self.assertFalse(self.watch.alive())
        self.assertEqual(sorted(self.api.user32.unhooked), [113, 114])


class InputWatchStartTests(unittest.TestCase):
    def test_a_hook_that_cannot_be_set_stops_the_run_and_unhooks_the_other(self) -> None:
        for failing, unhooked in (((13,), [114]), ((14,), [113]), ((13, 14), [])):
            with self.subTest(failing=failing):
                api = hook_api(failing)
                with self.assertRaisesRegex(docs_window.CaptureError, "the mouse and keyboard cannot be watched: "
                                            r"SetWindowsHookExW failed \(error 1428\)"):
                    docs_window.InputWatch(api)
                self.assertEqual(api.user32.unhooked, unhooked)

    def test_a_watch_whose_thread_fails_stops_the_run(self) -> None:
        def failing() -> int:
            raise OSError("no thread id")

        with self.assertRaisesRegex(docs_window.CaptureError, "the mouse and keyboard cannot be watched: no thread id"):
            docs_window.InputWatch(hook_api(thread_id=failing))


class WindowSearchTests(unittest.TestCase):
    def test_the_window_search_checks_for_someone_s_input_before_every_look(self) -> None:
        looks = []
        api = types.SimpleNamespace(user32=types.SimpleNamespace(EnumWindows=lambda procedure, _: looks.append(1)),
                                    WNDENUMPROC=lambda function: function)

        def check() -> None:
            if len(looks) == 2:
                raise docs_window.Interrupted("someone used the mouse or the keyboard: the run stopped")

        with unittest.mock.patch.object(docs_window, "WINDOW_SEARCH_INTERVAL_SECONDS", 0.001), \
                self.assertRaisesRegex(docs_window.Interrupted, "someone used the mouse"):
            docs_window.find_window(api, 5, 30, check)
        self.assertEqual(len(looks), 2)


class WindowListTests(unittest.TestCase):
    def test_only_the_process_s_visible_windows_owned_by_none_are_found(self) -> None:
        # window: (process, visible, owner)
        windows = {1: (5, True, 0), 2: (6, True, 0), 3: (5, False, 0), 4: (5, True, 1), 5: (5, True, 0)}

        def thread_process(window, owner) -> int:
            owner.value = windows[window][0]
            return 1

        user32 = types.SimpleNamespace(
            EnumWindows=lambda procedure, _: all(procedure(window, 0) for window in windows),
            GetWindowThreadProcessId=thread_process, IsWindowVisible=lambda window: windows[window][1],
            GetWindow=lambda window, kind: windows[window][2] if kind == 4 else 0)
        api = types.SimpleNamespace(user32=user32, WNDENUMPROC=lambda function: function,
                                    wintypes=types.SimpleNamespace(DWORD=Dword),
                                    ctypes=types.SimpleNamespace(byref=lambda value: value))
        self.assertEqual(docs_window.find_windows(api, 5, 30), [1, 5])
        self.assertEqual(docs_window.find_window(api, 5, 30), 1)
        self.assertEqual(docs_window.find_windows(api, 6, 30), [2])
        with unittest.mock.patch.object(docs_window, "WINDOW_SEARCH_INTERVAL_SECONDS", 0.001), \
                self.assertRaisesRegex(docs_window.CaptureError, r"conjure_editor \(process 7\) showed no window "
                                       "within 0 seconds"):
            docs_window.find_windows(api, 7, 0.01)


class AwakeKernel32:
    def __init__(self, takes: bool = True):
        self.takes = takes
        self.calls = []

    def SetThreadExecutionState(self, flags):  # noqa: N802
        self.calls.append(flags)
        return 0x80000000 if self.takes else 0


class AwakeUser32:
    def __init__(self, saver: bool):
        self.saver = saver

    def SystemParametersInfoW(self, action, parameter, pointer, update):  # noqa: N802
        if action != 0x0010:  # SPI_GETSCREENSAVEACTIVE
            return 0
        pointer._obj.value = int(self.saver)
        return 1


def awake_api(saver: bool = False, takes: bool = True):
    return types.SimpleNamespace(ctypes=ctypes, wintypes=types.SimpleNamespace(BOOL=ctypes.c_int),
                                 kernel32=AwakeKernel32(takes), user32=AwakeUser32(saver))


class KeptAwakeTests(unittest.TestCase):
    AWAKE, CLEARED = 0x80000000 | 0x00000001 | 0x00000002, 0x80000000

    def test_the_request_is_set_for_the_block_and_cleared_however_it_ends(self) -> None:
        for ending in (None, docs_window.Interrupted("the pointer was moved"), KeyboardInterrupt()):
            with self.subTest(ending=ending):
                api = awake_api()
                with unittest.mock.patch.object(docs_window, "win32", return_value=api):
                    try:
                        with docs_window.kept_awake() as warnings:
                            self.assertEqual(api.kernel32.calls, [self.AWAKE])
                            self.assertEqual(warnings, [])
                            if ending is not None:
                                raise ending
                    except (docs_window.Interrupted, KeyboardInterrupt) as error:
                        self.assertIs(error, ending)
                self.assertEqual(api.kernel32.calls, [self.AWAKE, self.CLEARED])

    def test_a_screen_saver_or_a_refused_request_is_warned_of(self) -> None:
        for saver, takes, expected in ((True, True, ["a screen saver is set"]),
                                       (False, False, ["did not take the request"]),
                                       (True, False, ["did not take the request", "a screen saver is set"])):
            with self.subTest(saver=saver, takes=takes):
                api = awake_api(saver, takes)
                with unittest.mock.patch.object(docs_window, "win32", return_value=api), \
                        docs_window.kept_awake() as warnings:
                    self.assertEqual(len(warnings), len(expected), warnings)
                    for warning, part in zip(warnings, expected):
                        self.assertIn(part, warning)
                self.assertEqual(api.kernel32.calls[-1], self.CLEARED)


class PictureTests(unittest.TestCase):
    def test_a_crop_keeps_the_rectangle(self) -> None:
        part = PICTURE.crop((1, 2, 3, 2))
        self.assertEqual((part.width, part.height), (3, 2))
        stride = WIDTH * 4
        self.assertEqual(part.pixels[:12], PIXELS[2 * stride + 4:2 * stride + 16])
        self.assertEqual(part.pixels[12:], PIXELS[3 * stride + 4:3 * stride + 16])
        for rect in ((0, 0, 6, 1), (4, 4, 2, 1), (-1, 0, 1, 1), (0, 0, 0, 1)):
            with self.subTest(rect=rect), self.assertRaises(ValueError):
                PICTURE.crop(rect)

    def test_a_change_counts_only_outside_the_ignored_rectangles(self) -> None:
        altered = bytearray(PIXELS)
        altered[(2 * WIDTH + 3) * 4] ^= 0xFF  # the pixel at x 3, y 2
        new = docs_window.Picture(WIDTH, HEIGHT, bytes(altered))
        self.assertFalse(docs_window.changed(PICTURE, PICTURE, []))
        self.assertTrue(docs_window.changed(PICTURE, new, []))
        self.assertFalse(docs_window.changed(PICTURE, new, [(3, 2, 1, 1)]))
        self.assertFalse(docs_window.changed(PICTURE, new, [(2, 0, 10, 10)]))  # clipped to the picture
        self.assertTrue(docs_window.changed(PICTURE, new, [(0, 2, 3, 1), (4, 2, 1, 1)]))
        self.assertTrue(docs_window.changed(PICTURE, PICTURE.crop((0, 0, 5, 4)), [(0, 0, 5, 5)]))

    def test_a_change_within_the_tolerance_is_none(self) -> None:
        for level, expected in ((6, False), (7, True), (-6, False), (-7, True)):
            altered = bytearray(PIXELS)
            altered[(2 * WIDTH + 3) * 4 + 1] = (altered[(2 * WIDTH + 3) * 4 + 1] + level) % 256  # green at x 3, y 2
            with self.subTest(level=level):
                self.assertEqual(docs_window.changed(PICTURE, docs_window.Picture(WIDTH, HEIGHT, bytes(altered)), [],
                                                     tolerance=6), expected)

    def test_kept_spans_merge_overlapping_rectangles(self) -> None:
        self.assertEqual(docs_window.kept_spans(1, 10, []), [(0, 10)])
        self.assertEqual(docs_window.kept_spans(1, 10, [(2, 0, 3, 2), (4, 1, 2, 1), (8, 5, 1, 1)]), [(0, 2), (6, 10)])
        self.assertEqual(docs_window.kept_spans(1, 10, [(-3, 1, 5, 1), (9, 1, 4, 1)]), [(2, 9)])


if __name__ == "__main__":
    unittest.main()
