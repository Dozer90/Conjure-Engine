#!/usr/bin/env python3
"""Self-test for tools/kit_triptych.py (docs/design/04b_editor_widget_kit.md 3.16.10 item 5).

Exercises the PNG codec (every filter and colour type the reader takes, and what it refuses), the area resampling,
CIELAB and CIEDE2000 against published values, the text mask's growth, the difference's ramp and hatching, the
triptych's composition, the refusal of a JPEG XL file with the PNG to take instead, and both command lines in a
temporary repository whose artboard is 16 pixels wide (a run's render paired with its own text mask and the mockup
render the run decoded, what the run did not leave named, a mockup's top by its theme in both, a render too short for
its top refused with the reason). Runs as the CTest entry `kit.triptych_tool`; no third-party test framework is
needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import math
import pathlib
import struct
import sys
import tempfile
import zlib

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "kit_triptych.py"

failures: list[str] = []


def load_tool():
    specification = importlib.util.spec_from_file_location("kit_triptych", TOOL)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def quiet_main(tool, arguments: list[str]) -> tuple[int, str, str]:
    """Runs the tool's command line with its output captured; argparse's own exit becomes the return code."""
    out = io.StringIO()
    err = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        try:
            code = tool.main(arguments)
        except SystemExit as stop:
            code = int(stop.code) if isinstance(stop.code, int) else 2
    return code, out.getvalue(), err.getvalue()


def expect(condition: bool, message: str) -> None:
    if not condition:
        failures.append(message)


def expect_refused(tool, data: bytes, fragment: str) -> None:
    try:
        tool.decode_png(data)
    except ValueError as error:
        expect(fragment in str(error), f"the refusal should mention {fragment!r}, got {error}")
        return
    failures.append(f"a PNG needing {fragment!r} was decoded")


def chunk(kind: bytes, payload: bytes) -> bytes:
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


def paeth(left: int, up: int, up_left: int) -> int:
    estimate = left + up - up_left
    distances = (abs(estimate - left), abs(estimate - up), abs(estimate - up_left))
    if distances[0] <= distances[1] and distances[0] <= distances[2]:
        return left
    return up if distances[1] <= distances[2] else up_left


def filtered(kind: int, line: bytes, previous: bytes, step: int) -> bytes:
    """One row filtered as a PNG encoder would, written here independently of the tool."""
    out = bytearray()
    for index, value in enumerate(line):
        left = line[index - step] if index >= step else 0
        up = previous[index]
        up_left = previous[index - step] if index >= step else 0
        predictor = (0, left, up, (left + up) >> 1, paeth(left, up, up_left))[kind]
        out.append((value - predictor) & 0xFF)
    return bytes(out)


def png(width: int, height: int, colour: int, rows: list[bytes], kinds: list[int], palette: bytes = b"",
        depth: int = 8, interlace: int = 0) -> bytes:
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[colour]
    raw = bytearray()
    previous = bytes(width * channels)
    for row, kind in zip(rows, kinds):
        raw.append(kind)
        raw += filtered(kind, row, previous, channels)
        previous = row
    header = struct.pack(">IIBBBBB", width, height, depth, colour, 0, 0, interlace)
    body = chunk(b"IHDR", header) + (chunk(b"PLTE", palette) if palette else b"")
    return b"\x89PNG\r\n\x1a\n" + body + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b"")


def test_png(tool) -> None:
    # Every filter, in RGBA, RGB, grey, grey with alpha and palette rows, decodes to the colours written.
    width = 5
    colours = [(index * 37 % 256, index * 91 % 256, index * 13 % 256) for index in range(width * 5)]
    expected = bytes(channel for colour in colours for channel in colour)
    rgba_rows = [bytes(c for colour in colours[row * width:(row + 1) * width] for c in (*colour, 200))
                 for row in range(5)]
    decoded = tool.decode_png(png(width, 5, 6, rgba_rows, [0, 1, 2, 3, 4]))
    expect((decoded.width, decoded.height) == (5, 5), "an RGBA PNG keeps its size")
    expect(bytes(decoded.pixels) == expected, "RGBA rows under every filter decode to their colours, alpha dropped")
    rgb_rows = [bytes(c for colour in colours[row * width:(row + 1) * width] for c in colour) for row in range(5)]
    expect(bytes(tool.decode_png(png(width, 5, 2, rgb_rows, [4, 3, 2, 1, 0])).pixels) == expected,
           "RGB rows under every filter decode")
    grey_rows = [bytes((row * 50 + column * 7) % 256 for column in range(width)) for row in range(3)]
    grey = tool.decode_png(png(width, 3, 0, grey_rows, [1, 4, 3]))
    expect(grey.pixel(2, 1) == (64, 64, 64), f"a grey pixel spreads to RGB, got {grey.pixel(2, 1)}")
    grey_alpha = tool.decode_png(png(2, 1, 4, [bytes((10, 255, 20, 0))], [2]))
    expect(grey_alpha.pixel(1, 0) == (20, 20, 20), "grey with alpha keeps the grey")
    palette = bytes((1, 2, 3, 40, 50, 60))
    indexed = tool.decode_png(png(3, 1, 3, [bytes((1, 0, 1))], [0], palette))
    expect(indexed.pixel(0, 0) == (40, 50, 60) and indexed.pixel(1, 0) == (1, 2, 3), "palette entries are looked up")

    # Pseudo-random rows (a fixed linear congruential sequence) under every filter, so ties in the Paeth predictor
    # and odd sums in the average filter occur: they decode to exactly the bytes written.
    state = 12345
    noise = []
    for _ in range(24 * 16 * 4):
        state = (state * 1103515245 + 12345) % 2147483648
        noise.append((state >> 16) % 4 * 85 if len(noise) % 3 else (state >> 16) % 256)
    noisy_rows = [bytes(noise[row * 24 * 4:(row + 1) * 24 * 4]) for row in range(16)]
    noisy = tool.decode_png(png(24, 16, 6, noisy_rows, [index % 5 for index in range(16)]))
    expected_noise = bytes(value for row in noisy_rows for index, value in enumerate(row) if index % 4 != 3)
    expect(bytes(noisy.pixels) == expected_noise, "pseudo-random RGBA rows under every filter decode exactly")

    # Paeth's tie between up and up-left goes to up: left 255, up 0, up-left 170 give an estimate 85 away from both.
    # (Its tie between left and up only arises where the two are equal.)
    tie = tool.decode_png(png(2, 2, 0, [bytes((170, 0)), bytes((255, 77))], [0, 4]))
    expect(tie.pixel(1, 1) == (77, 77, 77), f"Paeth's tie goes to up: {tie.pixel(1, 1)}")

    # What the tool writes reads back exactly.
    picture = tool.image(7, 4)
    for y in range(4):
        for x in range(7):
            picture.set_pixel(x, y, ((x * 40 + y) % 256, (y * 70 + x * 3) % 256, (x * y * 11) % 256))
    expect(bytes(tool.decode_png(tool.encode_png(picture)).pixels) == bytes(picture.pixels),
           "encode_png round-trips")

    # Refused: not a PNG, a damaged chunk, 16 bits, interlaced, a short image, a palette index past the palette.
    good = png(width, 5, 2, rgb_rows, [0] * 5)
    expect_refused(tool, b"GIF89a", "not a PNG")
    damaged = bytearray(good)
    damaged[40] ^= 0xFF
    expect_refused(tool, bytes(damaged), "CRC")
    expect_refused(tool, png(1, 1, 2, [bytes(3)], [0], depth=16), "8-bit")
    expect_refused(tool, png(1, 1, 2, [bytes(3)], [0], interlace=1), "interlaced")
    expect_refused(tool, png(width, 6, 2, rgb_rows, [0] * 5), "wrong length")
    expect_refused(tool, png(2, 1, 3, [bytes((0, 5))], [0], bytes(3)), "palette index")
    unknown = bytearray(png(1, 1, 2, [bytes(3)], [0]))
    start = unknown.index(b"IDAT")
    length = struct.unpack(">I", unknown[start - 4:start])[0]
    unknown[start - 4:start + 8 + length] = chunk(b"IDAT", zlib.compress(bytes((7, 0, 0, 0))))
    expect_refused(tool, bytes(unknown), "unknown filter")


def test_resampling(tool) -> None:
    # Weights: a span of 1.25 pixels takes 1 and 0.25 of its neighbours, normalised; a span past the edge is cut.
    edge = tool.area_weights(3, 0.0, 1.25, 3)
    expect(edge[2] == [(2, 1.0)], f"a span past the edge averages what lies on it: {edge[2]}")
    weights = tool.area_weights(2, 0.0, 1.25, 3)
    expect([index for index, _ in weights[0]] == [0, 1], f"the first span covers pixels 0 and 1: {weights[0]}")
    expect(math.isclose(weights[0][0][1], 0.8) and math.isclose(weights[0][1][1], 0.2), "1 and 0.25 of 1.25")
    expect(all(math.isclose(sum(weight for _, weight in taps), 1.0) for taps in weights), "weights sum to one")
    try:
        tool.area_weights(1, 5.0, 1.0, 3)
        failures.append("a span past the input was accepted")
    except ValueError:
        pass

    # A 4 x 2 image halved averages each pair; an offset start and an enlargement keep the area's values.
    source = tool.image(4, 2)
    for x in range(4):
        for y in range(2):
            source.set_pixel(x, y, (x * 60, y * 100, 10))
    halved = tool.resample(source, 0.0, 0.0, 2.0, 2, 1)
    expect(halved.pixel(0, 0) == (30, 50, 10) and halved.pixel(1, 0) == (150, 50, 10),
           f"a halving averages: {halved.pixel(0, 0)} {halved.pixel(1, 0)}")
    shifted = tool.resample(source, 1.0, 1.0, 1.0, 2, 1)
    expect(shifted.pixel(0, 0) == (60, 100, 10) and shifted.pixel(1, 0) == (120, 100, 10), "an offset start")
    doubled = tool.resample(source, 0.0, 0.0, 0.5, 8, 4)
    expect(doubled.pixel(3, 3) == (60, 100, 10) and doubled.pixel(0, 0) == (0, 0, 10), "an enlargement")


def test_colour(tool) -> None:
    white = tool.srgb_to_lab((255, 255, 255))
    expect(math.isclose(white[0], 100.0, abs_tol=1e-3) and abs(white[1]) < 1e-2 and abs(white[2]) < 1e-2,
           f"white is L 100: {white}")
    expect(tool.srgb_to_lab((0, 0, 0)) == (0.0, 0.0, 0.0), "black is L 0")
    red = tool.srgb_to_lab((255, 0, 0))
    expect(math.isclose(red[0], 53.24, abs_tol=0.01) and math.isclose(red[1], 80.09, abs_tol=0.02),
           f"sRGB red's Lab: {red}")
    # Pairs from Sharma, Wu and Dalal's CIEDE2000 test data (pairs 1, 7, 13, 17, 25 and 34).
    pairs = (
        ((50.0, 2.6772, -79.7751), (50.0, 0.0, -82.7485), 2.0425),
        ((50.0, 0.0, 0.0), (50.0, -1.0, 2.0), 2.3669),
        ((50.0, 2.49, -0.001), (50.0, -2.49, 0.0009), 7.1792),
        ((50.0, 2.5, 0.0), (73.0, 25.0, -18.0), 27.1492),
        ((60.2574, -34.0099, 36.2677), (60.4626, -34.1751, 39.4387), 1.2644),
        ((6.7747, -0.2908, -2.4247), (5.8714, -0.0985, -2.2286), 0.6377),
    )
    for first, second, expected in pairs:
        measured = tool.ciede2000(first, second)
        expect(math.isclose(measured, expected, abs_tol=1e-4), f"CIEDE2000 {first} {second}: {measured}")
        expect(math.isclose(tool.ciede2000(second, first), expected, abs_tol=1e-4), "CIEDE2000 is symmetric")

    one = tool.image(3, 1)
    two = tool.image(3, 1)
    one.set_pixel(1, 0, (255, 255, 255))
    two.set_pixel(1, 0, (255, 255, 255))
    two.set_pixel(2, 0, (255, 0, 0))
    deltas = tool.differences(one, two)
    expect(deltas[0] == 0.0 and deltas[1] == 0.0 and deltas[2] > 25.0, f"per-pixel differences: {deltas}")
    try:
        tool.differences(one, tool.image(2, 1))
        failures.append("images of two sizes were compared")
    except ValueError:
        pass


def test_composition(tool) -> None:
    # The mask grows 2 pixels across and 1 down from one marked pixel, and must match the render's size.
    mask = tool.image(9, 5)
    mask.set_pixel(4, 2, (255, 255, 255))
    masked = tool.masked_pixels(mask, 9, 5)
    marked = {(index % 9, index // 9) for index, value in enumerate(masked) if value}
    expect(marked == {(x, y) for x in range(2, 7) for y in range(1, 4)}, f"the grown mask: {sorted(marked)}")
    expect(not any(tool.masked_pixels(None, 9, 5)), "no mask masks nothing")
    try:
        tool.masked_pixels(mask, 8, 5)
        failures.append("a mask of another size was taken")
    except ValueError:
        pass

    # The difference: grey under 3, pink from 25, hatched where masked.
    render = tool.image(3, 1)
    render.fill((100, 100, 100))
    difference = tool.difference_image(render, [1.0, 30.0, 30.0], [False, False, True])
    grey = round((0.2126 + 0.7152 + 0.0722) * 100 * 0.3 + 18)
    expect(difference.pixel(0, 0) == (grey, grey, grey), f"an equal pixel is greyed: {difference.pixel(0, 0)}")
    expect(difference.pixel(1, 0) == tool.RAMP[-1][1], f"25 and past is the last colour: {difference.pixel(1, 0)}")
    expect(difference.pixel(2, 0) in (tool.HATCH_LIGHT, tool.HATCH_DARK), "a masked pixel is hatched")

    # Three labelled panels GAP apart, each the render's size under its band; the statistics give each region the
    # share of its pixels past each threshold (one white pixel of the top region's 64).
    saved_regions = tool.REGIONS
    tool.ARTBOARD_WIDTH = 16.0
    tool.REGIONS = (("top", 0, 0, 16, 4), ("bottom", 0, 4, 16, 9))
    try:
        mockup = tool.image(20, 14)
        mockup.fill((30, 32, 38))
        kit = tool.image(16, 9)
        kit.fill((30, 32, 38))
        kit.set_pixel(3, 3, (255, 255, 255))
        picture, statistics = tool.triptych(mockup, kit, None, "Test", 2.0)
        expect((picture.width, picture.height) == (16 * 3 + 2 * tool.GAP, 9 + tool.LABEL_BAND),
               f"the triptych's size: {picture.width} x {picture.height}")
        expect(picture.pixel(16, 20) == tool.GAP_COLOUR, "the panels are GAP apart")
        kit_pixel = picture.pixel(16 + tool.GAP + 3, tool.LABEL_BAND + 3)
        expect(kit_pixel == (255, 255, 255), "the kit's panel is the render")
        expect(len(statistics) == 2, f"a line per region: {statistics}")
        expect(statistics[0].startswith("top") and "64 px" in statistics[0] and ">3   1.6 %" in statistics[0],
               f"the top region: {statistics[0]}")
        expect(">3   0.0 %" in statistics[1] and ">12   0.0 %" in statistics[1], f"the bottom region: {statistics[1]}")
        # The mockup scaled: 1.25 mockup pixels per artboard pixel, starting 'top' artboard pixels down.
        stepped = tool.image(20, 14)
        for y in range(14):
            for x in range(20):
                stepped.set_pixel(x, y, (y * 15, 0, 0))
        scaled = tool.mockup_at(stepped, 16, 9, 2.0)
        # Output row 0 spans mockup rows 2.5 to 3.75: half of row 2 (30) and three quarters of row 3 (45).
        expect(scaled.pixel(0, 0) == (39, 0, 0), f"the mockup starts below its title row: {scaled.pixel(0, 0)}")
    finally:
        tool.ARTBOARD_WIDTH = 1600.0
        tool.REGIONS = saved_regions

    # The label font writes upper case and marks an unknown character.
    band = tool.image(40, 10)
    tool.draw_text(band, 0, 0, "a~", (255, 255, 255), 1)
    expect(band.pixel(0, 1) == (255, 255, 255) and band.pixel(6 + 2, 6) == (255, 255, 255),
           "the font draws A and the unknown mark")


def test_read_image(tool) -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        # A JPEG XL file, bare codestream or container, is refused with the PNG to take instead.
        for name, data in (("codestream.jxl", b"\xff\x0a\xfa\x1f"),
                           ("container.jxl", b"\x00\x00\x00\x0cJXL \r\n\x87\n\x00\x00\x00\x14ftypjxl ")):
            path = root / name
            path.write_bytes(data)
            try:
                tool.read_image(path)
                failures.append(f"{name} was read as an image")
            except ValueError as error:
                expect("JPEG XL" in str(error) and "kit_visual" in str(error) and "kit_golden" in str(error),
                       f"the JPEG XL refusal says what to do: {error}")
        # Anything else that is not a PNG (a WebP among them) is refused as such.
        for name, data in (("notes.txt", b"hello"), ("mockup.webp", b"RIFF\x04\x00\x00\x00WEBPVP8 ")):
            path = root / name
            path.write_bytes(data)
            try:
                tool.read_image(path)
                failures.append(f"{name} was read as an image")
            except ValueError as error:
                expect("not a PNG" in str(error), f"{name}: {error}")
        try:
            tool.read_image(root / "absent.png")
            failures.append("a missing file was read")
        except ValueError as error:
            expect("no such file" in str(error), str(error))
        picture = tool.image(2, 1)
        picture.set_pixel(1, 0, (9, 8, 7))
        (root / "picture.png").write_bytes(tool.encode_png(picture))
        expect(tool.read_image(root / "picture.png").pixel(1, 0) == (9, 8, 7), "a PNG is read")


def test_command_line(tool) -> None:
    # A 16-pixel artboard, its title row 2 pixels (High contrast's 1), so the images stay small.
    tool.ARTBOARD_WIDTH = 16.0
    tool.TITLE_ROWS = 2.0
    tool.MOCKUP_TOP = {"high-contrast": 1.0}
    try:
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            mockup = tool.image(20, 14)
            mockup.fill((30, 32, 38))
            render = tool.image(16, 9)
            render.fill((31, 33, 39))
            text = tool.image(16, 9)
            text.fill((255, 255, 255))
            # The references only name the variants: the tool never reads them.
            references = root / tool.LAYOUT_REFERENCES
            references.mkdir(parents=True)
            (references / "midnight_100.jxl").write_bytes(b"\xff\x0a")
            (references / "high_contrast_100.jxl").write_bytes(b"\xff\x0a")
            # What a golden run leaves: each variant's render and text mask, and the mockup renders decoded.
            build = root / "build" / "debug"
            outputs = build / tool.TEST_OUTPUT_LAYOUT
            mockups = build / tool.TEST_OUTPUT_MOCKUPS
            mockups.mkdir(parents=True)
            (mockups / "midnight.png").write_bytes(tool.encode_png(mockup))
            (mockups / "high-contrast.png").write_bytes(tool.encode_png(mockup))
            for variant in ("midnight_100", "high_contrast_100"):
                (outputs / variant).mkdir(parents=True)
                (outputs / variant / "render.png").write_bytes(tool.encode_png(render))
            # Midnight's run left its text mask, all text: its difference panel is hatched throughout.
            (outputs / "midnight_100" / "text_mask.png").write_bytes(tool.encode_png(text))

            out = root / "out"
            code, printed, warned = quiet_main(tool, ["--root", str(root), "--build-dir", str(build), "--out-dir",
                                                      str(out)])
            expect(code == 0, f"--build-dir succeeds: {warned}")
            for variant in ("midnight_100", "high_contrast_100"):
                written = tool.decode_png((out / f"triptych_{variant}.png").read_bytes())
                expect((written.width, written.height) == (16 * 3 + 2 * tool.GAP, 9 + tool.LABEL_BAND),
                       f"{variant}'s triptych has the triptych's size")
            panel = 2 * (16 + tool.GAP) + 4
            hatched = tool.decode_png((out / "triptych_midnight_100.png").read_bytes())
            expect(hatched.pixel(panel, tool.LABEL_BAND + 4) in (tool.HATCH_LIGHT, tool.HATCH_DARK),
                   "the run's text mask hatches its render's difference")
            warned = warned.replace("\\", "/")
            expect("high_contrast_100/text_mask.png is missing; no text mask" in warned,
                   f"a missing text mask is reported: {warned}")
            unhatched = tool.decode_png((out / "triptych_high_contrast_100.png").read_bytes())
            expect(unhatched.pixel(panel, tool.LABEL_BAND + 4) not in (tool.HATCH_LIGHT, tool.HATCH_DARK),
                   "without a text mask nothing is hatched")
            shown = tool.decode_png((out / "triptych_midnight_100.png").read_bytes())
            expect(shown.pixel(16 + tool.GAP + 4, tool.LABEL_BAND + 4) == (31, 33, 39),
                   "the triptych shows the run's render")
            expect(shown.pixel(4, tool.LABEL_BAND + 4) == (30, 32, 38), "and the mockup render the run decoded")
            stats = (out / "triptych_stats.txt").read_text(encoding="utf-8")
            expect("== midnight 100 %" in stats and "== high contrast 100 %" in stats, f"the report: {stats}")
            expect("== midnight 100 %" in printed, "the report is printed")

            single = root / "single.png"
            code, _, warned = quiet_main(tool, [
                "--render", str(outputs / "midnight_100" / "render.png"), "--mockup", str(mockups / "midnight.png"),
                "--text-mask", str(outputs / "midnight_100" / "text_mask.png"), "--out", str(single),
                "--title", "One"])
            expect(code == 0 and single.is_file(), f"one triptych: {warned}")
            # A reference or a mockup render as the repository keeps it, JPEG XL, is refused with the PNG to take.
            code, _, warned = quiet_main(tool, ["--render", str(references / "midnight_100.jxl"), "--mockup",
                                                str(mockups / "midnight.png"), "--out", str(root / "jxl.png")])
            expect(code == 2 and "JPEG XL" in warned and "kit_golden" in warned, f"a JPEG XL render: {warned}")

            # A mockup named after its theme takes its own top in both modes (the v12 images: --render and --mockup
            # failed on High contrast's render, a row shorter, unless --mockup-top was given, with a message that did
            # not say why). Here its render is 20 x 12, which a 2 px title row leaves too short for 9 rows.
            short = tool.image(20, 12)
            short.fill((30, 32, 38))
            decoded = root / "decoded"
            decoded.mkdir()
            (decoded / "high_contrast.png").write_bytes(tool.encode_png(short))
            (decoded / "other.png").write_bytes(tool.encode_png(short))
            render_hc = str(outputs / "high_contrast_100" / "render.png")
            code, _, warned = quiet_main(tool, ["--render", render_hc, "--mockup", str(decoded / "high_contrast.png"),
                                                "--out", str(root / "hc.png")])
            expect(code == 0 and (root / "hc.png").is_file(), f"High contrast's top by its name: {warned}")
            code, _, warned = quiet_main(tool, ["--render", render_hc, "--mockup", str(decoded / "other.png"),
                                                "--out", str(root / "other.png")])
            expect(code == 2 and "other.png" in warned and "--mockup-top" in warned and "20 x 12" in warned
                   and "high-contrast 1" in warned, f"a render too short says why: {warned}")
            code, _, warned = quiet_main(tool, ["--render", render_hc, "--mockup", str(decoded / "other.png"),
                                                "--out", str(root / "other.png"), "--mockup-top", "1"])
            expect(code == 0, f"--mockup-top still decides: {warned}")
            # A fault that is not the mockup's (a text mask of another size) names no mockup (the review: every
            # ValueError of the triptych was prefixed with the mockup's path, blaming it for the mask).
            (decoded / "wrong_mask.png").write_bytes(tool.encode_png(tool.image(3, 2)))
            code, _, warned = quiet_main(tool, ["--render", render_hc, "--mockup", str(decoded / "high_contrast.png"),
                                                "--text-mask", str(decoded / "wrong_mask.png"),
                                                "--out", str(root / "masked.png")])
            expect(code == 2 and "the text mask is 3 x 2" in warned and "high_contrast.png" not in warned,
                   f"a mask of another size is the mask's fault: {warned}")
            expect(tool.mockup_top_of(pathlib.Path("high-contrast.png")) == 1.0, "a mockup's top by its theme")
            expect(tool.mockup_top_of(pathlib.Path("x/High_Contrast.png")) == 1.0, "another spelling of the theme")
            expect(tool.mockup_top_of(pathlib.Path("midnight.png")) == tool.TITLE_ROWS, "the title row otherwise")
            # --build-dir takes the same: High contrast's short render passes there too.
            (mockups / "high-contrast.png").write_bytes(tool.encode_png(short))
            code, _, warned = quiet_main(tool, ["--root", str(root), "--build-dir", str(build), "--out-dir",
                                                str(out)])
            expect(code == 0, f"--build-dir takes High contrast's top: {warned}")

            # What the run did not leave is named, with the run to make.
            (mockups / "high-contrast.png").unlink()
            code, _, warned = quiet_main(tool, ["--root", str(root), "--build-dir", str(build), "--out-dir",
                                                str(out)])
            expect(code == 2 and "high-contrast.png is missing" in warned.replace("\\", "/")
                   and "kit_visual" in warned, f"a missing mockup render is reported: {warned}")
            (mockups / "high-contrast.png").write_bytes(tool.encode_png(mockup))
            (outputs / "high_contrast_100" / "render.png").unlink()
            code, _, warned = quiet_main(tool, ["--root", str(root), "--build-dir", str(build), "--out-dir",
                                                str(out)])
            expect(code == 2 and "high_contrast_100/render.png is missing" in warned.replace("\\", "/"),
                   f"a missing render is reported: {warned}")
            (outputs / "high_contrast_100" / "render.png").write_bytes(tool.encode_png(render))

            code, _, warned = quiet_main(tool, ["--render", str(single)])
            expect(code == 2, "a partial command line is a usage error")
            code, _, warned = quiet_main(tool, ["--build-dir", str(build)])
            expect(code == 2, "--build-dir without --out-dir is a usage error")
            code, _, warned = quiet_main(tool, ["--render", str(root / "absent.png"), "--mockup", str(single),
                                                "--out", str(root / "x.png")])
            expect(code == 2 and "no such file" in warned, f"a missing render is reported: {warned}")
            (references / "midnight.jxl").write_bytes(b"\xff\x0a")
            code, _, warned = quiet_main(tool, ["--root", str(root), "--build-dir", str(build), "--out-dir",
                                                str(out)])
            expect(code == 2 and "<theme>_<percent>" in warned, f"a stray reference is reported: {warned}")
            empty = root / "empty"
            code, _, warned = quiet_main(tool, ["--root", str(empty), "--build-dir", str(build), "--out-dir",
                                                str(out)])
            expect(code == 2 and "no layout references" in warned, f"no references is reported: {warned}")
    finally:
        tool.ARTBOARD_WIDTH = 1600.0
        tool.TITLE_ROWS = 33.0
        tool.MOCKUP_TOP = {"high-contrast": 32.2}


def main() -> int:
    tool = load_tool()
    test_png(tool)
    test_resampling(tool)
    test_colour(tool)
    test_composition(tool)
    test_read_image(tool)
    test_command_line(tool)
    for failure in failures:
        print(f"FAIL: {failure}", file=sys.stderr)
    if failures:
        return 1
    print("kit_triptych self-test passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
