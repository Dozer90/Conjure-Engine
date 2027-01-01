#!/usr/bin/env python3
"""Self-test for the helpers of tools/package_editor.py that need no build.

Asserts that a release tag gives its label only when its version is the project's, that a label CMake would refuse is
refused, that the package name is read from a CPack configuration, that the checksum file has the format CPack writes,
that the layout check names what an unpacked package lacks and every debug Visual C++ runtime it carries (fake
folders, for both platforms), that the subsystem of a PE file is read and the Windows editor is held to a GUI
program with a console twin, and that unpacking a .zip and a .tar.gz gives their single top folder. It also reads
.github/workflows/release.yml, which runs the script: each package job deletes the fixed release folder its copy step
made, never a folder an inherited RELEASE_ROOT names.
Runs as the CTest entry `build.package_tool`; no third-party test framework is needed.
"""

from __future__ import annotations

import contextlib
import gzip
import hashlib
import importlib.util
import io
import json
import pathlib
import re
import shutil
import sys
import tarfile
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "package_editor.py"
RELEASE_WORKFLOW = HERE.parent.parent / ".github" / "workflows" / "release.yml"


def load_tool():
    specification = importlib.util.spec_from_file_location("package_editor", TOOL)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def expect_error(tool, call, fragment: str) -> None:
    try:
        call()
    except tool.PackagingError as error:
        assert fragment in str(error), f"'{fragment}' not in '{error}'"
        return
    raise AssertionError(f"no PackagingError mentioning '{fragment}'")


def tag_gives_label(tool) -> None:
    assert tool.label_from_tag("v0.1.0-preview.1", "0.1.0") == "preview.1"
    assert tool.label_from_tag("v1.2.3-rc.2", "1.2.3") == "rc.2"
    expect_error(tool, lambda: tool.label_from_tag("v0.2.0-preview.1", "0.1.0"), "the project's version is 0.1.0")
    expect_error(tool, lambda: tool.label_from_tag("v0.1.0", "0.1.0"), "is not v0.1.0-<label>")
    expect_error(tool, lambda: tool.label_from_tag("0.1.0-preview.1", "0.1.0"), "is not v0.1.0-<label>")
    expect_error(tool, lambda: tool.label_from_tag("v0.1.0-", "0.1.0"), "letters, digits and dots")
    expect_error(tool, lambda: tool.label_from_tag("v0.1.0-preview-1", "0.1.0"), "letters, digits and dots")


def project_version_read(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        root = pathlib.Path(scratch)
        (root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.28)\nproject(Conjure VERSION 2.5.1 LANGUAGES C CXX)\n", encoding="utf-8")
        assert tool.project_version(root) == "2.5.1"
        (root / "CMakeLists.txt").write_text("project(Other VERSION 1.0.0)\n", encoding="utf-8")
        expect_error(tool, lambda: tool.project_version(root), "names no project(Conjure VERSION")
    # The real file names one.
    assert tool.PROJECT_VERSION_PATTERN.search((HERE.parent.parent / "CMakeLists.txt").read_text(encoding="utf-8"))


def package_name_read(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        tree = pathlib.Path(scratch)
        expect_error(tool, lambda: tool.package_file_name(tree), "has no CPackConfig.cmake")
        (tree / "CPackConfig.cmake").write_text(
            'set(CPACK_PACKAGE_NAME "Conjure")\n'
            'set(CPACK_PACKAGE_FILE_NAME "Conjure-0.1.0-preview.1-windows-x64")\n', encoding="utf-8")
        assert tool.package_file_name(tree) == "Conjure-0.1.0-preview.1-windows-x64"
        (tree / "CPackConfig.cmake").write_text('set(CPACK_PACKAGE_NAME "Conjure")\n', encoding="utf-8")
        expect_error(tool, lambda: tool.package_file_name(tree), "sets no CPACK_PACKAGE_FILE_NAME")


def checksum_format(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        package = pathlib.Path(scratch) / "Conjure-x.zip"
        package.write_bytes(b"conjure")
        checksum = tool.write_checksum(package)
        assert checksum.name == "Conjure-x.zip.sha256", checksum.name
        expected = f"{hashlib.sha256(b'conjure').hexdigest()}  Conjure-x.zip\n"
        assert checksum.read_bytes() == expected.encode("ascii"), checksum.read_bytes()


def make_package(top: pathlib.Path, windows: bool) -> None:
    for entry in tool_module.expected_layout(windows):
        path = top / entry.rstrip("/")
        if entry.endswith("/"):
            path.mkdir(parents=True, exist_ok=True)
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"x")


def layout_checked(tool) -> None:
    for windows in (True, False):
        with tempfile.TemporaryDirectory() as scratch:
            top = pathlib.Path(scratch) / "Conjure"
            make_package(top, windows)
            assert tool.layout_problems(top, windows) == [], tool.layout_problems(top, windows)
            (top / "managed" / "conjure_managed_sdk.json").unlink()
            (top / "managed" / "Conjure.Managed.dll").unlink()
            (top / "player" / "shaders").rmdir()
            problems = tool.layout_problems(top, windows)
            assert problems == [
                "missing managed/conjure_managed_sdk.json",
                "missing managed/Conjure.Managed.dll",
                "missing player/shaders/",
            ], problems
        # The runtime component, its notices, the UI assembly and the engine content are required too.
        with tempfile.TemporaryDirectory() as scratch:
            top = pathlib.Path(scratch) / "Conjure"
            make_package(top, windows)
            component = "conjure_freetype.dll" if windows else "libconjure_freetype.so"
            (top / "player" / component).unlink()
            (top / "player" / "THIRD_PARTY_NOTICES.freetype.txt").unlink()
            (top / component).unlink()
            (top / "managed" / "Conjure.Ui.dll").unlink()
            (top / "engine").rmdir()
            problems = tool.layout_problems(top, windows)
            assert problems == [
                f"missing {component}",
                "missing engine/",
                "missing managed/Conjure.Ui.dll",
                f"missing player/{component}",
                "missing player/THIRD_PARTY_NOTICES.freetype.txt",
            ], problems
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch) / "Conjure"
        make_package(top, True)
        for name in ("vcruntime140d.dll", "player/MSVCP140D_ATOMIC_WAIT.dll", "vcruntime140_1d.dll"):
            (top / name).write_bytes(b"x")
        (top / "msvcp140_2.dll").write_bytes(b"x")
        problems = tool.layout_problems(top, True)
        assert problems == [
            "the debug Visual C++ runtime player/MSVCP140D_ATOMIC_WAIT.dll",
            "the debug Visual C++ runtime vcruntime140_1d.dll",
            "the debug Visual C++ runtime vcruntime140d.dll",
        ], problems


def starter_checked(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch)
        folder = top / "starter"
        ignore = shutil.ignore_patterns(".conjure", "bin", "obj")
        shutil.copytree(tool.ROOT / "editor" / "starter", folder, ignore=ignore)
        assert tool.starter_problems(top) == []
        scene = "templates/game-2d/assets/scenes/main.scene.json"
        meta = "assets/Starter/Pictures/Player.jxl.meta"
        (folder / scene).unlink()
        (folder / meta).write_bytes(b"old")
        (folder / "extra.cs").write_bytes(b"unlisted")
        (top / "player" / "starter").mkdir(parents=True)
        problems = tool.starter_problems(top)
        assert problems == [
            f"changed starter/{meta}",
            f"missing starter/{scene}",
            "unexpected starter/extra.cs",
            "starter content in player/",
        ], problems


def pe_image(subsystem: int, pe32_plus: bool, offset: int = 0x80) -> bytes:
    """The headers of a PE file whose optional header names <subsystem>, as far as pe_subsystem() reads them."""
    image = bytearray(offset + 4 + 20 + 96)
    image[0:2] = b"MZ"
    image[0x3C:0x40] = offset.to_bytes(4, "little")
    image[offset:offset + 4] = b"PE\0\0"
    optional = offset + 4 + 20
    image[optional:optional + 2] = (0x20B if pe32_plus else 0x10B).to_bytes(2, "little")
    image[optional + 68:optional + 70] = subsystem.to_bytes(2, "little")
    return bytes(image)


def subsystems_read(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        folder = pathlib.Path(scratch)
        for pe32_plus in (True, False):
            for subsystem in (tool.PE_SUBSYSTEM_GUI, tool.PE_SUBSYSTEM_CONSOLE):
                path = folder / f"image_{pe32_plus}_{subsystem}.exe"
                path.write_bytes(pe_image(subsystem, pe32_plus, offset=0xF8))
                assert tool.pe_subsystem(path) == subsystem, (pe32_plus, subsystem, tool.pe_subsystem(path))
        (folder / "script.exe").write_bytes(b"#!/bin/sh\n")
        assert tool.pe_subsystem(folder / "script.exe") is None
        broken = bytearray(pe_image(tool.PE_SUBSYSTEM_GUI, True))
        broken[0x80:0x84] = b"NE\0\0"
        (folder / "broken.exe").write_bytes(bytes(broken))
        assert tool.pe_subsystem(folder / "broken.exe") is None
        (folder / "short.exe").write_bytes(pe_image(tool.PE_SUBSYSTEM_GUI, True)[:0x80 + 60])
        assert tool.pe_subsystem(folder / "short.exe") is None

        top = folder / "Conjure"
        top.mkdir()
        (top / "conjure_editor.exe").write_bytes(pe_image(tool.PE_SUBSYSTEM_GUI, True))
        (top / "conjure_editor_cli.exe").write_bytes(pe_image(tool.PE_SUBSYSTEM_CONSOLE, True))
        assert tool.subsystem_problems(top) == [], tool.subsystem_problems(top)
        # The GUI editor built as a console program again (the console window #295 removed), and a twin built as a
        # GUI program, which PowerShell would not wait for.
        (top / "conjure_editor.exe").write_bytes(pe_image(tool.PE_SUBSYSTEM_CONSOLE, True))
        (top / "conjure_editor_cli.exe").write_bytes(pe_image(tool.PE_SUBSYSTEM_GUI, True))
        problems = tool.subsystem_problems(top)
        assert problems == [
            "conjure_editor.exe is not a GUI program (subsystem 3, wanted 2)",
            "conjure_editor_cli.exe is not a console program (subsystem 2, wanted 3)",
        ], problems

    # The twin is part of the Windows layout, and the Linux package has none.
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch) / "Conjure"
        make_package(top, True)
        (top / "conjure_editor_cli.exe").unlink()
        problems = tool.layout_problems(top, True)
        assert problems == ["missing conjure_editor_cli.exe"], problems
    assert not any("conjure_editor_cli" in entry for entry in tool.expected_layout(False)), tool.expected_layout(False)


def archives_unpacked(tool) -> None:
    with tempfile.TemporaryDirectory() as scratch:
        work = pathlib.Path(scratch)
        source = work / "Conjure-0.1.0-dev-linux-x64"
        make_package(source, False)
        zipped = work / "package.zip"
        with zipfile.ZipFile(zipped, "w") as bundle:
            for path in sorted(source.rglob("*")):
                bundle.write(path, path.relative_to(work).as_posix())
        tarred = work / "package.tar.gz"
        with tarfile.open(tarred, "w:gz") as bundle:
            bundle.add(source, arcname=source.name)
        for archive in (zipped, tarred):
            top = tool.unpack(archive, work / f"out_{archive.suffix}")
            assert top.name == source.name, top
            assert tool.layout_problems(top, False) == []
        twice = work / "two.zip"
        with zipfile.ZipFile(twice, "w") as bundle:
            bundle.writestr("a/x.txt", "x")
            bundle.writestr("b/y.txt", "y")
        expect_error(tool, lambda: tool.unpack(twice, work / "out_two"), "unpacks into 2 top folders, not one")


def path_findings_reported(tool) -> None:
    # Every file of an unpacked package is read against the roots; one that names a root is a finding, in any
    # batch of tools/check_distribution_paths.py runs.
    with tempfile.TemporaryDirectory() as scratch:
        work = pathlib.Path(scratch)
        root = work / "checkout"
        root.mkdir()
        top = work / "Conjure"
        make_package(top, True)
        assert tool.build_path_findings(top, [root]) == []
        files = sorted(path for path in top.rglob("*") if path.is_file())
        assert len(files) < tool.PATH_CHECK_BATCH * 3, len(files)
        for index in range(tool.PATH_CHECK_BATCH + 5):
            (top / "shaders" / f"blob_{index:03}.dxil").write_bytes(b"x")
        named = top / "shaders" / f"blob_{tool.PATH_CHECK_BATCH + 4:03}.dxil"
        named.write_bytes(b"\0" + str(root / "engine" / "shaders" / "blit.hlsl").encode("utf-8") + b"\0")
        findings = tool.build_path_findings(top, [root])
        assert len(findings) == 1, findings
        assert named.name in findings[0], findings
        assert "checkout" in findings[0], findings


def dependency_roots_read(tool) -> None:
    # The dependency sources a tree takes from elsewhere are roots of the path check; relative and empty entries,
    # and other FETCHCONTENT_ entries, are not.
    with tempfile.TemporaryDirectory() as scratch:
        tree = pathlib.Path(scratch)
        (tree / "CMakeCache.txt").write_text("\n".join([
            "FETCHCONTENT_SOURCE_DIR_JOLTPHYSICS:PATH=D:/deps/joltphysics-src",
            "FETCHCONTENT_SOURCE_DIR_IMGUI:PATH=/srv/deps/imgui-src",
            "FETCHCONTENT_SOURCE_DIR_GLFW:PATH=",
            "FETCHCONTENT_SOURCE_DIR_YYJSON:PATH=deps/yyjson-src",
            "FETCHCONTENT_BASE_DIR:PATH=E:/fetched",
            "FETCHCONTENT_FULLY_DISCONNECTED:BOOL=ON",
            "//FETCHCONTENT_SOURCE_DIR_NOTE:PATH=C:/comment",
        ]) + "\n", encoding="utf-8")
        roots = tool.dependency_roots(tree)
        assert roots == [pathlib.Path("E:/fetched"), pathlib.Path("/srv/deps/imgui-src"),
                         pathlib.Path("D:/deps/joltphysics-src")], roots
        expect_error(tool, lambda: tool.dependency_roots(tree / "missing"), "no CMakeCache.txt")
        # A value spelled with backslashes is a root on Windows, in CMake's spelling, and none elsewhere.
        with (tree / "CMakeCache.txt").open("a", encoding="utf-8") as cache:
            cache.write("FETCHCONTENT_SOURCE_DIR_LIBJXL:PATH=F:\\cache\\libjxl-src\n")
        windows = tool.WINDOWS
        try:
            tool.WINDOWS = True
            assert [root.as_posix() for root in tool.dependency_roots(tree)][-1] == "F:/cache/libjxl-src"
            tool.WINDOWS = False
            assert "libjxl" not in " ".join(root.as_posix() for root in tool.dependency_roots(tree))
        finally:
            tool.WINDOWS = windows


def machine_traces_found(tool) -> None:
    # The scan finds a machine folder as a prefix, in UTF-8 or UTF-16LE, with either separator and in any case; an
    # account name anywhere, or as a whole path component when it is short; it skips excluded files and never quotes
    # the text it found.
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch)
        folders = [("home folder", pathlib.PureWindowsPath("C:/Users/someone")),
                   ("temp folder", pathlib.PureWindowsPath("C:/Users/someone/AppData/Local/Temp")),
                   ("runner temp folder", pathlib.PurePosixPath("/srv/runner/_temp"))]
        names = ["someone", "ab"]
        (top / "a.pdb").write_bytes(b"\x00c:/users/SOMEONE/appdata\\local\\temp\\lnk{1}.tmp\x00")
        (top / "sub").mkdir()
        (top / "sub" / "b.dll").write_bytes("D:\\work\\Someone-files".encode("utf-16-le"))
        (top / "c.so").write_bytes(b"/home/ab/.cache /srv/runner/_temp/dotnet")
        (top / "d.so").write_bytes(b"tab/cab /ab_x /abc C:\\Users\\other D:\\srv\\runner")
        (top / "skipped.zip").write_bytes(b"someone")
        findings = tool.machine_findings(top, folders, names, ("skipped.zip",))
        assert findings == [
            "a.pdb: home folder at 1 place(s), temp folder at 1 place(s), the account name at 1 place(s)",
            "c.so: runner temp folder at 1 place(s), the account name at 1 place(s)",
            "sub/b.dll: the account name at 1 place(s)",
        ], findings
        assert all("someone" not in line.lower() for line in findings)
        # A file named after the account is listed without its name.
        (top / "someone.txt").write_bytes(b"/home/ab")
        assert "<account>.txt: the account name at 1 place(s)" in tool.machine_findings(top, folders, names)


def folder_prefix_found(tool) -> None:
    # A folder is found as a prefix, in UTF-8 or UTF-16LE, with either separator and in any case, at every place it
    # appears; a file that names another folder, or the folder's parent only, does not name it.
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch)
        folders = [("temp folder", pathlib.PureWindowsPath("C:/Users/someone/AppData/Local/Temp"))]
        (top / "narrow.pdb").write_bytes(b"\x00c:/users/SOMEONE/appdata\\local\\temp\\lnk{1}.tmp\x00" * 2)
        (top / "sub").mkdir()
        wide = "C:\\Users\\someone\\AppData\\Local\\Temp\\x"
        (top / "sub" / "wide.pdb").write_bytes(wide.encode("utf-16-le"))
        (top / "clean.pdb").write_bytes(b"C:\\Users\\someone\\AppData\\Local\\Tmp D:\\build\\dev")
        (top / "parent.pdb").write_bytes(b"C:\\Users\\someone\\AppData\\Local\\")
        findings = tool.machine_findings(top, folders, [])
        assert findings == [
            "narrow.pdb: temp folder at 2 place(s)", "sub/wide.pdb: temp folder at 1 place(s)",
        ], findings
        # A folder that starts with a separator keeps it: /home/ab is found in /var/home/ab/x but not in
        # /usr/xhome/ab. (A shared folder such as /tmp is no machine folder: machine_folders_chosen.)
        posix = top / "posix"
        posix.mkdir()
        (posix / "named.o").write_bytes(b"/var/home/ab/x")
        (posix / "other.o").write_bytes(b"/usr/xhome/ab")
        findings = tool.machine_findings(posix, [("home folder", pathlib.PurePosixPath("/home/ab"))], [])
        assert findings == ["named.o: home folder at 1 place(s)"], findings


def machine_folders_chosen(tool) -> None:
    # The home folder always, also in its 8.3 short spelling; the temp folder only when it lies inside the home folder
    # (a sibling whose name starts with the account's is not inside), since a shared one such as /tmp or
    # C:\Windows\Temp names no one; the runner's temp folder, work folder (the parent of RUNNER_WORKSPACE) and tool
    # cache in an Actions job only. Containment is decided on resolved paths, so a TEMP spelled with short names counts,
    # in its own spelling and its resolved one. real_path and short_path stand in for Path.resolve() and
    # GetShortPathNameW: this short spelling exists on no volume.
    home_variable = "USERPROFILE" if tool.WINDOWS else "HOME"
    runner_variables = ("RUNNER_TEMP", "RUNNER_WORKSPACE", "RUNNER_TOOL_CACHE")
    saved = {name: tool.os.environ.get(name) for name in (home_variable, *runner_variables)}
    saved_temp = tool.tempfile.tempdir
    saved_helpers = (tool.real_path, tool.short_path)
    with tempfile.TemporaryDirectory() as scratch:
        home = pathlib.Path(scratch) / "home" / "someone"
        short_home = pathlib.Path(scratch) / "home" / "SOMEON~1"
        inside = home / "AppData" / "Local" / "Temp"

        def resolve(path: pathlib.Path) -> pathlib.Path:
            return home / path.relative_to(short_home) if path.is_relative_to(short_home) else path

        try:
            tool.real_path = resolve
            tool.short_path = lambda path: None
            tool.os.environ[home_variable] = str(home)
            for name in runner_variables:
                tool.os.environ.pop(name, None)
            tool.tempfile.tempdir = str(inside)
            assert tool.machine_folders() == [("home folder", home), ("temp folder", inside)]
            for shared in (pathlib.Path(scratch) / "tmp", pathlib.Path(scratch) / "home" / "someone2" / "tmp"):
                tool.tempfile.tempdir = str(shared)
                assert tool.machine_folders() == [("home folder", home)], shared
            tool.short_path = lambda path: short_home if path == home else None
            short_temp = short_home / "AppData" / "Local" / "Temp"
            tool.tempfile.tempdir = str(short_temp)
            assert tool.machine_folders() == [
                ("home folder", home), ("home folder", short_home),
                ("temp folder", short_temp), ("temp folder", inside),
            ]
            tool.short_path = lambda path: None
            tool.tempfile.tempdir = str(pathlib.Path(scratch) / "tmp")
            work = pathlib.Path(scratch) / "runner" / "_work"
            tool_cache = pathlib.Path(scratch) / "toolcache"
            tool.os.environ["RUNNER_TEMP"] = str(work / "_temp")
            tool.os.environ["RUNNER_WORKSPACE"] = str(work / "Conjure-Engine")
            tool.os.environ["RUNNER_TOOL_CACHE"] = str(tool_cache)
            assert tool.machine_folders() == [
                ("home folder", home), ("runner temp folder", work / "_temp"),
                ("runner work folder", work), ("runner tool cache", tool_cache),
            ]
        finally:
            tool.real_path, tool.short_path = saved_helpers
            tool.tempfile.tempdir = saved_temp
            for name, value in saved.items():
                if value is None:
                    tool.os.environ.pop(name, None)
                else:
                    tool.os.environ[name] = value


def short_names_resolved(tool) -> None:
    # The helpers machine_folders() uses agree on this machine: a folder's 8.3 short spelling, where the volume keeps
    # one (GetShortPathNameW, Windows only), resolves back to the folder; a name of 8.3 characters or fewer keeps its
    # spelling (its parents may not), and off Windows no path has another spelling.
    with tempfile.TemporaryDirectory() as scratch:
        long_folder = pathlib.Path(scratch) / "a_folder_with_a_long_name"
        long_folder.mkdir()
        (pathlib.Path(scratch) / "short").mkdir()
        kept = tool.short_path(pathlib.Path(scratch) / "short")
        assert kept is None or kept.name == "short", kept
        short = tool.short_path(long_folder)
        if not tool.WINDOWS:
            assert short is None, short
        elif short is not None:
            assert short.name != long_folder.name and "~" in short.name, short.name
            assert tool.real_path(short) == tool.real_path(long_folder), (short, long_folder)


def package_files_read_unpacked(tool) -> None:
    # Every file a release uploads is read as what it holds, never as compressed bytes: a .tar.gz as its tar stream
    # (a member's name and its content), a .zip as its members (not its comment), the installer as its staged folder
    # and the scripts beside it (not the .exe; the build roots' paths in the scripts are no finding, what else they
    # name is), a .sha256 as it is; the symbols zip is left out.
    with tempfile.TemporaryDirectory() as scratch:
        dev = pathlib.Path(scratch) / "dev"
        packages = dev / "packages"
        packages.mkdir(parents=True)
        folders = [("home folder", pathlib.PurePosixPath("/home/ab"))]
        roots = [pathlib.PurePosixPath("/home/ab/checkout")]

        def tar_member(bundle: tarfile.TarFile, name: str, content: bytes) -> None:
            info = tarfile.TarInfo(name)
            info.size = len(content)
            bundle.addfile(info, io.BytesIO(content))

        with tarfile.open(packages / "Conjure-0.1.0-dev-linux-x64.tar.gz", "w:gz") as bundle:
            tar_member(bundle, "Conjure/bin/clean", b"nothing")
            tar_member(bundle, "Conjure/bin/named", b"x /home/ab/.cache y")
        with tarfile.open(packages / "Conjure-0.1.0-dev-linux-x64-header.tar.gz", "w:gz") as bundle:
            # A header names a folder where a link points into it.
            link = tarfile.TarInfo("Conjure/libconjure_shared.so")
            link.type = tarfile.SYMTYPE
            link.linkname = "/home/ab/build/libconjure_shared.so"
            bundle.addfile(link)
        with zipfile.ZipFile(packages / "Conjure-0.1.0-dev-windows-x64.zip", "w", zipfile.ZIP_DEFLATED) as bundle:
            bundle.comment = b"/home/ab in the comment is no file of the package"
            bundle.writestr("Conjure/clean.dll", b"nothing")
            bundle.writestr("Conjure/named.dll", "/home/ab/x".encode("utf-16-le"))
        with zipfile.ZipFile(packages / "Conjure-0.1.0-dev-windows-x64-symbols.zip", "w") as bundle:
            bundle.writestr("named.pdb", b"/home/ab")
        (packages / "Conjure-0.1.0-dev-windows-x64-setup.exe").write_bytes(b"compressed /home/ab")
        (packages / "Conjure-0.1.0-dev-windows-x64.zip.sha256").write_bytes(b"00  /home/ab/x.zip\n")
        skipped = ("Conjure-0.1.0-dev-windows-x64-symbols.zip",)
        expect_error(tool, lambda: tool.package_findings(packages, dev, folders, [], skipped, roots),
                     "NSIS folders, not one")
        nsis = dev / "_CPack_Packages" / "win64" / "NSIS"
        staged = nsis / "Conjure-0.1.0-dev-windows-x64-setup"
        (staged / "player").mkdir(parents=True)
        expect_error(tool, lambda: tool.package_findings(packages, dev, folders, [], skipped, roots),
                     "no project.nsi")
        (staged / "player" / "conjure_runtime.exe").write_bytes(b"/home/ab/x /home/ab/y")
        # The roots are left out on the lines makensis only reads (the rest of the path, or another path, is not);
        # a root on any other line, or in another script, is a finding.
        (nsis / "project.nsi").write_bytes(b'!define INST_DIR "/home/ab/checkout/build/NSIS"\n'
                                           b'  !define MUI_ICON "\\home\\AB\\checkout\\editor\\conjure_editor.ico"\n'
                                           b'outfile "/home/ab/out.exe"\n'
                                           b'WriteRegStr HKCU "Software\\Conjure" "Source" "/home/ab/checkout/x"\n'
                                           b'!define INST_DIRECTORY "/home/ab/checkout/y"\n')
        # NSIS.InstallOptions.ini is no script makensis reads paths from: even a line that looks like one counts.
        (nsis / "NSIS.InstallOptions.ini").write_bytes(b"[Field 1]\nText=/home/ab/checkout/z\n"
                                                       b"OutFile /home/ab/checkout/w\n")
        (nsis / "Conjure-0.1.0-dev-windows-x64-setup.exe").write_bytes(b"compressed /home/ab")
        findings = tool.package_findings(packages, dev, folders, [], skipped, roots)
        assert findings == [
            "Conjure-0.1.0-dev-linux-x64-header.tar.gz (its tar stream): home folder at 1 place(s)",
            "Conjure-0.1.0-dev-linux-x64.tar.gz (its tar stream): home folder at 1 place(s)",
            "Conjure-0.1.0-dev-windows-x64-setup.exe, staged: player/conjure_runtime.exe: home folder at 2 place(s)",
            "Conjure-0.1.0-dev-windows-x64-setup.exe, built by NSIS.InstallOptions.ini: home folder at 2 place(s)",
            "Conjure-0.1.0-dev-windows-x64-setup.exe, built by project.nsi: home folder at 3 place(s)",
            "Conjure-0.1.0-dev-windows-x64.zip: Conjure/named.dll: home folder at 1 place(s)",
            "Conjure-0.1.0-dev-windows-x64.zip.sha256: home folder at 1 place(s)",
        ], findings


def local_symbols_kept_apart(tool) -> None:
    # Clean symbols are zipped into packages/ under the name a release uploads; symbols that name the home folder are
    # refused, unless --local-symbols, which writes them outside packages/ under a name that says so.
    saved_run = tool.run
    with tempfile.TemporaryDirectory() as scratch:
        dev = pathlib.Path(scratch) / "dev"
        packages = dev / "packages"
        packages.mkdir(parents=True)
        (dev / "CMakeCache.txt").write_text("CMAKE_COMMAND:INTERNAL=cmake\n", encoding="utf-8")
        content = {"pdb": b"clean"}

        def install(command, env=None, cwd=None, timeout=0.0):
            prefix = pathlib.Path(command[command.index("--prefix") + 1])
            prefix.mkdir(parents=True, exist_ok=True)
            (prefix / "conjure_editor.pdb").write_bytes(content["pdb"])

        base = "Conjure-0.1.0-dev-windows-x64"
        try:
            tool.run = install
            archive = tool.write_symbols(dev, packages, base, {}, False)
            assert archive == packages / f"{base}-symbols.zip"
            with zipfile.ZipFile(archive) as bundle:
                assert bundle.namelist() == [f"{base}-symbols/conjure_editor.pdb"]
            archive.unlink()
            pathlib.Path(f"{archive}.sha256").unlink()
            content["pdb"] = str(pathlib.Path.home() / "build" / "x.obj").encode("utf-8")
            expect_error(tool, lambda: tool.write_symbols(dev, packages, base, {}, False), "--local-symbols")
            with contextlib.redirect_stdout(io.StringIO()):
                archive = tool.write_symbols(dev, packages, base, {}, True)
            assert archive == dev / "local_symbols" / f"{base}-symbols-LOCAL-ONLY.zip"
            with zipfile.ZipFile(archive) as bundle:
                assert bundle.namelist() == [f"{base}-symbols-LOCAL-ONLY/conjure_editor.pdb"]
            assert sorted(path.name for path in packages.iterdir()) == [], list(packages.iterdir())
        finally:
            tool.run = saved_run


def undo_printed_on_failure(tool) -> None:
    # With --use-everyday-tree the undo command is printed also when a step fails after the tree was chosen.
    saved = (tool.build_tree, sys.argv)
    dist_preset, dev_preset = tool.presets()

    def fail(*arguments, **keywords):
        raise tool.PackagingError("the build failed")

    try:
        tool.build_tree = fail
        sys.argv = ["package_editor.py", "--use-everyday-tree", "--dev-build-dir",
                    str(tool.ROOT / "build" / dev_preset)]
        output = io.StringIO()
        errors = io.StringIO()
        with contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
            result = tool.main()
        assert result == 1, result
        assert "the build failed" in errors.getvalue(), errors.getvalue()
        assert "undo it with: python tools/build.py --preset " + dev_preset in output.getvalue(), output.getvalue()
    finally:
        tool.build_tree, sys.argv = saved


def account_values_read(tool) -> None:
    # The names come from USERNAME and USER at run time, once each and without blanks; redact() hides a name in any
    # case.
    saved = {name: tool.os.environ.get(name) for name in ("USERNAME", "USER")}
    try:
        tool.os.environ["USERNAME"] = "Builder"
        tool.os.environ["USER"] = " Builder "
        assert tool.account_names() == ["Builder"]
        tool.os.environ["USER"] = "other"
        assert tool.account_names() == ["Builder", "other"]
        assert tool.redact("A:/Users/BUILDER/x and builder", ["Builder"]) == "A:/Users/<account>/x and <account>"
    finally:
        for name, value in saved.items():
            if value is None:
                tool.os.environ.pop(name, None)
            else:
                tool.os.environ[name] = value


def link_temp_in_tree(tool) -> None:
    # On Windows the Development tree links with TEMP and TMP in the tree, so its .pdb files name no temp folder of
    # the account; elsewhere the build keeps this environment.
    windows = tool.WINDOWS
    try:
        with tempfile.TemporaryDirectory() as scratch:
            tree = pathlib.Path(scratch) / "dev"
            tool.WINDOWS = True
            env = tool.link_environment(tree)
            assert env is not None
            assert env["TEMP"] == env["TMP"] == str(tree / "link_temp"), env["TEMP"]
            assert (tree / "link_temp").is_dir()
            assert "PATH" in env or "Path" in env
            tool.WINDOWS = False
            assert tool.link_environment(tree) is None
    finally:
        tool.WINDOWS = windows


def everyday_tree_refused(tool) -> None:
    # build/<dev preset> is the everyday tree: refused unless asked for, and the refusal says how to undo it; any
    # other tree is not everyday.
    everyday = tool.ROOT / "build" / "windows-msvc-dev"
    expect_error(tool, lambda: tool.check_everyday_tree(everyday, "windows-msvc-dev", False),
                 "-DCONJURE_TRIM_BUILD_PATHS=OFF -DCONJURE_VERSION_LABEL= -DCONJURE_EXAMPLE_TAG= "
                 "-DCONJURE_PACKAGE_PLAYER_BUILD_DIR=")
    expect_error(tool, lambda: tool.check_everyday_tree(everyday, "windows-msvc-dev", False),
                 "build/package-windows-msvc-dev")
    assert tool.check_everyday_tree(everyday, "windows-msvc-dev", True)
    assert not tool.check_everyday_tree(tool.ROOT / "build" / "package-windows-msvc-dev", "windows-msvc-dev", False)
    assert not tool.check_everyday_tree(tool.ROOT / "build" / "dev", "windows-msvc-dev", False)


def tar_owners_normalized(tool) -> None:
    # CPack's .tar.gz names the account in every header; the rewrite keeps name, type, mode, mtime, link target and
    # content, in order, and names no owner, and the gzip header names no file. The findings never quote a name.
    with tempfile.TemporaryDirectory() as scratch:
        archive = pathlib.Path(scratch) / "Conjure-0.1.0-dev-linux-x64.tar.gz"
        with tarfile.open(archive, "w:gz") as bundle:
            def add(name: str, kind: bytes, mode: int, data: bytes = b"", link: str = "") -> None:
                member = tarfile.TarInfo(name)
                member.type = kind
                member.mode = mode
                member.mtime = 1700000000
                member.uid = 1000
                member.gid = 1000
                member.uname = "someone"
                member.gname = "someone"
                member.linkname = link
                member.size = len(data) if kind == tarfile.REGTYPE else 0
                bundle.addfile(member, io.BytesIO(data) if kind == tarfile.REGTYPE else None)
            add("Conjure", tarfile.DIRTYPE, 0o755)
            add("Conjure/conjure_editor", tarfile.REGTYPE, 0o755, b"editor bytes")
            add("Conjure/libconjure_shared.so", tarfile.SYMTYPE, 0o777, link="libconjure_shared.so.0")
            add("Conjure/" + "n" * 120 + ".txt", tarfile.REGTYPE, 0o644, b"a long name")
        before = tool.tar_owner_findings(archive)
        assert len(before) == 4 and all("someone" not in line for line in before), before
        assert "uid 1000, gid 1000; a user or group name" in before[1], before
        tool.normalize_tar_owners(archive)
        assert tool.tar_owner_findings(archive) == []
        assert not (archive.parent / (archive.name + ".rewrite")).exists()
        raw = archive.read_bytes()
        assert raw[3] & 0x08 == 0, "the gzip header names a file"
        assert b"someone" not in gzip.decompress(raw)
        long_name = "Conjure/" + "n" * 120 + ".txt"
        with tarfile.open(archive, "r:gz") as bundle:
            members = bundle.getmembers()
            names = [member.name for member in members]
            assert names == ["Conjure", "Conjure/conjure_editor", "Conjure/libconjure_shared.so", long_name], names
            assert [member.mode for member in members] == [0o755, 0o755, 0o777, 0o644]
            assert all(member.mtime == 1700000000 for member in members)
            assert members[0].isdir() and members[2].issym() and members[2].linkname == "libconjure_shared.so.0"
            assert bundle.extractfile(members[1]).read() == b"editor bytes"
            assert bundle.extractfile(members[3]).read() == b"a long name"


def account_names_in_tar_streams(tool) -> None:
    # The account name is found anywhere in a tar stream, in a header or in a member's content, also inside a longer
    # word and in either case, as in a URL a .pdb carries. normalize_tar_owners() clears the headers, never a
    # member's content, and a stream that names no one is no finding. The findings never quote the name.
    with tempfile.TemporaryDirectory() as scratch:
        dev = pathlib.Path(scratch) / "dev"
        packages = dev / "packages"
        packages.mkdir(parents=True)
        named = packages / "Conjure-0.1.0-dev-linux-x64.tar.gz"
        clean = packages / "Conjure-0.1.0-dev-linux-x64-clean.tar.gz"
        source_link = b'{"documents":{"/_/*":"https://raw.githubusercontent.com/XRUNNER7x/Conjure/0123/*"}}'

        def write_tar(archive: pathlib.Path, owner: str, members: list[tuple[str, bytes]]) -> None:
            with tarfile.open(archive, "w:gz") as bundle:
                for name, content in members:
                    member = tarfile.TarInfo(name)
                    member.size = len(content)
                    member.uname = owner
                    member.gname = owner
                    bundle.addfile(member, io.BytesIO(content))

        write_tar(named, "runner7", [("Conjure/managed/Conjure.Bootstrap.pdb", source_link),
                                     ("Conjure/managed/Conjure.Managed.pdb", source_link),
                                     ("Conjure/bin/clean", b"nothing")])
        write_tar(clean, "", [("Conjure/bin/clean", b"nothing")])
        names = ["runner7"]
        findings = tool.package_findings(packages, dev, [], names, (), [])
        # Three headers name the owner twice (user and group), and two members' content once each.
        assert findings == ["Conjure-0.1.0-dev-linux-x64.tar.gz (its tar stream): the account name at 8 place(s)"], \
            findings
        tool.normalize_tar_owners(named)
        findings = tool.package_findings(packages, dev, [], names, (), [])
        assert findings == ["Conjure-0.1.0-dev-linux-x64.tar.gz (its tar stream): the account name at 2 place(s)"], \
            findings
        assert all("runner7" not in line.lower() for line in findings), findings


def response_read(tool) -> None:
    # The result of one request among the --out lines, past events and blank lines; a failed or missing response is
    # refused.
    lines = "\n".join([
        '{"event":"log.message","payload":{}}',
        '{"id":1,"ok":true,"result":{"path":"x"}}',
        "",
        '{"id":2,"ok":true,"result":{"engineVersion":"0.1.0-dev","protocolVersion":1}}',
        '{"id":3,"ok":false,"error":{"code":"NOT_AVAILABLE","message":"no"}}',
    ])
    assert tool.response_result(lines, 2)["engineVersion"] == "0.1.0-dev"
    expect_error(tool, lambda: tool.response_result(lines, 3), "NOT_AVAILABLE")
    expect_error(tool, lambda: tool.response_result(lines, 4), "no response to request 4")


def runtime_components_match(tool) -> None:
    """Compare each packaged library and its notice id with the rows the engine actually loads."""
    root = HERE.parent.parent
    header = (root / "engine/src/engine/runtime_components.h").read_text(encoding="utf-8")
    rows = re.findall(r'\{\s*core::runtime_component::(\w+)\s*,\s*"([^"]+)"\s*\}', header)
    count = re.search(r'std::array<runtime_component_row,\s*(\d+)>\s+RUNTIME_COMPONENT_TABLE', header)
    assert count and rows and len(rows) == int(count[1]), "could not read every RUNTIME_COMPONENT_TABLE row"
    expected = sorted((component.lower(), library) for component, library in rows)
    assert sorted(tool.RUNTIME_COMPONENTS) == expected, (tool.RUNTIME_COMPONENTS, expected)

    cmake = (root / "cmake/ConjurePackaging.cmake").read_text(encoding="utf-8")
    targets = re.search(r'set\(conjurePackageRuntimeComponents\s+([^)]+)\)', cmake)
    assert targets, "missing CMake runtime component list"
    libraries = sorted(library for _, library in rows)
    assert sorted(targets[1].split()) == libraries, (targets[1], libraries)


def dynamic_text_checked(tool) -> None:
    # The component's files on each system, and what an export holds wrongly of them in each direction.
    assert tool.component_files("freetype", True) == ["conjure_freetype.dll", "THIRD_PARTY_NOTICES.freetype.txt"]
    assert tool.component_files("freetype", False) == ["libconjure_freetype.so", "THIRD_PARTY_NOTICES.freetype.txt"]
    # The export appends player/'s fragment to the game's THIRD_PARTY_NOTICES.txt byte for byte, so the check looks
    # for the fragment there, not for a file of its own.
    with tempfile.TemporaryDirectory() as scratch:
        player = pathlib.Path(scratch) / "player"
        exported = pathlib.Path(scratch) / "exported"
        player.mkdir()
        exported.mkdir()
        fragment = b"FreeType\r\nPortions of this software are copyright The FreeType Project.\r\n"
        (player / "THIRD_PARTY_NOTICES.freetype.txt").write_bytes(fragment)
        (exported / "THIRD_PARTY_NOTICES.txt").write_bytes(b"Engine notices\r\n")
        assert tool.component_problems(exported, player, "freetype", True, needed=False) == []
        assert tool.component_problems(exported, player, "freetype", True, needed=True) == [
            "missing conjure_freetype.dll", "THIRD_PARTY_NOTICES.txt lacks THIRD_PARTY_NOTICES.freetype.txt"]
        (exported / "conjure_freetype.dll").write_bytes(b"MZ")
        # A separate copy of the fragment, or a fragment that only resembles it, is not the game's notices.
        (exported / "THIRD_PARTY_NOTICES.freetype.txt").write_bytes(fragment)
        (exported / "THIRD_PARTY_NOTICES.txt").write_bytes(b"Engine notices\r\n\r\n" + fragment.replace(b"\r\n", b"\n"))
        assert tool.component_problems(exported, player, "freetype", True, needed=True) == [
            "THIRD_PARTY_NOTICES.txt lacks THIRD_PARTY_NOTICES.freetype.txt"]
        (exported / "THIRD_PARTY_NOTICES.txt").write_bytes(b"Engine notices\r\n\r\n" + fragment)
        assert tool.component_problems(exported, player, "freetype", True, needed=True) == []
        assert tool.component_problems(exported, player, "freetype", True, needed=False) == [
            "unneeded conjure_freetype.dll", "THIRD_PARTY_NOTICES.txt holds THIRD_PARTY_NOTICES.freetype.txt"]

    # The game gets the screen below its assets root and the ui section, and keeps the rest of its SmokeGame.cnjr.
    with tempfile.TemporaryDirectory() as scratch:
        game = pathlib.Path(scratch) / "SmokeGame"
        game.mkdir()
        (game / "SmokeGame.cnjr").write_text(
            json.dumps({"name": "SmokeGame", "assets_root": "content", "ui": {"registry": ""}}), encoding="utf-8")
        tool.add_dynamic_text(game)
        settings = json.loads((game / "SmokeGame.cnjr").read_text(encoding="utf-8"))
        assert settings["name"] == "SmokeGame" and settings["assets_root"] == "content", settings
        assert settings["ui"] == tool.SMOKE_TEXT_SETTINGS, settings["ui"]
        registry = json.loads((game / "content" / "ui" / "game.uiregistry.json").read_text(encoding="utf-8"))
        screen = json.loads((game / "content" / "ui" / "hud.ui.json").read_text(encoding="utf-8"))
        assert settings["ui"]["registry"] == "assets://ui/game.uiregistry.json"
        assert registry["instances"][0]["asset"] == "assets://ui/hud.ui.json", registry

    # The label has no font of its own, so it takes the default family, and that family is the engine's DYNAMIC one:
    # the export needs freetype only while both hold.
    labels = [node for node in screen["root"]["children"] if node["type"] == "label"]
    assert len(labels) == 1 and "font" not in labels[0], labels
    default_font = tool.SMOKE_TEXT_SETTINGS["default_font"]
    assert default_font.startswith("engine://"), default_font
    font = json.loads((HERE.parent.parent / "engine" / "content" / default_font.removeprefix("engine://"))
                      .read_text(encoding="utf-8"))
    assert font["render"]["mode"] == "DYNAMIC", font["render"]


tool_module = load_tool()


def workflow_steps(text: str) -> dict[str, list[str]]:
    """The steps of each job of a workflow, keyed by the job's name, as text without comment lines."""
    jobs: dict[str, list[str]] = {}
    job = None
    for line in text.splitlines():
        if line.lstrip().startswith("#"):
            continue
        header = re.match(r"^  ([A-Za-z0-9_-]+):\s*$", line)
        if header:
            job = header.group(1)
            jobs[job] = []
        elif job is not None and line.startswith("      - "):
            jobs[job].append(line + "\n")
        elif job is not None and jobs[job]:
            jobs[job][-1] += line + "\n"
    return jobs


def release_cleanup_fixed(_tool) -> None:
    """An always() cleanup that read RELEASE_ROOT would delete what the runner's environment names when the copy step
    never ran: each package job's cleanup sets the copy step's path itself and deletes that."""
    jobs = workflow_steps(RELEASE_WORKFLOW.read_text(encoding="utf-8"))
    for job, delete in (("package-windows", 'cmd /c rd /s /q "$root"'), ("package-linux", 'rm -rf "$root"')):
        copy_steps = [step for step in jobs[job] if "name: Copy the checkout to the release folder" in step]
        cleanups = [step for step in jobs[job] if "name: Delete the release folder" in step]
        assert len(copy_steps) == 1 and len(cleanups) == 1, f"{job}: {len(copy_steps)} copy, {len(cleanups)} cleanup"
        root = re.search(r"^\s*(\$root = .+|root=.+)$", copy_steps[0], re.MULTILINE)
        assert root, f"{job}: the copy step sets no root"
        cleanup = cleanups[0]
        assert re.search(rf"^\s*{re.escape(root.group(1))}$", cleanup, re.MULTILINE), f"{job}: another root"
        assert "RELEASE_ROOT" not in cleanup, f"{job}: the cleanup reads RELEASE_ROOT"
        assert delete in cleanup and "if: always()" in cleanup, f"{job}: no always() delete of $root"


def project_file_choice(tool) -> None:
    """Smoke preparation edits just one source project, preserving the leaf and every other file."""
    with tempfile.TemporaryDirectory() as scratch:
        folder = pathlib.Path(scratch)
        chosen = folder / "First Game.CNJR"
        chosen.write_text("{}", encoding="utf-8")
        (folder / "project.json").write_text("untouched", encoding="utf-8")
        assert tool.project_file.require(folder) == chosen
        (folder / "Other.cnjr").write_text("{}", encoding="utf-8")
        assert tool.project_file.find(folder) is None
        try:
            tool.add_dynamic_text(folder)
        except ValueError as error:
            assert ".cnjr" in str(error), error
        else:
            raise AssertionError("Smoke preparation selected a sibling")
        assert chosen.read_text(encoding="utf-8") == "{}"
        assert (folder / "project.json").read_text(encoding="utf-8") == "untouched"
        assert not (folder / "assets").exists()


def project_association(tool) -> None:
    """A double click supplies one file argument even when both paths contain spaces."""
    source = (tool.ROOT / "cmake/packaging/NSIS.template.in").read_text(encoding="utf-8")
    install, uninstall = source.split('Section "Uninstall"')
    command = r'"$INSTDIR\${APP_EXE}" --project "%1"'
    assert r'!define PROJECT_EXT "Software\Classes\.cnjr"' in install
    assert command in install and command in uninstall
    assert r'OpenWithProgids' in install and 'ReadRegStr $1 HKCR ".cnjr"' in install
    assert r'DeleteRegKey SHCTX "${PROJECT_EXT}"' not in uninstall
    assert 'SHChangeNotify' in install and 'SHChangeNotify' in uninstall


def main() -> int:
    cases = [
        ("package_editor - smoke preparation requires one .cnjr file", project_file_choice),
        ("package_editor - the .cnjr association quotes both paths and keeps existing handlers", project_association),
        ("package_editor - a release tag gives its label only for the project's version", tag_gives_label),
        ("package_editor - the project's version is read from CMakeLists.txt", project_version_read),
        ("package_editor - the package name is read from the CPack configuration", package_name_read),
        ("package_editor - the checksum file has CPack's format", checksum_format),
        ("package_editor - the editor alone gets exact starter files and templates", starter_checked),
        ("package_editor - the layout check names what is missing and every debug runtime", layout_checked),
        ("package_editor - a .zip and a .tar.gz unpack into their one top folder", archives_unpacked),
        ("package_editor - the subsystem of a PE file is read, the editor's two executables are held to theirs and "
         "the Windows layout holds the twin", subsystems_read),
        ("package_editor - a file that names a root is found, past the first batch", path_findings_reported),
        ("package_editor - the dependency sources outside a tree are roots of the path check", dependency_roots_read),
        ("package_editor - the Development tree links with its temporary files in the tree", link_temp_in_tree),
        ("package_editor - a file that names a machine folder or the account is found, never quoted",
         machine_traces_found),
        ("package_editor - a folder is found as a prefix at every place, its parent is not", folder_prefix_found),
        ("package_editor - the account names are read at run time and redacted", account_values_read),
        ("package_editor - the machine folders are the home, a temp folder inside it and the runner temp folder",
         machine_folders_chosen),
        ("package_editor - a folder's 8.3 short spelling resolves back to it, on Windows only", short_names_resolved),
        ("package_editor - package files are read as what they hold, never as compressed bytes",
         package_files_read_unpacked),
        ("package_editor - --local-symbols writes its zip outside packages/ under a name that says so",
         local_symbols_kept_apart),
        ("package_editor - --use-everyday-tree prints its undo also when a step fails", undo_printed_on_failure),
        ("package_editor - the everyday Development tree is refused unless asked for", everyday_tree_refused),
        ("package_editor - the .tar.gz is rewritten so that no header names an owner", tar_owners_normalized),
        ("package_editor - the account name in a tar stream is a finding, in a header or a member's content",
         account_names_in_tar_streams),
        ("package_editor - the result of one --exec response is read past events", response_read),
        ("package_editor - the runtime components match the engine and CMake", runtime_components_match),
        ("package_editor - only the smoke export with DYNAMIC text needs the freetype component",
         dynamic_text_checked),
        ("package_editor - release.yml deletes the release folder of its copy step, never RELEASE_ROOT's",
         release_cleanup_fixed),
    ]
    failures: list[str] = []
    for title, case in cases:
        try:
            case(tool_module)
        except (Exception, SystemExit) as failure:
            failures.append(f"{title}: {type(failure).__name__}: {failure}")
            continue
        print(f"ok: {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"build.package_tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
