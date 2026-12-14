#!/usr/bin/env python3
"""Pictures of the editor window for tools/docs_screenshots.py.

Windows' own capture of a window's client area (with the pointer drawn in when a shot asks), the real pointer moved
and pressed on the window under guards that stop a run at its next step once the user takes the pointer back, text
and keys posted to the window, picture files written and read with the standard library (PPM for cjxl, PAM and PPM
from djxl, PNG for the site), and the comparison that decides whether a picture taken again changed. The picture
functions work on every OS; the window functions call user32, gdi32 and kernel32 through ctypes and need Windows.
"""

from __future__ import annotations

import dataclasses
import pathlib
import re
import struct
import time
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PNG_RGBA = 6
# The DPI of a 100 % display scale. The editor multiplies its UI scale by the window's DPI / 96, and a window created
# on a scaled display is scaled too (window_flags::SCALE_TO_MONITOR), so only this DPI gives the pictures' size.
UNSCALED_DPI = 96
WINDOW_SEARCH_INTERVAL_SECONDS = 0.25
PLACE_ATTEMPTS = 5
PLACE_SETTLE_SECONDS = 0.2
FRONT_SECONDS = 2.0
FRONT_INTERVAL_SECONDS = 0.05
# SendInput queues its input: the pointer may reach the point a moment after the call returns.
MOVE_SECONDS = 0.25
MOVE_INTERVAL_SECONDS = 0.005
# The keys a command file may press, by name, with their virtual-key codes. No modifiers: GLFW reads the state of Ctrl,
# Shift and Alt from the real keyboard, which posted messages do not change.
KEYS = {"enter": 0x0D, "escape": 0x1B, "tab": 0x09, "backspace": 0x08, "delete": 0x2E, "space": 0x20, "left": 0x25,
        "up": 0x26, "right": 0x27, "down": 0x28, "home": 0x24, "end": 0x23}
BUTTONS = ("left", "right")

# A rectangle: x, y, width, height, in pixels.
Rect = tuple[int, int, int, int]


class CaptureError(Exception):
    """A window cannot be found, placed or captured."""


class Interrupted(CaptureError):
    """The user took the pointer back, or another window came between it and the editor: the run stops at once."""


@dataclasses.dataclass(frozen=True)
class Picture:
    """RGBA pixels, 8 bits a channel, rows from the top with no padding."""
    width: int
    height: int
    pixels: bytes

    def crop(self, rect: Rect) -> Picture:
        """The part of the picture inside 'rect', which must lie inside the picture."""
        x, y, width, height = rect
        if x < 0 or y < 0 or width <= 0 or height <= 0 or x + width > self.width or y + height > self.height:
            raise ValueError(f"{list(rect)} does not lie inside a {self.width}x{self.height} picture")
        stride = self.width * 4
        rows = (self.pixels[(y + row) * stride + x * 4:(y + row) * stride + (x + width) * 4] for row in range(height))
        return Picture(width, height, b"".join(rows))


# ---------------------------------------------------------------------------------------------------------------------
# Picture files


def write_png(path: pathlib.Path, picture: Picture) -> None:
    """Writes 'picture' as an 8-bit RGBA PNG, every row unfiltered."""
    stride = picture.width * 4
    rows = bytearray()
    for row in range(picture.height):
        rows.append(0)
        rows += picture.pixels[row * stride:(row + 1) * stride]

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", picture.width, picture.height, 8, PNG_RGBA, 0, 0, 0)
    path.write_bytes(PNG_SIGNATURE + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(bytes(rows), 6))
                     + chunk(b"IEND", b""))


def write_ppm(path: pathlib.Path, picture: Picture) -> None:
    """Writes 'picture' as an 8-bit binary PPM (P6), for cjxl: the colour channels, without the alpha, which is opaque
    in every capture."""
    rgb = bytearray(picture.width * picture.height * 3)
    for channel in range(3):
        rgb[channel::3] = picture.pixels[channel::4]
    path.write_bytes(f"P6\n{picture.width} {picture.height}\n255\n".encode("ascii") + bytes(rgb))


def read_pnm(path: pathlib.Path) -> Picture:
    """Reads an 8-bit binary PPM (P6) or PAM (P7) of RGB or RGB_ALPHA, as djxl writes them; the alpha is opaque when the
    file has none. ValueError for any other file."""
    data = path.read_bytes()
    if data.startswith(b"P6"):
        fields = re.match(rb"P6(?:\s+|#[^\n]*\n)+(\d+)\s+(\d+)\s+(\d+)\s", data)
        if fields is None:
            raise ValueError(f"{path.name} has no readable PPM header")
        width, height, maximum = (int(value) for value in fields.groups())
        depth, start = 3, fields.end()
    elif data.startswith(b"P7\n") and b"\nENDHDR\n" in data:
        start = data.index(b"\nENDHDR\n") + len(b"\nENDHDR\n")
        header = dict(line.split(maxsplit=1) for line in data[3:start - 8].decode("ascii").splitlines()
                      if line and not line.startswith("#"))
        try:
            width, height, depth, maximum = (int(header[key]) for key in ("WIDTH", "HEIGHT", "DEPTH", "MAXVAL"))
        except (KeyError, ValueError) as error:
            raise ValueError(f"{path.name} has no readable PAM header") from error
    else:
        raise ValueError(f"{path.name} is no binary PPM or PAM file")
    if maximum != 255 or depth not in (3, 4):
        raise ValueError(f"{path.name} is not 8-bit RGB or RGBA (maximum {maximum}, {depth} channels)")
    body = data[start:]
    if len(body) != width * height * depth:
        raise ValueError(f"{path.name} holds {len(body)} bytes of pixels, not {width * height * depth}")
    if depth == 4:
        return Picture(width, height, bytes(body))
    pixels = bytearray(b"\xff" * (width * height * 4))
    for channel in range(3):
        pixels[channel::4] = body[channel::3]
    return Picture(width, height, bytes(pixels))


# ---------------------------------------------------------------------------------------------------------------------
# Comparing


def changed(old: Picture, new: Picture, ignored: list[Rect], tolerance: int = 0) -> bool:
    """True when the two pictures differ in size, or in a pixel outside every rectangle of 'ignored' where a channel
    differs by more than 'tolerance' levels."""
    if (old.width, old.height) != (new.width, new.height):
        return True
    stride = new.width * 4
    for row in range(new.height):
        start = row * stride
        for begin, end in kept_spans(row, new.width, ignored):
            before = old.pixels[start + begin * 4:start + end * 4]
            after = new.pixels[start + begin * 4:start + end * 4]
            # Equal spans, most of every picture, are settled by one comparison; only a span that differs is walked.
            if before != after and any(abs(a - b) > tolerance for a, b in zip(before, after)):
                return True
    return False


def kept_spans(row: int, width: int, ignored: list[Rect]) -> list[tuple[int, int]]:
    """The [begin, end) column spans of a row that no rectangle of 'ignored' covers."""
    covered = sorted((max(0, x), min(width, x + w)) for x, y, w, h in ignored if y <= row < y + h)
    spans = []
    begin = 0
    for left, right in covered:
        if left > begin:
            spans.append((begin, left))
        begin = max(begin, right)
    if begin < width:
        spans.append((begin, width))
    return spans


# ---------------------------------------------------------------------------------------------------------------------
# Windows


class WindowsCapture:
    """The capture of tools/docs_screenshots.py on Windows: the editor's window found by its process, placed at the top
    left of the primary monitor's work area with an exact client size, its client area captured, the real pointer
    moved on it, and text and keys posted to it."""

    def attach(self, process_id: int, size: tuple[int, int], timeout: float) -> int:
        """The window of the process, placed with a client area of 'size'. CaptureError when it does not appear
        within 'timeout' seconds, cannot be given that size, or is not at UNSCALED_DPI once on the primary monitor
        (the editor scales to the monitor it is on, so only the placed window's DPI counts)."""
        api = win32()
        window = find_window(api, process_id, timeout)
        place(api, window, size)
        dpi = api.user32.GetDpiForWindow(window)
        if dpi != UNSCALED_DPI:
            raise CaptureError(
                f"the editor's window is at {dpi * 100 // UNSCALED_DPI} % display scale; set the primary monitor's "
                "scale to 100 % (Settings > System > Display > Scale) before taking pictures")
        return window

    def capture(self, window: int, cursor: bool = False) -> Picture:
        """The window's client area as it is now, with the pointer drawn where it is when 'cursor' is set; the window
        need not be in front."""
        return capture(win32(), window, cursor)

    def pointer(self, window: int) -> Pointer:
        """The real pointer on the window, under Pointer's guards."""
        return Pointer(WindowsDesk(win32()), window)

    def type(self, window: int, text: str) -> None:
        """Posts 'text' to the window, one character message per UTF-16 unit, as the keyboard's would come."""
        post_text(win32(), window, text)

    def press(self, window: int, key: str) -> None:
        """Posts a press and release of the key named 'key' (one of KEYS)."""
        post_key(win32(), window, KEYS[key])


class Pointer:
    """The real pointer moved and pressed on the editor's window, in client pixels, for hover, clicks and drags,
    which the editor (GLFW) only takes from the real pointer. The first move brings the window to the front. Every
    point must lie inside the client area and every press must land on the editor's window. Before every step the
    pointer must still be where it was put and the editor still in front, or Interrupted ends the run: the user took
    the pointer back. let_go releases any button still held, whatever happened."""

    def __init__(self, desk, window: int):
        self.desk = desk
        self.window = window
        self.placed: tuple[int, int] | None = None  # where this pointer last put the real one, in screen pixels
        self.held: list[str] = []

    def check(self) -> None:
        """Interrupted unless the pointer is where it was put and the editor is in front; nothing before the first
        move."""
        if self.placed is None:
            return
        if self.desk.foreground() != self.window:
            raise Interrupted("another window came to the front: the run stopped and released the pointer")
        if self.desk.cursor() != self.placed:
            raise Interrupted("the pointer was moved: the run stopped and released it")

    def move(self, x: int, y: int) -> None:
        width, height = self.desk.client_size(self.window)
        if not (0 <= x < width and 0 <= y < height):
            raise CaptureError(f"({x}, {y}) lies outside the editor's {width}x{height} client area")
        if self.placed is None:
            self.desk.bring_to_front(self.window)
            if self.desk.foreground() != self.window:
                raise CaptureError("the editor's window could not be brought to the front")
        else:
            self.check()
        point = self.desk.to_screen(self.window, x, y)
        self.desk.move(point)
        if self.desk.cursor() != point:
            raise Interrupted("the pointer did not stay where it was put: the run stopped and released it")
        self.placed = point

    def press(self, button: str) -> None:
        if self.placed is None:
            raise CaptureError("a press before the pointer was moved onto the editor")
        self.check()
        if self.desk.window_at(self.placed) != self.window:
            raise Interrupted("another window lies under the pointer: the run stopped and released it")
        # Held before it is sent: should the press fail half way, let_go still releases it.
        self.held.append(button)
        self.desk.button(button, True)

    def release(self, button: str) -> None:
        self.check()
        self.desk.button(button, False)
        self.held.remove(button)

    def let_go(self) -> None:
        """Releases every button still held. A release Windows refuses (another desktop, such as the sign-in screen,
        has the input) is passed over: Windows resets the buttons when it switches desktops."""
        while self.held:
            try:
                self.desk.button(self.held.pop(), False)
            except CaptureError:
                pass


def absolute(coordinate: int, origin: int, size: int) -> int:
    """SendInput's normalised coordinate (0 to 65535 across the virtual screen) of a pixel: the smallest one whose
    pixel, coordinate * size // 65536, is this one."""
    return ((coordinate - origin) * 65536 + size - 1) // size


class WindowsDesk:
    """The desktop as Pointer uses it: the real pointer through SendInput, the foreground and the window under a
    point."""

    def __init__(self, api):
        self.api = api

    def client_size(self, window: int) -> tuple[int, int]:
        return rect_of(self.api, self.api.user32.GetClientRect, window)[2:]

    def foreground(self) -> int:
        return self.api.user32.GetForegroundWindow() or 0

    def bring_to_front(self, window: int) -> None:
        """Windows gives the foreground only to the process the user works in; joining its input queue for a moment
        lets this one hand it to the editor, as the user's own click would."""
        user32 = self.api.user32
        current = user32.GetForegroundWindow()
        own = self.api.kernel32.GetCurrentThreadId()
        other = user32.GetWindowThreadProcessId(current, None) if current else 0
        joined = bool(other) and other != own and user32.AttachThreadInput(own, other, True)
        try:
            user32.BringWindowToTop(window)
            user32.SetForegroundWindow(window)
        finally:
            if joined:
                user32.AttachThreadInput(own, other, False)
        deadline = time.monotonic() + FRONT_SECONDS
        while self.foreground() != window and time.monotonic() < deadline:
            time.sleep(FRONT_INTERVAL_SECONDS)

    def cursor(self) -> tuple[int, int]:
        point = self.api.wintypes.POINT()
        self.api.user32.GetCursorPos(self.api.ctypes.byref(point))
        return point.x, point.y

    def to_screen(self, window: int, x: int, y: int) -> tuple[int, int]:
        point = self.api.wintypes.POINT(x, y)
        self.api.user32.ClientToScreen(window, self.api.ctypes.byref(point))
        return point.x, point.y

    def window_at(self, point: tuple[int, int]) -> int:
        GA_ROOT = 2
        found = self.api.user32.WindowFromPoint(self.api.wintypes.POINT(*point))
        return (self.api.user32.GetAncestor(found, GA_ROOT) or 0) if found else 0

    def move(self, point: tuple[int, int]) -> None:
        """An absolute move through SendInput; should its rounding miss the pixel, SetCursorPos puts it there."""
        MOUSEEVENTF_MOVE, MOUSEEVENTF_VIRTUALDESK, MOUSEEVENTF_ABSOLUTE = 0x0001, 0x4000, 0x8000
        metrics = self.api.user32.GetSystemMetrics
        x = absolute(point[0], metrics(76), metrics(78))  # SM_XVIRTUALSCREEN, SM_CXVIRTUALSCREEN
        y = absolute(point[1], metrics(77), metrics(79))
        self.send(x, y, MOUSEEVENTF_MOVE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_ABSOLUTE)
        # Waiting for the queued move first keeps it from landing after SetCursorPos and moving the pointer again.
        if not self.reaches(point):
            self.api.user32.SetCursorPos(*point)

    def reaches(self, point: tuple[int, int]) -> bool:
        """Whether the pointer is at 'point' within MOVE_SECONDS."""
        deadline = time.monotonic() + MOVE_SECONDS
        while self.cursor() != point:
            if time.monotonic() >= deadline:
                return False
            time.sleep(MOVE_INTERVAL_SECONDS)
        return True

    def button(self, button: str, down: bool) -> None:
        """A press or release; with the buttons swapped in Windows' settings, the physical button that means it."""
        SM_SWAPBUTTON = 23
        physical = button
        if self.api.user32.GetSystemMetrics(SM_SWAPBUTTON):
            physical = {"left": "right", "right": "left"}[button]
        flags = {("left", True): 0x0002, ("left", False): 0x0004, ("right", True): 0x0008, ("right", False): 0x0010}
        self.send(0, 0, flags[(physical, down)])

    def send(self, dx: int, dy: int, flags: int) -> None:
        INPUT_MOUSE = 0
        entry = self.api.INPUT()
        entry.type = INPUT_MOUSE
        entry.mi.dx, entry.mi.dy, entry.mi.dwFlags = dx, dy, flags
        # Windows refuses input while another desktop has it (the sign-in screen, an elevation prompt) or the window
        # in front runs elevated: the user's, so the run stops.
        if self.api.user32.SendInput(1, self.api.ctypes.byref(entry), self.api.ctypes.sizeof(entry)) != 1:
            raise Interrupted(f"Windows refused the pointer input (error {self.api.ctypes.get_last_error()}): the run "
                              "stopped")


_API = None
WM_CHAR, WM_KEYDOWN, WM_KEYUP = 0x0102, 0x0100, 0x0101


def win32():
    """user32 and gdi32 with the signatures this file calls, loaded once. The process becomes per-monitor DPI aware
    first, so every rectangle is in physical pixels."""
    global _API
    if _API is not None:
        return _API
    import ctypes
    from ctypes import wintypes

    class Api:
        pass

    api = Api()
    api.ctypes = ctypes
    api.wintypes = wintypes
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    api.user32 = user32
    api.gdi32 = gdi32
    api.kernel32 = kernel32

    class MONITORINFO(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("rcMonitor", wintypes.RECT), ("rcWork", wintypes.RECT),
                    ("dwFlags", wintypes.DWORD)]

    class BITMAPINFOHEADER(ctypes.Structure):
        _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG), ("biHeight", wintypes.LONG),
                    ("biPlanes", wintypes.WORD), ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                    ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG),
                    ("biYPelsPerMeter", wintypes.LONG), ("biClrUsed", wintypes.DWORD),
                    ("biClrImportant", wintypes.DWORD)]

    class BITMAPINFO(ctypes.Structure):
        _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wintypes.DWORD * 1)]

    class MOUSEINPUT(ctypes.Structure):
        _fields_ = [("dx", wintypes.LONG), ("dy", wintypes.LONG), ("mouseData", wintypes.DWORD),
                    ("dwFlags", wintypes.DWORD), ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]

    class KEYBDINPUT(ctypes.Structure):
        _fields_ = [("wVk", wintypes.WORD), ("wScan", wintypes.WORD), ("dwFlags", wintypes.DWORD),
                    ("time", wintypes.DWORD), ("dwExtraInfo", ctypes.c_size_t)]

    class HARDWAREINPUT(ctypes.Structure):
        _fields_ = [("uMsg", wintypes.DWORD), ("wParamL", wintypes.WORD), ("wParamH", wintypes.WORD)]

    class INPUT(ctypes.Structure):
        # The union's three members give INPUT the size SendInput checks.
        class _U(ctypes.Union):
            _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]
        _anonymous_ = ("u",)
        _fields_ = [("type", wintypes.DWORD), ("u", _U)]

    class CURSORINFO(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("flags", wintypes.DWORD), ("hCursor", wintypes.HANDLE),
                    ("ptScreenPos", wintypes.POINT)]

    class ICONINFO(ctypes.Structure):
        _fields_ = [("fIcon", wintypes.BOOL), ("xHotspot", wintypes.DWORD), ("yHotspot", wintypes.DWORD),
                    ("hbmMask", wintypes.HBITMAP), ("hbmColor", wintypes.HBITMAP)]

    api.MONITORINFO = MONITORINFO
    api.BITMAPINFO = BITMAPINFO
    api.INPUT = INPUT
    api.CURSORINFO = CURSORINFO
    api.ICONINFO = ICONINFO
    api.WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def declare(function, arguments, result):
        function.argtypes = arguments
        function.restype = result

    HWND, HDC, BOOL, UINT, INT = wintypes.HWND, wintypes.HDC, wintypes.BOOL, wintypes.UINT, ctypes.c_int
    declare(user32.SetProcessDpiAwarenessContext, [ctypes.c_void_p], BOOL)
    declare(user32.EnumWindows, [api.WNDENUMPROC, wintypes.LPARAM], BOOL)
    declare(user32.GetWindowThreadProcessId, [HWND, ctypes.POINTER(wintypes.DWORD)], wintypes.DWORD)
    declare(user32.IsWindowVisible, [HWND], BOOL)
    declare(user32.GetWindow, [HWND, UINT], HWND)
    declare(user32.GetDpiForWindow, [HWND], UINT)
    declare(user32.IsIconic, [HWND], BOOL)
    declare(user32.IsZoomed, [HWND], BOOL)
    declare(user32.ShowWindow, [HWND, INT], BOOL)
    declare(user32.GetWindowRect, [HWND, ctypes.POINTER(wintypes.RECT)], BOOL)
    declare(user32.GetClientRect, [HWND, ctypes.POINTER(wintypes.RECT)], BOOL)
    declare(user32.SetWindowPos, [HWND, HWND, INT, INT, INT, INT, UINT], BOOL)
    declare(user32.MonitorFromPoint, [wintypes.POINT, wintypes.DWORD], wintypes.HMONITOR)
    declare(user32.GetMonitorInfoW, [wintypes.HMONITOR, ctypes.POINTER(MONITORINFO)], BOOL)
    declare(user32.GetDC, [HWND], HDC)
    declare(user32.ReleaseDC, [HWND, HDC], INT)
    declare(user32.PrintWindow, [HWND, HDC, UINT], BOOL)
    declare(gdi32.CreateCompatibleDC, [HDC], HDC)
    declare(gdi32.CreateDIBSection,
            [HDC, ctypes.POINTER(BITMAPINFO), UINT, ctypes.POINTER(ctypes.c_void_p), wintypes.HANDLE, wintypes.DWORD],
            wintypes.HBITMAP)
    declare(gdi32.SelectObject, [HDC, wintypes.HGDIOBJ], wintypes.HGDIOBJ)
    declare(gdi32.DeleteObject, [wintypes.HGDIOBJ], BOOL)
    declare(gdi32.DeleteDC, [HDC], BOOL)
    declare(gdi32.GdiFlush, [], BOOL)
    declare(user32.PostMessageW, [HWND, UINT, wintypes.WPARAM, wintypes.LPARAM], BOOL)
    declare(user32.MapVirtualKeyW, [UINT, UINT], UINT)
    declare(user32.GetForegroundWindow, [], HWND)
    declare(user32.SetForegroundWindow, [HWND], BOOL)
    declare(user32.BringWindowToTop, [HWND], BOOL)
    declare(user32.AttachThreadInput, [wintypes.DWORD, wintypes.DWORD, BOOL], BOOL)
    declare(kernel32.GetCurrentThreadId, [], wintypes.DWORD)
    declare(user32.GetCursorPos, [ctypes.POINTER(wintypes.POINT)], BOOL)
    declare(user32.SetCursorPos, [INT, INT], BOOL)
    declare(user32.ClientToScreen, [HWND, ctypes.POINTER(wintypes.POINT)], BOOL)
    declare(user32.WindowFromPoint, [wintypes.POINT], HWND)
    declare(user32.GetAncestor, [HWND, UINT], HWND)
    declare(user32.GetSystemMetrics, [INT], INT)
    declare(user32.SendInput, [UINT, ctypes.POINTER(INPUT), INT], UINT)
    declare(user32.GetCursorInfo, [ctypes.POINTER(CURSORINFO)], BOOL)
    declare(user32.GetIconInfo, [wintypes.HANDLE, ctypes.POINTER(ICONINFO)], BOOL)
    declare(user32.DrawIconEx, [HDC, INT, INT, wintypes.HANDLE, INT, INT, UINT, wintypes.HBRUSH, UINT], BOOL)

    # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2. It fails when the process already chose; that choice stands.
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    _API = api
    return api


def find_window(api, process_id: int, timeout: float) -> int:
    """The visible top-level window, owned by no other window, of the process; waits up to 'timeout' seconds."""
    GW_OWNER = 4
    deadline = time.monotonic() + timeout
    while True:
        found = []

        def visit(window, _):
            owner = api.wintypes.DWORD()
            api.user32.GetWindowThreadProcessId(window, api.ctypes.byref(owner))
            if owner.value == process_id and api.user32.IsWindowVisible(window) and \
                    not api.user32.GetWindow(window, GW_OWNER):
                found.append(window)
            return True

        api.user32.EnumWindows(api.WNDENUMPROC(visit), 0)
        if found:
            return found[0]
        if time.monotonic() >= deadline:
            raise CaptureError(f"conjure_editor (process {process_id}) showed no window within {timeout:.0f} seconds")
        time.sleep(WINDOW_SEARCH_INTERVAL_SECONDS)


def rect_of(api, function, window: int) -> Rect:
    rect = api.wintypes.RECT()
    if not function(window, api.ctypes.byref(rect)):
        raise CaptureError(f"the editor's window cannot be measured (error {api.ctypes.get_last_error()})")
    return rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top


def place(api, window: int, size: tuple[int, int]) -> None:
    """Moves the window to the top left of the primary monitor's work area and sizes it so that its client area is
    'size', measuring again after each move (the window's frame is the OS's, its size the window's own business)."""
    SW_RESTORE, MONITOR_DEFAULTTOPRIMARY = 9, 1
    SWP_NOZORDER, SWP_NOACTIVATE = 0x0004, 0x0010
    if api.user32.IsIconic(window) or api.user32.IsZoomed(window):
        api.user32.ShowWindow(window, SW_RESTORE)
    monitor = api.user32.MonitorFromPoint(api.wintypes.POINT(0, 0), MONITOR_DEFAULTTOPRIMARY)
    info = api.MONITORINFO()
    info.cbSize = api.ctypes.sizeof(info)
    if not api.user32.GetMonitorInfoW(monitor, api.ctypes.byref(info)):
        raise CaptureError("the primary monitor's work area cannot be read")
    work = info.rcWork
    work_width, work_height = work.right - work.left, work.bottom - work.top
    for _ in range(PLACE_ATTEMPTS):
        x, y, outer_width, outer_height = rect_of(api, api.user32.GetWindowRect, window)
        client = rect_of(api, api.user32.GetClientRect, window)[2:]
        if client == tuple(size) and (x, y) == (work.left, work.top):
            return
        outer_width += size[0] - client[0]
        outer_height += size[1] - client[1]
        if outer_width > work_width or outer_height > work_height:
            raise CaptureError(
                f"a {size[0]}x{size[1]} client area needs a {outer_width}x{outer_height} window, larger than the "
                f"primary monitor's {work_width}x{work_height} work area")
        api.user32.SetWindowPos(window, None, work.left, work.top, outer_width, outer_height,
                                SWP_NOZORDER | SWP_NOACTIVATE)
        time.sleep(PLACE_SETTLE_SECONDS)
    raise CaptureError(f"the editor's window did not keep a {size[0]}x{size[1]} client area")


def capture(api, window: int, cursor: bool = False) -> Picture:
    """The window's client area through PrintWindow with PW_RENDERFULLCONTENT, which reads what the compositor shows
    (a Direct3D swapchain included) even when other windows cover it; with 'cursor', the pointer drawn in as the
    screen shows it (PrintWindow leaves it out)."""
    PW_CLIENTONLY, PW_RENDERFULLCONTENT = 0x1, 0x2
    BI_RGB, DIB_RGB_COLORS = 0, 0
    _, _, width, height = rect_of(api, api.user32.GetClientRect, window)
    if width <= 0 or height <= 0:
        raise CaptureError("the editor's window has no client area (is it minimised?)")
    info = api.BITMAPINFO()
    info.bmiHeader.biSize = api.ctypes.sizeof(info.bmiHeader)
    info.bmiHeader.biWidth = width
    info.bmiHeader.biHeight = -height  # rows from the top
    info.bmiHeader.biPlanes = 1
    info.bmiHeader.biBitCount = 32
    info.bmiHeader.biCompression = BI_RGB
    screen = api.user32.GetDC(None)
    memory = api.gdi32.CreateCompatibleDC(screen)
    bits = api.ctypes.c_void_p()
    bitmap = api.gdi32.CreateDIBSection(memory, api.ctypes.byref(info), DIB_RGB_COLORS, api.ctypes.byref(bits), None, 0)
    try:
        if not bitmap or not bits.value:
            raise CaptureError(f"no {width}x{height} bitmap for the capture (error {api.ctypes.get_last_error()})")
        previous = api.gdi32.SelectObject(memory, bitmap)
        printed = api.user32.PrintWindow(window, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT)
        if printed and cursor:
            draw_cursor(api, memory, window)
        api.gdi32.GdiFlush()
        api.gdi32.SelectObject(memory, previous)
        if not printed:
            raise CaptureError(f"PrintWindow failed (error {api.ctypes.get_last_error()})")
        bgra = api.ctypes.string_at(bits.value, width * height * 4)
    finally:
        if bitmap:
            api.gdi32.DeleteObject(bitmap)
        api.gdi32.DeleteDC(memory)
        api.user32.ReleaseDC(None, screen)
    rgba = bytearray(len(bgra))
    rgba[0::4] = bgra[2::4]
    rgba[1::4] = bgra[1::4]
    rgba[2::4] = bgra[0::4]
    rgba[3::4] = b"\xff" * (width * height)
    if not bgra.strip(b"\x00"):
        raise CaptureError("PrintWindow gave an empty picture: the window may not have drawn yet")
    return Picture(width, height, bytes(rgba))


def draw_cursor(api, memory: int, window: int) -> None:
    """Draws the pointer, as it shows now, into the device context of the window's client area: its hot spot at the
    pointer's position. Nothing when the pointer is hidden."""
    CURSOR_SHOWING, DI_NORMAL = 0x1, 0x3
    info = api.CURSORINFO()
    info.cbSize = api.ctypes.sizeof(info)
    if not api.user32.GetCursorInfo(api.ctypes.byref(info)) or not info.flags & CURSOR_SHOWING or not info.hCursor:
        return
    icon = api.ICONINFO()
    if not api.user32.GetIconInfo(info.hCursor, api.ctypes.byref(icon)):
        return
    for bitmap in (icon.hbmMask, icon.hbmColor):
        if bitmap:
            api.gdi32.DeleteObject(bitmap)
    origin = api.wintypes.POINT(0, 0)
    api.user32.ClientToScreen(window, api.ctypes.byref(origin))
    x = info.ptScreenPos.x - origin.x - icon.xHotspot
    y = info.ptScreenPos.y - origin.y - icon.yHotspot
    api.user32.DrawIconEx(memory, x, y, info.hCursor, 0, 0, 0, None, DI_NORMAL)


def post(api, window: int, message: int, wparam: int, lparam: int) -> None:
    if not api.user32.PostMessageW(window, message, wparam, lparam):
        raise CaptureError(f"input could not be posted to the editor's window (error {api.ctypes.get_last_error()})")


def post_text(api, window: int, text: str) -> None:
    """One WM_CHAR a UTF-16 unit, so a character outside the BMP comes as its surrogate pair, as from a keyboard."""
    units = text.encode("utf-16-le")
    for index in range(0, len(units), 2):
        post(api, window, WM_CHAR, int.from_bytes(units[index:index + 2], "little"), 1)


def post_key(api, window: int, virtual_key: int) -> None:
    """A key's press and release. GLFW names a key by the scan code in the message, not by its virtual-key code, so
    the message carries the scan code and the extended-key flag (arrows, Home, End and Delete have it)."""
    MAPVK_VK_TO_VSC_EX = 4
    scan = api.user32.MapVirtualKeyW(virtual_key, MAPVK_VK_TO_VSC_EX)
    extended = 1 if (scan & 0xFF00) in (0xE000, 0xE100) else 0
    pressed = 1 | ((scan & 0xFF) << 16) | (extended << 24)
    post(api, window, WM_KEYDOWN, virtual_key, pressed)
    post(api, window, WM_KEYUP, virtual_key, pressed | (1 << 30) | (1 << 31))
