#!/usr/bin/env python3
"""Pictures of the editor window for tools/docs_screenshots.py.

Windows' own capture of a window's client area (with the pointer drawn in when a shot asks), the real pointer moved
and pressed on the window under guards that stop a run before its next touch of the desktop once anyone else uses the
mouse or keyboard (a low-level input watch: a person's input, any key, another program's clicks and wheel; a watch
that stopped stops the run too), moves the pointer or the foreground, or puts a window over the editor, text and keys
posted to the window, the display kept awake while a run lasts, picture files written and read with the standard
library (PPM for cjxl, PAM and PPM from djxl, PNG for the site), and the comparison that decides whether a picture
taken again changed. For tools/editor_soak.py also: keys with Ctrl or Shift held, Alt for orbits and the wheel through
SendInput under the same guards, and the editor's memory and handle counts. The picture functions work on every OS;
the window functions call user32, gdi32 and kernel32 through ctypes and need Windows.
"""

from __future__ import annotations

import contextlib
import dataclasses
import functools
import json
import math
import ntpath
import os
import pathlib
import re
import struct
import tempfile
import threading
import time
import types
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
# While a button is down the editor may hold the pointer itself (a drag of a number field, a look around the Scene
# view): it hides the pointer and keeps bringing it back to the middle of its window, so the drag never ends at the
# screen's edge. Once the button is up it has this long to put the pointer back where the press found it.
GIVE_BACK_SECONDS = 1.0
# The dwExtraInfo of every input this run sends through SendInput, by which its input watch counts its own input: the
# tool's mark with this process's id folded in, so the input of another run, even of this tool, counts as someone
# else's. Folded, not shifted above it: the low-level hooks get only dwExtraInfo's low 32 bits (seen on Windows 11
# x64), and no two running processes share an id.
RUN_TAG = 0x434E4A44 ^ os.getpid()
# The input watch must see each input this tool sends within WATCH_SECONDS, or the run stops: Windows removes a
# low-level hook that answers too slowly, without telling, and a watch without its hooks would see no user either.
WATCH_SECONDS = 1.0
WATCH_START_SECONDS = 5.0
# Inputs held across frames, by physical virtual-key code. Left Alt for an orbit follows the same watch, marker and
# cleanup as its mouse button. It is neither a mouse button in a recipe nor a modifier available to arbitrary chords.
BUTTON_KEYS = {"left": 0x01, "right": 0x02, "middle": 0x04, "x1": 0x05, "x2": 0x06, "alt": 0xA4}
# Fewer pixels than this between a window's top and its client area are a border, not a title bar.
TITLE_BAR_PIXELS = 8
# One run at a time: a run holds this named mutex from its start to its end, and Windows lets go of it when the run
# ends, however it ends (a killed run's is then "abandoned", which the next run takes as free). A run that finds it
# held does not start.
RUN_LOCK_NAME = "Local\\conjure-docs-screenshots"
# The marker of the run in progress: the buttons it holds down, and when Windows last took input (GetLastInputInfo),
# as of the run's own last input, which the watch saw with no one else's (None before the first, or once anyone else's
# came): claimed under the run lock when the run begins, a button named before its press, the time renewed after each
# of the run's own inputs while it holds a button, each write replacing the file whole, and deleted when the run ends.
# A killed run's marker vouches for the buttons it names only when no input came since that time, and the next run
# then releases them, and only them; a marker that cannot be read may name a button someone's run left down, so the
# next run does not start.
HELD_MARKER = pathlib.Path(tempfile.gettempdir()) / "conjure-docs-screenshots-held.json"
# GetLastInputInfo and GetTickCount move in steps of the system timer (about 15.6 ms), so someone's input in the same
# step as the run's carries the same time. The time of the run's input vouches only once the clock is this far past it
# (more than one step after the input, whenever in its step the input came), so that anyone's input with that time
# went to the hooks, and once the watch then ran every hook call Windows gave it (InputLedger.caught_up). The wait for
# all of it, from the confirm, ends after OWN_INPUT_WAIT_SECONDS (two steps and the scheduler's slack), and the time
# then vouches for nothing.
OWN_INPUT_MARGIN_MS = 20
OWN_INPUT_WAIT_SECONDS = 0.05
OWN_INPUT_INTERVAL_SECONDS = 0.002
# A write of the held-button marker waits this long for another thread's to end; past it, the write fails as one that
# cannot reach the file would (a Ctrl+C between taking the lock and the block that lets it go could leave it held).
MARKER_LOCK_SECONDS = 2.0
WM_MOUSEMOVE = 0x0200
WM_CAUGHT_UP = 0x8000  # WM_APP: the run's question to the input watch's thread, InputWatch.caught_up
# The keys a command file may press, by name, with their virtual-key codes. No modifiers: GLFW reads the state of Ctrl,
# Shift and Alt from the real keyboard, which posted messages do not change (a chord goes through SendInput instead).
KEYS = {"enter": 0x0D, "escape": 0x1B, "tab": 0x09, "backspace": 0x08, "delete": 0x2E, "space": 0x20, "left": 0x25,
        "up": 0x26, "right": 0x27, "down": 0x28, "home": 0x24, "end": 0x23}
# The keys of KEYS that sit on their own keys rather than the numeric keypad, whose messages carry the extended-key
# flag. The flag is the only thing that tells End from the keypad's 1 (one scan code, 0x4F): without it GLFW reads the
# keypad key, which a text field ignores. MapVirtualKeyW cannot say which is meant, even asked for an extended scan
# code (Windows 11 answers 0x4F, not 0xE04F, for End), so the set is fixed here.
EXTENDED_KEYS = frozenset(KEYS[name] for name in ("delete", "left", "up", "right", "down", "home", "end"))
# The keys a chord (Pointer.chord) may press: those of KEYS, the letters, the digits and F1 to F12. And the modifiers it
# may hold, the left-hand keys: Alt is left out, since Windows gives a lone Alt to the window's system menu.
CHORD_KEYS = {**KEYS, **{chr(code).lower(): code for code in range(0x41, 0x5B)},
              **{str(digit): 0x30 + digit for digit in range(10)},
              **{f"f{number}": 0x6F + number for number in range(1, 13)}}
MODIFIERS = {"ctrl": 0xA2, "shift": 0xA0}
WHEEL_DELTA = 120  # one notch of the wheel, as Windows counts it
BUTTONS = ("left", "right")

# A rectangle: x, y, width, height, in pixels.
Rect = tuple[int, int, int, int]


class CaptureError(Exception):
    """A window cannot be found, placed or captured."""


class Interrupted(CaptureError):
    """Someone else used the mouse or keyboard, took the pointer back, or brought another window between it and the
    editor: the run stops at once."""


class Refused(Interrupted):
    """Windows did not insert all of a SendInput call's input (another desktop has the input, or a program running as
    administrator is in front): what it did not insert never went, a press last in the call included."""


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
# Highlights


@dataclasses.dataclass(frozen=True)
class Highlight:
    """A control that a picture points at: its rectangle, in the picture's pixels, and the number on its box, for a
    page whose steps are numbered."""
    rect: Rect
    number: int | None = None


# The box: the documentation's orange, which no theme of the editor uses for a selection, around the control's
# rectangle and never on it.
HIGHLIGHT_COLOUR = (255, 168, 0)
HIGHLIGHT_STROKE = 3.0
HIGHLIGHT_OUTSET = 3.0
HIGHLIGHT_RADIUS = 6.0
# What is left of the brightness around the controls, in percent.
FOCUS_BRIGHTNESS = 42
BADGE_RADIUS = 11.0
# How far the number's middle lies outside the box's corner, so that it covers little of the control.
BADGE_OUTSET = 3.0
BADGE_INK = (20, 20, 20)
MAX_BADGE_NUMBER = 99
DIGIT_WIDTH, DIGIT_HEIGHT, DIGIT_STROKE = 6.0, 10.0, 1.9
DIGIT_GAP = 2.4
# Two digits are drawn at this scale, so that they fit the badge.
TWO_DIGIT_SCALE = 0.85


def highlighted(picture: Picture, highlights: list[Highlight], focus: bool = True) -> Picture:
    """The picture with a box around every highlight, the highlight's number at the box's top left corner (at the bottom
    left one when the picture ends just above the box) and, with 'focus', everything outside the boxes darkened. A box
    or number that would leave the picture is moved inside it.
    ValueError for a rectangle that does not lie inside the picture and a number that no badge holds."""
    for highlight in highlights:
        x, y, width, height = highlight.rect
        if x < 0 or y < 0 or width <= 0 or height <= 0 or x + width > picture.width or y + height > picture.height:
            raise ValueError(f"{list(highlight.rect)} does not lie inside a {picture.width}x{picture.height} picture")
        if highlight.number is not None and not 1 <= highlight.number <= MAX_BADGE_NUMBER:
            raise ValueError(f"a highlight's number is 1 to {MAX_BADGE_NUMBER}, not {highlight.number}")
    pixels = bytearray(picture.pixels)
    if focus and highlights:
        pixels = bytearray(picture.pixels.translate(bytes(value * FOCUS_BRIGHTNESS // 100 for value in range(256))))
        pixels[3::4] = picture.pixels[3::4]
    boxes = [box_around(highlight.rect, picture) for highlight in highlights]
    # Every inside comes back before the first line is drawn, so that a box keeps its line where another overlaps it.
    for box in boxes:
        uncover(pixels, picture, box)
    for box in boxes:
        draw_box(pixels, picture, box)
    for highlight, (left, top, _, bottom) in zip(highlights, boxes):
        if highlight.number is not None:
            above, below = top - BADGE_OUTSET, bottom + BADGE_OUTSET
            fits_below = below <= picture.height - BADGE_RADIUS
            y = below if above < BADGE_RADIUS and fits_below else above
            draw_badge(pixels, picture, left - BADGE_OUTSET, y, highlight.number)
    return Picture(picture.width, picture.height, bytes(pixels))


def box_around(rect: Rect, picture: Picture) -> tuple[float, float, float, float]:
    """The middle of the line around 'rect': left, top, right and bottom, with the whole line inside the picture."""
    x, y, width, height = rect
    edge = HIGHLIGHT_STROKE / 2
    return (max(edge, x - HIGHLIGHT_OUTSET), max(edge, y - HIGHLIGHT_OUTSET),
            min(picture.width - edge, x + width + HIGHLIGHT_OUTSET),
            min(picture.height - edge, y + height + HIGHLIGHT_OUTSET))


def box_distance(x: float, y: float, box: tuple[float, float, float, float]) -> float:
    """How far a point lies outside the box's line with its round corners; negative inside."""
    left, top, right, bottom = box
    radius = min(HIGHLIGHT_RADIUS, (right - left) / 2, (bottom - top) / 2)
    beside = abs(x - (left + right) / 2) - (right - left) / 2 + radius
    above = abs(y - (top + bottom) / 2) - (bottom - top) / 2 + radius
    return math.hypot(max(beside, 0.0), max(above, 0.0)) + min(max(beside, above), 0.0) - radius


def box_edge(picture: Picture, box: tuple[float, float, float, float]):
    """The pixels near the box's line, as (x, y, distance). The rest of a large box needs no look at each pixel."""
    left, top, right, bottom = box
    reach = math.ceil(HIGHLIGHT_RADIUS + HIGHLIGHT_STROKE)
    columns = range(max(0, int(left) - reach), min(picture.width, int(right) + reach + 1))
    for y in range(max(0, int(top) - reach), min(picture.height, int(bottom) + reach + 1)):
        whole_row = y < top + reach or y > bottom - reach
        for x in columns if whole_row else (x for x in columns if x < left + reach or x > right - reach):
            yield x, y, box_distance(x + 0.5, y + 0.5, box)


def uncover(pixels: bytearray, picture: Picture, box: tuple[float, float, float, float]) -> None:
    """Puts the picture's own pixels back inside the box."""
    left, top, right, bottom = box
    reach = math.ceil(HIGHLIGHT_RADIUS + HIGHLIGHT_STROKE)
    first, last = math.ceil(left + reach), math.floor(right - reach)
    for y in range(math.ceil(top + reach) - 1, math.floor(bottom - reach) + 2):
        if first <= last and 0 <= y < picture.height:
            begin, end = (y * picture.width + max(0, first - 1)) * 4, (y * picture.width + last + 1) * 4
            pixels[begin:end] = picture.pixels[begin:end]
    for x, y, distance in box_edge(picture, box):
        if distance < 0:
            at = (y * picture.width + x) * 4
            pixels[at:at + 4] = picture.pixels[at:at + 4]


def draw_box(pixels: bytearray, picture: Picture, box: tuple[float, float, float, float]) -> None:
    for x, y, distance in box_edge(picture, box):
        blend(pixels, picture, x, y, HIGHLIGHT_COLOUR, HIGHLIGHT_STROKE / 2 + 0.5 - abs(distance))


def draw_badge(pixels: bytearray, picture: Picture, x: float, y: float, number: int) -> None:
    """A filled circle with the number in it, its middle at (x, y) or as near as the picture's edges allow."""
    x = max(BADGE_RADIUS, min(picture.width - BADGE_RADIUS, x))
    y = max(BADGE_RADIUS, min(picture.height - BADGE_RADIUS, y))
    digits = str(number)
    scale = 1.0 if len(digits) == 1 else TWO_DIGIT_SCALE
    width = len(digits) * DIGIT_WIDTH + (len(digits) - 1) * DIGIT_GAP
    lines = [[((point_x + index * (DIGIT_WIDTH + DIGIT_GAP) - width / 2) * scale,
               (point_y - DIGIT_HEIGHT / 2) * scale) for point_x, point_y in line]
             for index, digit in enumerate(digits) for line in digit_lines(digit)]
    for row in range(max(0, int(y - BADGE_RADIUS) - 1), min(picture.height, int(y + BADGE_RADIUS) + 2)):
        for column in range(max(0, int(x - BADGE_RADIUS) - 1), min(picture.width, int(x + BADGE_RADIUS) + 2)):
            beside, below = column + 0.5 - x, row + 0.5 - y
            blend(pixels, picture, column, row, HIGHLIGHT_COLOUR, BADGE_RADIUS + 0.5 - math.hypot(beside, below))
            ink = min(line_distance(beside, below, line) for line in lines)
            blend(pixels, picture, column, row, BADGE_INK, DIGIT_STROKE * scale / 2 + 0.5 - ink)


def arc(x: float, y: float, across: float, down: float, start: int, end: int) -> list[tuple[float, float]]:
    """Points of an ellipse round (x, y), from one angle in degrees to another; 0 is right and 90 below."""
    steps = max(2, abs(end - start) // 15)
    angles = (math.radians(start + (end - start) * step / steps) for step in range(steps + 1))
    return [(x + across * math.cos(angle), y + down * math.sin(angle)) for angle in angles]


def digit_lines(digit: str) -> list[list[tuple[float, float]]]:
    """The lines that draw a digit in a DIGIT_WIDTH x DIGIT_HEIGHT cell. The standard library has no fonts."""
    lines = {
        "0": [arc(3, 5, 2.7, 4.6, 0, 360)],
        "1": [[(1.1, 2.2), (3.6, 0.4), (3.6, 9.6)]],
        "2": [arc(3, 3.1, 2.6, 2.7, -170, 25) + [(0.5, 9.6), (5.7, 9.6)]],
        "3": [arc(2.8, 2.8, 2.4, 2.4, -155, 90) + arc(2.8, 7.2, 2.8, 2.4, -90, 155)],
        "4": [[(4.4, 9.6), (4.4, 0.4), (0.3, 6.9), (6.0, 6.9)]],
        "5": [[(5.3, 0.4), (1.1, 0.4), (0.7, 4.5)] + arc(2.8, 6.7, 2.8, 2.9, -125, 150)],
        "6": [[(4.7, 0.4), (0.9, 5.2)], arc(3, 6.8, 2.7, 2.8, 0, 360)],
        "7": [[(0.4, 0.4), (5.7, 0.4), (2.1, 9.6)]],
        "8": [arc(3, 2.7, 2.2, 2.3, 0, 360), arc(3, 7.3, 2.7, 2.3, 0, 360)],
        "9": [[(1.3, 9.6), (5.1, 4.8)], arc(3, 3.2, 2.7, 2.8, 0, 360)],
    }
    return lines[digit]


def line_distance(x: float, y: float, line: list[tuple[float, float]]) -> float:
    """How far a point lies from the nearest part of a line through the given points."""
    nearest = math.inf
    for (start_x, start_y), (end_x, end_y) in zip(line, line[1:]):
        along_x, along_y = end_x - start_x, end_y - start_y
        length = along_x * along_x + along_y * along_y
        part = max(0.0, min(1.0, ((x - start_x) * along_x + (y - start_y) * along_y) / length)) if length > 0 else 0.0
        nearest = min(nearest, math.hypot(x - start_x - part * along_x, y - start_y - part * along_y))
    return nearest


def blend(pixels: bytearray, picture: Picture, x: int, y: int, colour: tuple[int, int, int], cover: float) -> None:
    """Lays 'colour' over a pixel; 'cover' is how much of the pixel it takes, from 0 or less to 1 or more."""
    if cover <= 0:
        return
    at = (y * picture.width + x) * 4
    for channel, value in enumerate(colour):
        below = pixels[at + channel]
        pixels[at + channel] = round(below + (value - below) * min(cover, 1.0))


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
    moved on it, and text and keys posted to it. One serves a whole run: from its creation to close it watches the
    mouse and keyboard (InputWatch), and it holds the run's Guard, which every page's Pointer shares. It takes the run
    lock, releases a button that a run killed past its finally left down, as 'marker' names it ('released' names them),
    and claims the marker for this run, all until close, which the thread that made it calls (a mutex is its thread's).
    CaptureError when the input watch cannot start, another run of this tool holds the lock, the marker cannot be read,
    or a button is down that no killed run vouches for."""

    def __init__(self, marker: pathlib.Path = HELD_MARKER):
        api = win32()
        self.watch = InputWatch(api)
        try:
            self.desk = WindowsDesk(api, self.watch, marker)
            self.released = self.desk.release_stale()
            self.guard = Guard(self.desk)
        except BaseException:
            self.watch.stop()
            raise
        self.live: Pointer | None = None  # the pointer of the page in progress

    def close(self) -> None:
        """Stops watching the mouse and keyboard, gives up the marker unless it still names a held button, and lets go
        of the run lock."""
        self.watch.stop()
        self.desk.give_up_run()

    def check(self) -> None:
        """Interrupted once anyone else used the mouse or keyboard, or the run was stopped: for the steps between
        pages, which no Pointer guards."""
        reason = self.desk.interruption()
        if reason:
            raise Interrupted(f"{reason}: the run stopped")

    def stop(self) -> None:
        """For a console handler's thread: no checked input goes from now on (the run stops at its next step), and
        what the page in progress holds is released."""
        with self.desk.lock:
            self.desk.stopped = True
        if self.live is not None:
            self.live.let_go()

    def attach(self, process_id: int, size: tuple[int, int], timeout: float) -> int:
        """The window of the process, placed with a client area of 'size'. CaptureError when it does not appear
        within 'timeout' seconds, cannot be given that size, or is not at UNSCALED_DPI once on the primary monitor
        (the editor scales to the monitor it is on, so only the placed window's DPI counts)."""
        api = win32()
        return placed(api, find_window(api, process_id, timeout, self.check), size)

    def reattach(self, process_id: int, old: int, size: tuple[int, int], timeout: float) -> int:
        """The window of the process once project.open restarted the editor's engine, which closes the engine's
        window and opens another in the same process: placed as attach places it. CaptureError when the window 'old'
        is still there, the process shows more than one window (the run follows one), or none within 'timeout'
        seconds; only the process the run started counts, so a window of any other process is never taken."""
        api = win32()
        if api.user32.IsWindow(old):
            raise CaptureError("the editor's window from before project.open is still there: the run follows one "
                               "window, so it stopped")
        windows = find_windows(api, process_id, timeout, self.check)
        if len(windows) > 1:
            raise CaptureError(f"the editor shows {len(windows)} windows after project.open: the run follows one, so "
                               "it stopped")
        return placed(api, windows[0], size)

    def capture(self, window: int, cursor: bool = False) -> Picture:
        """The window's client area as it is now, with the pointer drawn where it is when 'cursor' is set; the window
        need not be in front."""
        return capture(win32(), window, cursor)

    def pointer(self, window: int) -> Pointer:
        """The real pointer on one page's window, under the run's guard."""
        self.live = Pointer(self.desk, window, self.guard)
        return self.live

    def type(self, window: int, text: str) -> None:
        """Posts 'text' to the window, one character message per UTF-16 unit, as the keyboard's would come."""
        post_text(win32(), window, text)

    def press(self, window: int, key: str) -> None:
        """Posts a press and release of the key named 'key' (one of KEYS)."""
        post_key(win32(), window, KEYS[key])

    def editor_dialog(self, window: int) -> int:
        """The window in front when it is another window of the editor's process (a dialog of the editor's own); 0
        otherwise."""
        front = self.desk.foreground()
        return front if front and front != window and self.desk.same_process(front, window) else 0

    def dismiss(self, dialog: int) -> None:
        """Posts Escape to a dialog of the editor's own (editor_dialog): the one input such a window may get."""
        post_key(win32(), dialog, KEYS["escape"])

    def metrics(self, process_id: int) -> dict:
        """The process's memory and handle counts (process_metrics)."""
        return process_metrics(win32(), process_id)

    def exists(self, window: int) -> bool:
        """Whether the window is still there: an editor that crashed has none."""
        return bool(win32().user32.IsWindow(window))

    def hung(self, window: int) -> bool:
        """Whether Windows takes the window for hung (it has not taken its messages for 5 seconds): a capture of it
        may wait on it."""
        return bool(win32().user32.IsHungAppWindow(window))


class Guard:
    """The run's hold on the desktop, shared by the Pointer of every page. The run touches the desktop only while it is
    as the run left it: no input came but the run's own (the input watch), the pointer is where the run last put it
    (where it was when the run began, at first), and the window in front is the page's editor or, before the page
    brought that to the front, a window of the editor's process, none, or the window the run last left in front (the
    one in front when the run began, then the one Windows chose as each page's editor closed). Anything else is the
    user, or another program, taking the desktop back: Interrupted.

    A pointer the editor holds is no pointer the user moved: from a press of the run until the editor gave the pointer
    back, at most GIVE_BACK_SECONDS after the last button came up, it may be hidden inside the editor's window
    (WindowsDesk.holds_pointer) instead of where the run put it. The input watch sees the user's own mouse all that
    time."""

    def __init__(self, desk, clock=time.monotonic):
        self.desk = desk
        self.clock = clock
        self.placed = desk.cursor()
        self.front = desk.foreground()
        self.lent = False  # from a press of the run until the editor gave the pointer back
        self.up: float | None = None  # when the editor was first seen to hold the pointer with every button up

    def lend(self) -> None:
        """The run pressed a button: the editor may take the pointer until the button is up."""
        self.lent = True
        self.up = None

    def holds(self, window: int) -> bool:
        """Whether the editor holds the pointer now."""
        return self.lent and self.desk.holds_pointer(window)

    def check(self, window: int, fronted: bool) -> None:
        reason = self.desk.interruption()
        if reason:
            raise Interrupted(f"{reason}: the run stopped and released the pointer")
        front = self.desk.foreground()
        expected = front in (self.front, 0) or self.desk.same_process(front, window)
        if front != window and (fronted or not expected):
            raise Interrupted("another window came to the front: the run stopped and released the pointer")
        self.check_pointer(window)

    def check_pointer(self, window: int) -> None:
        """Interrupted unless the pointer is where the run put it, or the editor holds it for a button that is down, or
        came up less than GIVE_BACK_SECONDS ago."""
        if self.desk.cursor() == self.placed:
            return
        if self.holds(window):
            if self.desk.buttons_down():
                self.up = None
                return
            if self.up is None:
                self.up = self.clock()
            if self.clock() - self.up < GIVE_BACK_SECONDS:
                return
            raise Interrupted(f"the editor still held the pointer {GIVE_BACK_SECONDS:g} s after the button came up: "
                              "the run stopped and released it")
        # The editor may have given it back between the two looks.
        if not self.lent or self.desk.cursor() != self.placed:
            raise Interrupted("the pointer was moved: the run stopped and released it")

    def given_back(self, window: int) -> None:
        """Before the run's next input with every button up: waits until the pointer is where the press found it, at
        most GIVE_BACK_SECONDS, and ends the loan."""
        while self.lent and self.desk.cursor() != self.placed:
            self.check_pointer(window)
            time.sleep(MOVE_INTERVAL_SECONDS)
        self.lent = False
        self.up = None

    def leave(self) -> None:
        """Notes the window in front once a page's editor closed: Windows chose it, not the user."""
        self.front = self.desk.settled_foreground()


def system_chord(modifiers: list[str], key: str) -> bool:
    """Whether Windows' shell takes the chord itself, whatever window is in front: Ctrl+Esc opens Start and
    Ctrl+Shift+Esc opens Task Manager (elevated, for an administrator, with no prompt)."""
    return key == "escape" and "ctrl" in modifiers


class Pointer:
    """The real pointer moved and pressed on one page's editor window, in client pixels, for hover, clicks and drags,
    which the editor (GLFW) only takes from the real pointer. The run's Guard must hold before every step. The first
    step brings the window to the front, and it must come there. Every point must lie inside the client area and on the
    editor's window (no other window over it), and every press must land on the editor's window with no mouse button
    down. park puts the pointer on the window's title bar, off the pictures; let_go releases any button still held,
    whatever happened, and only those Windows took the press of. While the editor holds the pointer (Guard), a move
    goes as the distance from the last point, as a mouse's would, and the next point counts from there. A press's
    sending and its noting in 'held', and a release's sending and its removal from 'held', happen under the desk's
    lock, so a console handler's let_go never comes between them."""

    def __init__(self, desk, window: int, guard: Guard):
        self.desk = desk
        self.window = window
        self.guard = guard
        self.fronted = False
        self.moved = False
        self.at = (0, 0)  # the last client point asked for, which a held pointer's distances count from
        self.held: list[str] = []

    def check(self) -> None:
        """Interrupted unless the desktop is as the run left it (Guard.check)."""
        self.guard.check(self.window, self.fronted)

    def park(self) -> None:
        """Brings the editor to the front and puts the pointer on its title bar: outside every picture and widget, so
        the page's first pictures show nothing under the pointer, wherever an earlier page left it."""
        self.front()
        self.put(self.desk.title_point(self.window))

    def move(self, x: int, y: int) -> None:
        width, height = self.desk.client_size(self.window)
        if not (0 <= x < width and 0 <= y < height):
            raise CaptureError(f"({x}, {y}) lies outside the editor's {width}x{height} client area")
        self.front()
        if self.held and self.guard.holds(self.window):
            self.desk.nudge(x - self.at[0], y - self.at[1])
        else:
            self.put(self.desk.to_screen(self.window, x, y))
        self.at = (x, y)
        self.moved = True

    def press(self, button: str) -> None:
        """Presses 'button' where the pointer is, once a move put it onto the editor (press_here)."""
        if not self.moved:
            raise CaptureError("a press before the pointer was moved onto the editor")
        self.press_here(button)

    def press_here(self, button: str) -> None:
        """Presses 'button' where the pointer is. The marker names it first, so that nothing slow (a file write an
        antivirus may scan) lies between the last check and the press. A press refused before it went (the guard,
        someone's input, a stopped run, the marker or Windows refusing it) holds nothing and drops its marker: let_go
        never releases a button the run did not press, which may be the user's own."""
        if not self.held:
            self.guard.given_back(self.window)
        self.desk.mark_press(button)
        pressed = False
        try:
            self.check()
            unowned = self.desk.buttons_down() - set(self.held)
            if "alt" in unowned:
                raise Interrupted("Alt is held down: the run stopped and released the pointer")
            if unowned:
                raise Interrupted("a mouse button is held down: the run stopped and released the pointer")
            if self.desk.window_at(self.guard.placed) != self.window:
                raise Interrupted("another window lies under the pointer: the run stopped and released it")
            with self.desk.lock:
                seen = self.desk.press(button, self.guard.placed)
                self.held.append(button)  # Windows took the press: from here on let_go releases it
                pressed = True
                self.guard.lend()
        finally:
            if not pressed and button not in self.held:
                self.desk.unmark(button)
        self.desk.confirm(seen)

    def release(self, button: str) -> None:
        self.check()
        with self.desk.lock:
            if button not in self.held:  # a console handler let go of it already
                return
            self.desk.release(button)
            self.held.remove(button)

    def chord(self, modifiers: list[str], key: str) -> None:
        """Presses 'key' (one of CHORD_KEYS) with 'modifiers' (of MODIFIERS) held, every key down and up in one
        SendInput call (WindowsDesk.chord), so nothing stays down between calls and no one's input comes between them.
        SendInput gives keys to the window in front, so the editor must be there: front, whose guard stops the run
        before anything goes when another window is. CaptureError, with nothing sent, for a chord Windows itself
        takes (system_chord)."""
        if system_chord(modifiers, key):
            raise CaptureError(f"{'+'.join([*modifiers, key])} is a chord Windows takes itself, whatever window is in "
                               "front: the run sends none")
        codes = [MODIFIERS[name] for name in modifiers]
        self.front()
        with self.desk.lock:
            seen = self.desk.chord(codes, CHORD_KEYS[key])
        self.desk.confirm(seen)

    def wheel(self, notches: int) -> None:
        """Turns the wheel 'notches' notches where the pointer is (away from the user when positive), once a move put
        it onto the editor and with the editor's window under it."""
        if not self.moved:
            raise CaptureError("a wheel turn before the pointer was moved onto the editor")
        self.check()
        if self.desk.window_at(self.guard.placed) != self.window:
            raise Interrupted("another window lies under the pointer: the run stopped and released it")
        self.desk.wheel(notches)

    def let_go(self) -> None:
        """Releases every button still held. A release Windows refuses (another desktop, such as the sign-in screen,
        has the input) is passed over: Windows resets the buttons when it switches desktops. A console handler's thread
        may let go at the same time as the run's: each button is taken from 'held' once, under the desk's lock."""
        while True:
            with self.desk.lock:
                if not self.held:
                    return
                button = self.held.pop()
                with contextlib.suppress(CaptureError):
                    self.desk.release(button)

    def leave(self) -> None:
        """For the end of the page, once its editor closed: the guard notes the window Windows put in front."""
        self.guard.leave()

    def front(self) -> None:
        """Checks the guard, then brings the editor to the front once a page; when a window nobody can see keeps the
        front, one click on the editor's title bar (front_by_click). Interrupted when the editor does not come."""
        self.check()
        if self.fronted:
            return
        self.desk.bring_to_front(self.window)
        if self.desk.foreground() != self.window:
            self.front_by_click()
        self.fronted = True

    def front_by_click(self) -> None:
        """Windows will not hand the front over from a program running as administrator to a run that does not, and a
        hidden window of such a program may get the front when the window before closes. When the window in front is
        one nobody can see (WindowsDesk.unseen) and not the editor's process's, the run clicks the editor's title bar
        once, as the user would, under every guard of a press, and the editor must then come to the front. Any other
        window in front is someone's: Interrupted, as is a click Windows refuses (nothing is then held, so no release
        follows) and an editor still not in front after it. Never more than this one click: the run does not retry."""
        front = self.desk.foreground()
        why = self.desk.unseen(front) if front and not self.desk.same_process(front, self.window) else ""
        if not why:
            raise Interrupted("the editor's window could not be brought to the front: the run stopped")
        name, elevated = self.desk.program_of(front)
        state = {True: "running elevated", False: "not elevated", None: "elevation unknown"}[elevated]
        self.desk.say(f"a window of {name} that nobody can see ({why}; {state}) holds the front: one click on the "
                      "editor's title bar brings the editor there")
        try:
            self.put(self.desk.title_point(self.window))
            self.press_here("left")
            self.release("left")
        except Refused as error:
            raise Interrupted(f"Windows refused the click on the editor's title bar while a hidden window of {name} "
                              "held the front: the run stopped") from error
        if not self.desk.reaches_front(self.window):
            raise Interrupted(f"the editor did not come to the front after one click on its title bar (a hidden "
                              f"window of {name} held it): the run stopped")

    def put(self, point: tuple[int, int]) -> None:
        if not self.held:
            self.guard.given_back(self.window)
        if self.desk.window_at(point) != self.window:
            raise Interrupted("another window lies over the editor where the pointer would go: the run stopped")
        self.desk.move(point)
        if self.desk.cursor() != point:
            raise Interrupted("the pointer did not stay where it was put: the run stopped and released it")
        self.guard.placed = point


class InputLedger:
    """What the input watch saw. 'ours' counts the input this tool sent (injected and tagged RUN_TAG), which shows the
    watch still sees input. 'foreign' turns on at the first other input, and stays on: anything no program sent through
    SendInput (a person's hands), any key but the run's chords, and any mouse button or wheel input another program
    sent (a remote-desktop or KVM program, another agent's computer use). Only another program's pointer moves are
    left to the guard, which sees the pointer move."""

    def __init__(self):
        self.foreign = False
        self.ours = 0

    def alive(self) -> bool:
        """Whether the watch still sees input; a ledger is fed by its caller."""
        return True

    def caught_up(self, deadline: float) -> bool:
        """Whether every input Windows gave the hooks before this call reached the ledger by 'deadline' (a
        time.monotonic() time); a ledger is fed by its caller, so it did."""
        return True

    def saw_mouse(self, message: int, injected: bool, extra: int) -> None:
        """A mouse input: 'message' is the window message the hook got (WM_MOUSEMOVE, a button's or the wheel's)."""
        if injected and extra == RUN_TAG:
            self.ours += 1
        elif not injected or message != WM_MOUSEMOVE:
            self.foreign = True

    def saw_key(self, injected: bool, extra: int) -> None:
        if injected and extra == RUN_TAG:
            self.ours += 1
        else:
            self.foreign = True


class InputWatch(InputLedger):
    """Windows' low-level mouse and keyboard hooks, on a thread of their own with its message loop, reporting every
    input to the ledger. A hook procedure must answer at once, so it only notes the input and passes it on; an input it
    cannot read counts as someone else's. CaptureError when the hooks cannot be set."""

    def __init__(self, api):
        super().__init__()
        self.api = api
        self.thread_id = 0
        self.problem = ""
        self.procedures = ()
        self.ready = threading.Event()
        self.asked = 0  # the number of the run's last question (caught_up) and of the last the thread answered
        self.answered = 0
        self.answers = threading.Condition()
        self.thread = threading.Thread(target=self.run, name="docs-input-watch", daemon=True)
        self.thread.start()
        if not self.ready.wait(WATCH_START_SECONDS) or self.problem:
            raise CaptureError(f"the mouse and keyboard cannot be watched: {self.problem or 'the hooks did not start'}")

    def run(self) -> None:
        api = self.api
        LLMHF_INJECTED, LLKHF_INJECTED = 0x01, 0x10
        WH_KEYBOARD_LL, WH_MOUSE_LL = 13, 14

        def mouse(code, wparam, lparam):
            if code >= 0:
                try:
                    info = api.ctypes.cast(lparam, api.ctypes.POINTER(api.MSLLHOOKSTRUCT)).contents
                    self.saw_mouse(wparam, bool(info.flags & LLMHF_INJECTED), info.dwExtraInfo)
                except Exception:  # noqa: BLE001 (an input it cannot read counts as someone else's)
                    self.foreign = True
            return api.user32.CallNextHookEx(None, code, wparam, lparam)

        def keyboard(code, wparam, lparam):
            if code >= 0:
                try:
                    info = api.ctypes.cast(lparam, api.ctypes.POINTER(api.KBDLLHOOKSTRUCT)).contents
                    self.saw_key(bool(info.flags & LLKHF_INJECTED), info.dwExtraInfo)
                except Exception:  # noqa: BLE001 (as above)
                    self.foreign = True
            return api.user32.CallNextHookEx(None, code, wparam, lparam)

        hooks = []
        try:
            self.procedures = (api.HOOKPROC(mouse), api.HOOKPROC(keyboard))  # alive while hooked
            self.thread_id = api.kernel32.GetCurrentThreadId()
            module = api.kernel32.GetModuleHandleW(None)
            for kind, procedure in zip((WH_MOUSE_LL, WH_KEYBOARD_LL), self.procedures):
                hooks.append(api.user32.SetWindowsHookExW(kind, procedure, module, 0))
            if not all(hooks):
                self.problem = f"SetWindowsHookExW failed (error {api.ctypes.get_last_error()})"
                return
            self.ready.set()
            message = api.wintypes.MSG()
            while api.user32.GetMessageW(api.ctypes.byref(message), None, 0, 0) > 0:
                if message.message == WM_CAUGHT_UP:
                    with self.answers:
                        self.answered = max(self.answered, message.wParam)
                        self.answers.notify_all()
        except Exception as error:  # noqa: BLE001 (reported to the constructor, which waits on 'ready')
            self.problem = str(error)
        finally:
            for hook in hooks:
                if hook:
                    api.user32.UnhookWindowsHookEx(hook)
            self.ready.set()

    def alive(self) -> bool:
        """Whether the hooks' thread still runs: once it ended, no input reaches the ledger."""
        return self.thread.is_alive()

    def caught_up(self, deadline: float) -> bool:
        """Whether the hooks' thread ran, by 'deadline', every hook call Windows gave it before this call. A message
        posted to the thread asks: GetMessage runs the hook calls waiting for the thread (Windows sends them) before it
        returns a posted message, so the answer comes after them. Each question has its own number, and only its
        answer or a later question's counts (posted messages come in order): an earlier question's answer that came too
        late says nothing of the calls since."""
        with self.answers:
            self.asked += 1
            question = self.asked
        if not self.thread.is_alive() \
                or not self.api.user32.PostThreadMessageW(self.thread_id, WM_CAUGHT_UP, question, 0):
            return False
        with self.answers:
            return self.answers.wait_for(lambda: self.answered >= question, max(0.0, deadline - time.monotonic()))

    def stop(self) -> None:
        WM_QUIT = 0x0012
        if self.thread.is_alive():
            self.api.user32.PostThreadMessageW(self.thread_id, WM_QUIT, 0, 0)
            self.thread.join(WATCH_START_SECONDS)


def absolute(coordinate: int, origin: int, size: int) -> int:
    """SendInput's normalised coordinate (0 to 65535 across the virtual screen) of a pixel: the smallest one whose
    pixel, coordinate * size // 65536, is this one."""
    return ((coordinate - origin) * 65536 + size - 1) // size


class WindowsDesk:
    """The desktop as Pointer and Guard use it: the real pointer through SendInput, the input watch, the foreground,
    the window under a point and the buttons down. 'marker' is the run's marker (HELD_MARKER), 'held_names' the
    buttons it names; 'lock' keeps a press or release and its sending together; 'run_lock' is the handle of the run lock
    (RUN_LOCK_NAME) while the run holds it; 'stopped' says a console handler stopped the run."""

    def __init__(self, api, watch: InputLedger, marker: pathlib.Path = HELD_MARKER):
        self.api = api
        self.watch = watch
        self.marker = marker
        self.lock = threading.Lock()
        # One write of the marker at a time: a console handler's let_go (under 'lock') and the run's own confirm may
        # write it together, and both write through the same .part file.
        self.marker_lock = threading.Lock()
        self.run_lock = None
        self.stopped = False
        self.held_names: set[str] = set()
        # GetLastInputInfo's time after the run's last input that the watch saw with no one else's (confirm): the
        # only time the marker vouches with, so that it never vouches for someone's press. None until then.
        self.own_input: int | None = None

    def interruption(self) -> str:
        """Why the run may not touch the desktop now; empty when it may."""
        if self.stopped:
            return "a console event (Ctrl+C, Ctrl+Break or closing the console)"
        if self.watch.foreign:
            return "someone used the mouse or the keyboard"
        if not self.watch.alive():
            return "the input watch stopped, so the run would not see anyone's input"
        return ""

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
        self.reaches_front(window)

    def reaches_front(self, window: int) -> bool:
        """Whether 'window' is in front within FRONT_SECONDS."""
        deadline = time.monotonic() + FRONT_SECONDS
        while self.foreground() != window:
            if time.monotonic() >= deadline:
                return False
            time.sleep(FRONT_INTERVAL_SECONDS)
        return True

    def unseen(self, window: int) -> str:
        """Why nobody can see 'window': it has no client area, or no part of it lies on a monitor; empty when someone
        may see it."""
        MONITOR_DEFAULTTONULL = 0
        rect = self.api.wintypes.RECT()
        if not self.api.user32.GetClientRect(window, self.api.ctypes.byref(rect)) \
                or rect.right - rect.left <= 0 or rect.bottom - rect.top <= 0:
            return "it has no client area"
        if not self.api.user32.GetWindowRect(window, self.api.ctypes.byref(rect)):
            return "it has no client area"  # gone since
        if not self.api.user32.MonitorFromRect(self.api.ctypes.byref(rect), MONITOR_DEFAULTTONULL):
            return "it lies off every monitor"
        return ""

    def program_of(self, window: int) -> tuple[str, bool | None]:
        """The file name of the program whose process owns 'window' (its image name alone, never its folder), and
        whether it runs elevated (None when Windows does not say)."""
        PROCESS_QUERY_LIMITED_INFORMATION, TOKEN_QUERY, TOKEN_ELEVATION = 0x1000, 0x0008, 20
        api = self.api
        process = api.wintypes.DWORD()
        api.user32.GetWindowThreadProcessId(window, api.ctypes.byref(process))
        handle = api.kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, process.value)
        if not handle:
            return "an unnamed program", None
        try:
            image = api.ctypes.create_unicode_buffer(32768)
            size = api.wintypes.DWORD(32768)
            named = api.kernel32.QueryFullProcessImageNameW(handle, 0, image, api.ctypes.byref(size))
            name = ntpath.basename(image.value) if named and image.value else "an unnamed program"
            token = api.wintypes.HANDLE()
            if not api.advapi32.OpenProcessToken(handle, TOKEN_QUERY, api.ctypes.byref(token)):
                return name, None
            try:
                value, returned = api.wintypes.DWORD(), api.wintypes.DWORD()
                if not api.advapi32.GetTokenInformation(token, TOKEN_ELEVATION, api.ctypes.byref(value), 4,
                                                        api.ctypes.byref(returned)):
                    return name, None
                return name, bool(value.value)
            finally:
                api.kernel32.CloseHandle(token)
        finally:
            api.kernel32.CloseHandle(handle)

    def say(self, line: str) -> None:
        """A line for the run's log, printed at once."""
        print(f"docs_screenshots: {line}", flush=True)

    def settled_foreground(self) -> int:
        """The window in front once Windows chose one after a window closed (it may hold none for a moment)."""
        deadline = time.monotonic() + FRONT_SECONDS
        while not self.foreground() and time.monotonic() < deadline:
            time.sleep(FRONT_INTERVAL_SECONDS)
        return self.foreground()

    def same_process(self, one: int, other: int) -> bool:
        processes = []
        for window in (one, other):
            process = self.api.wintypes.DWORD()
            if window:
                self.api.user32.GetWindowThreadProcessId(window, self.api.ctypes.byref(process))
            processes.append(process.value)
        return processes[0] == processes[1] != 0

    def buttons_down(self) -> set[str]:
        """The mouse buttons down now, by what Windows' settings make them mean, and the orbit modifier."""
        SM_SWAPBUTTON = 23
        down = {name for name, key in BUTTON_KEYS.items() if self.api.user32.GetAsyncKeyState(key) & 0x8000}
        if self.api.user32.GetSystemMetrics(SM_SWAPBUTTON):
            down = {{"left": "right", "right": "left"}.get(name, name) for name in down}
        return down

    def release_stale(self) -> list[str]:
        """Takes the run lock, then releases the buttons down when a run begins that a killed run's marker names, when
        no input came since it last wrote the marker; their names. Then claims the marker for this run. CaptureError,
        sending nothing and holding no lock, when another run holds the lock, the marker cannot be read, a button is
        down that no marker vouches for (someone may hold it), or the marker cannot be claimed."""
        self.take_run_lock()
        try:
            return self.claim()
        except BaseException:
            self.release_run_lock()
            raise

    def take_run_lock(self) -> None:
        """Takes the run lock; CaptureError when another run holds it or Windows will not make it."""
        WAIT_OBJECT_0, WAIT_ABANDONED, WAIT_TIMEOUT = 0, 0x80, 0x102
        kernel32 = self.api.kernel32
        handle = kernel32.CreateMutexW(None, False, RUN_LOCK_NAME)
        if not handle:
            raise CaptureError(f"the run lock {RUN_LOCK_NAME} cannot be made (Windows error "
                               f"{self.api.ctypes.get_last_error()}), so the run did not start")
        result = kernel32.WaitForSingleObject(handle, 0)
        if result in (WAIT_OBJECT_0, WAIT_ABANDONED):  # abandoned: the run that held it ended without letting go
            self.run_lock = handle
            return
        error = self.api.ctypes.get_last_error()
        kernel32.CloseHandle(handle)
        if result == WAIT_TIMEOUT:
            raise CaptureError(f"another run of this tool holds the run lock {RUN_LOCK_NAME}, so the run did not "
                               "start")
        raise CaptureError(f"the run lock {RUN_LOCK_NAME} cannot be taken (wait result {result:#x}, Windows error "
                           f"{error}), so the run did not start")

    def release_run_lock(self) -> None:
        """Lets go of the run lock, if the run holds it."""
        handle, self.run_lock = self.run_lock, None
        if handle:
            self.api.kernel32.ReleaseMutex(handle)
            self.api.kernel32.CloseHandle(handle)

    def claim(self) -> list[str]:
        """release_stale's work under the run lock."""
        try:
            record = self.record()
        except ValueError as error:
            raise CaptureError(f"the held-button marker {self.marker} cannot be read ({error}): it may name a button "
                               "a run left down, so the run did not start; once no mouse button is held, delete "
                               "it") from error
        last = self.last_input()
        vouched = set(record["buttons"]) if record is not None and last is not None and record["input"] == last \
            else set()
        down = self.buttons_down()
        if self.last_input() != last or self.watch.foreign:
            raise CaptureError("someone used the mouse or the keyboard as the run began (Windows took input, or the "
                               "watch saw it, while it read the buttons down), so the run did not start")
        unmarked = sorted(down - vouched)
        if unmarked:
            if "alt" in unmarked:
                raise CaptureError("Alt is already down and the run cannot claim it, so the run did not start")
            named = record is not None and bool(set(unmarked) & set(record["buttons"]))
            raise CaptureError(f"the {' and '.join(unmarked)} mouse button(s) are down, and no run left them down: "
                               "someone holds them, so the run did not start"
                               + (" (a killed run's marker names them, but input came after it)" if named else ""))
        stale = sorted(down & vouched, key=lambda name: (name == "alt", name))  # let go of the mouse first
        for button in stale:
            self.release(button)
        try:
            self.write_marker()
        except OSError as error:
            raise CaptureError(f"the held-button marker {self.marker} cannot be written: {error}") from error
        return stale

    def give_up_run(self) -> None:
        """At the run's end: deletes its marker, unless it still names a button (a press no release followed), which
        the next run then finds; then lets go of the run lock."""
        try:
            if self.run_lock and not self.held_names:
                with contextlib.suppress(OSError):
                    self.marker.unlink(missing_ok=True)
        finally:
            self.release_run_lock()

    def record(self) -> dict | None:
        """The marker as a run of this tool wrote it: the time of the last input of the run's own that it saw Windows
        take (None when it had none) and the buttons it held; None without a marker. ValueError when the marker
        cannot be read or is not one this tool writes."""
        try:
            record = json.loads(self.marker.read_text(encoding="utf-8"))
        except FileNotFoundError:
            return None
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
            raise ValueError(str(error)) from error
        if not isinstance(record, dict) or set(record) != {"input", "buttons"}:
            raise ValueError("not a marker of this tool")
        if record["input"] is not None and type(record["input"]) is not int:
            raise ValueError("its input time is not a number")
        buttons = record["buttons"]
        if not isinstance(buttons, list) or not all(type(name) is str and name in BUTTON_KEYS for name in buttons):
            raise ValueError("its buttons are not mouse buttons")
        return record

    def marked(self) -> set[str]:
        """The buttons the marker names; none without a marker. ValueError as record."""
        record = self.record()
        return set(record["buttons"]) if record is not None else set()

    def mark(self, button: str, held: bool) -> None:
        """Names 'button' in the run's marker, or drops it."""
        (self.held_names.add if held else self.held_names.discard)(button)
        self.write_marker()

    def write_marker(self) -> None:
        """Writes the run's marker, the buttons it holds and the time of its own last input, to a file beside it that
        then replaces it whole: a run killed mid-write leaves the marker before it, never half of one. One thread
        writes at a time (MARKER_LOCK_SECONDS), each the state as it then stands."""
        if not self.marker_lock.acquire(timeout=MARKER_LOCK_SECONDS):
            raise OSError("another write of the marker did not end")
        try:
            record = {"input": self.own_input, "buttons": sorted(self.held_names)}
            partial = self.marker.with_name(f"{self.marker.name}.part")
            try:
                partial.write_text(json.dumps(record), encoding="utf-8")
                os.replace(partial, self.marker)
            finally:
                with contextlib.suppress(OSError):
                    partial.unlink(missing_ok=True)
        finally:
            self.marker_lock.release()

    def mark_press(self, button: str) -> None:
        """Names 'button' in the marker before its press: CaptureError when the marker cannot be written."""
        try:
            self.mark(button, True)
        except OSError as error:
            raise CaptureError(f"the held-button marker {self.marker} cannot be written: {error}") from error

    def unmark(self, button: str) -> None:
        """Drops 'button' from the marker; a marker that cannot be written is passed over (a run begins by releasing
        only the buttons a killed run's marker vouches for)."""
        with contextlib.suppress(OSError):
            self.mark(button, False)

    def last_input(self) -> int | None:
        """When Windows last took anyone's input, the run's own included (GetLastInputInfo's tick count); None when it
        does not say."""
        info = self.api.LASTINPUTINFO()
        info.cbSize = self.api.ctypes.sizeof(info)
        if not self.api.user32.GetLastInputInfo(self.api.ctypes.byref(info)):
            return None
        return info.dwTime

    def title_point(self, window: int) -> tuple[int, int]:
        """A point on the window's title bar, a quarter of the way along: off the client area every picture shows, and
        clear of the window's own buttons."""
        top = rect_of(self.api, self.api.user32.GetWindowRect, window)[1]
        left, client_top = self.to_screen(window, 0, 0)
        title = client_top - top
        if title < TITLE_BAR_PIXELS:
            raise CaptureError("the editor's window has no title bar to park the pointer on")
        return left + self.client_size(window)[0] // 4, top + title // 2

    def cursor(self) -> tuple[int, int]:
        point = self.api.wintypes.POINT()
        self.api.user32.GetCursorPos(self.api.ctypes.byref(point))
        return point.x, point.y

    def holds_pointer(self, window: int) -> bool:
        """Whether the window's program holds the pointer: hidden (GLFW's disabled cursor sets none, which Windows may
        still call showing), and inside the window's client area."""
        CURSOR_SHOWING = 0x0001
        info = self.api.CURSORINFO()
        info.cbSize = self.api.ctypes.sizeof(self.api.CURSORINFO)
        if not self.api.user32.GetCursorInfo(self.api.ctypes.byref(info)):
            return False
        if info.flags & CURSOR_SHOWING and info.hCursor:
            return False
        width, height = self.client_size(window)
        left, top = self.to_screen(window, 0, 0)
        return left <= info.ptScreenPos.x < left + width and top <= info.ptScreenPos.y < top + height

    def nudge(self, dx: int, dy: int) -> None:
        """A move by a distance, for a pointer the editor holds: it brings the pointer back to the middle after each
        one, so there is no point to wait for. None goes for no distance: Windows makes no event of it, which the watch
        would wait for."""
        MOUSEEVENTF_MOVE = 0x0001
        if dx or dy:
            self.send(dx, dy, MOUSEEVENTF_MOVE)

    def to_screen(self, window: int, x: int, y: int) -> tuple[int, int]:
        point = self.api.wintypes.POINT(x, y)
        self.api.user32.ClientToScreen(window, self.api.ctypes.byref(point))
        return point.x, point.y

    def window_at(self, point: tuple[int, int]) -> int:
        GA_ROOT = 2
        found = self.api.user32.WindowFromPoint(self.api.wintypes.POINT(*point))
        return (self.api.user32.GetAncestor(found, GA_ROOT) or 0) if found else 0

    def move(self, point: tuple[int, int]) -> None:
        """An absolute move through SendInput. Should its rounding leave the pointer a pixel off, SetCursorPos puts it
        there; anywhere farther, someone else moved it: Interrupted."""
        self.send(*self.move_input(point))
        # Waiting for the queued move first keeps it from landing after SetCursorPos and moving the pointer again.
        if self.reaches(point):
            return
        x, y = self.cursor()
        if max(abs(x - point[0]), abs(y - point[1])) > 1:
            raise Interrupted(f"the pointer went to ({x}, {y}), not ({point[0]}, {point[1]}): someone moved it; the "
                              "run stopped and released it")
        self.api.user32.SetCursorPos(*point)

    def reaches(self, point: tuple[int, int]) -> bool:
        """Whether the pointer is at 'point' within MOVE_SECONDS."""
        deadline = time.monotonic() + MOVE_SECONDS
        while self.cursor() != point:
            if time.monotonic() >= deadline:
                return False
            time.sleep(MOVE_INTERVAL_SECONDS)
        return True

    def move_input(self, point: tuple[int, int]) -> tuple[int, int, int]:
        """The SendInput mouse input (dx, dy, flags) of an absolute move to 'point' on the virtual screen."""
        MOUSEEVENTF_MOVE, MOUSEEVENTF_VIRTUALDESK, MOUSEEVENTF_ABSOLUTE = 0x0001, 0x4000, 0x8000
        metrics = self.api.user32.GetSystemMetrics
        x = absolute(point[0], metrics(76), metrics(78))  # SM_XVIRTUALSCREEN, SM_CXVIRTUALSCREEN
        y = absolute(point[1], metrics(77), metrics(79))
        return x, y, MOUSEEVENTF_MOVE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_ABSOLUTE

    def button_flag(self, button: str, down: bool) -> int:
        """The SendInput flag of a press or release; with the buttons swapped in Windows' settings, that of the physical
        button that means it."""
        SM_SWAPBUTTON = 23
        physical = button
        if self.api.user32.GetSystemMetrics(SM_SWAPBUTTON):
            physical = {"left": "right", "right": "left"}[button]
        return {("left", True): 0x0002, ("left", False): 0x0004, ("right", True): 0x0008, ("right", False): 0x0010}[
            (physical, down)]

    def orbit_alt(self, up: bool) -> None:
        """One tagged left Alt press or release for a guarded orbit drag."""
        if self.insert_keys([(BUTTON_KEYS["alt"], up)]) != 1:
            error = self.api.ctypes.get_last_error()
            raise Refused(f"Windows refused the orbit key input (error {error}): the run stopped")

    def press(self, button: str, point: tuple[int, int]) -> int:
        """Presses the orbit modifier or sends a mouse press with a move to 'point' in one SendInput call, so no one's
        input comes between the move and the press and the press lands on 'point'.
        Interrupted, with no press sent, when the run may not touch the desktop or Windows refuses the press. The count
        of the run's own input the watch saw before, for confirm. The caller holds the desk's lock and marked the
        button."""
        reason = self.interruption()
        if reason:
            raise Interrupted(f"{reason}: the run stopped and released the pointer")
        seen = self.watch.ours
        if button == "alt":
            self.orbit_alt(False)
        else:
            self.insert([self.move_input(point), (0, 0, self.button_flag(button, True))])
        return seen

    def release(self, button: str) -> None:
        """Sends the release of 'button', never held back (it only lets go), then drops it from the marker, whether it
        went or not. Interrupted when Windows refuses it."""
        try:
            if button == "alt":
                self.orbit_alt(True)
            else:
                self.insert([(0, 0, self.button_flag(button, False))])
        finally:
            self.unmark(button)

    def send(self, dx: int, dy: int, flags: int, data: int = 0) -> None:
        """One checked mouse input: it goes only while the watch has seen no one else's input, and the watch must then
        see it."""
        reason = self.interruption()
        if reason:
            raise Interrupted(f"{reason}: the run stopped and released the pointer")
        seen = self.watch.ours
        self.insert([(dx, dy, flags, data)])
        self.confirm(seen)

    def wheel(self, notches: int) -> None:
        """A checked turn of the wheel by 'notches' notches (send)."""
        MOUSEEVENTF_WHEEL = 0x0800
        self.send(0, 0, MOUSEEVENTF_WHEEL, notches * WHEEL_DELTA)

    def chord(self, modifiers: list[int], key: int) -> int:
        """Sends the modifiers' and the key's presses, then their releases in the reverse order, through one SendInput
        call, each tagged RUN_TAG, with its scan code and, for the keys of EXTENDED_KEYS, the extended-key flag (GLFW
        names a key by its scan code). Interrupted, with nothing sent, when the run may not touch the desktop; Refused
        when Windows inserts only a part, after the keys that part pressed are let up again. The count of the run's own
        input the watch saw before, for confirm. The caller holds the desk's lock."""
        reason = self.interruption()
        if reason:
            raise Interrupted(f"{reason}: the run stopped and released the pointer")
        seen = self.watch.ours
        codes = [*modifiers, key]
        keys = [(code, False) for code in codes] + [(code, True) for code in reversed(codes)]
        sent = self.insert_keys(keys)
        if sent != len(keys):
            error = self.api.ctypes.get_last_error()  # the refusal's, before the release below can change it
            # Windows inserts in order: whatever the part that went pressed and did not let up is let up now, tried
            # once and passed over when refused too (Windows resets the keys when it switches desktops).
            went = keys[:sent]
            down = [code for index, (code, up) in enumerate(went) if not up and (code, True) not in went[index + 1:]]
            if down:
                self.insert_keys([(code, True) for code in reversed(down)])
            raise Refused(f"Windows refused the keyboard input (error {error}): the run stopped")
        return seen

    def insert_keys(self, keys: list[tuple[int, bool]]) -> int:
        """Key presses and releases (virtual-key code, released) through one SendInput call; how many Windows
        inserted."""
        INPUT_KEYBOARD, KEYEVENTF_EXTENDEDKEY, KEYEVENTF_KEYUP, MAPVK_VK_TO_VSC = 1, 0x0001, 0x0002, 0
        entries = (self.api.INPUT * len(keys))()
        for entry, (code, up) in zip(entries, keys):
            entry.type = INPUT_KEYBOARD
            entry.ki.wVk = code
            entry.ki.wScan = self.api.user32.MapVirtualKeyW(code, MAPVK_VK_TO_VSC) & 0xFF
            entry.ki.dwFlags = (KEYEVENTF_EXTENDEDKEY if code in EXTENDED_KEYS else 0) | (KEYEVENTF_KEYUP if up else 0)
            entry.ki.dwExtraInfo = RUN_TAG
        return self.api.user32.SendInput(len(keys), entries, self.api.ctypes.sizeof(self.api.INPUT))

    def insert(self, inputs: list[tuple[int, ...]]) -> None:
        """Mouse inputs (dx, dy, flags, and the wheel's data when there is one) through one SendInput call, each tagged
        RUN_TAG. Interrupted unless Windows inserted them all; it inserts them in order, so a press last in the call
        went only when all went."""
        INPUT_MOUSE = 0
        entries = (self.api.INPUT * len(inputs))()
        for entry, (dx, dy, flags, *data) in zip(entries, inputs):
            entry.type = INPUT_MOUSE
            entry.mi.dx, entry.mi.dy, entry.mi.dwFlags, entry.mi.dwExtraInfo = dx, dy, flags, RUN_TAG
            if data:
                entry.mi.mouseData = data[0] & 0xFFFFFFFF  # a DWORD: a turn towards the user is negative
        # Windows refuses input while another desktop has it (the sign-in screen, an elevation prompt) or the window
        # in front runs elevated: the user's, so the run stops.
        if self.api.user32.SendInput(len(inputs), entries, self.api.ctypes.sizeof(self.api.INPUT)) != len(inputs):
            raise Refused(f"Windows refused the pointer input (error {self.api.ctypes.get_last_error()}): the run "
                          "stopped")

    def confirm(self, seen: int) -> None:
        """Interrupted unless the watch counts more of the run's own input than 'seen' within WATCH_SECONDS: a watch
        that misses the run's input would miss the user's."""
        if not self.watched(seen):
            raise Interrupted("the input watch did not see the run's own input, so it would not see the user's either: "
                              "the run stopped")
        # Windows took the run's input: its time is the run's own, once nobody else's can share it.
        self.own_input = self.settled()
        if self.held_names:
            # The marker's time becomes this input's, so a run killed from here on leaves a marker the next run
            # trusts, as long as no one else's input comes after.
            with contextlib.suppress(OSError):
                self.write_marker()

    def settled(self) -> int | None:
        """The time Windows gives for the run's input just confirmed, once nobody else's input can share it: the clock
        is OWN_INPUT_MARGIN_MS past it, so that anyone's input in the same timer step went to the hooks, and the watch
        then ran every hook call Windows gave it (InputLedger.caught_up), all within OWN_INPUT_WAIT_SECONDS from before
        the time is read. None, which vouches for nothing, when any of that fails (a stall past the deadline, however
        far the clock got, leaves the watch unproven), when the watch saw someone's input, when Windows took any input
        since, or when a button is down that the run does not hold: Windows sets a button's state once the hooks let
        its press through, or skipped one that took too long, so this catches a press the watch missed. The times wrap
        every 49.7 days, as Windows' own do."""
        deadline = time.monotonic() + OWN_INPUT_WAIT_SECONDS
        last = self.last_input()
        if last is None:
            return None
        # A clock that reads before 'last' (a difference past half the range) has not got there either.
        while not OWN_INPUT_MARGIN_MS <= (self.api.kernel32.GetTickCount() - last) & 0xFFFFFFFF < 0x80000000:
            if time.monotonic() >= deadline:
                return None
            time.sleep(OWN_INPUT_INTERVAL_SECONDS)
        if time.monotonic() >= deadline or not self.watch.caught_up(deadline):
            return None
        if self.watch.foreign or self.last_input() != last or not self.buttons_down() <= self.held_names:
            return None
        return last

    def watched(self, seen: int) -> bool:
        """Whether the watch counts more of the run's own input than 'seen' within WATCH_SECONDS."""
        deadline = time.monotonic() + WATCH_SECONDS
        while self.watch.ours <= seen:
            if time.monotonic() >= deadline:
                return False
            time.sleep(MOVE_INTERVAL_SECONDS)
        return True


_API = None
WM_CHAR, WM_KEYDOWN, WM_KEYUP = 0x0102, 0x0100, 0x0101


@functools.cache
def structures():
    """The structures and callback type the run's input passes through: SendInput's INPUT (with MOUSEINPUT and
    KEYBDINPUT), the low-level hooks' MSLLHOOKSTRUCT, KBDLLHOOKSTRUCT and HOOKPROC, GetLastInputInfo's LASTINPUTINFO,
    and GetProcessMemoryInfo's PROCESS_MEMORY_COUNTERS_EX for the soak driver. Built once,
    loading no library, of fixed-width fields (wintypes' LONG and DWORD are 8 bytes off Windows), so that the tests
    use the very types a run uses and check their layout on any OS."""
    import ctypes
    LONG, DWORD, WORD, ULONG_PTR = ctypes.c_int32, ctypes.c_uint32, ctypes.c_uint16, ctypes.c_size_t

    class POINT(ctypes.Structure):
        _fields_ = [("x", LONG), ("y", LONG)]

    class MOUSEINPUT(ctypes.Structure):
        _fields_ = [("dx", LONG), ("dy", LONG), ("mouseData", DWORD), ("dwFlags", DWORD), ("time", DWORD),
                    ("dwExtraInfo", ULONG_PTR)]

    class KEYBDINPUT(ctypes.Structure):
        _fields_ = [("wVk", WORD), ("wScan", WORD), ("dwFlags", DWORD), ("time", DWORD), ("dwExtraInfo", ULONG_PTR)]

    class HARDWAREINPUT(ctypes.Structure):
        _fields_ = [("uMsg", DWORD), ("wParamL", WORD), ("wParamH", WORD)]

    class INPUT(ctypes.Structure):
        # The union's three members give INPUT the size SendInput checks.
        class _U(ctypes.Union):
            _fields_ = [("mi", MOUSEINPUT), ("ki", KEYBDINPUT), ("hi", HARDWAREINPUT)]
        _anonymous_ = ("u",)
        _fields_ = [("type", DWORD), ("u", _U)]

    class MSLLHOOKSTRUCT(ctypes.Structure):
        _fields_ = [("pt", POINT), ("mouseData", DWORD), ("flags", DWORD), ("time", DWORD),
                    ("dwExtraInfo", ULONG_PTR)]

    class KBDLLHOOKSTRUCT(ctypes.Structure):
        _fields_ = [("vkCode", DWORD), ("scanCode", DWORD), ("flags", DWORD), ("time", DWORD),
                    ("dwExtraInfo", ULONG_PTR)]

    class LASTINPUTINFO(ctypes.Structure):
        _fields_ = [("cbSize", ctypes.c_uint32), ("dwTime", DWORD)]

    class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
        _fields_ = [("cb", DWORD), ("PageFaultCount", DWORD)] + [(name, ctypes.c_size_t) for name in (
            "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage", "QuotaPagedPoolUsage",
            "QuotaPeakNonPagedPoolUsage", "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage",
            "PrivateUsage")]

    # Windows calls a hook procedure as stdcall (on x64 the one calling convention); off Windows, where no hook is set,
    # the C type serves the tests.
    callback = getattr(ctypes, "WINFUNCTYPE", ctypes.CFUNCTYPE)
    return types.SimpleNamespace(
        POINT=POINT, INPUT=INPUT, MOUSEINPUT=MOUSEINPUT, KEYBDINPUT=KEYBDINPUT, MSLLHOOKSTRUCT=MSLLHOOKSTRUCT,
        KBDLLHOOKSTRUCT=KBDLLHOOKSTRUCT, LASTINPUTINFO=LASTINPUTINFO,
        PROCESS_MEMORY_COUNTERS_EX=PROCESS_MEMORY_COUNTERS_EX,
        HOOKPROC=callback(ctypes.c_ssize_t, ctypes.c_int, ctypes.c_size_t, ctypes.c_ssize_t))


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
    advapi32 = ctypes.WinDLL("advapi32", use_last_error=True)
    api.user32 = user32
    api.gdi32 = gdi32
    api.kernel32 = kernel32
    api.advapi32 = advapi32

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

    kinds = structures()
    INPUT = kinds.INPUT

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
    api.MSLLHOOKSTRUCT = kinds.MSLLHOOKSTRUCT
    api.KBDLLHOOKSTRUCT = kinds.KBDLLHOOKSTRUCT
    api.LASTINPUTINFO = kinds.LASTINPUTINFO
    api.PROCESS_MEMORY_COUNTERS_EX = kinds.PROCESS_MEMORY_COUNTERS_EX
    api.WNDENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    api.HOOKPROC = kinds.HOOKPROC
    api.HANDLER_ROUTINE = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.DWORD)

    def declare(function, arguments, result):
        function.argtypes = arguments
        function.restype = result

    HWND, HDC, BOOL, UINT, INT = wintypes.HWND, wintypes.HDC, wintypes.BOOL, wintypes.UINT, ctypes.c_int
    declare(user32.SetProcessDpiAwarenessContext, [ctypes.c_void_p], BOOL)
    declare(user32.EnumWindows, [api.WNDENUMPROC, wintypes.LPARAM], BOOL)
    declare(user32.GetWindowThreadProcessId, [HWND, ctypes.POINTER(wintypes.DWORD)], wintypes.DWORD)
    declare(user32.IsWindowVisible, [HWND], BOOL)
    declare(user32.IsWindow, [HWND], BOOL)
    declare(user32.IsHungAppWindow, [HWND], BOOL)
    declare(user32.GetWindow, [HWND, UINT], HWND)
    declare(user32.GetDpiForWindow, [HWND], UINT)
    declare(user32.IsIconic, [HWND], BOOL)
    declare(user32.IsZoomed, [HWND], BOOL)
    declare(user32.ShowWindow, [HWND, INT], BOOL)
    declare(user32.GetWindowRect, [HWND, ctypes.POINTER(wintypes.RECT)], BOOL)
    declare(user32.GetClientRect, [HWND, ctypes.POINTER(wintypes.RECT)], BOOL)
    declare(user32.SetWindowPos, [HWND, HWND, INT, INT, INT, INT, UINT], BOOL)
    declare(user32.MonitorFromPoint, [wintypes.POINT, wintypes.DWORD], wintypes.HMONITOR)
    declare(user32.MonitorFromRect, [ctypes.POINTER(wintypes.RECT), wintypes.DWORD], wintypes.HMONITOR)
    declare(kernel32.OpenProcess, [wintypes.DWORD, BOOL, wintypes.DWORD], wintypes.HANDLE)
    declare(kernel32.QueryFullProcessImageNameW,
            [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)], BOOL)
    declare(advapi32.OpenProcessToken, [wintypes.HANDLE, wintypes.DWORD, ctypes.POINTER(wintypes.HANDLE)], BOOL)
    declare(advapi32.GetTokenInformation,
            [wintypes.HANDLE, INT, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)], BOOL)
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
    declare(user32.GetAsyncKeyState, [INT], ctypes.c_short)
    declare(user32.SetWindowsHookExW, [INT, api.HOOKPROC, wintypes.HINSTANCE, wintypes.DWORD], wintypes.HHOOK)
    declare(user32.UnhookWindowsHookEx, [wintypes.HHOOK], BOOL)
    declare(user32.CallNextHookEx, [wintypes.HHOOK, INT, wintypes.WPARAM, wintypes.LPARAM], wintypes.LPARAM)
    declare(user32.GetMessageW, [ctypes.POINTER(wintypes.MSG), HWND, UINT, UINT], BOOL)
    declare(user32.PostThreadMessageW, [wintypes.DWORD, UINT, wintypes.WPARAM, wintypes.LPARAM], BOOL)
    declare(kernel32.GetModuleHandleW, [wintypes.LPCWSTR], wintypes.HMODULE)
    declare(kernel32.SetConsoleCtrlHandler, [api.HANDLER_ROUTINE, BOOL], BOOL)
    declare(kernel32.SetThreadExecutionState, [wintypes.DWORD], wintypes.DWORD)
    declare(kernel32.GetTickCount, [], wintypes.DWORD)
    declare(user32.SystemParametersInfoW, [UINT, UINT, ctypes.c_void_p, UINT], BOOL)
    declare(user32.GetLastInputInfo, [ctypes.POINTER(kinds.LASTINPUTINFO)], BOOL)
    declare(kernel32.CreateMutexW, [ctypes.c_void_p, BOOL, wintypes.LPCWSTR], wintypes.HANDLE)
    declare(kernel32.WaitForSingleObject, [wintypes.HANDLE, wintypes.DWORD], wintypes.DWORD)
    declare(kernel32.ReleaseMutex, [wintypes.HANDLE], BOOL)
    declare(kernel32.CloseHandle, [wintypes.HANDLE], BOOL)
    declare(kernel32.K32GetProcessMemoryInfo, [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD], BOOL)
    declare(kernel32.GetProcessHandleCount, [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)], BOOL)
    declare(kernel32.GetExitCodeProcess, [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)], BOOL)
    declare(user32.GetGuiResources, [wintypes.HANDLE, wintypes.DWORD], wintypes.DWORD)

    # DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2. It fails when the process already chose; that choice stands.
    user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    _API = api
    return api


def process_metrics(api, process_id: int) -> dict:
    """The memory and handle counts of a running process: its working set and private bytes (GetProcessMemoryInfo),
    its kernel handles (GetProcessHandleCount) and its GDI and USER objects (GetGuiResources). CaptureError when the
    process cannot be opened or read, or has ended: one whose handle the caller still holds (as subprocess.Popen does)
    opens and reads, with counts near nothing, so its exit code is asked first."""
    PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_VM_READ = 0x1000, 0x0010
    STILL_ACTIVE = 259
    GR_GDIOBJECTS, GR_USEROBJECTS = 0, 1
    handle = api.kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, False, process_id)
    if not handle:
        raise CaptureError(f"process {process_id} cannot be opened (error {api.ctypes.get_last_error()})")
    try:
        code = api.wintypes.DWORD()
        if not api.kernel32.GetExitCodeProcess(handle, api.ctypes.byref(code)):
            raise CaptureError(f"process {process_id} cannot be read (error {api.ctypes.get_last_error()})")
        if code.value != STILL_ACTIVE:
            raise CaptureError(f"process {process_id} has ended (exit code {code.value})")
        counters = api.PROCESS_MEMORY_COUNTERS_EX()
        counters.cb = api.ctypes.sizeof(counters)
        handles = api.wintypes.DWORD()
        if not api.kernel32.K32GetProcessMemoryInfo(handle, api.ctypes.byref(counters), counters.cb) \
                or not api.kernel32.GetProcessHandleCount(handle, api.ctypes.byref(handles)):
            raise CaptureError(f"process {process_id} cannot be read (error {api.ctypes.get_last_error()})")
        objects = []
        for kind in (GR_GDIOBJECTS, GR_USEROBJECTS):
            # 0 is a count or a failure; only the last error, cleared first, tells them apart.
            api.ctypes.set_last_error(0)
            count = api.user32.GetGuiResources(handle, kind)
            if not count and api.ctypes.get_last_error():
                raise CaptureError(f"process {process_id}'s GUI objects cannot be read "
                                   f"(error {api.ctypes.get_last_error()})")
            objects.append(count)
        return {"workingSetBytes": counters.WorkingSetSize, "privateBytes": counters.PrivateUsage,
                "handles": handles.value, "gdiObjects": objects[0], "userObjects": objects[1]}
    finally:
        api.kernel32.CloseHandle(handle)


def on_console_end(callback) -> bool:
    """Runs 'callback' when Ctrl+C, Ctrl+Break or the console's closing reaches the process: at once, on the thread
    Windows starts for it, before Python's own handling (KeyboardInterrupt for Ctrl+C) or the end of the process (a
    closed console, or Ctrl+Break unless a SIGBREAK handler takes it), which would skip every finally. Windows calls no
    console handler at log-off or shutdown in a process that loads user32, but those end the desktop session, and with
    it every held button and program. Whether Windows took the handler."""
    api = win32()

    def handler(event):
        with contextlib.suppress(Exception):
            callback()
        return False  # the next handler, Python's, goes on

    api.console_handler = api.HANDLER_ROUTINE(handler)  # alive for the process
    return bool(api.kernel32.SetConsoleCtrlHandler(api.console_handler, True))


@contextlib.contextmanager
def kept_awake():
    """Keeps the display and the system awake while the block runs (SetThreadExecutionState, on the calling thread,
    cleared at its end however it ends), so display sleep cannot come between a run and the editor. Windows still
    starts a screen saver: the block gets a warning when one is set, which changes no setting."""
    ES_CONTINUOUS, ES_SYSTEM_REQUIRED, ES_DISPLAY_REQUIRED = 0x80000000, 0x00000001, 0x00000002
    SPI_GETSCREENSAVEACTIVE = 0x0010
    api = win32()
    warnings = []
    if not api.kernel32.SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED):
        warnings.append("Windows did not take the request to keep the display awake")
    try:
        active = api.wintypes.BOOL()
        if api.user32.SystemParametersInfoW(SPI_GETSCREENSAVEACTIVE, 0, api.ctypes.byref(active), 0) and active.value:
            warnings.append("a screen saver is set: should it start, it comes to the front and stops the run (this "
                            "tool does not change the setting)")
        yield warnings
    finally:
        api.kernel32.SetThreadExecutionState(ES_CONTINUOUS)


def find_window(api, process_id: int, timeout: float, check=lambda: None) -> int:
    """The visible top-level window, owned by no other window, of the process (the first, should it show more); waits
    as find_windows does."""
    return find_windows(api, process_id, timeout, check)[0]


def find_windows(api, process_id: int, timeout: float, check=lambda: None) -> list[int]:
    """The visible top-level windows, owned by no other window, of the process, once it shows one; waits up to
    'timeout' seconds, calling 'check' (which may raise Interrupted) before every look."""
    GW_OWNER = 4
    deadline = time.monotonic() + timeout
    while True:
        check()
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
            return found
        if time.monotonic() >= deadline:
            raise CaptureError(f"conjure_editor (process {process_id}) showed no window within {timeout:.0f} seconds")
        time.sleep(WINDOW_SEARCH_INTERVAL_SECONDS)


def placed(api, window: int, size: tuple[int, int]) -> int:
    """'window', placed with a client area of 'size' (place); CaptureError when it is not at UNSCALED_DPI once on the
    primary monitor (the editor scales to the monitor it is on, so only the placed window's DPI counts)."""
    place(api, window, size)
    dpi = api.user32.GetDpiForWindow(window)
    if dpi != UNSCALED_DPI:
        raise CaptureError(
            f"the editor's window is at {dpi * 100 // UNSCALED_DPI} % display scale; set the primary monitor's "
            "scale to 100 % (Settings > System > Display > Scale) before taking pictures")
    return window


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
    the message carries the scan code and, for the keys in EXTENDED_KEYS (arrows, Home, End and Delete), the
    extended-key flag."""
    MAPVK_VK_TO_VSC = 0
    scan = api.user32.MapVirtualKeyW(virtual_key, MAPVK_VK_TO_VSC)
    extended = 1 if virtual_key in EXTENDED_KEYS else 0
    pressed = 1 | ((scan & 0xFF) << 16) | (extended << 24)
    post(api, window, WM_KEYDOWN, virtual_key, pressed)
    post(api, window, WM_KEYUP, virtual_key, pressed | (1 << 30) | (1 << 31))
