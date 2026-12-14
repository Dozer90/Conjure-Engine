#!/usr/bin/env python3
"""Self-test for tools/docs_pictures.py, the MkDocs hook that serves .jxl pictures with PNG copies.

djxl is a stand-in, a small script that copies its source, a PPM file named .jxl, to its target (or fails on a
source whose name says so), so the hook's choices are tested without libjxl: which <img> tags it wraps, which files it
leaves out of the site, when it needs djxl, the PNG copy it writes and what it does when a conversion fails. Standard
library only (the hook reaches MkDocs only in its on_* entry points, which the cases avoid where MkDocs would be
needed); runs in CI's Documentation step.
"""

from __future__ import annotations

import os
import pathlib
import stat
import struct
import sys
import tempfile
import textwrap
import types
import unittest
import unittest.mock
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import docs_pictures as pictures  # noqa: E402

FAKE_DJXL = textwrap.dedent("""\
    import pathlib, sys
    source, target = map(pathlib.Path, sys.argv[1:3])
    if "broken" in source.name:
        print("decoding failed: DECODE_FAILED", file=sys.stderr)
        sys.exit(1)
    target.write_bytes(source.read_bytes())
    """)


def ppm(*pixels: tuple[int, int, int]) -> bytes:
    """A one-row PPM of the given pixels."""
    return f"P6\n{len(pixels)} 1\n255\n".encode("ascii") + bytes(channel for pixel in pixels for channel in pixel)


def png_row(path: pathlib.Path) -> tuple[int, int, bytes]:
    """The width, the height and the first row's RGBA bytes of a PNG written by docs_window.write_png."""
    data = path.read_bytes()
    width, height = struct.unpack(">II", data[16:24])
    length = struct.unpack(">I", data[33:37])[0]
    rows = zlib.decompress(data[41:41 + length])
    return width, height, rows[1:1 + width * 4]


def make_djxl(folder: pathlib.Path) -> pathlib.Path:
    script = folder / "fake_djxl.py"
    script.write_text(FAKE_DJXL, encoding="utf-8")
    if os.name == "nt":
        launcher = folder / "djxl.cmd"
        launcher.write_text(f'@"{sys.executable}" -I "{script}" %*\r\n', encoding="utf-8")
    else:
        launcher = folder / "djxl"
        launcher.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{script}" "$@"\n', encoding="utf-8")
        launcher.chmod(launcher.stat().st_mode | stat.S_IXUSR)
    return launcher


class MarkupTests(unittest.TestCase):
    def test_a_jpeg_xl_image_is_offered_with_its_png_copy(self) -> None:
        html = '<p><img alt="The editor" src="images/tour/main-window.jxl" /></p>'
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<p><picture><source srcset="images/tour/main-window.jxl" type="image/jxl">'
            '<img alt="The editor" src="images/tour/main-window.png" /></picture></p>')

    def test_attributes_on_both_sides_of_src_are_kept_and_case_is_ignored(self) -> None:
        html = '<IMG title="t" src="a/B.JXL" width="400">'
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<picture><source srcset="a/B.JXL" type="image/jxl"><IMG title="t" src="a/B.png" width="400"></picture>')

    def test_other_images_and_images_inside_a_picture_are_left_alone(self) -> None:
        html = ('<img src="logo.png"><img src="x.jxl.png"><img src="x.jxlx">'
                '<picture><source srcset="a.avif"><img src="a.jxl#only-dark"></picture>'
                '<img alt="after" src="b.jxl">')
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<img src="logo.png"><img src="x.jxl.png"><img src="x.jxlx">'
            '<picture><source srcset="a.avif"><img src="a.jxl#only-dark"></picture>'
            '<picture><source srcset="b.jxl" type="image/jxl"><img alt="after" src="b.png"></picture>')

    def test_a_query_or_fragment_stays_on_both_and_single_quotes_are_kept(self) -> None:
        html = ('<img alt="dark" src="a.jxl#only-dark"><img alt="light" src="a.jxl#only-light" />'
                "<img src='b.jxl?v=1'><img src='c.jxl'><img src=\"owner's.jxl#only-dark\"><img src='say \"hi\".jxl'>")
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<picture><source srcset="a.jxl#only-dark" type="image/jxl"><img alt="dark" src="a.png#only-dark">'
            '</picture>'
            '<picture><source srcset="a.jxl#only-light" type="image/jxl"><img alt="light" src="a.png#only-light" />'
            '</picture>'
            "<picture><source srcset='b.jxl?v=1' type=\"image/jxl\"><img src='b.png?v=1'></picture>"
            "<picture><source srcset='c.jxl' type=\"image/jxl\"><img src='c.png'></picture>"
            "<picture><source srcset=\"owner's.jxl#only-dark\" type=\"image/jxl\"><img src=\"owner's.png#only-dark\">"
            "</picture>"
            "<picture><source srcset='say \"hi\".jxl' type=\"image/jxl\"><img src='say \"hi\".png'></picture>")
        self.assertEqual(pictures.offer_png_copies('<img src="a.jxl\'>'), '<img src="a.jxl\'>')  # quotes must pair

    def test_any_space_before_src_is_read_and_kept(self) -> None:
        html = '<img\n  src="x.jxl"\n  alt="a"><img alt="b"  src=\'y.jxl\'><img\tsrc="z.jxl">'
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<picture><source srcset="x.jxl" type="image/jxl"><img\n  src="x.png"\n  alt="a"></picture>'
            '<picture><source srcset=\'y.jxl\' type="image/jxl"><img alt="b"  src=\'y.png\'></picture>'
            '<picture><source srcset="z.jxl" type="image/jxl"><img\tsrc="z.png"></picture>')
        self.assertEqual(pictures.shown_pictures(html), ["x.jxl", "y.jxl", "z.jxl"])

    def test_a_src_inside_another_attribute_s_value_is_not_the_image_s(self) -> None:
        html = ('<img alt="Set src=\'icon.jxl\' in the field" src="images/ui/field.jxl">'
                "<img title='a src=\"x.jxl\" here' data-note=plain src='y.jxl'>")
        self.assertEqual(
            pictures.offer_png_copies(html),
            '<picture><source srcset="images/ui/field.jxl" type="image/jxl">'
            '<img alt="Set src=\'icon.jxl\' in the field" src="images/ui/field.png"></picture>'
            "<picture><source srcset='y.jxl' type=\"image/jxl\"><img title='a src=\"x.jxl\" here' data-note=plain "
            "src='y.png'></picture>")
        self.assertEqual(pictures.shown_pictures(html), ["images/ui/field.jxl", "y.jxl"])

    def test_text_without_images_is_unchanged(self) -> None:
        html = "<p>pictures are <code>&lt;img src=\"x.jxl\"&gt;</code></p>"
        self.assertEqual(pictures.offer_png_copies(html), html)


class FileTests(unittest.TestCase):
    def test_only_the_command_files_of_the_picture_folders_are_left_out(self) -> None:
        self.assertTrue(pictures.is_command_file("api/images/tour/commands.json"))
        self.assertTrue(pictures.is_command_file("api/images/guide/first/commands.json"))
        self.assertFalse(pictures.is_command_file("api/images/tour/main-window.jxl"))
        self.assertFalse(pictures.is_command_file("api/commands.json"))
        self.assertFalse(pictures.is_command_file("handbook/images/commands.json"))

    def test_on_files_removes_the_command_files(self) -> None:
        kept = types.SimpleNamespace(src_uri="api/images/tour/main-window.jxl")
        dropped = types.SimpleNamespace(src_uri="api/images/tour/commands.json")
        files = [kept, dropped]
        self.assertEqual(pictures.on_files(files, config=None), [kept])


class ToolTests(unittest.TestCase):
    def setUp(self) -> None:
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name)

    def test_without_djxl_the_copies_are_left_out_unless_the_build_deploys(self) -> None:
        self.assertIsNone(pictures.resolve_tool({}))
        self.assertIsNone(pictures.resolve_tool({pictures.DEPLOY_VARIABLE: "0"}))
        with self.assertRaisesRegex(ValueError, "needs\\s+libjxl's djxl"):
            pictures.resolve_tool({pictures.DEPLOY_VARIABLE: "1"})

    def test_a_folder_without_djxl_is_refused(self) -> None:
        with self.assertRaisesRegex(ValueError, "holds no djxl"):
            pictures.resolve_tool({pictures.TOOL_VARIABLE: str(self.root)})
        tool = self.root / ("djxl.exe" if os.name == "nt" else "djxl")
        tool.write_bytes(b"")
        self.assertEqual(pictures.resolve_tool({pictures.TOOL_VARIABLE: str(self.root),
                                                pictures.DEPLOY_VARIABLE: "1"}), tool)

    def test_every_jpeg_xl_file_of_the_site_gets_its_png_copy(self) -> None:
        site = self.root / "site"
        (site / "api" / "images" / "tour").mkdir(parents=True)
        (site / "api" / "images" / "tour" / "main-window.jxl").write_bytes(ppm((1, 2, 3), (4, 5, 6)))
        (site / "handbook" / "deep").mkdir(parents=True)
        (site / "handbook" / "deep" / "Diagram.JXL").write_bytes(ppm((7, 8, 9)))
        (site / "api" / "logo.png").write_bytes(b"logo")
        converted, failures = pictures.write_png_copies(make_djxl(self.root), site)
        self.assertEqual((converted, failures), (2, []))
        self.assertEqual(png_row(site / "api" / "images" / "tour" / "main-window.png"),
                         (2, 1, bytes([1, 2, 3, 255, 4, 5, 6, 255])))
        self.assertEqual(png_row(site / "handbook" / "deep" / "Diagram.png"), (1, 1, bytes([7, 8, 9, 255])))
        self.assertEqual((site / "api" / "logo.png").read_bytes(), b"logo")
        self.assertEqual(list(site.rglob("*.pam")), [])

    def test_a_failed_conversion_is_reported_with_djxl_s_message(self) -> None:
        site = self.root / "site"
        site.mkdir()
        (site / "good.jxl").write_bytes(ppm((1, 1, 1)))
        (site / "broken.jxl").write_bytes(b"bad")
        (site / "unreadable.jxl").write_bytes(b"P5 not a colour picture")
        converted, failures = pictures.write_png_copies(make_djxl(self.root), site)
        self.assertEqual(converted, 1)
        self.assertEqual(len(failures), 2, failures)
        self.assertIn("broken.jxl: djxl exited with 1: decoding failed: DECODE_FAILED", failures[0])
        self.assertIn("unreadable.jxl: no PNG copy: unreadable.pam is no binary PPM or PAM file", failures[1])
        self.assertFalse((site / "broken.png").exists())
        self.assertEqual(list(site.rglob("*.pam")), [])

    def test_pages_are_rewritten_only_when_copies_will_exist(self) -> None:
        html = '<img alt="x" src="a.jxl">'
        try:
            pictures.BUILD["tool"] = None
            self.assertEqual(pictures.on_post_page(html, page=None, config=None), html)
            pictures.BUILD["tool"] = make_djxl(self.root)
            self.assertIn("<picture>", pictures.on_post_page(html, page=None, config=None))
        finally:
            pictures.BUILD["tool"] = None

    def build(self, pages: list[str], environment: dict[str, str]) -> pathlib.Path:
        """A build without djxl: the site holds design renders no page shows, and each of 'pages' is post-processed;
        returns the site after on_post_build, which plugin_error makes raise RuntimeError."""
        site = self.root / "site"
        (site / "assets" / "mockup").mkdir(parents=True, exist_ok=True)
        for name in ("aurora", "midnight"):
            (site / "assets" / "mockup" / f"{name}.jxl").write_bytes(b"render")
        environment = {pictures.CHECK_VARIABLE: "", pictures.TOOL_VARIABLE: "", pictures.CI_VARIABLE: "",
                       **environment}
        with unittest.mock.patch.dict(os.environ, environment), \
                unittest.mock.patch.object(pictures, "plugin_error", RuntimeError):
            pictures.on_config(None)
            for index, html in enumerate(pages):
                pictures.on_post_page(html, page=types.SimpleNamespace(url=f"page-{index}/"), config=None)
            pictures.on_post_build(config=types.SimpleNamespace(site_dir=str(site)))
        return site

    def tearDown(self) -> None:
        pictures.BUILD.update(tool=None, shown=set())
        self.folder.cleanup()

    def test_pictures_no_page_shows_need_no_copies(self) -> None:
        site = self.build(['<img alt="logo" src="logo.png">', "<p>no picture</p>"], {})
        self.assertEqual(list(site.rglob("*.png")), [])

    def test_a_build_whose_pages_show_pictures_and_no_converter_fails(self) -> None:
        pages = ['<img alt="a" src="images/tour/a.jxl">',
                 '<picture><source srcset="b.jxl" type="image/jxl"><img alt="b" src="images/tour/b.jxl"></picture>',
                 '<img alt="a" src="images/tour/a.jxl">']  # the same picture on another page counts again
        for environment in ({}, {pictures.CHECK_VARIABLE: "0", pictures.CI_VARIABLE: "true"}):
            with self.subTest(environment=environment), \
                    self.assertRaisesRegex(RuntimeError, "the pages show 3 .jxl picture\\(s\\) and there is no djxl"):
                self.build(pages, environment)

    def test_a_check_only_build_in_ci_writes_no_copies(self) -> None:
        site = self.build(['<img alt="a" src="images/tour/a.jxl">'],
                          {pictures.CHECK_VARIABLE: "1", pictures.CI_VARIABLE: "true"})
        self.assertEqual(list(site.rglob("*.png")), [])

    def test_a_check_only_build_outside_ci_is_refused(self) -> None:
        for ci in ("", "false", "1", "True"):
            with self.subTest(ci=ci), self.assertRaisesRegex(ValueError, "honoured only in CI"):
                pictures.resolve_tool({pictures.CHECK_VARIABLE: "1", pictures.CI_VARIABLE: ci})
        self.assertIsNone(pictures.resolve_tool({pictures.CHECK_VARIABLE: "1", pictures.CI_VARIABLE: "true"}))

    def test_a_build_s_shown_pictures_start_empty(self) -> None:
        pictures.BUILD["shown"] = {("old/", "a.jxl")}
        with unittest.mock.patch.dict(os.environ, {pictures.CHECK_VARIABLE: "", pictures.TOOL_VARIABLE: ""}):
            pictures.on_config(None)
        self.assertEqual(pictures.BUILD["shown"], set())

    def test_the_pictures_a_page_shows_are_its_jxl_images(self) -> None:
        html = ('<img alt="a" src="a.jxl"><img src="b.png"><picture><source srcset="c.jxl" type="image/jxl">'
                '<IMG class="x" SRC="c.jxl" /></picture><img src="d.jxl?v=1"><img src="e.jxl#only-dark">'
                "<img src='f.jxl'><img src=\"owner's.jxl?v=2\">")
        self.assertEqual(pictures.shown_pictures(html),
                         ["a.jxl", "c.jxl", "d.jxl?v=1", "e.jxl#only-dark", "f.jxl", "owner's.jxl?v=2"])

    def test_only_a_check_only_build_in_ci_or_one_without_pictures_may_lack_copies(self) -> None:
        ci = {pictures.CHECK_VARIABLE: "1", pictures.CI_VARIABLE: "true"}
        self.assertIsNone(pictures.missing_copies({}, 0))
        self.assertIsNone(pictures.missing_copies(ci, 3))
        for environment in ({}, {pictures.CHECK_VARIABLE: "1"},
                            {pictures.CHECK_VARIABLE: "0", pictures.CI_VARIABLE: "true"},
                            {pictures.CHECK_VARIABLE: "", pictures.CI_VARIABLE: "true"}):
            with self.subTest(environment=environment):
                self.assertIn(f"set {pictures.TOOL_VARIABLE}", pictures.missing_copies(environment, 3))

    def test_a_build_both_deployed_and_only_checked_is_refused(self) -> None:
        for ci in ("", "true"):
            with self.subTest(ci=ci), self.assertRaisesRegex(ValueError, "are both set"):
                pictures.resolve_tool({pictures.DEPLOY_VARIABLE: "1", pictures.CHECK_VARIABLE: "1",
                                       pictures.CI_VARIABLE: ci})


if __name__ == "__main__":
    unittest.main()
