#!/usr/bin/env python3
"""Builds the downloadable Conjure editor (ticket #101) and checks what it built.

1. Builds the Distribution tree's player (conjure_runtime, conjure_shared, the runtime components, the shaders) and
   the Development tree's editor (conjure_editor and, on Windows, its console twin conjure_editor_cli; the runtime
   components, the engine content, the shaders, the export-flavoured managed SDK), each with tools/build.py and its
   preset: windows-msvc-dist and windows-msvc-dev on Windows, linux-gcc-dist and linux-gcc-dev on Linux. The Development
   tree is configured with CONJURE_TRIM_BUILD_PATHS, so the editor's binaries and shaders name no path of this
   machine (the Distribution player never does), and with CONJURE_VERSION_LABEL, the version the editor shows. On
   Windows it is built with TEMP and TMP in <development tree>/link_temp: the linker records the paths of its
   temporary files in the .pdb files, and the account's own temp folder names the account.
2. Runs cpack in the Development tree (cmake/ConjurePackaging.cmake), which takes the Distribution tree's player
   component as player/: a .zip and an NSIS installer on Windows, a .tar.gz on Linux, each with a .sha256 file, in
   <development tree>/packages. The .tar.gz is rewritten so that no header names the account that ran cpack
   (owner uid and gid 0, no user or group name), and its .sha256 with it.
3. On Windows zips the editor's .pdb files into Conjure-<version>-windows-x64-symbols.zip beside them, after checking
   that none of them names this machine's account (USERNAME or USER, read at run time), its home folder, a temp
   folder inside it or, in a GitHub Actions job, the runner's temp folder, work folder or tool cache; they name the
   build tree by nature, so release.yml builds in a folder outside the runner's work folder. A shared temp folder (/tmp,
   C:\\Windows\\Temp) names no one and is not looked for. A checkout under the home folder names the account, so a
   local run passes --local-symbols, which lists what the symbols name instead of failing and writes them as
   <development tree>/local_symbols/Conjure-<version>-windows-x64-symbols-LOCAL-ONLY.zip, never into packages/.
   Then every file a release uploads is read for the same traces as what it holds, never as compressed bytes, in
   which a short folder turns up by chance: the .tar.gz as its tar stream, the .zip as its members, the installer as
   what cpack built it from (the staged folder, and its scripts; the checkout's and the Development tree's paths on the
   lines of project.nsi that makensis only reads while it compiles, which the installer keeps none of, are left out).
4. Smoke-tests the archive: checks that no .tar.gz header names an owner, unpacks it into a scratch folder, checks
   its layout, runs
   tools/check_distribution_paths.py over every file in it with the checkout, both build trees and the dependency
   sources they take from elsewhere as roots (code sweep F613: no file may name them), reads every file for this
   machine's account and folders as in 3, on Windows checks that conjure_editor.exe is a GUI program and
   conjure_editor_cli.exe a console one (04_editor.md D29: no console window opens beside the editor the shortcuts
   start), asks the unpacked editor for session.hello (its engineVersion must be <version>-<label>; on Windows both
   executables are asked), has the unpacked editor (the console twin on Windows, which a shell waits for) create
   a project and export it with no distribution directory (so the export takes player/ and the prebuilt SDK of
   managed/), and runs the exported game headless for a few frames. That export must hold no freetype component, and
   an export of a copy with one label of DYNAMIC text must hold its library and notices and run too. Then, with the
   runtime taken out of player/, the export must fail, name it and write nothing, while an export that names a
   distribution directory, and one with copyRuntime false, must still succeed. The NSIS installer is not run:
   installing changes the machine's registry.

The version is the project's (CMakeLists.txt) with a pre-release label: --label preview.1 gives 0.1.0-preview.1, and
--tag v0.1.0-preview.1 takes the label from a release tag after checking that its version is the project's. The
default label is "dev".

The trees are build/package-<preset> by default, never the build/<preset> tree tools/build.py builds every day:
packaging leaves CONJURE_TRIM_BUILD_PATHS, CONJURE_VERSION_LABEL and CONJURE_PACKAGE_PLAYER_BUILD_DIR in the
Development tree's cache, and with them an editor that knows no Conjure.Bootstrap project. The script refuses the
everyday Development tree unless --use-everyday-tree is given, and says how to undo it. A fresh build tree fetches
every pinned dependency: the default trees fetch them on their first run and reuse them after.

Examples:
    python tools/package_editor.py --label preview.1
    python tools/package_editor.py --tag v0.1.0-preview.1
    python tools/package_editor.py --skip-build       (packages the default trees an earlier run built)
    python tools/package_editor.py --local-symbols    (a run on a machine whose checkout is under the home folder)
"""

from __future__ import annotations

import argparse
import ctypes
import gzip
import hashlib
import json
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import make_examples  # noqa: E402
import project_file  # noqa: E402

WINDOWS = os.name == "nt"
# The Subsystem values of a Windows executable's optional header: the GUI editor opens no console window, its twin is
# the console program a shell waits for (04_editor.md D29).
PE_SUBSYSTEM_GUI = 2
PE_SUBSYSTEM_CONSOLE = 3
LABEL_PATTERN = re.compile(r"^[0-9A-Za-z.]+$")
PROJECT_VERSION_PATTERN = re.compile(r"project\(\s*Conjure\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)")
PACKAGE_NAME_PATTERN = re.compile(r'^set\(CPACK_PACKAGE_FILE_NAME "([^"]+)"\)$', re.MULTILINE)
PROCESS_TIMEOUT_SECONDS = 600.0
# The .NET host's files of the prebuilt SDK, which an export of a scripted project copies into the game's managed/
# (MANAGED_SDK_FILES in engine/src/engine/export_pipeline.cpp). The install rules take the SDK from the
# CONJURE_MANAGED_OUTPUT_DIR of conjure_managed_sdk_export (cmake/ConjurePackaging.cmake): a change of the managed
# output that leaves any of them, or the manifest, out of the package fails the layout check and the smoke test.
MANAGED_HOST_FILES = ("Conjure.Bootstrap.dll", "Conjure.Bootstrap.runtimeconfig.json", "Conjure.Managed.dll",
                      "Conjure.Ui.dll")
# The optional runtime components (docs/design/19_ui_system.md 12.1.15, the component table of
# engine/src/engine/runtime_components.h): the editor loads each from its own folder, and export step 5 copies one,
# with its THIRD_PARTY_NOTICES.<component>.txt, from player/ into a game whose content needs it.
RUNTIME_COMPONENTS = (("freetype", "conjure_freetype"),)
# The game's licence notices (export_pipeline::NOTICES_FILE_NAME), to which an export appends each component's.
NOTICES_FILE = "THIRD_PARTY_NOTICES.txt"
SMOKE_FRAMES = "5"
# The smoke test's game with DYNAMIC text: a screen whose one label has no font of its own takes the project's default
# family, here the engine's Inter, whose render mode is DYNAMIC (engine/content/fonts/inter/inter.font.json). Its
# export needs the freetype component, which a game that draws no DYNAMIC text does not (12.1.15).
SMOKE_TEXT_FILES = {
    "ui/hud.ui.json": {
        "format": "conjure.ui", "version": 1, "kind": "SCREEN", "nextNodeId": 3, "nextMemberId": 1,
        "contract": {"name": "SmokeHud", "properties": [], "events": []},
        "root": {"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
            {"id": 2, "type": "label", "name": "Score", "text": "Score 120", "size": 24},
        ]},
        "bindings": [], "routes": [],
    },
    "ui/game.uiregistry.json": {
        "format": "conjure.ui_registry", "version": 1,
        "instances": [{"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}],
    },
}
SMOKE_TEXT_SETTINGS = {"registry": "assets://ui/game.uiregistry.json",
                       "default_font": "engine://fonts/inter/inter.font.json"}
# Files per run of tools/check_distribution_paths.py: each is one --binary argument, and a Windows command line holds
# at most 32767 characters.
PATH_CHECK_BATCH = 40
PATH_CHECK_FINDINGS = 1
# The environment variables that name the account this script runs as: USERNAME on Windows, USER on Linux. The names
# are read at run time to look for them in the packages and the symbols. The script writes them into no file and
# shows them redacted in its findings and errors (redact()); the paths it prints, as every build tool's output does,
# still name the account where the checkout lies in the home folder (a local run, a runner whose work folder lies
# there).
ACCOUNT_VARIABLES = ("USERNAME", "USER")
# An account name shorter than this would match the bytes of any large binary as a plain pattern: it is looked for as
# a whole path component instead.
PLAIN_NAME_MINIMUM = 4
# The cache entries that name dependency sources outside a tree, and the spelling of an absolute path in them.
DEPENDENCY_ROOT_PATTERN = re.compile(r"FETCHCONTENT_(BASE_DIR|SOURCE_DIR_.+)$")
ABSOLUTE_PATTERN = re.compile(r"(/|[A-Za-z]:/)")


class PackagingError(Exception):
    """A step that failed; the message names it."""


def project_version(root: pathlib.Path = ROOT) -> str:
    """The VERSION of project(Conjure ...) in <root>/CMakeLists.txt."""
    match = PROJECT_VERSION_PATTERN.search((root / "CMakeLists.txt").read_text(encoding="utf-8"))
    if match is None:
        raise PackagingError(f"{root / 'CMakeLists.txt'} names no project(Conjure VERSION x.y.z)")
    return match.group(1)


def label_from_tag(tag: str, version: str) -> str:
    """The pre-release label of a release tag v<version>-<label>; refuses a tag of another version or without a
    label, and a label CMake would refuse (cmake/ConjurePackaging.cmake)."""
    prefix = f"v{version}-"
    if not tag.startswith(prefix):
        raise PackagingError(f"the tag '{tag}' is not v{version}-<label>: the project's version is {version}")
    label = tag[len(prefix):]
    check_label(label)
    return label


def check_label(label: str) -> None:
    """Refuses a label that is not letters, digits and dots."""
    if not LABEL_PATTERN.match(label):
        raise PackagingError(f"the label '{label}' may hold only letters, digits and dots (preview.1, rc.2)")


def presets() -> tuple[str, str]:
    """The Distribution and Development configure presets of this platform."""
    if WINDOWS:
        return "windows-msvc-dist", "windows-msvc-dev"
    if sys.platform.startswith("linux"):
        return "linux-gcc-dist", "linux-gcc-dev"
    raise PackagingError(f"no editor package is built on {platform.system()} yet")


def undo_command(dev_preset: str, dev_dir: pathlib.Path) -> str:
    """The command that turns a Development tree configured for packaging back into an everyday one."""
    return (f'python tools/build.py --preset {dev_preset} --build-dir "{dev_dir}" --configure-only -- '
            "-DCONJURE_TRIM_BUILD_PATHS=OFF -DCONJURE_VERSION_LABEL= -DCONJURE_EXAMPLE_TAG= "
            "-DCONJURE_PACKAGE_PLAYER_BUILD_DIR=")


def check_everyday_tree(dev_dir: pathlib.Path, dev_preset: str, allowed: bool) -> bool:
    """Whether <dev_dir> is build/<dev_preset>, the tree tools/build.py builds by default. Refuses it, unless
    <allowed>, since packaging configures it for a release (the module docstring says how)."""
    everyday = dev_dir.resolve() == (ROOT / "build" / dev_preset).resolve()
    if everyday and not allowed:
        raise PackagingError(f"{dev_dir} is the everyday {dev_preset} tree, and packaging would leave "
                             "CONJURE_TRIM_BUILD_PATHS=ON and a version label in its cache: leave --dev-build-dir "
                             f"out (the default is build/package-{dev_preset}), or pass --use-everyday-tree and undo "
                             f"it afterwards with: {undo_command(dev_preset, dev_dir)}")
    return everyday


def run(command: list[str], env: dict[str, str] | None = None, cwd: pathlib.Path | None = None,
        timeout: float | None = None) -> subprocess.CompletedProcess:
    """Runs <command>, echoing it, and raises PackagingError when it fails or times out."""
    print("+", " ".join(command), flush=True)
    try:
        result = subprocess.run(command, env=env, cwd=cwd, timeout=timeout, check=False)
    except subprocess.TimeoutExpired as error:
        raise PackagingError(f"'{command[0]}' did not finish within {timeout:.0f} seconds") from error
    if result.returncode != 0:
        raise PackagingError(f"'{' '.join(command)}' exited with {result.returncode}")
    return result


def build_tree(preset: str, build_dir: pathlib.Path, targets: list[str], cmake_args: list[str],
               env: dict[str, str] | None = None) -> None:
    """Configures and builds <targets> of the tree <build_dir> with tools/build.py, in <env> (default: this one)."""
    command = [sys.executable, str(ROOT / "tools" / "build.py"), "--preset", preset, "--build-dir", str(build_dir)]
    for target in targets:
        command += ["--target", target]
    if cmake_args:
        command += ["--", *cmake_args]
    run(command, env=env)


def link_environment(dev_dir: pathlib.Path) -> dict[str, str] | None:
    """The environment the Development tree is built in. The MSVC linker writes temporary files (lnk{GUID}.tmp) into
    TEMP and records their paths in the .pdb files the symbols download carries, and the user's own temp folder names
    the account: on Windows TEMP and TMP point into the tree (<dev_dir>/link_temp). Elsewhere None, this
    environment."""
    if not WINDOWS:
        return None
    folder = dev_dir / "link_temp"
    folder.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env["TEMP"] = str(folder)
    env["TMP"] = str(folder)
    return env


def cache_value(build_dir: pathlib.Path, name: str) -> str:
    """The value of the cache entry <name> of the configured tree <build_dir>."""
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        raise PackagingError(f"{build_dir} is not a configured build directory (no CMakeCache.txt)")
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        key, separator, value = line.partition("=")
        if separator and key.split(":", 1)[0] == name:
            return value
    raise PackagingError(f"{cache} has no {name}")


def dependency_roots(build_dir: pathlib.Path) -> list[pathlib.Path]:
    """The dependency sources the configured tree <build_dir> takes from outside itself: its FETCHCONTENT_BASE_DIR and
    every FETCHCONTENT_SOURCE_DIR_<NAME>, absolute and not empty (cmake/ConjureDistributionPaths.cmake trims them too),
    in the order of their names. On Windows a value spelled with backslashes (as a first configure keeps one given
    on the command line) counts in CMake's spelling, as that file reads it; elsewhere a backslash is a name's
    character."""
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        raise PackagingError(f"{build_dir} is not a configured build directory (no CMakeCache.txt)")
    entries = {}
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        key, separator, value = line.partition("=")
        name = key.split(":", 1)[0]
        if WINDOWS:
            value = value.replace("\\", "/")
        if separator and DEPENDENCY_ROOT_PATTERN.match(name) and ABSOLUTE_PATTERN.match(value):
            entries[name] = pathlib.Path(value)
    return [entries[name] for name in sorted(entries)]


def tool_environment() -> dict[str, str]:
    """The environment cpack and cmake --install run in: on Windows the MSVC one, whose dumpbin reads the imports of
    the installed binaries."""
    if not WINDOWS:
        return dict(os.environ)
    import build  # noqa: E402  (tools/build.py, the build driver)
    return build.msvc_environment()


def package_file_name(dev_dir: pathlib.Path) -> str:
    """CPACK_PACKAGE_FILE_NAME of the Development tree's CPack configuration (Conjure-<version>-<platform>-<arch>)."""
    config = dev_dir / "CPackConfig.cmake"
    if not config.is_file():
        raise PackagingError(f"{dev_dir} has no CPackConfig.cmake: its configure did not reach the packaging rules")
    match = PACKAGE_NAME_PATTERN.search(config.read_text(encoding="utf-8"))
    if match is None:
        raise PackagingError(f"{config} sets no CPACK_PACKAGE_FILE_NAME")
    return match.group(1)


def write_checksum(path: pathlib.Path) -> pathlib.Path:
    """Writes <path>.sha256 as CPack does ("<hex>  <file name>") and returns its path."""
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    checksum = path.with_name(path.name + ".sha256")
    checksum.write_text(f"{digest.hexdigest()}  {path.name}\n", encoding="utf-8", newline="\n")
    return checksum


def normalize_tar_owners(archive: pathlib.Path) -> None:
    """Rewrites the .tar.gz <archive> so that no member names an owner: uid and gid 0, no user or group name. CPack's
    archive generator writes the account that ran it into every header (policy CMP0206 OLD). Each member keeps its
    name, type, mode, mtime, link target and content, in order; the gzip header names no file and no time."""
    rewritten = archive.with_name(archive.name + ".rewrite")
    with tarfile.open(archive, "r:gz") as source, rewritten.open("wb") as stream:
        with gzip.GzipFile(filename="", mode="wb", fileobj=stream, mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode="w", format=tarfile.PAX_FORMAT) as target:
                for member in source:
                    clean = tarfile.TarInfo(member.name)
                    clean.type = member.type
                    clean.mode = member.mode
                    clean.mtime = member.mtime
                    clean.linkname = member.linkname
                    clean.devmajor = member.devmajor
                    clean.devminor = member.devminor
                    clean.uid = 0
                    clean.gid = 0
                    clean.uname = ""
                    clean.gname = ""
                    content = None
                    if member.isreg():
                        clean.size = member.size
                        content = source.extractfile(member)
                    target.addfile(clean, content)
    os.replace(rewritten, archive)


def tar_owner_findings(archive: pathlib.Path) -> list[str]:
    """The members of the .tar.gz <archive> whose header names an owner: a uid or gid other than 0, or a user or
    group name other than none or root. The lines never quote a name, which may be the account's."""
    findings = []
    with tarfile.open(archive, "r:gz") as bundle:
        for member in bundle:
            owners = []
            if member.uid != 0 or member.gid != 0:
                owners.append(f"uid {member.uid}, gid {member.gid}")
            if member.uname not in ("", "root") or member.gname not in ("", "root"):
                owners.append("a user or group name")
            if owners:
                findings.append(f"{member.name}: " + "; ".join(owners))
    return findings


def local_symbols_folder(dev_dir: pathlib.Path) -> pathlib.Path:
    """The folder of the symbols zip --local-symbols writes: outside packages/, which holds what a release uploads."""
    return dev_dir / "local_symbols"


def write_symbols(dev_dir: pathlib.Path, packages: pathlib.Path, base_name: str, env: dict[str, str],
                  local: bool) -> pathlib.Path:
    """Installs the symbols component of the Development tree and zips it as <packages>/<base_name>-symbols.zip,
    after checking that no .pdb file names this machine's account or one of its folders (machine_folders(),
    machine_findings()). Such symbols are refused, unless <local> (--local-symbols): then the zip is for this machine
    only, its findings are listed, and it is <base_name>-symbols-LOCAL-ONLY.zip in local_symbols_folder(), never in
    <packages> under the name a release uploads. Returns the zip's path."""
    cmake = cache_value(dev_dir, "CMAKE_COMMAND")
    archive = packages / f"{base_name}-symbols.zip"
    if local:
        folder = local_symbols_folder(dev_dir)
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir(parents=True)
        archive = folder / f"{base_name}-symbols-LOCAL-ONLY.zip"
    with tempfile.TemporaryDirectory(prefix="conjure_symbols_", dir=scratch_parent(dev_dir)) as scratch:
        staging = pathlib.Path(scratch) / "symbols"
        run([cmake, "--install", str(dev_dir), "--component", "symbols", "--prefix", str(staging)], env=env)
        files = sorted(path for path in staging.rglob("*") if path.is_file())
        if not files:
            raise PackagingError("the symbols component installed no file: the tree wrote no .pdb files")
        # The .pdb files name the build tree by nature (in a release, the release folder outside the runner's work
        # folder), but never this machine's account or its own folders.
        findings = machine_findings(staging, machine_folders(), account_names())
        if findings:
            report = "\n".join(findings)
            if not local:
                raise PackagingError(
                    f"the symbols of {dev_dir} name this machine's account or one of its folders, so they cannot be "
                    "published. A build tree under the home folder names the account: pass --local-symbols for a "
                    "zip that stays on this machine. A temp folder means the binaries were linked outside this "
                    "script: delete conjure_editor, conjure_editor_cli, conjure_shared and conjure_freetype from its "
                    "bin/ and run it without --skip-build, which links them with TEMP in the tree.\n" + report
                )
            print("package_editor: the symbols zip is for this machine only (--local-symbols), and names:\n" + report,
                  flush=True)
        top = archive.name[:-len(".zip")]
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED) as bundle:
            for path in files:
                bundle.write(path, f"{top}/{path.relative_to(staging).as_posix()}")
    write_checksum(archive)
    return archive


def component_files(component: str, windows: bool) -> list[str]:
    """The library and the notices fragment of the runtime component <component>, as player/ and an export that needs
    it hold them."""
    library = dict(RUNTIME_COMPONENTS)[component]
    return [f"{library}.dll" if windows else f"lib{library}.so", f"THIRD_PARTY_NOTICES.{component}.txt"]


def component_problems(exported: pathlib.Path, player: pathlib.Path, component: str, windows: bool,
                       needed: bool) -> list[str]:
    """What the game exported from <player> to <exported> holds wrongly of the runtime component <component>: its
    library, and its notices, which the export appends to the game's THIRD_PARTY_NOTICES.txt byte for byte
    (append_notices_fragment in engine/src/engine/export_pipeline.cpp). Each the game lacks when it is <needed>, each
    it holds when it is not."""
    library, fragment_name = component_files(component, windows)
    fragment = (player / fragment_name).read_bytes()
    notices_file = exported / NOTICES_FILE
    has_notices = bool(fragment.strip()) and notices_file.is_file() and fragment in notices_file.read_bytes()
    problems = []
    if needed:
        problems += [] if (exported / library).is_file() else [f"missing {library}"]
        problems += [] if has_notices else [f"{NOTICES_FILE} lacks {fragment_name}"]
    else:
        problems += [f"unneeded {library}"] if (exported / library).exists() else []
        problems += [f"{NOTICES_FILE} holds {fragment_name}"] if has_notices else []
    return problems


def add_dynamic_text(game: pathlib.Path) -> None:
    """Gives the project at <game> the smoke test's screen with DYNAMIC text: SMOKE_TEXT_FILES below its assets root and
    SMOKE_TEXT_SETTINGS as the "ui" section of its source project."""
    settings_file = project_file.require(game)
    settings = json.loads(settings_file.read_text(encoding="utf-8"))
    assets = game / settings.get("assets_root", "assets")
    for relative, document in SMOKE_TEXT_FILES.items():
        (assets / relative).parent.mkdir(parents=True, exist_ok=True)
        (assets / relative).write_text(json.dumps(document, indent=4) + "\n", encoding="utf-8")
    settings["ui"] = dict(SMOKE_TEXT_SETTINGS)
    settings_file.write_text(json.dumps(settings, indent=4) + "\n", encoding="utf-8")


def expected_layout(windows: bool) -> list[str]:
    """The files and folders every editor package holds, relative to its top folder."""
    executable = ".exe" if windows else ""
    shared = "conjure_shared.dll" if windows else "libconjure_shared.so"
    components = []
    for component, _ in RUNTIME_COMPONENTS:
        components += component_files(component, windows)
    layout = [
        f"conjure_editor{executable}", *(["conjure_editor_cli.exe"] if windows else []), shared, *components,
        "THIRD_PARTY_NOTICES.txt", "LICENSE", "NOTICE", "fonts/", "engine/", "shaders/",
        "managed/conjure_managed_sdk.json", *(f"managed/{name}" for name in MANAGED_HOST_FILES),
        f"player/conjure_runtime{executable}", f"player/{shared}", *(f"player/{name}" for name in components),
        "player/THIRD_PARTY_NOTICES.txt", "player/shaders/",
    ]
    if windows:
        layout += ["nethost.dll", "vcruntime140.dll", "player/nethost.dll", "player/vcruntime140.dll"]
    return layout


def starter_problems(top: pathlib.Path) -> list[str]:
    """Compare the editor's complete starter tree with the release checkout, including its two template projects."""
    source = ROOT / "editor" / "starter"
    catalogue = json.loads((source / "catalogue.json").read_bytes())
    files = {"README.md", "catalogue.json"}
    for pack in catalogue["packs"]:
        for item in pack["items"]:
            files.update(item["files"])
    for game in catalogue["templates"]:
        files.update(f"templates/{game['id']}/{path}" for path in game["files"])
    problems = []
    folder = top / "starter"
    for path in sorted(files):
        if not (folder / path).is_file():
            problems.append(f"missing starter/{path}")
        elif (folder / path).read_bytes() != (source / path).read_bytes():
            problems.append(f"changed starter/{path}")
    for path in sorted(folder.rglob("*")):
        if path.is_file() and path.relative_to(folder).as_posix() not in files:
            problems.append(f"unexpected {path.relative_to(top).as_posix()}")
    if (top / "player" / "starter").exists():
        problems.append("starter content in player/")
    return problems


def pe_subsystem(path: pathlib.Path) -> int | None:
    """The Subsystem field of the Windows executable <path> (PE_SUBSYSTEM_GUI, PE_SUBSYSTEM_CONSOLE, ...): the u16 at
    offset 68 of the optional header, which follows the PE signature and the 20-byte file header, in PE32 and PE32+
    alike. None when <path> is no PE file."""
    with path.open("rb") as stream:
        dos = stream.read(64)
        if len(dos) < 64 or dos[:2] != b"MZ":
            return None
        stream.seek(int.from_bytes(dos[0x3C:0x40], "little"))
        header = stream.read(4 + 20 + 70)
    if len(header) < 94 or header[:4] != b"PE\0\0":
        return None
    return int.from_bytes(header[92:94], "little")


def subsystem_problems(top: pathlib.Path) -> list[str]:
    """What is wrong with the subsystems of the Windows editor package <top>: conjure_editor.exe must be a GUI
    program and conjure_editor_cli.exe a console one (04_editor.md D29)."""
    problems = []
    for name, wanted, kind in (("conjure_editor.exe", PE_SUBSYSTEM_GUI, "a GUI program"),
                               ("conjure_editor_cli.exe", PE_SUBSYSTEM_CONSOLE, "a console program")):
        found = pe_subsystem(top / name)
        if found != wanted:
            problems.append(f"{name} is not {kind} (subsystem {found}, wanted {wanted})")
    return problems


def layout_problems(top: pathlib.Path, windows: bool) -> list[str]:
    """What the unpacked package <top> lacks, and any debug Visual C++ runtime it carries (never redistributable)."""
    problems = []
    for entry in expected_layout(windows):
        path = top / entry.rstrip("/")
        present = path.is_dir() if entry.endswith("/") else path.is_file()
        if not present:
            problems.append(f"missing {entry}")
    debug_runtime = re.compile(r"^(vcruntime140|msvcp140)(d.*|.*d)\.dll$", re.IGNORECASE)
    for path in sorted(top.rglob("*.dll")):
        if debug_runtime.match(path.name):
            problems.append(f"the debug Visual C++ runtime {path.relative_to(top).as_posix()}")
    return problems


def build_path_findings(top: pathlib.Path, roots: list[pathlib.Path]) -> list[str]:
    """What tools/check_distribution_paths.py finds of <roots> (the checkout and the build trees) in every file of the
    unpacked package <top>: one line per string found, empty when no file names a root."""
    files = sorted(path for path in top.rglob("*") if path.is_file())
    findings = []
    for start in range(0, len(files), PATH_CHECK_BATCH):
        command = [sys.executable, "-I", str(ROOT / "tools" / "check_distribution_paths.py")]
        for root in roots:
            command += ["--root", str(root)]
        for path in files[start:start + PATH_CHECK_BATCH]:
            command += ["--binary", str(path)]
        try:
            result = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace",
                                    timeout=PROCESS_TIMEOUT_SECONDS, check=False)
        except subprocess.TimeoutExpired as error:
            raise PackagingError("tools/check_distribution_paths.py did not finish within "
                                 f"{PROCESS_TIMEOUT_SECONDS:.0f} seconds") from error
        if result.returncode == PATH_CHECK_FINDINGS:
            # The tool's own lines start with its name; each finding is indented under its file's line.
            findings += [line.strip() for line in result.stdout.splitlines() if line.startswith((" ", "\t"))]
            if not findings:
                raise PackagingError(f"tools/check_distribution_paths.py reported findings it did not list: "
                                     f"{result.stdout.strip()}")
        elif result.returncode != 0:
            raise PackagingError(f"tools/check_distribution_paths.py exited with {result.returncode}: "
                                 f"{(result.stderr or result.stdout).strip()}")
    return findings


def account_names() -> list[str]:
    """The names of the account this script runs as, read from ACCOUNT_VARIABLES at run time. They are looked for,
    written into no file, and shown redacted in findings and errors (redact())."""
    values = (os.environ.get(variable, "").strip() for variable in ACCOUNT_VARIABLES)
    return sorted({value for value in values if value})


def real_path(path: pathlib.Path) -> pathlib.Path:
    """<path> with its links followed and, on Windows, its 8.3 short names spelled out (Path.resolve())."""
    return path.resolve()


def short_path(path: pathlib.Path) -> pathlib.Path | None:
    """The 8.3 short spelling of the existing <path> on Windows (GetShortPathNameW), or None elsewhere, where the
    volume keeps no short names, or where it is spelled the same."""
    if not WINDOWS:
        return None
    function = ctypes.WinDLL("kernel32", use_last_error=True).GetShortPathNameW
    function.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32]
    function.restype = ctypes.c_uint32
    size = function(str(path), None, 0)
    if size == 0:
        return None
    buffer = ctypes.create_unicode_buffer(size)
    if function(str(path), buffer, size) == 0:
        return None
    short = pathlib.Path(buffer.value)
    return None if str(short).lower() == str(path).lower() else short


def machine_folders() -> list[tuple[str, pathlib.Path]]:
    """This machine's folders that no package and no symbols zip may name, each with what it is: the home folder, also
    in its 8.3 short spelling on Windows (C:\\Users\\ABCDEF~1), the temp folder when it lies inside the home folder
    (as a Windows account's does), in its own spelling and its resolved one, and in a GitHub Actions job the runner's
    temp folder (RUNNER_TEMP), its work folder (the parent of RUNNER_WORKSPACE, which holds every workspace, _temp,
    _tool and _actions) and its tool cache (RUNNER_TOOL_CACHE, which may lie elsewhere): release.yml builds in a folder
    outside them, so a package or symbol that names one fails the job. Whether the temp folder lies inside the home
    folder is decided on the resolved paths, so a TEMP spelled with short names still counts. A shared temp folder
    such as /tmp, /var/tmp or C:\\Windows\\Temp names no one, and a name as short as /tmp turns up in large files by
    chance."""
    home = pathlib.Path.home()
    folders = [("home folder", home)]
    short_home = short_path(home)
    if short_home is not None:
        folders.append(("home folder", short_home))
    temp = pathlib.Path(tempfile.gettempdir())
    resolved_temp = real_path(temp)
    if resolved_temp.is_relative_to(real_path(home)):
        folders.append(("temp folder", temp))
        if str(resolved_temp).lower() != str(temp).lower():
            folders.append(("temp folder", resolved_temp))
    runner_temp = os.environ.get("RUNNER_TEMP", "")
    if runner_temp:
        folders.append(("runner temp folder", pathlib.Path(runner_temp)))
    runner_workspace = os.environ.get("RUNNER_WORKSPACE", "")
    if runner_workspace:
        folders.append(("runner work folder", pathlib.Path(runner_workspace).parent))
    tool_cache = os.environ.get("RUNNER_TOOL_CACHE", "")
    if tool_cache:
        folders.append(("runner tool cache", pathlib.Path(tool_cache)))
    return folders


def redact(text: str, names: list[str]) -> str:
    """<text> with every account name in <names> replaced by <account>, ASCII letters in either case."""
    for name in names:
        text = re.compile(re.escape(name), re.IGNORECASE).sub("<account>", text)
    return text


def encoded_patterns(parts: list[str], leading: bool, whole: bool) -> list[re.Pattern[bytes]]:
    """The patterns of the path components <parts> in UTF-8 and UTF-16LE: joined by '/' or '\\', ASCII letters in
    either case, as Windows compares paths. With <leading> a separator comes first; with <whole> the last part must
    end its component (no letter, digit, '.', '_' or '-' follows)."""
    patterns = []
    for encoding in ("utf-8", "utf-16-le"):
        separator = b"(?:" + re.escape("\\".encode(encoding)) + b"|" + re.escape("/".encode(encoding)) + b")+"
        body = separator.join(re.escape(part.encode(encoding)) for part in parts)
        if leading:
            body = separator + body
        if whole:
            body += b"(?![A-Za-z0-9._-]" + (b"\x00" if encoding == "utf-16-le" else b"") + b")"
        patterns.append(re.compile(body, re.IGNORECASE))
    return patterns


TraceGroups = list[tuple[str, list[re.Pattern[bytes]]]]


def trace_groups(folders: list[tuple[str, pathlib.PurePath]], names: list[str]) -> TraceGroups:
    """The patterns of <folders> and of the account <names>, each group with what it names. A folder is found as a
    prefix (a sibling whose name starts with its last component counts too: the scan errs on the side of a finding);
    a name of PLAIN_NAME_MINIMUM characters or more anywhere, a shorter one as a whole path component."""
    groups = []
    for label, folder in folders:
        parts = [part for part in re.split(r"[\\/]+", str(folder)) if part]
        if parts:
            groups.append((label, encoded_patterns(parts, str(folder)[:1] in ("/", "\\"), False)))
    for name in names:
        short = len(name) < PLAIN_NAME_MINIMUM
        groups.append(("the account name", encoded_patterns([name], short, short)))
    return groups


def trace_counts(blobs: list[bytes], groups: TraceGroups) -> dict[str, int]:
    """How many places of the <blobs>, each read on its own, every group of <groups> matches, by label; a label that
    matches nowhere is left out."""
    counts: dict[str, int] = {}
    for label, patterns in groups:
        places = sum(len(pattern.findall(blob)) for blob in blobs for pattern in patterns)
        if places:
            counts[label] = counts.get(label, 0) + places
    return counts


def trace_line(where: str, counts: dict[str, int], names: list[str]) -> str:
    """The finding of <where> with what it names and at how many places, the account <names> redacted."""
    named = ", ".join(f"{label} at {places} place(s)" for label, places in counts.items())
    return f"{redact(where, names)}: {named}"


def machine_findings(top: pathlib.Path, folders: list[tuple[str, pathlib.PurePath]], names: list[str],
                     exclude: tuple[str, ...] = ()) -> list[str]:
    """The files under <top>, but those whose names <exclude> lists, that name one of <folders> or one of the account
    <names> (trace_groups()): one line per file with what it names and at how many places, never the text found.
    tools/check_distribution_paths.py always looks for the checkout as well, which the .pdb files of a tree inside
    it name by nature, so the symbols are read here; the packages too, for one scan of the machine's own traces.
    Every file is read as it is: never give it compressed files (package_findings())."""
    groups = trace_groups(folders, names)
    findings = []
    for path in sorted(path for path in top.rglob("*") if path.is_file()):
        if path.name in exclude:
            continue
        counts = trace_counts([path.read_bytes()], groups)
        if counts:
            findings.append(trace_line(path.relative_to(top).as_posix(), counts, names))
    return findings


# The lines of project.nsi (cmake/packaging/NSIS.template.in) whose paths makensis reads while it compiles and the
# installer keeps none of: the staged folder (INST_DIR, which only File /r reads), the icons and the output file.
COMPILE_TIME_LINE = re.compile(rb"^[ \t]*(?:!define[ \t]+(?:INST_DIR|MUI_ICON|MUI_UNICON)|(?i:OutFile))[ \t]")


def without_build_roots(script: bytes, roots: list[pathlib.PurePath]) -> bytes:
    """project.nsi <script> with the paths of <roots> (either separator, any case; the rest of a longer path stays)
    taken out of its COMPILE_TIME_LINE lines only. Those lines name the checkout and the Development tree by nature;
    every other line, and every other script, is scanned as it is, so a root anywhere else is a finding."""
    patterns = []
    for root in roots:
        parts = [part for part in re.split(r"[\\/]+", str(root)) if part]
        if parts:
            patterns += encoded_patterns(parts, str(root)[:1] in ("/", "\\"), True)
    lines = script.splitlines(keepends=True)
    for index, line in enumerate(lines):
        if COMPILE_TIME_LINE.match(line):
            for pattern in patterns:
                line = pattern.sub(b"<build root>", line)
            lines[index] = line
    return b"".join(lines)


def installer_sources(dev_dir: pathlib.Path, installer: pathlib.Path) -> tuple[pathlib.Path, list[pathlib.Path]]:
    """What cpack built the NSIS <installer> from in the Development tree <dev_dir>: the staged folder
    _CPack_Packages/<system>/NSIS/<installer name without .exe> and the scripts beside it (project.nsi,
    NSIS.InstallOptions.ini). The installer itself is compressed, so it is never read for traces."""
    nsis = sorted(path for path in dev_dir.glob("_CPack_Packages/*/NSIS") if path.is_dir())
    if len(nsis) != 1:
        raise PackagingError(f"{dev_dir} holds {len(nsis)} _CPack_Packages/<system>/NSIS folders, not one: what "
                             f"{installer.name} was built from cannot be read")
    staged = nsis[0] / installer.stem
    scripts = sorted(path for path in nsis[0].iterdir() if path.is_file() and path.suffix.lower() != ".exe")
    if not staged.is_dir() or nsis[0] / "project.nsi" not in scripts:
        raise PackagingError(f"{nsis[0]} holds no {installer.stem}/ folder or no project.nsi: what {installer.name} "
                             "was built from cannot be read")
    return staged, scripts


def package_findings(packages: pathlib.Path, dev_dir: pathlib.Path, folders: list[tuple[str, pathlib.PurePath]],
                     names: list[str], skipped: tuple[str, ...], build_roots: list[pathlib.PurePath]) -> list[str]:
    """What the files of <packages>, but those whose names <skipped> lists, name of <folders> and the account <names>
    (machine_findings()), each read as what it holds, never as compressed bytes, in which a short folder turns up by
    chance: a .tar.gz as its decompressed tar stream (every header and every file), a .zip as the names and contents
    of its members, the NSIS installer as what cpack built it from (installer_sources(): the staged folder in full,
    the scripts as they are but for the paths of <build_roots>, the checkout and the Development tree, on the lines of
    project.nsi that makensis only reads, without_build_roots()), any other file (a .sha256) as it is."""
    groups = trace_groups(folders, names)
    findings = []
    for path in sorted(path for path in packages.iterdir() if path.is_file()):
        if path.name in skipped:
            continue
        if path.name.endswith(".tar.gz"):
            with gzip.open(path, "rb") as stream:
                counts = trace_counts([stream.read()], groups)
            if counts:
                findings.append(trace_line(f"{path.name} (its tar stream)", counts, names))
        elif path.name.endswith(".zip"):
            with zipfile.ZipFile(path) as bundle:
                for member in bundle.infolist():
                    counts = trace_counts([member.filename.encode("utf-8"), bundle.read(member)], groups)
                    if counts:
                        findings.append(trace_line(f"{path.name}: {member.filename}", counts, names))
        elif path.name.endswith("-setup.exe"):
            staged, scripts = installer_sources(dev_dir, path)
            findings += [f"{path.name}, staged: {line}" for line in machine_findings(staged, folders, names)]
            for script in scripts:
                data = script.read_bytes()
                if script.name == "project.nsi":
                    data = without_build_roots(data, build_roots)
                counts = trace_counts([data], groups)
                if counts:
                    findings.append(trace_line(f"{path.name}, built by {script.name}", counts, names))
        else:
            counts = trace_counts([path.read_bytes()], groups)
            if counts:
                findings.append(trace_line(path.name, counts, names))
    return findings


def response_result(ndjson: str, request_id: int) -> dict:
    """The result of the response to request <request_id> among the lines an --exec run wrote with --out (events
    have no id); refuses a missing or failed response."""
    for line in ndjson.splitlines():
        if not line.strip():
            continue
        message = json.loads(line)
        if isinstance(message, dict) and message.get("id") == request_id:
            if message.get("ok") is not True:
                raise PackagingError(f"request {request_id} failed: {json.dumps(message.get('error'))}")
            return message.get("result", {})
    raise PackagingError(f"the editor wrote no response to request {request_id}")


def scratch_parent(dev_dir: pathlib.Path) -> pathlib.Path:
    """The folder of this script's scratch folders, in the Development tree: a scratch folder in the temp folder
    would put the account's temp path into the log of every command that names it, also where the checkout does not
    lie in the home folder."""
    folder = dev_dir / "package_scratch"
    folder.mkdir(parents=True, exist_ok=True)
    return folder


def unpack(archive: pathlib.Path, destination: pathlib.Path) -> pathlib.Path:
    """Unpacks <archive> (.zip or .tar.gz) into <destination> and returns its single top folder."""
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(destination)
    else:
        with tarfile.open(archive, "r:gz") as bundle:
            bundle.extractall(destination, filter="data")
    tops = [path for path in destination.iterdir() if path.is_dir()]
    if len(tops) != 1:
        raise PackagingError(f"{archive.name} unpacks into {len(tops)} top folders, not one")
    return tops[0]


def smoke_test(archive: pathlib.Path, roots: list[pathlib.Path], scratch_folder: pathlib.Path,
               release_version: str) -> None:
    """Checks that no header of a .tar.gz names an owner; unpacks the editor package, checks its layout and that no
    file in it names one of <roots>, and has the unpacked editor create a project, export it with its player and run
    the exported game headless, with the freetype component only in the export of a copy with DYNAMIC text; then,
    with the runtime taken out of player/, the export must fail and name it."""
    executable = ".exe" if WINDOWS else ""
    names = account_names()
    with tempfile.TemporaryDirectory(prefix="conjure_package_smoke_", dir=scratch_folder) as scratch:
        work = pathlib.Path(scratch)
        if archive.name.endswith(".tar.gz"):
            owners = tar_owner_findings(archive)
            if owners:
                raise PackagingError(f"{len(owners)} headers of {archive.name} name an owner:\n" + "\n".join(owners))
            print(f"smoke test: no header of {archive.name} names an owner", flush=True)
        top = unpack(archive, work / "unpacked")
        problems = layout_problems(top, WINDOWS) + starter_problems(top)
        if problems:
            raise PackagingError(f"{archive.name}: " + "; ".join(problems))
        print(f"smoke test: {archive.name} holds the editor, its folders and player/", flush=True)
        if WINDOWS:
            problems = subsystem_problems(top)
            if problems:
                raise PackagingError(f"{archive.name}: " + "; ".join(problems))
            print("smoke test: conjure_editor.exe is a GUI program and conjure_editor_cli.exe a console one",
                  flush=True)
        findings = build_path_findings(top, roots)
        if findings:
            raise PackagingError(f"{len(findings)} strings in {archive.name} name the checkout or a build tree (code "
                                 "sweep F613):\n" + redact("\n".join(findings), names))
        traces = machine_findings(top, machine_folders(), names)
        if traces:
            raise PackagingError(f"{len(traces)} files of {archive.name} name this machine's account or one of its "
                                 "folders:\n" + "\n".join(traces))
        print(f"smoke test: no file of {archive.name} names the checkout, a build tree, this machine's account or one "
              "of its folders", flush=True)

        # The console twin on Windows: a shell waits for it and reads its streams, as for a script's run.
        editor = top / ("conjure_editor_cli.exe" if WINDOWS else "conjure_editor")
        config = work / "user_config"
        trust = work / "trust.json"
        game = work / "SmokeGame"
        requests = work / "create.json"
        requests.write_text(json.dumps([
            {"id": 1, "cmd": "project.create", "args": {"path": game.as_posix(), "name": "SmokeGame"}},
            {"id": 2, "cmd": "session.hello", "args": {"clientName": "package_editor"}},
        ]), encoding="utf-8")
        common = ["--headless", "--user-config", str(config), "--trust-store", str(trust)]
        answers = work / "create.ndjson"
        run([str(editor), *common, "--exec", str(requests), "--out", str(answers)], timeout=PROCESS_TIMEOUT_SECONDS)
        # The editor reports the version it was built with (CONJURE_VERSION_LABEL): a tree configured without the
        # label would package an editor that calls itself the bare version.
        shown = response_result(answers.read_text(encoding="utf-8"), 2).get("engineVersion")
        if shown != release_version:
            raise PackagingError(f"the unpacked editor reports engine version {shown!r}, not {release_version!r}")
        print(f"smoke test: the unpacked editor reports version {release_version}", flush=True)
        if WINDOWS:
            # The GUI editor answers the same request through --out, so the check reads none of its streams: a
            # shortcut gives it none. Python waits for a GUI program, where PowerShell returns at once.
            hello = work / "hello.json"
            hello.write_text(json.dumps([{"id": 1, "cmd": "session.hello", "args": {"clientName": "package_editor"}}]),
                             encoding="utf-8")
            gui_answers = work / "hello_gui.ndjson"
            run([str(top / "conjure_editor.exe"), *common, "--exec", str(hello), "--out", str(gui_answers)],
                timeout=PROCESS_TIMEOUT_SECONDS)
            shown = response_result(gui_answers.read_text(encoding="utf-8"), 1).get("engineVersion")
            if shown != release_version:
                raise PackagingError(f"the unpacked GUI editor reports engine version {shown!r}, not "
                                     f"{release_version!r}")
            print(f"smoke test: the unpacked GUI editor also runs and reports version {release_version}", flush=True)
        exported = work / "exported"
        run([str(editor), *common, "--project", str(game), "--trust-project", "--export", str(exported)],
            timeout=PROCESS_TIMEOUT_SECONDS)
        program = f"SmokeGame{executable}"
        runtime = exported / program
        if not runtime.is_file():
            raise PackagingError("the unpacked editor exported the game without the runtime of its player/ folder")
        # A new project enables scripting, so the export copies the prebuilt SDK of managed/ into the game.
        missing = [name for name in MANAGED_HOST_FILES if not (exported / "managed" / name).is_file()]
        if missing:
            raise PackagingError("the unpacked editor exported a scripted game without managed/"
                                 + ", managed/".join(missing))
        run([str(runtime), "--headless", "--frames", SMOKE_FRAMES], cwd=exported, timeout=PROCESS_TIMEOUT_SECONDS)
        print("smoke test: the unpacked editor exported a game with its player and managed code, and the game ran",
              flush=True)

        # The freetype component ships only with a game that needs it: for a game with DYNAMIC text, export step 5
        # copies its library from player/ and appends its notices to the game's, and the game loads it at startup.
        problems = component_problems(exported, top / "player", "freetype", WINDOWS, needed=False)
        if problems:
            raise PackagingError("the export of a game with no DYNAMIC text holds the freetype component: "
                                 + "; ".join(problems))
        text_game = work / "TextGame"
        shutil.copytree(game, text_game)
        add_dynamic_text(text_game)
        exported_text = work / "exported_text"
        run([str(editor), *common, "--project", str(text_game), "--trust-project", "--export", str(exported_text)],
            timeout=PROCESS_TIMEOUT_SECONDS)
        problems = component_problems(exported_text, top / "player", "freetype", WINDOWS, needed=True)
        if problems:
            raise PackagingError("the export of a game with DYNAMIC text lacks the freetype component: "
                                 + "; ".join(problems))
        run([str(exported_text / program), "--headless", "--frames", SMOKE_FRAMES],
            cwd=exported_text, timeout=PROCESS_TIMEOUT_SECONDS)
        print("smoke test: only the game with DYNAMIC text got the freetype component and its notices, and it ran",
              flush=True)

        # A player/ folder without its runtime is a broken install: the export fails before it writes anything and
        # names the missing file (support::default_distribution_directory).
        runtime_name = f"conjure_runtime{executable}"
        complete_player = work / "complete_player"
        shutil.copytree(top / "player", complete_player)
        (top / "player" / runtime_name).unlink()
        partial = work / "exported_without_runtime"
        command = [str(editor), *common, "--project", str(game), "--trust-project", "--export", str(partial)]
        print("+", " ".join(command), flush=True)
        try:
            refused = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace",
                                     timeout=PROCESS_TIMEOUT_SECONDS, check=False)
        except subprocess.TimeoutExpired as error:
            raise PackagingError(f"the export from a player/ folder without {runtime_name} did not finish within "
                                 f"{PROCESS_TIMEOUT_SECONDS:.0f} seconds") from error
        if refused.returncode == 0 or f"has no {runtime_name}" not in refused.stderr:
            raise PackagingError(f"the export from a player/ folder without {runtime_name} exited with "
                                 f"{refused.returncode} and did not name the missing file: {refused.stderr.strip()}")
        if (partial / program).exists() or (partial / runtime_name).exists() or (partial / "project.json").exists():
            raise PackagingError(f"the refused export from a player/ folder without {runtime_name} wrote {partial}")
        print(f"smoke test: an export from a player/ folder without {runtime_name} fails and names it", flush=True)

        # The two ways past an incomplete player/, which project.export takes before it looks at that folder: a
        # distribution directory named (here a complete copy of player/), whose runtime the game gets, and
        # copyRuntime false, which exports the game without a runtime. test_editor_process.cpp checks the same on a
        # copy of the build's editor with stand-in files; here they run on the packaged editor and its real player.
        named = work / "exported_with_named_player"
        run([str(editor), *common, "--project", str(game), "--trust-project", "--export", str(named),
             "--distribution", str(complete_player)], timeout=PROCESS_TIMEOUT_SECONDS)
        if not (named / program).is_file():
            raise PackagingError(f"the export with a distribution directory past an incomplete player/ has no "
                                 f"{program}")
        bare = work / "exported_without_copy"
        requests = work / "export_without_runtime.json"
        requests.write_text(json.dumps([
            {"id": 1, "cmd": "project.export", "args": {"directory": bare.as_posix(), "copyRuntime": False}},
        ]), encoding="utf-8")
        answers = work / "export_without_runtime.ndjson"
        run([str(editor), *common, "--project", str(game), "--trust-project", "--exec", str(requests), "--out",
             str(answers)], timeout=PROCESS_TIMEOUT_SECONDS)
        response_result(answers.read_text(encoding="utf-8"), 1)
        if not (bare / "project.json").is_file() or (bare / runtime_name).exists() or (bare / program).exists():
            raise PackagingError("the export with copyRuntime false past an incomplete player/ did not export the "
                                 f"game without {program}")
        print("smoke test: a named distribution directory and copyRuntime false export past an incomplete player/",
              flush=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    naming = parser.add_mutually_exclusive_group()
    naming.add_argument("--label", default="dev", help="pre-release label of the version (default: %(default)s)")
    naming.add_argument("--tag", help="a release tag v<project version>-<label>, which gives the label")
    dist_preset, dev_preset = presets()
    parser.add_argument("--dist-build-dir", type=pathlib.Path, default=ROOT / "build" / f"package-{dist_preset}",
                        help=f"the Distribution tree (default: build/package-{dist_preset})")
    parser.add_argument("--dev-build-dir", type=pathlib.Path, default=ROOT / "build" / f"package-{dev_preset}",
                        help=f"the Development tree (default: build/package-{dev_preset})")
    parser.add_argument("--use-everyday-tree", action="store_true",
                        help=f"let --dev-build-dir be build/{dev_preset}, which packaging configures for a release")
    parser.add_argument("--release-examples", action="store_true",
                        help="attach example packs to a draft v<version>-<label> instead of embedding them")
    parser.add_argument("--skip-build", action="store_true",
                        help="package trees that are configured and built already")
    parser.add_argument("--skip-smoke-test", action="store_true", help="do not unpack and run the archive")
    parser.add_argument("--local-symbols", action="store_true",
                        help="the symbols zip stays on this machine: list what of this machine it names (a checkout "
                             "under the home folder names the account) instead of failing, and write it as "
                             "local_symbols/<package>-symbols-LOCAL-ONLY.zip in the Development tree, outside "
                             "packages/; the release workflow never passes it")
    args = parser.parse_args()

    everyday = False
    local_symbols = None
    try:
        version = project_version()
        label = label_from_tag(args.tag, version) if args.tag else args.label
        check_label(label)
        tag = f"v{version}-{label}" if args.tag or args.release_examples else ""
        dist_dir = args.dist_build_dir.resolve()
        dev_dir = args.dev_build_dir.resolve()
        everyday = not args.skip_build and check_everyday_tree(dev_dir, dev_preset, args.use_everyday_tree)
        if not args.skip_build:
            build_tree(dist_preset, dist_dir, ["conjure_runtime", "conjure_shaders"], [])
            editor_targets = ["conjure_editor", "conjure_editor_cli"] if WINDOWS else ["conjure_editor"]
            build_tree(dev_preset, dev_dir, [*editor_targets, "conjure_shaders", "conjure_managed_sdk_export"], [
                f"-DCONJURE_VERSION_LABEL={label}",
                f"-DCONJURE_EXAMPLE_TAG={tag}",
                "-DCONJURE_TRIM_BUILD_PATHS=ON",
                f"-DCONJURE_PACKAGE_PLAYER_BUILD_DIR={dist_dir.as_posix()}",
            ], link_environment(dev_dir))
        env = tool_environment()
        base_name = package_file_name(dev_dir)
        if not base_name.startswith(f"Conjure-{version}-{label}-"):
            raise PackagingError(f"{dev_dir} packages {base_name}, not version {version}-{label}: configure it with "
                                 f"-DCONJURE_VERSION_LABEL={label}, or build it here")
        if cache_value(dev_dir, "CONJURE_TRIM_BUILD_PATHS").upper() not in ("ON", "TRUE", "1", "YES"):
            raise PackagingError(f"{dev_dir} keeps its source and build paths in the editor: configure it with "
                                 "-DCONJURE_TRIM_BUILD_PATHS=ON, or build it here")
        cpack = pathlib.Path(cache_value(dev_dir, "CMAKE_COMMAND")).with_name("cpack" + (".exe" if WINDOWS else ""))
        examples = dev_dir / "bin" / "examples"
        if cache_value(dev_dir, "CONJURE_EXAMPLE_TAG") != tag:
            raise PackagingError("rebuild the Development tree with this example release tag")
        try:
            make_examples.make(examples, tag, check=True)
        except (OSError, ValueError) as error:
            raise PackagingError(f"example packs: {error}") from error
        packages = dev_dir / "packages"
        if packages.exists():
            shutil.rmtree(packages)
        run([str(cpack), "--config", str(dev_dir / "CPackConfig.cmake")], env=env, cwd=dev_dir)
        if tag:
            example = packages / make_examples.ARCHIVE
            shutil.copyfile(examples / example.name, example)
            write_checksum(example)
        archive = packages / (f"{base_name}.zip" if WINDOWS else f"{base_name}.tar.gz")
        if not archive.is_file():
            raise PackagingError(f"cpack wrote no {archive.name}")
        if archive.name.endswith(".tar.gz"):
            normalize_tar_owners(archive)
            write_checksum(archive)
        if WINDOWS:
            installer = packages / f"{base_name}-setup.exe"
            if not installer.is_file():
                raise PackagingError(f"cpack wrote no {installer.name}: is NSIS 3.03 or newer installed?")
            staged, _ = installer_sources(dev_dir, installer)
            problems = starter_problems(staged)
            if problems:
                raise PackagingError(f"{installer.name}: " + "; ".join(problems))
            symbols = write_symbols(dev_dir, packages, base_name, env, args.local_symbols)
            if args.local_symbols:
                local_symbols = symbols
        # Every file a release uploads, each read as what it holds (package_findings()): the .tar.gz as its tar
        # stream, the .zip as its members, the installer as what cpack built it from. The symbols zip is left out:
        # write_symbols() read its .pdb files before zipping them.
        traces = package_findings(packages, dev_dir, machine_folders(), account_names(),
                                  (f"{base_name}-symbols.zip",), [ROOT, dev_dir])
        if traces:
            raise PackagingError("package files name this machine's account or one of its folders:\n"
                                 + "\n".join(traces))
        if not args.skip_smoke_test:
            smoke_test(archive, [ROOT, dist_dir, dev_dir, *dependency_roots(dist_dir), *dependency_roots(dev_dir)],
                       scratch_parent(dev_dir), f"{version}-{label}")
        for path in sorted(packages.iterdir()):
            if path.is_file():
                print(f"{path.stat().st_size:>14,}  {path}")
        if local_symbols is not None:
            print(f"{local_symbols.stat().st_size:>14,}  {local_symbols}")
            print(f"package_editor: {local_symbols} is for this machine only (--local-symbols): never publish it. A "
                  "release builds its symbols without the flag.", flush=True)
    except PackagingError as error:
        print(f"package_editor: {redact(str(error), account_names())}", file=sys.stderr)
        return 1
    finally:
        # Also after a failure: the configure may have changed the everyday tree's cache before the step that failed.
        if everyday:
            print(f"package_editor: {dev_dir} is configured for a release; undo it with: "
                  f"{undo_command(dev_preset, dev_dir)}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
