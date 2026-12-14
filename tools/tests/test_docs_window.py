#!/usr/bin/env python3
"""Self-test for tools/docs_window.py, the pictures of the docs screenshot runner.

The PPM and PAM files of cjxl and djxl are written and read, the PNG writer's rows are checked, the comparison is
checked with and without ignored rectangles, the messages of posted input are checked against a stand-in for user32,
the real pointer's guards against a stand-in desktop, and its SendInput entries and the drawn cursor's place against
stand-ins for user32. Finding, placing and capturing a window, the editor taking the input, and Windows putting the
pointer on the pixel asked need a real window on a Windows desktop: the first run of tools/docs_screenshots.py proves
them, not this test. Standard library only; runs in CI's Documentation step.
"""

from __future__ import annotations

import pathlib
import struct
import sys
import tempfile
import types
import unittest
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


class FakeUser32:
    """Records posted messages; MapVirtualKeyW answers as Windows does for the keys the tests press."""

    def __init__(self, fail: bool = False):
        self.posted = []
        self.fail = fail

    def PostMessageW(self, window, message, wparam, lparam):  # noqa: N802 (Windows' name)
        self.posted.append((window, message, wparam, lparam))
        return 0 if self.fail else 1

    def MapVirtualKeyW(self, code, kind):  # noqa: N802
        return {(0x26, 4): 0xE048, (0x0D, 4): 0x001C}[(code, kind)]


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

    def test_a_message_that_cannot_be_posted_is_an_error(self) -> None:
        with self.assertRaisesRegex(docs_window.CaptureError, "could not be posted.*error 1400"):
            docs_window.post_text(fake_api(fail=True), 7, "a")


class FakeDesk:
    """A desktop for Pointer: the editor is window 7, its 100x50 client area at screen (1000, 200); another window, 3,
    is in front until the editor is brought there. The pointer goes where it is moved unless 'stuck'. 'actions' holds
    what reached the desktop; a case moves 'pointer', 'front' or 'under' to act as the user or another program."""

    def __init__(self):
        self.front = 3
        self.under = 7
        self.pointer = (5, 5)
        self.stuck = False
        self.comes_to_front = True
        self.refused = set()  # the buttons whose presses and releases Windows refuses
        self.actions = []

    def client_size(self, window: int) -> tuple[int, int]:
        return 100, 50

    def foreground(self) -> int:
        return self.front

    def bring_to_front(self, window: int) -> None:
        if self.comes_to_front:
            self.actions.append(("front", window))
            self.front = window

    def cursor(self) -> tuple[int, int]:
        return self.pointer

    def to_screen(self, window: int, x: int, y: int) -> tuple[int, int]:
        return 1000 + x, 200 + y

    def window_at(self, point: tuple[int, int]) -> int:
        return self.under

    def move(self, point: tuple[int, int]) -> None:
        self.actions.append(("move", point))
        if not self.stuck:
            self.pointer = point

    def button(self, button: str, down: bool) -> None:
        if button in self.refused:
            raise docs_window.Interrupted("Windows refused the pointer input (error 5): the run stopped")
        self.actions.append((button, down))


class PointerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.desk = FakeDesk()
        self.pointer = docs_window.Pointer(self.desk, 7)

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

    def test_an_editor_that_does_not_come_to_the_front_is_never_touched(self) -> None:
        self.desk.comes_to_front = False
        with self.assertRaisesRegex(docs_window.CaptureError, "could not be brought to the front"):
            self.pointer.move(1, 1)
        self.assertEqual(self.desk.actions, [])

    def test_a_pointer_the_user_moved_stops_every_next_step(self) -> None:
        self.pointer.move(10, 20)
        self.pointer.press("left")
        self.desk.pointer = (1011, 220)
        for name, step in (("move", lambda: self.pointer.move(30, 30)), ("press", lambda: self.pointer.press("right")),
                           ("release", lambda: self.pointer.release("left")), ("check", self.pointer.check)):
            with self.subTest(step=name), self.assertRaisesRegex(docs_window.Interrupted, "the pointer was moved"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220)), ("left", True)])

    def test_another_window_in_front_stops_every_next_step(self) -> None:
        self.pointer.move(10, 20)
        self.desk.front = 3
        for step in (lambda: self.pointer.move(30, 30), lambda: self.pointer.press("left"), self.pointer.check):
            with self.subTest(step=step), \
                    self.assertRaisesRegex(docs_window.Interrupted, "another window came to the front"):
                step()
        self.assertEqual(self.desk.actions, [("front", 7), ("move", (1010, 220))])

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

    def test_a_refused_press_is_still_released_by_let_go(self) -> None:
        self.pointer.move(10, 20)
        self.desk.refused = {"left"}
        with self.assertRaises(docs_window.Interrupted):
            self.pointer.press("left")
        self.desk.refused = set()
        self.pointer.let_go()
        self.assertEqual(self.desk.actions[-1], ("left", False))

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


class Point:
    def __init__(self, x: int = 0, y: int = 0):
        self.x, self.y = x, y


class FakeInput:
    def __init__(self):
        self.type = None
        self.mi = types.SimpleNamespace(dx=0, dy=0, dwFlags=0)


class FakeDesktop32:
    """user32 as WindowsDesk and draw_cursor use it. The virtual screen spans 3840x1080 from (-1920, 0), and SendInput
    puts the pointer where Windows would, unless 'lands' is off; window 7 lies under every point, as child 70, and
    its client area starts at screen (1000, 200). The foreground, window 3, belongs to thread 40."""

    def __init__(self, swapped: bool = False, sent: int = 1, lands: bool = True, late: int = 0):
        self.swapped = swapped
        self.sent = sent
        self.lands = lands
        self.late = late  # how many reads of the pointer pass before a sent move lands
        self.pending = None
        self.cursor = (0, 0)
        self.front = 3
        self.calls = []

    def GetSystemMetrics(self, index):  # noqa: N802 (Windows' names, here and below)
        return {76: -1920, 77: 0, 78: 3840, 79: 1080, 23: int(self.swapped)}[index]

    def SendInput(self, count, entry, size):  # noqa: N802
        self.calls.append(("send", count, entry.type, entry.mi.dx, entry.mi.dy, entry.mi.dwFlags))
        if self.sent and entry.mi.dwFlags & 0x8000 and self.lands:
            self.pending = [(-1920 + entry.mi.dx * 3840 // 65536, entry.mi.dy * 1080 // 65536), self.late]
        return self.sent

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
        return {3: 40, 7: 41}[window]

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


def desktop_api(**options):
    user32 = FakeDesktop32(**options)
    user32.cursor_shown = 1
    deleted = []
    return types.SimpleNamespace(
        user32=user32, kernel32=types.SimpleNamespace(GetCurrentThreadId=lambda: 9),
        gdi32=types.SimpleNamespace(DeleteObject=deleted.append, deleted=deleted),
        ctypes=types.SimpleNamespace(byref=lambda value: value, sizeof=lambda value: 40, get_last_error=lambda: 5),
        wintypes=types.SimpleNamespace(POINT=Point), INPUT=FakeInput,
        CURSORINFO=lambda: types.SimpleNamespace(cbSize=0, flags=0, hCursor=None, ptScreenPos=Point()),
        ICONINFO=lambda: types.SimpleNamespace(xHotspot=0, yHotspot=0, hbmMask=None, hbmColor=None))


class DesktopTests(unittest.TestCase):
    def test_every_pixel_of_a_screen_has_a_normalised_coordinate_that_maps_back_to_it(self) -> None:
        for origin, size in ((0, 1080), (0, 1920), (-1920, 3840), (-2560, 7680), (0, 65536)):
            with self.subTest(origin=origin, size=size):
                for pixel in range(origin, origin + size):
                    coordinate = docs_window.absolute(pixel, origin, size)
                    self.assertTrue(0 <= coordinate <= 65535)
                    self.assertEqual(origin + coordinate * size // 65536, pixel)

    def test_a_move_is_one_absolute_send_input_on_the_virtual_screen(self) -> None:
        api = desktop_api()
        docs_window.WindowsDesk(api).move((-5, 1079))
        x, y = docs_window.absolute(-5, -1920, 3840), docs_window.absolute(1079, 0, 1080)
        self.assertEqual(api.user32.calls, [("send", 1, 0, x, y, 0x0001 | 0x4000 | 0x8000)])
        self.assertEqual(api.user32.cursor, (-5, 1079))

    def test_a_move_that_lands_late_is_waited_for_and_not_put_right(self) -> None:
        api = desktop_api(late=5)
        docs_window.WindowsDesk(api).move((300, 40))
        self.assertEqual([call[0] for call in api.user32.calls], ["send"])
        self.assertEqual(api.user32.cursor, (300, 40))

    def test_a_move_that_lands_elsewhere_is_put_right(self) -> None:
        api = desktop_api(lands=False)
        docs_window.WindowsDesk(api).move((300, 40))
        self.assertEqual(api.user32.calls[-1], ("set", 300, 40))
        self.assertEqual(api.user32.cursor, (300, 40))

    def test_buttons_press_the_physical_button_that_means_them(self) -> None:
        for swapped, expected in ((False, [0x0002, 0x0004, 0x0008, 0x0010]), (True, [0x0008, 0x0010, 0x0002, 0x0004])):
            with self.subTest(swapped=swapped):
                api = desktop_api(swapped=swapped)
                desk = docs_window.WindowsDesk(api)
                for button in ("left", "right"):
                    desk.button(button, True)
                    desk.button(button, False)
                self.assertEqual([call[5] for call in api.user32.calls], expected)

    def test_input_windows_refuses_stops_the_run(self) -> None:
        with self.assertRaisesRegex(docs_window.Interrupted,
                                    "refused the pointer input \\(error 5\\): the run stopped"):
            docs_window.WindowsDesk(desktop_api(sent=0)).button("left", True)

    def test_the_editor_comes_to_the_front_through_the_foreground_s_input_queue(self) -> None:
        api = desktop_api()
        docs_window.WindowsDesk(api).bring_to_front(7)
        self.assertEqual(api.user32.calls,
                         [("attach", 9, 40, True), ("top", 7), ("front", 7), ("attach", 9, 40, False)])

    def test_the_window_under_a_point_is_its_top_level_window(self) -> None:
        api = desktop_api()
        self.assertEqual(docs_window.WindowsDesk(api).window_at((1010, 220)), 7)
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
