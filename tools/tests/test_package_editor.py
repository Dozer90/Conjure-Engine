#!/usr/bin/env python3
"""Self-test for the helpers of tools/package_editor.py that need no build.

Asserts that a release tag gives its label only when its version is the project's, that a label CMake would refuse is
refused, that the package name is read from a CPack configuration, that the checksum file has the format CPack writes,
that the layout check names what an unpacked package lacks and every debug Visual C++ runtime it carries (fake
folders, for both platforms), and that unpacking a .zip and a .tar.gz gives their single top folder.
Runs as the CTest entry `build.package_tool`; no third-party test framework is needed.
"""

from __future__ import annotations

import gzip
import hashlib
import importlib.util
import io
import pathlib
import sys
import tarfile
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "package_editor.py"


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


def folder_named(tool) -> None:
    # A file names the temp folder in UTF-8 or UTF-16LE, with either separator and in any case; a file that names
    # another folder, or the folder's parent only, does not.
    with tempfile.TemporaryDirectory() as scratch:
        top = pathlib.Path(scratch)
        folder = pathlib.Path("C:/Users/someone/AppData/Local/Temp")
        (top / "narrow.pdb").write_bytes(b"\x00c:/users/SOMEONE/appdata\\local\\temp\\lnk{1}.tmp\x00" * 2)
        (top / "sub").mkdir()
        (top / "sub" / "wide.pdb").write_bytes("C:\\Users\\someone\\AppData\\Local\\Temp\\x".encode("utf-16-le"))
        (top / "clean.pdb").write_bytes(b"C:\\Users\\someone\\AppData\\Local\\Tmp D:\\build\\dev")
        (top / "parent.pdb").write_bytes(b"C:\\Users\\someone\\AppData\\Local\\")
        findings = tool.folder_findings(top, folder)
        assert findings == ["narrow.pdb: 2 place(s)", "sub/wide.pdb: 1 place(s)"], findings
        # A folder that starts with a separator keeps it: /tmp is found in /var/tmp/x but not in /usr/atmp.
        posix = top / "posix"
        posix.mkdir()
        (posix / "named.o").write_bytes(b"/var/tmp/x")
        (posix / "other.o").write_bytes(b"/usr/atmp")
        findings = tool.folder_findings(posix, pathlib.PurePosixPath("/tmp"))
        assert findings == ["named.o: 1 place(s)"], findings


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
                 "-DCONJURE_TRIM_BUILD_PATHS=OFF -DCONJURE_VERSION_LABEL= -DCONJURE_PACKAGE_PLAYER_BUILD_DIR=")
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


tool_module = load_tool()


def main() -> int:
    cases = [
        ("package_editor - a release tag gives its label only for the project's version", tag_gives_label),
        ("package_editor - the project's version is read from CMakeLists.txt", project_version_read),
        ("package_editor - the package name is read from the CPack configuration", package_name_read),
        ("package_editor - the checksum file has CPack's format", checksum_format),
        ("package_editor - the layout check names what is missing and every debug runtime", layout_checked),
        ("package_editor - a .zip and a .tar.gz unpack into their one top folder", archives_unpacked),
        ("package_editor - a file that names a root is found, past the first batch", path_findings_reported),
        ("package_editor - the dependency sources outside a tree are roots of the path check", dependency_roots_read),
        ("package_editor - the Development tree links with its temporary files in the tree", link_temp_in_tree),
        ("package_editor - a file that names the temp folder is found in either encoding", folder_named),
        ("package_editor - the everyday Development tree is refused unless asked for", everyday_tree_refused),
        ("package_editor - the .tar.gz is rewritten so that no header names an owner", tar_owners_normalized),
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
