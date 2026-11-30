#!/usr/bin/env python3
"""Builds the widget kit's review triptychs for the owner's checkpoints (docs/design/04b_editor_widget_kit.md 3.16.10
item 5, "Visual"): per render, side by side,

  1. the owner's mockup render (docs/assets/editor_mockup/<theme>.jxl, the 1600 x 900 artboard at 1.25 times),
     cropped below its title row (the editor keeps the operating system's caption) and resampled by area to the
     render's size, so 100 % gives 1600 x 867 and 150 % 2400 x 1300;
  2. the kit's render of the default layout: the render a golden run left in the test output (render.png, masked, as
     it was compared with its reference, tests/editor/data/kit_golden/layout/<variant>.jxl);
  3. their difference in CIEDE2000 over the render, greyed: yellow from 3, orange from 6, red from 12, pink from 25,
     with the text the render drew hatched in blue (the golden case writes that mask, text_mask.png, beside the
     render of the same run; its masked areas are in it too), because text is compared as type roles, not as pixels.

Each panel carries a label, and the share of pixels past each threshold outside the hatching is printed for the
regions of 3.16.3 (menu bar, toolbar, columns, docks, status bar). The triptych is for the owner's eyes and is not
a gate; the goldens are the gate, and the run that left the render has compared it with the committed reference.

Images are read and written with the standard library alone: PNG of 8 bits per channel (grey, RGB, palette, with or
without alpha; not interlaced). The repository keeps its images as lossless JPEG XL, which the standard library cannot
decode, so the tool reads what the kit goldens leave in a build's test output, decoded with the engine's own codec:
each layout's render.png and text_mask.png, and the owner's mockup renders as kit_golden/mockup/<theme>.png. A JPEG
XL file given to it is refused with that advice.

Usage:
    # every layout variant, from a build's last golden run (bin/conjure_editor_tests -tc="*[kit_visual]*")
    python tools/kit_triptych.py --build-dir build/debug --out-dir <folder>
    # one triptych, from the same run's output (test_output/conjure_editor_tests/kit_golden under the build)
    python tools/kit_triptych.py --render <kit_golden>/layout/midnight_100/render.png \\
        --mockup <kit_golden>/mockup/midnight.png --text-mask <kit_golden>/layout/midnight_100/text_mask.png \\
        --out triptych_midnight_100.png
"""

from __future__ import annotations

import argparse
import math
import pathlib
import struct
import sys
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent

LAYOUT_REFERENCES = pathlib.PurePosixPath("tests/editor/data/kit_golden/layout")
# What a golden run leaves under its build: per layout variant its render and text mask, and the owner's mockup
# renders decoded (tests/editor/kit/golden/test_kit_golden.cpp).
TEST_OUTPUT_GOLDENS = pathlib.PurePosixPath("test_output/conjure_editor_tests/kit_golden")
TEST_OUTPUT_LAYOUT = TEST_OUTPUT_GOLDENS / "layout"
TEST_OUTPUT_MOCKUPS = TEST_OUTPUT_GOLDENS / "mockup"

# The artboard (3.16.3): 1600 px wide; the editor's client area is the artboard less the mockup's 32 px title row and
# its 1 px line, 867 px tall.
ARTBOARD_WIDTH = 1600.0
TITLE_ROWS = 33.0

# Where the owner's renders start their menu bar, in artboard pixels, where it is not TITLE_ROWS: the High contrast
# render is 2 px shorter than the others (2000 x 1123) and its title row's line lies one render pixel higher. Both
# command lines take a mockup's value from its file's name (mockup_top_of), unless --mockup-top gives one.
MOCKUP_TOP = {"high-contrast": 32.2}

# The theme files' names in the golden variants and in the mockup renders' file names.
THEMES = {
    "midnight": "midnight",
    "autumn": "autumn",
    "deep_ocean": "deep-ocean",
    "aurora": "aurora",
    "synthwave": "synthwave",
    "high_contrast": "high-contrast",
}

# The regions of 3.16.3 in artboard pixels at 100 %: (name, left, top, right, bottom).
REGIONS = (
    ("menu bar", 0, 0, 1600, 27),
    ("toolbar", 0, 27, 1600, 68),
    ("hierarchy", 0, 68, 262, 607),
    ("scene tabs and strip", 263, 68, 1259, 130),
    ("scene picture", 263, 130, 1259, 607),
    ("inspector", 1260, 68, 1600, 607),
    ("bottom left dock", 0, 607, 946, 843),
    ("bottom right dock", 947, 607, 1600, 843),
    ("status bar", 0, 843, 1600, 867),
)

# The difference's ramp: from each CIEDE2000 threshold on, the pixel is tinted towards its colour by its strength.
RAMP = (
    (3.0, (230, 220, 60), 0.45),
    (6.0, (250, 160, 30), 0.75),
    (12.0, (240, 50, 40), 0.9),
    (25.0, (255, 60, 255), 1.0),
)
THRESHOLDS = (3.0, 6.0, 12.0)
# The text mask grows by 2 pixels across and 1 down, so the anti-aliased edges of the kit's glyphs, and the mockup's
# text a pixel or two from them, are hatched too.
MASK_GROWTH = (2, 1)
HATCH_LIGHT = (60, 90, 120)
HATCH_DARK = (30, 45, 60)
HATCH_PERIOD = 6

LABEL_BAND = 26
LABEL_SCALE = 2
LABEL_BACKGROUND = (40, 40, 40)
LABEL_INK = (255, 255, 255)
GAP = 8
GAP_COLOUR = (255, 0, 255)

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
# JPEG XL's signatures: a bare codestream, and the container's signature box.
JPEG_XL_CODESTREAM = b"\xff\x0a"
JPEG_XL_CONTAINER = b"\x00\x00\x00\x0cJXL \r\n\x87\n"


class image:
    """An RGB image: width, height and 3 bytes a pixel, rows from the top."""

    def __init__(self, width: int, height: int, pixels: bytearray | None = None) -> None:
        if width < 0 or height < 0:
            raise ValueError(f"an image of {width} x {height}")
        self.width = width
        self.height = height
        self.pixels = pixels if pixels is not None else bytearray(width * height * 3)
        if len(self.pixels) != width * height * 3:
            raise ValueError(f"{len(self.pixels)} bytes for an image of {width} x {height}")

    def pixel(self, x: int, y: int) -> tuple[int, int, int]:
        offset = (y * self.width + x) * 3
        return self.pixels[offset], self.pixels[offset + 1], self.pixels[offset + 2]

    def set_pixel(self, x: int, y: int, colour: tuple[int, int, int]) -> None:
        offset = (y * self.width + x) * 3
        self.pixels[offset:offset + 3] = bytes(colour)

    def fill(self, colour: tuple[int, int, int]) -> None:
        self.pixels[:] = bytes(colour) * (self.width * self.height)


# ---------------------------------------------------------------------------------------------------------------
# PNG


def paeth(left: int, up: int, up_left: int) -> int:
    estimate = left + up - up_left
    to_left = abs(estimate - left)
    to_up = abs(estimate - up)
    to_up_left = abs(estimate - up_left)
    if to_left <= to_up and to_left <= to_up_left:
        return left
    if to_up <= to_up_left:
        return up
    return up_left


def unfilter(kind: int, line: bytearray, previous: bytes, step: int, row: int) -> bytearray:
    """Undoes one row's PNG filter in place ('step' bytes a pixel) and returns the row."""
    if kind == 0:
        return line
    if kind == 2:
        return bytearray((value + above) & 0xFF for value, above in zip(line, previous))
    if kind == 1:
        for index in range(step, len(line)):
            line[index] = (line[index] + line[index - step]) & 0xFF
        return line
    if kind == 3:
        for index in range(len(line)):
            left = line[index - step] if index >= step else 0
            line[index] = (line[index] + ((left + previous[index]) >> 1)) & 0xFF
        return line
    if kind == 4:
        for index in range(len(line)):
            left = line[index - step] if index >= step else 0
            up_left = previous[index - step] if index >= step else 0
            line[index] = (line[index] + paeth(left, previous[index], up_left)) & 0xFF
        return line
    raise ValueError(f"PNG row {row} has unknown filter {kind}")


def decode_png(data: bytes) -> image:
    """Decodes an 8-bit PNG (grey, grey and alpha, RGB, RGBA or palette; not interlaced) to RGB, dropping alpha."""
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError("not a PNG")
    offset = len(PNG_SIGNATURE)
    header: tuple[int, ...] | None = None
    palette = b""
    compressed = bytearray()
    while offset + 12 <= len(data):
        length, kind = struct.unpack(">I4s", data[offset:offset + 8])
        payload = data[offset + 8:offset + 8 + length]
        trailer = data[offset + 8 + length:offset + 12 + length]
        intact = len(payload) == length and len(trailer) == 4
        if not intact or struct.unpack(">I", trailer)[0] != zlib.crc32(kind + payload):
            raise ValueError(f"PNG chunk {kind!r} is truncated or fails its CRC")
        if kind == b"IHDR":
            header = struct.unpack(">IIBBBBB", payload)
        elif kind == b"PLTE":
            palette = payload
        elif kind == b"IDAT":
            compressed += payload
        elif kind == b"IEND":
            break
        offset += 12 + length
    if header is None:
        raise ValueError("PNG without IHDR")
    width, height, depth, colour, _, _, interlace = header
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(colour)
    if depth != 8 or channels is None or interlace != 0:
        raise ValueError(f"only 8-bit, non-interlaced PNGs are read (depth {depth}, colour type {colour}, "
                         f"interlace {interlace})")
    if colour == 3 and not palette:
        raise ValueError("palette PNG without PLTE")
    try:
        raw = zlib.decompress(bytes(compressed))
    except zlib.error as error:
        raise ValueError(f"PNG image data does not inflate: {error}") from error
    stride = width * channels
    if len(raw) != height * (stride + 1):
        raise ValueError("PNG image data has the wrong length")
    result = image(width, height)
    previous = bytes(stride)
    out = result.pixels
    for row in range(height):
        start = row * (stride + 1)
        line = unfilter(raw[start], bytearray(raw[start + 1:start + 1 + stride]), previous, channels, row)
        previous = bytes(line)
        base = row * width * 3
        if colour == 2:
            out[base:base + width * 3] = line
        elif colour == 6:
            out[base:base + width * 3:3] = line[0::4]
            out[base + 1:base + width * 3:3] = line[1::4]
            out[base + 2:base + width * 3:3] = line[2::4]
        elif colour == 0 or colour == 4:
            grey = line[0::channels]
            out[base:base + width * 3:3] = grey
            out[base + 1:base + width * 3:3] = grey
            out[base + 2:base + width * 3:3] = grey
        else:
            for x, index in enumerate(line):
                entry = palette[index * 3:index * 3 + 3]
                if len(entry) != 3:
                    raise ValueError(f"PNG palette index {index} past its {len(palette) // 3} entries")
                out[base + x * 3:base + x * 3 + 3] = entry
    return result


def png_chunk(kind: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def encode_png(picture: image) -> bytes:
    """An 8-bit RGB PNG, every row filtered with Sub (filter 1)."""
    stride = picture.width * 3
    raw = bytearray()
    for row in range(picture.height):
        line = picture.pixels[row * stride:(row + 1) * stride]
        filtered = bytearray(line)
        for index in range(len(line) - 1, 2, -1):
            filtered[index] = (line[index] - line[index - 3]) & 0xFF
        raw.append(1)
        raw += filtered
    header = struct.pack(">IIBBBBB", picture.width, picture.height, 8, 2, 0, 0, 0)
    return (PNG_SIGNATURE + png_chunk(b"IHDR", header) + png_chunk(b"IDAT", zlib.compress(bytes(raw), 6))
            + png_chunk(b"IEND", b""))


def read_image(path: pathlib.Path) -> image:
    """A PNG; a JPEG XL file is refused with the PNG of it to take instead (see the module's description)."""
    if not path.is_file():
        raise ValueError(f"{path}: no such file")
    data = path.read_bytes()
    if data.startswith(PNG_SIGNATURE):
        return decode_png(data)
    if data.startswith(JPEG_XL_CODESTREAM) or data.startswith(JPEG_XL_CONTAINER):
        raise ValueError(f"{path}: a JPEG XL file, which the standard library cannot decode; run the kit goldens "
                         f"(bin/conjure_editor_tests -tc=\"*[kit_visual]*\") and pass the PNG they leave under "
                         f"{TEST_OUTPUT_GOLDENS} in the build")
    raise ValueError(f"{path}: not a PNG")


# ---------------------------------------------------------------------------------------------------------------
# Resampling


def area_weights(outputs: int, start: float, step: float, inputs: int) -> list[list[tuple[int, float]]]:
    """For each output pixel, the input pixels its span [start + o * step, start + (o + 1) * step) covers, each
    weighted by its share of the covered part (box filter, exact overlaps): a span past the input's edge averages
    what lies on it."""
    weights = []
    for output in range(outputs):
        low = start + output * step
        high = low + step
        taps = []
        total = 0.0
        for index in range(max(0, math.floor(low)), min(inputs, math.ceil(high))):
            overlap = min(high, index + 1.0) - max(low, float(index))
            if overlap > 0.0:
                taps.append((index, overlap))
                total += overlap
        if total <= 0.0:
            raise ValueError(f"output pixel {output} covers nothing of {inputs} input pixels")
        weights.append([(index, overlap / total) for index, overlap in taps])
    return weights


def resample(source: image, left: float, top: float, step: float, width: int, height: int) -> image:
    """The area of 'source' from (left, top), 'step' source pixels per output pixel, averaged into width x height."""
    columns = area_weights(width, left, step, source.width)
    rows = area_weights(height, top, step, source.height)
    stride = source.width * 3
    # Horizontally first, each channel of each source row a vertical pass reads; then vertically, row by row.
    horizontal: dict[int, list[list[float]]] = {}
    for row in sorted({index for taps in rows for index, _ in taps}):
        line = source.pixels[row * stride:(row + 1) * stride]
        horizontal[row] = [
            [sum(values[index] * weight for index, weight in taps) for taps in columns]
            for values in (line[0::3], line[1::3], line[2::3])
        ]
    result = image(width, height)
    for output, taps in enumerate(rows):
        base = output * width * 3
        for channel in range(3):
            first, weight = taps[0]
            mixed = [value * weight for value in horizontal[first][channel]]
            for index, weight in taps[1:]:
                mixed = [total + value * weight for total, value in zip(mixed, horizontal[index][channel])]
            result.pixels[base + channel:base + width * 3:3] = bytes(min(255, int(value + 0.5)) for value in mixed)
    return result


def mockup_top_of(mockup_path: pathlib.Path) -> float:
    """The artboard pixels above a mockup render's menu bar, by its file's name (its theme, "high-contrast.png" as the
    goldens leave it, or "high_contrast.png"): MOCKUP_TOP's value for that theme, else TITLE_ROWS."""
    name = mockup_path.name.split(".", 1)[0].lower().replace("_", "-")
    return MOCKUP_TOP.get(name, TITLE_ROWS)


class MockupTooShort(ValueError):
    """The owner's render holds too few rows below its title row for the kit render's: a fault of the mockup or of
    the top given for it, which the command line reports with the mockup's path."""


def mockup_at(mockup: image, render_width: int, render_height: int, top: float) -> image:
    """The owner's render below its title row ('top' artboard pixels), resampled to the kit render's size. Raises
    MockupTooShort, saying why, when the render's rows below 'top' are too few for the kit render's (the menu bar
    starts higher in that render than 'top' says)."""
    mockup_scale = mockup.width / ARTBOARD_WIDTH
    render_scale = render_width / ARTBOARD_WIDTH
    start = top * mockup_scale
    step = mockup_scale / render_scale
    if start + (render_height - 1) * step >= mockup.height:
        known = ", ".join(f"{name} {value:g}" for name, value in sorted(MOCKUP_TOP.items()))
        raise MockupTooShort(
            f"the mockup render is {mockup.width} x {mockup.height}: below a title row of {top:g} artboard px it holds "
            f"{mockup.height - start:g} render px, fewer than the {render_height * step:g} the kit render's "
            f"{render_height} rows need, so its menu bar starts higher than that; pass --mockup-top with the artboard "
            f"px above its menu bar (by its theme: {known}; {TITLE_ROWS:g} otherwise), which a mockup named after its "
            f"theme gets by default")
    return resample(mockup, 0.0, start, step, render_width, render_height)


# ---------------------------------------------------------------------------------------------------------------
# CIEDE2000


def srgb_to_lab(colour: tuple[int, int, int]) -> tuple[float, float, float]:
    """CIELAB (D65) of an sRGB colour."""
    linear = []
    for channel in colour:
        value = channel / 255.0
        linear.append(value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4)
    red, green, blue = linear
    x = (0.4124564 * red + 0.3575761 * green + 0.1804375 * blue) / 0.95047
    y = 0.2126729 * red + 0.7151522 * green + 0.0721750 * blue
    z = (0.0193339 * red + 0.1191920 * green + 0.9503041 * blue) / 1.08883
    epsilon = 216.0 / 24389.0
    kappa = 24389.0 / 27.0

    def f(value: float) -> float:
        return value ** (1.0 / 3.0) if value > epsilon else (kappa * value + 16.0) / 116.0

    fx, fy, fz = f(x), f(y), f(z)
    return 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)


def ciede2000(first: tuple[float, float, float], second: tuple[float, float, float]) -> float:
    """The CIEDE2000 colour difference of two CIELAB colours (Sharma, Wu and Dalal 2005; kL = kC = kH = 1)."""
    l1, a1, b1 = first
    l2, a2, b2 = second
    c1 = math.hypot(a1, b1)
    c2 = math.hypot(a2, b2)
    mean_c = (c1 + c2) / 2.0
    g = 0.5 * (1.0 - math.sqrt(mean_c ** 7 / (mean_c ** 7 + 25.0 ** 7)))
    a1p = (1.0 + g) * a1
    a2p = (1.0 + g) * a2
    c1p = math.hypot(a1p, b1)
    c2p = math.hypot(a2p, b2)
    h1p = math.degrees(math.atan2(b1, a1p)) % 360.0 if c1p != 0.0 else 0.0
    h2p = math.degrees(math.atan2(b2, a2p)) % 360.0 if c2p != 0.0 else 0.0
    delta_l = l2 - l1
    delta_c = c2p - c1p
    if c1p * c2p == 0.0:
        delta_h_angle = 0.0
    else:
        delta_h_angle = h2p - h1p
        if delta_h_angle > 180.0:
            delta_h_angle -= 360.0
        elif delta_h_angle < -180.0:
            delta_h_angle += 360.0
    delta_h = 2.0 * math.sqrt(c1p * c2p) * math.sin(math.radians(delta_h_angle / 2.0))
    mean_l = (l1 + l2) / 2.0
    mean_cp = (c1p + c2p) / 2.0
    if c1p * c2p == 0.0:
        mean_h = h1p + h2p
    elif abs(h1p - h2p) <= 180.0:
        mean_h = (h1p + h2p) / 2.0
    elif h1p + h2p < 360.0:
        mean_h = (h1p + h2p + 360.0) / 2.0
    else:
        mean_h = (h1p + h2p - 360.0) / 2.0
    t = (1.0 - 0.17 * math.cos(math.radians(mean_h - 30.0)) + 0.24 * math.cos(math.radians(2.0 * mean_h))
         + 0.32 * math.cos(math.radians(3.0 * mean_h + 6.0)) - 0.20 * math.cos(math.radians(4.0 * mean_h - 63.0)))
    delta_theta = 30.0 * math.exp(-(((mean_h - 275.0) / 25.0) ** 2))
    r_c = 2.0 * math.sqrt(mean_cp ** 7 / (mean_cp ** 7 + 25.0 ** 7))
    s_l = 1.0 + 0.015 * (mean_l - 50.0) ** 2 / math.sqrt(20.0 + (mean_l - 50.0) ** 2)
    s_c = 1.0 + 0.045 * mean_cp
    s_h = 1.0 + 0.015 * mean_cp * t
    r_t = -math.sin(math.radians(2.0 * delta_theta)) * r_c
    return math.sqrt((delta_l / s_l) ** 2 + (delta_c / s_c) ** 2 + (delta_h / s_h) ** 2
                     + r_t * (delta_c / s_c) * (delta_h / s_h))


def differences(first: image, second: image) -> list[float]:
    """CIEDE2000 per pixel of two images of one size (each distinct pair of colours is computed once)."""
    if (first.width, first.height) != (second.width, second.height):
        raise ValueError(f"images of {first.width} x {first.height} and {second.width} x {second.height}")
    labs: dict[bytes, tuple[float, float, float]] = {}
    pairs: dict[bytes, float] = {}
    result = []
    left = first.pixels
    right = second.pixels
    for offset in range(0, len(left), 3):
        key = bytes(left[offset:offset + 3]) + bytes(right[offset:offset + 3])
        delta = pairs.get(key)
        if delta is None:
            one = labs.get(key[:3])
            if one is None:
                one = labs[key[:3]] = srgb_to_lab((key[0], key[1], key[2]))
            two = labs.get(key[3:])
            if two is None:
                two = labs[key[3:]] = srgb_to_lab((key[3], key[4], key[5]))
            delta = pairs[key] = ciede2000(one, two)
        result.append(delta)
    return result


# ---------------------------------------------------------------------------------------------------------------
# Composition


def masked_pixels(mask: image | None, width: int, height: int) -> list[bool]:
    """True where the text mask is set (its red at 128 or more), grown by MASK_GROWTH; all False without a mask."""
    if mask is None:
        return [False] * (width * height)
    if (mask.width, mask.height) != (width, height):
        raise ValueError(f"the text mask is {mask.width} x {mask.height}, the render {width} x {height}")
    rows = [bytes(1 if value >= 128 else 0 for value in mask.pixels[row * width * 3:(row + 1) * width * 3:3])
            for row in range(height)]
    across, down = MASK_GROWTH
    grown_rows = []
    for row in rows:
        grown = bytearray(row)
        for shift in range(1, across + 1):
            grown[shift:] = bytes(a | b for a, b in zip(grown[shift:], row[:-shift]))
            grown[:-shift] = bytes(a | b for a, b in zip(grown[:-shift], row[shift:]))
        grown_rows.append(bytes(grown))
    result: list[bool] = []
    for index in range(height):
        merged = bytearray(grown_rows[index])
        for neighbour in range(max(0, index - down), min(height, index + down + 1)):
            merged = bytearray(a | b for a, b in zip(merged, grown_rows[neighbour]))
        result.extend(value != 0 for value in merged)
    return result


def difference_image(render: image, deltas: list[float], masked: list[bool]) -> image:
    """The render greyed, tinted along RAMP by each pixel's difference, the masked pixels hatched."""
    result = image(render.width, render.height)
    source = render.pixels
    out = result.pixels
    for index in range(render.width * render.height):
        offset = index * 3
        if masked[index]:
            x = index % render.width
            y = index // render.width
            colour = HATCH_LIGHT if ((x + y) // (HATCH_PERIOD // 2)) % 2 == 0 else HATCH_DARK
            out[offset:offset + 3] = bytes(colour)
            continue
        grey = (0.2126 * source[offset] + 0.7152 * source[offset + 1] + 0.0722 * source[offset + 2]) * 0.3 + 18.0
        red = green = blue = grey
        for limit, tint, strength in RAMP:
            if deltas[index] >= limit:
                red = red * (1.0 - strength) + tint[0] * strength
                green = green * (1.0 - strength) + tint[1] * strength
                blue = blue * (1.0 - strength) + tint[2] * strength
        out[offset] = min(255, int(red + 0.5))
        out[offset + 1] = min(255, int(green + 0.5))
        out[offset + 2] = min(255, int(blue + 0.5))
    return result


# A 5 x 7 bitmap font for the labels: each glyph's rows, top first, as 5-bit masks (bit 4 the leftmost column).
GLYPHS = {
    "A": (14, 17, 17, 31, 17, 17, 17), "B": (30, 17, 17, 30, 17, 17, 30), "C": (14, 17, 16, 16, 16, 17, 14),
    "D": (30, 17, 17, 17, 17, 17, 30), "E": (31, 16, 16, 30, 16, 16, 31), "F": (31, 16, 16, 30, 16, 16, 16),
    "G": (14, 17, 16, 23, 17, 17, 15), "H": (17, 17, 17, 31, 17, 17, 17), "I": (14, 4, 4, 4, 4, 4, 14),
    "J": (7, 2, 2, 2, 2, 18, 12), "K": (17, 18, 20, 24, 20, 18, 17), "L": (16, 16, 16, 16, 16, 16, 31),
    "M": (17, 27, 21, 21, 17, 17, 17), "N": (17, 17, 25, 21, 19, 17, 17), "O": (14, 17, 17, 17, 17, 17, 14),
    "P": (30, 17, 17, 30, 16, 16, 16), "Q": (14, 17, 17, 17, 21, 18, 13), "R": (30, 17, 17, 30, 20, 18, 17),
    "S": (15, 16, 16, 14, 1, 1, 30), "T": (31, 4, 4, 4, 4, 4, 4), "U": (17, 17, 17, 17, 17, 17, 14),
    "V": (17, 17, 17, 17, 17, 10, 4), "W": (17, 17, 17, 21, 21, 21, 10), "X": (17, 17, 10, 4, 10, 17, 17),
    "Y": (17, 17, 10, 4, 4, 4, 4), "Z": (31, 1, 2, 4, 8, 16, 31), "0": (14, 17, 19, 21, 25, 17, 14),
    "1": (4, 12, 4, 4, 4, 4, 14), "2": (14, 17, 1, 2, 4, 8, 31), "3": (31, 2, 4, 2, 1, 17, 14),
    "4": (2, 6, 10, 18, 31, 2, 2), "5": (31, 16, 30, 1, 1, 17, 14), "6": (6, 8, 16, 30, 17, 17, 14),
    "7": (31, 1, 2, 4, 8, 8, 8), "8": (14, 17, 17, 14, 17, 17, 14), "9": (14, 17, 17, 15, 1, 2, 12),
    " ": (0, 0, 0, 0, 0, 0, 0), ".": (0, 0, 0, 0, 0, 12, 12), ",": (0, 0, 0, 0, 12, 4, 8),
    "-": (0, 0, 0, 31, 0, 0, 0), "%": (24, 25, 2, 4, 8, 19, 3), "(": (2, 4, 8, 8, 8, 4, 2),
    ")": (8, 4, 2, 2, 2, 4, 8), ":": (0, 12, 12, 0, 12, 12, 0), ";": (0, 12, 12, 0, 12, 4, 8),
    "/": (0, 1, 2, 4, 8, 16, 0),
    "_": (0, 0, 0, 0, 0, 0, 31), "?": (14, 17, 1, 2, 4, 0, 4),
}


def draw_text(picture: image, x: int, y: int, text: str, colour: tuple[int, int, int], scale: int) -> None:
    """Writes 'text' in the bitmap font (upper case; '?' for a character it lacks), clipped to the image."""
    cursor = x
    for character in text.upper():
        rows = GLYPHS.get(character, GLYPHS["?"])
        for row, bits in enumerate(rows):
            for column in range(5):
                if not bits & (16 >> column):
                    continue
                for dy in range(scale):
                    for dx in range(scale):
                        px = cursor + column * scale + dx
                        py = y + row * scale + dy
                        if 0 <= px < picture.width and 0 <= py < picture.height:
                            picture.set_pixel(px, py, colour)
        cursor += 6 * scale


def labelled(picture: image, title: str) -> image:
    """'picture' under a band holding its title."""
    result = image(picture.width, picture.height + LABEL_BAND)
    result.fill(LABEL_BACKGROUND)
    result.pixels[LABEL_BAND * picture.width * 3:] = picture.pixels
    draw_text(result, 6, (LABEL_BAND - 7 * LABEL_SCALE) // 2, title, LABEL_INK, LABEL_SCALE)
    return result


def side_by_side(pictures: list[image]) -> image:
    """The pictures left to right, GAP apart, on GAP_COLOUR; shorter ones padded below."""
    height = max(picture.height for picture in pictures)
    width = sum(picture.width for picture in pictures) + GAP * (len(pictures) - 1)
    result = image(width, height)
    result.fill(GAP_COLOUR)
    left = 0
    for picture in pictures:
        for row in range(picture.height):
            start = (row * width + left) * 3
            result.pixels[start:start + picture.width * 3] = picture.pixels[
                row * picture.width * 3:(row + 1) * picture.width * 3]
        left += picture.width + GAP
    return result


def region_statistics(deltas: list[float], masked: list[bool], width: int, height: int) -> list[str]:
    """Per region of 3.16.3 (scaled to the render): the pixels compared and the share past each threshold."""
    scale = width / ARTBOARD_WIDTH
    lines = []
    for name, left, top, right, bottom in REGIONS:
        x0, y0 = min(width, round(left * scale)), min(height, round(top * scale))
        x1, y1 = min(width, round(right * scale)), min(height, round(bottom * scale))
        compared = 0
        past = [0] * len(THRESHOLDS)
        for y in range(y0, y1):
            for x in range(x0, x1):
                index = y * width + x
                if masked[index]:
                    continue
                compared += 1
                for slot, limit in enumerate(THRESHOLDS):
                    if deltas[index] > limit:
                        past[slot] += 1
        if compared == 0:
            lines.append(f"{name:22s} nothing compared")
            continue
        shares = "  ".join(f">{limit:g} {100.0 * count / compared:5.1f} %" for limit, count in zip(THRESHOLDS, past))
        lines.append(f"{name:22s} {compared:8d} px  {shares}")
    return lines


def triptych(mockup: image, render: image, mask: image | None, title: str, top: float) -> tuple[image, list[str]]:
    """The labelled triptych and its region statistics."""
    scaled = mockup_at(mockup, render.width, render.height, top)
    masked = masked_pixels(mask, render.width, render.height)
    deltas = differences(scaled, render)
    difference = difference_image(render, deltas, masked)
    percent = round(100.0 * render.width / ARTBOARD_WIDTH)
    hatching = "text hatched" if mask is not None else "no text mask"
    panels = [
        labelled(scaled, f"{title}: owner mockup render, {percent} %"),
        labelled(render, f"{title}: kit render, {percent} %"),
        labelled(difference, f"{title}: CIEDE2000, {hatching}; yellow 3, orange 6, red 12, pink 25"),
    ]
    return side_by_side(panels), region_statistics(deltas, masked, render.width, render.height)


# ---------------------------------------------------------------------------------------------------------------
# Command line


def build_one(render_path: pathlib.Path, mockup_path: pathlib.Path, mask_path: pathlib.Path | None,
              out_path: pathlib.Path, title: str, top: float | None) -> list[str]:
    """One triptych; 'top' None takes the mockup's own (mockup_top_of). A mockup too short for its top is reported with
    its path; any other fault (a text mask of another size, a render the reader refuses) with its own words."""
    render = read_image(render_path)
    mockup = read_image(mockup_path)
    mask = read_image(mask_path) if mask_path is not None else None
    try:
        picture, statistics = triptych(mockup, render, mask, title,
                                       mockup_top_of(mockup_path) if top is None else top)
    except MockupTooShort as error:
        raise MockupTooShort(f"{mockup_path}: {error}") from error
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(encode_png(picture))
    return statistics


def build_all(root: pathlib.Path, build_dir: pathlib.Path, out_dir: pathlib.Path) -> list[str]:
    """A triptych per layout reference, of the render and the text mask 'build_dir's last golden run left, a pair of
    the same run so that the hatching lies on the render's text, beside the mockup render the run decoded. A render or
    a mockup render the run did not leave fails, naming the run to make; a missing text mask leaves the difference
    unhatched."""
    references = sorted((root / LAYOUT_REFERENCES).glob("*.jxl"))
    if not references:
        raise ValueError(f"no layout references in {root / LAYOUT_REFERENCES}")
    report = []
    for reference in references:
        variant = reference.stem
        theme_file, _, percent = variant.rpartition("_")
        mockup_name = THEMES.get(theme_file)
        if mockup_name is None or not percent.isdigit():
            raise ValueError(f"{reference}: not a <theme>_<percent>.jxl reference")
        output = build_dir / TEST_OUTPUT_LAYOUT / variant
        render = output / "render.png"
        mask: pathlib.Path | None = output / "text_mask.png"
        mockup = build_dir / TEST_OUTPUT_MOCKUPS / f"{mockup_name}.png"
        for needed in (render, mockup):
            if not needed.is_file():
                raise ValueError(f"{needed} is missing: run the kit goldens in {build_dir} first "
                                 f"(bin/conjure_editor_tests -tc=\"*[kit_visual]*\")")
        if not mask.is_file():
            print(f"kit_triptych: {mask} is missing; no text mask", file=sys.stderr)
            mask = None
        title = f"{theme_file.replace('_', ' ')} {percent} %"
        statistics = build_one(render, mockup, mask, out_dir / f"triptych_{variant}.png", title, None)
        report.append(f"== {title}")
        report.extend(statistics)
    (out_dir / "triptych_stats.txt").write_text("\n".join(report) + "\n", encoding="utf-8")
    return report


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build the widget kit's mockup | kit | difference triptychs for the owner's checkpoints.")
    parser.add_argument("--render", type=pathlib.Path,
                        help="the kit's render (PNG: a golden run's render.png or a failed one's actual.png)")
    parser.add_argument("--mockup", type=pathlib.Path,
                        help="the owner's mockup render (PNG: a golden run's kit_golden/mockup/<theme>.png)")
    parser.add_argument("--text-mask", type=pathlib.Path, help="the render's text_mask.png (optional)")
    parser.add_argument("--out", type=pathlib.Path, help="the triptych to write (PNG)")
    parser.add_argument("--title", default="kit", help="the panels' title (default: kit)")
    parser.add_argument("--mockup-top", type=float, default=None,
                        help=f"artboard pixels above the mockup's menu bar (default: by the mockup's theme, "
                             f"{TITLE_ROWS:g} for most, as --build-dir takes it)")
    parser.add_argument("--build-dir", type=pathlib.Path,
                        help="every layout variant, from the renders, text masks and mockup renders this build's "
                             "last golden run left")
    parser.add_argument("--out-dir", type=pathlib.Path, help="where --build-dir writes its triptychs")
    parser.add_argument("--root", type=pathlib.Path, default=ROOT, help="repository root (default: this checkout)")
    arguments = parser.parse_args(argv)
    try:
        if arguments.build_dir is not None:
            if arguments.out_dir is None:
                parser.error("--build-dir needs --out-dir")
            report = build_all(arguments.root, arguments.build_dir, arguments.out_dir)
        else:
            if arguments.render is None or arguments.mockup is None or arguments.out is None:
                parser.error("give --render, --mockup and --out, or --build-dir and --out-dir")
            report = build_one(arguments.render, arguments.mockup, arguments.text_mask, arguments.out,
                               arguments.title, arguments.mockup_top)
    except (ValueError, OSError) as error:
        print(f"kit_triptych: {error}", file=sys.stderr)
        return 2
    print("\n".join(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
