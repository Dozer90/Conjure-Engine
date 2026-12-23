#!/usr/bin/env python3
"""The console-portability check (docs/CONVENTIONS.md section 9, #222).

Code that a Distribution build ships (shipped_code in tools/portability/runtime_components.json: engine/src,
engine/include and runtime/src without the editor, plus the shipped C# of Conjure.Managed and Conjure.Bootstrap)
follows four rules. The first has no exceptions: it is an allowlist. The other three list the existing code that
breaks them in tools/portability/existing_violations.json, and new code may not add to that list.

Runtime-loaded components (the allowlist, tools/portability/runtime_components.json)
  raw-loader          only the backends of core::dynamic_library (loader.files) call the operating system's loader
                      (LoadLibrary*, LdrLoadDll, dlopen, dlmopen, NSAddImage, CFBundleLoadExecutable)
  unlisted-site       every dynamic_library::load call is a site of an entry ("gate": "admit"); the loader files
                      define it
  missing-admit       an admit site asks runtime_loading::admit(runtime_component::<its component>, ...) earlier in
                      the same function than each of its loading calls
  third-party-site    a library's own loading entry point (glfwInit, ma_context_init, ...: "gate": "startup") is
                      called only from the startup files the entry lists
  managed-loader      the shipped C# loads assemblies and native libraries (Assembly.Load*, AssemblyLoadContext
                      LoadFrom*, NativeLibrary.Load/TryLoad) only in the files the C# runtime entry lists
  gate-off            shipped code never calls runtime_loading::set_enforced (the tests' switch; loader.gate_source
                      defines it)
  stale-site          a listed site whose file or call no longer exists
  components          the entries name every runtime_component of runtime_loading.h, each with a known name
  third-party         every dependency third_party/ declares (FetchContent_Declare) is classified as loading code
                      or not, one that does names its entries, and no classified dependency is gone
  docs                CONVENTIONS.md section 9 links runtime_components.json, its allowlist table has one row per
                      entry with the entry's name, and each row names the entry's libraries
File IO through core::vfs
  file-io             std::ifstream/ofstream/fstream, fopen and the std::filesystem calls that open, write, list or
                      delete, outside core/vfs, platform and the platform backends (*_windows, *_posix, ...)
  plain-path          a std::filesystem call or a stream outside core/vfs and the platform backends, the editor's code
                      included, takes its path through core::native_path or native_walk_root (conjure/core/
                      native_path.h): Windows refuses the usual form of a path past 260 characters. A call that is
                      right without it is listed with its reason in tools/portability/plain_path_calls.json
Narrow seams
  os-header           operating-system headers outside platform, core/system, core/vfs and the backends
  graphics-api        Vulkan, D3D12 and DXGI headers (and NVRHI's API-specific ones) outside rhi
Explicit memory budgets
  memory-budget       every engine module (CONJURE_ENGINE_MODULES but the editor) has a row in
                      tools/portability/memory_budgets.json; a row without a budget is an existing violation

Existing violations are counted per file (lines that match). A count above the listed one, or a file the list does not
name, is a finding; so is a listed count above the real one (stale: lower it) and a listed module that now has a
budget. Comments and string literals are not code: they are blanked before C++ and C# are matched.

Exit code 0 when clean, 1 when a finding was reported, 2 on usage errors. Output is one `path:line: rule: message`
per finding.

Usage:
    python tools/check_portability.py [--root <repo>]            check the repository
    python tools/check_portability.py --write-existing           rewrite existing_violations.json from the tree
                                                                 (for review: the diff shows what changed)
    python tools/check_portability.py --self-test                run tools/tests/test_check_portability.py
"""

from __future__ import annotations

import argparse
import dataclasses
import importlib.util
import json
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

EXIT_CLEAN = 0
EXIT_FINDINGS = 1
EXIT_USAGE = 2

COMPONENTS_FILE = "tools/portability/runtime_components.json"
EXISTING_FILE = "tools/portability/existing_violations.json"
BUDGETS_FILE = "tools/portability/memory_budgets.json"
PLAIN_PATHS_FILE = "tools/portability/plain_path_calls.json"
CONVENTIONS_FILE = "docs/CONVENTIONS.md"
ENGINE_MODULES_FILE = "engine/CMakeLists.txt"

SKIPPED_DIRECTORIES = ("build", "out", ".git", "__pycache__", "node_modules")
CPP_SUFFIXES = (".cpp", ".h", ".hpp", ".inl", ".c", ".mm")

RAW_LOADER_PATTERN = re.compile(
    r"\b(?:LoadLibrary(?:Ex)?[AW]?|LoadPackagedLibrary|LdrLoadDll|dlopen|dlmopen|NSAddImage"
    r"|CFBundleLoadExecutable)\s*\("
)
LOAD_CALL_PATTERN = re.compile(r"\bdynamic_library\s*::\s*load\s*\(")
SET_ENFORCED_PATTERN = re.compile(r"\bruntime_loading\s*::\s*set_enforced\s*\(")
MANAGED_LOADER_PATTERN = re.compile(
    r"\bAssembly\s*\.\s*(?:LoadFrom|LoadFile|UnsafeLoadFrom|Load)\s*\("
    r"|\bLoadFromAssemblyPath\s*\(|\bLoadFromStream\s*\(|\bLoadFromNativeImagePath\s*\(|\bLoadUnmanagedDllFromPath\s*\("
    r"|\bNativeLibrary\s*\.\s*(?:Load|TryLoad)\s*\("
)
FILE_IO_PATTERN = re.compile(
    r"\bstd\s*::\s*(?:basic_)?(?:i|o)?fstream\b|\b_?w?fopen(?:_s)?\s*\("
    r"|\bstd\s*::\s*filesystem\s*::\s*(?:copy|copy_file|copy_symlink|create_directory|create_directories"
    r"|create_hard_link|create_symlink|create_directory_symlink|remove|remove_all|rename|resize_file"
    r"|last_write_time|permissions|directory_iterator|recursive_directory_iterator)\b"
)
# Calls that hand a path to the operating system, with the number of paths they take. status objects and
# directory_entry members are no such calls.
PATH_CALL_PATTERN = re.compile(
    r"\bstd\s*::\s*filesystem\s*::\s*(?P<two>copy|copy_file|copy_symlink|create_hard_link|create_symlink"
    r"|create_directory_symlink|equivalent|rename)\s*\("
    r"|\bstd\s*::\s*filesystem\s*::\s*(?:canonical|weakly_canonical|create_directory|create_directories|exists"
    r"|file_size|is_directory|is_empty|is_regular_file|is_symlink|last_write_time|permissions|read_symlink|remove"
    r"|remove_all|resize_file|space|status|symlink_status)\s*\("
    r"|\bstd\s*::\s*filesystem\s*::\s*(?:recursive_)?directory_iterator(?:\s+\w+)?\s*[({]"
    r"|\bstd\s*::\s*(?:i|o)?fstream(?:\s+\w+)?\s*[({]"
    r"|\b_?w?fopen(?:_s)?\s*\("
)
# Other names for std::filesystem or its calls, behind which the pattern above would find none of them.
PATH_ALIAS_PATTERN = re.compile(
    r"\bnamespace\s+\w+\s*=\s*std\s*::\s*filesystem\b|\busing\s+namespace\s+std\s*::\s*filesystem\b"
    r"|\busing\s+std\s*::\s*filesystem\s*::\s*\w+"
    r"|\busing\s+\w+\s*=\s*std\s*::\s*(?:(?:i|o)?fstream|filesystem\s*::\s*(?:recursive_)?directory_iterator)\b"
)
STREAM_PATTERN = re.compile(r"\bstd\s*::\s*(?:i|o)?fstream\s+(\w+)\b")
NATIVE_CALL_PATTERN = re.compile(r"(?:(?:conjure\s*::\s*)?core\s*::\s*)?native_(?:path|(?P<walk>walk_root))\s*\(")
STATUS_CALL_PATTERN = re.compile(r".*\b(?:symlink_)?status\s*\(.*\)", re.DOTALL)
PLAIN_PATHS_ROOTS = ("engine/src/", "engine/include/", "runtime/src/", "editor/src/")
PLAIN_PATHS_ALLOWED = ("engine/src/core/vfs/",)
OS_HEADER_PATTERN = re.compile(
    r"^\s*#\s*include\s*<(?:windows|Windows|winbase|winnt|winuser|shlobj|ShlObj|shellapi|objbase|combaseapi"
    r"|unistd|dlfcn|pthread|fcntl|poll|signal|spawn|termios|dirent|pwd|grp|sys/[A-Za-z0-9_]+|mach/[A-Za-z0-9_]+"
    r"|mach-o/[A-Za-z0-9_]+|X11/[A-Za-z0-9_]+|wayland-[A-Za-z0-9_-]+|CoreFoundation/[A-Za-z0-9_]+)\.h>",
    re.MULTILINE,
)
GRAPHICS_API_PATTERN = re.compile(
    r"^\s*#\s*include\s*<(?:vulkan/[A-Za-z0-9_.]+|d3d12[A-Za-z0-9_]*\.h|d3dx12[A-Za-z0-9_]*\.h|dxgi[A-Za-z0-9_]*\.h"
    r"|d3dcompiler\.h|dxcapi\.h|directx/[A-Za-z0-9_./]+|nvrhi/(?:vulkan|d3d12|d3d11)\.h)>",
    re.MULTILINE,
)
BACKEND_FILE_PATTERN = re.compile(r"_(?:windows|win32|posix|linux|macos|apple)\.(?:cpp|h|mm)$")
FILE_IO_ALLOWED = ("engine/src/core/vfs/", "engine/src/platform/", "engine/include/conjure/core/vfs/")
OS_HEADER_ALLOWED = (
    "engine/src/core/vfs/", "engine/src/platform/", "engine/src/core/system/", "engine/include/conjure/core/vfs/",
    "engine/include/conjure/core/platform_detect.h",
)
GRAPHICS_API_ALLOWED = ("engine/src/rhi/", "engine/include/conjure/rhi/")
FETCH_DECLARE_PATTERN = re.compile(r"^\s*FetchContent_Declare\s*\(\s*([A-Za-z0-9_.+-]+)", re.MULTILINE)
ENGINE_MODULES_PATTERN = re.compile(r"set\s*\(\s*CONJURE_ENGINE_MODULES\b(?P<body>[^)]*)\)", re.DOTALL)
ENUM_PATTERN = re.compile(r"enum\s+class\s+runtime_component\b[^{]*\{(?P<body>[^}]*)\}", re.DOTALL)
SECTION_9_PATTERN = re.compile(r"^## 9\..*?(?=^## |\Z)", re.MULTILINE | re.DOTALL)
TABLE_ROW_PATTERN = re.compile(r"^\s*\|(?P<cells>.*)\|\s*$")
CONTROL_HEADER_PATTERN = re.compile(r"^\s*(?:if|for|while|switch|catch|else|do|return|sizeof|decltype)\b")
FUNCTION_HEADER_PATTERN = re.compile(r"\)\s*(?:const\b|noexcept\b|override\b|final\b|mutable\b|->[^{;]*|\s)*$")


@dataclasses.dataclass(frozen=True)
class finding:
    path: str
    line: int
    rule: str
    message: str

    def __str__(self) -> str:
        return f"{self.path}:{self.line}: {self.rule}: {self.message}"


#------------------------------------------------------------------------------
# Source reading
#------------------------------------------------------------------------------

def blank_comments_and_strings(text: str, csharp: bool = False) -> str:
    """Replaces comments and the contents of string and character literals with spaces, keeping every newline and
    every offset, so line numbers and function boundaries stay where they were."""
    out = list(text)
    index = 0
    length = len(text)

    def blank(start: int, end: int) -> None:
        for position in range(start, min(end, length)):
            if out[position] != "\n":
                out[position] = " "

    while index < length:
        character = text[index]
        if text.startswith("//", index):
            end = text.find("\n", index)
            end = length if end < 0 else end
            blank(index, end)
            index = end
            continue
        if text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            blank(index, end)
            index = end
            continue
        if not csharp and character == "R" and text.startswith('R"', index) and (index == 0 or not
                                                                                 (text[index - 1].isalnum()
                                                                                  or text[index - 1] == "_")):
            match = re.match(r'R"([^(\s]{0,16})\(', text[index:])
            if match is not None:
                closing = ")" + match.group(1) + '"'
                end = text.find(closing, index + match.end())
                end = length if end < 0 else end + len(closing)
                blank(index + 2, end - 1)
                index = end
                continue
        if csharp and character == "@" and text.startswith('@"', index):
            end = index + 2
            while end < length:
                if text[end] == '"' and text.startswith('""', end):
                    end += 2
                    continue
                if text[end] == '"':
                    break
                end += 1
            blank(index + 2, end)
            index = end + 1
            continue
        if character in "\"'":
            if character == "'" and not csharp and index > 0 and text[index - 1].isalnum():
                # A digit separator (1'000'000).
                index += 1
                continue
            end = index + 1
            while end < length and text[end] != character and text[end] != "\n":
                end += 2 if text[end] == "\\" else 1
            blank(index + 1, end)
            index = end + 1
            continue
        index += 1
    return "".join(out)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def enclosing_function_start(code: str, offset: int) -> int:
    """The offset of the '{' that opens the outermost function body around 'offset' (a header that ends in a
    parameter list and is no control statement), or -1 when there is none."""
    stack: list[int] = []
    for index in range(offset):
        character = code[index]
        if character == "{":
            stack.append(index)
        elif character == "}" and stack:
            stack.pop()
    for opening in stack:
        start = max(code.rfind(";", 0, opening), code.rfind("}", 0, opening), code.rfind("{", 0, opening)) + 1
        header = code[start:opening].strip()
        if "(" in header and not CONTROL_HEADER_PATTERN.match(header) and FUNCTION_HEADER_PATTERN.search(header):
            return opening
    return -1


#------------------------------------------------------------------------------
# Repository access
#------------------------------------------------------------------------------

class repository:
    """The files of one checkout: git's index when it is one, else a walk that skips build trees."""

    def __init__(self, root: pathlib.Path, files: list[str] | None = None) -> None:
        self.root = root
        self.files = sorted(files if files is not None else self._list())
        self._texts: dict[str, str] = {}

    def _list(self) -> list[str]:
        try:
            completed = subprocess.run(["git", "-C", str(self.root), "ls-files", "-z", "--cached", "--others",
                                        "--exclude-standard"], capture_output=True, check=False)
        except OSError:
            completed = None
        if completed is not None and completed.returncode == 0:
            listed = [path for path in completed.stdout.decode("utf-8").split("\0") if path]
            return [path for path in listed if (self.root / path).is_file()]
        files: list[str] = []
        for directory, subdirectories, names in os.walk(self.root):
            subdirectories[:] = [name for name in subdirectories
                                 if name not in SKIPPED_DIRECTORIES and not name.startswith("build")]
            for name in names:
                files.append(pathlib.Path(directory, name).relative_to(self.root).as_posix())
        return files

    def exists(self, path: str) -> bool:
        return (self.root / path).is_file()

    def text(self, path: str) -> str:
        if path not in self._texts:
            self._texts[path] = (self.root / path).read_text(encoding="utf-8", errors="replace")
        return self._texts[path]

    def json(self, path: str) -> dict:
        return json.loads(self.text(path))


def is_under(path: str, prefixes) -> bool:
    return any(path == prefix or path.startswith(prefix) for prefix in prefixes)


def shipped_cpp_files(repo: repository, components: dict) -> list[str]:
    scope = components["shipped_code"]
    return [path for path in repo.files
            if path.endswith(CPP_SUFFIXES) and is_under(path, scope["roots"])
            and not is_under(path, scope["not_shipped"])]


def shipped_managed_files(repo: repository, components: dict) -> list[str]:
    return [path for path in repo.files
            if path.endswith(".cs") and is_under(path, components["shipped_code"]["managed_roots"])]


#------------------------------------------------------------------------------
# The allowlist
#------------------------------------------------------------------------------

def gate_components(repo: repository, components: dict) -> list[str]:
    header = repo.text(components["loader"]["gate_header"])
    match = ENUM_PATTERN.search(blank_comments_and_strings(header))
    if match is None:
        return []
    names = re.findall(r"\b([A-Z][A-Z0-9_]*)\s*=", match.group("body"))
    return [name.lower() for name in names if name != "COUNT"]


def check_entries(repo: repository, components: dict) -> list[finding]:
    findings: list[finding] = []
    known = gate_components(repo, components)
    gateHeader = components["loader"]["gate_header"]
    if not known:
        findings.append(finding(gateHeader, 1, "components", "no runtime_component enumeration found"))
    names: set[str] = set()
    listed: set[str] = set()
    for entry in components["entries"]:
        name = entry.get("name", "")
        if not name or name in names:
            findings.append(finding(COMPONENTS_FILE, 1, "components", f"entry name '{name}' is empty or repeated"))
        names.add(name)
        component = entry.get("component", "")
        if component not in known:
            findings.append(finding(COMPONENTS_FILE, 1, "components",
                                    f"entry '{name}' names '{component}', which runtime_component does not have"))
        listed.add(component)
        for field in ("loads", "identity", "export"):
            if not entry.get(field):
                findings.append(finding(COMPONENTS_FILE, 1, "components", f"entry '{name}' has no '{field}'"))
    for component in known:
        if component not in listed:
            findings.append(finding(gateHeader, 1, "components",
                                    f"runtime_component '{component.upper()}' is no entry of {COMPONENTS_FILE}"))
    return findings


def check_loading(repo: repository, components: dict) -> list[finding]:
    findings: list[finding] = []
    loaderFiles = set(components["loader"]["files"])
    gateSource = components["loader"].get("gate_source", "")
    admitSites: dict[str, list[tuple[str, dict]]] = {}
    startupSites: dict[str, list[tuple[str, dict]]] = {}
    for entry in components["entries"]:
        for site in entry.get("sites", []):
            target = admitSites if site.get("gate") == "admit" else startupSites
            target.setdefault(site["file"], []).append((entry["component"], site))
            if site.get("gate") not in ("admit", "startup"):
                findings.append(finding(COMPONENTS_FILE, 1, "components",
                                        f"site '{site['file']}' of '{entry['name']}' has no gate admit or startup"))
    for path in loaderFiles:
        if not repo.exists(path):
            findings.append(finding(COMPONENTS_FILE, 1, "stale-site", f"loader file '{path}' does not exist"))

    startupCalls = {site["call"] for sites in startupSites.values() for _, site in sites}
    seenAdmit: set[str] = set()
    seenStartup: set[tuple[str, str]] = set()
    for path in shipped_cpp_files(repo, components):
        code = blank_comments_and_strings(repo.text(path))
        if path not in loaderFiles:
            for match in RAW_LOADER_PATTERN.finditer(code):
                findings.append(finding(path, line_of(code, match.start()), "raw-loader",
                                        f"'{match.group(0).rstrip('( ')}' loads code outside core::dynamic_library; "
                                        f"load through it from a listed site ({COMPONENTS_FILE})"))
        for match in SET_ENFORCED_PATTERN.finditer(code if path != gateSource else ""):
            findings.append(finding(path, line_of(code, match.start()), "gate-off",
                                    "shipped code must not switch the runtime-loading gate (tests only)"))
        for match in LOAD_CALL_PATTERN.finditer(code if path not in loaderFiles else ""):
            line = line_of(code, match.start())
            sites = admitSites.get(path)
            if not sites:
                findings.append(finding(path, line, "unlisted-site",
                                        f"dynamic_library::load is not a site of any entry of {COMPONENTS_FILE}; "
                                        "a new need becomes a new entry by review"))
                continue
            seenAdmit.add(path)
            body = enclosing_function_start(code, match.start())
            if body < 0:
                # No function the check can see (a lambda or macro at namespace scope): an admit call elsewhere in
                # the file would not guard this load, so the site is reported.
                findings.append(finding(path, line, "missing-admit",
                                        "the load is in no function the check can see; load from a function that "
                                        "asks runtime_loading::admit() first"))
                continue
            before = code[body:match.start()]
            for component, _ in sites:
                admit = re.compile(r"\bruntime_loading\s*::\s*admit\s*\(\s*(?:(?:conjure\s*::\s*)?core\s*::\s*)?"
                                   r"runtime_component\s*::\s*" + component.upper() + r"\b")
                if admit.search(before) is None:
                    findings.append(finding(path, line, "missing-admit",
                                            f"the load does not ask runtime_loading::admit(runtime_component::"
                                            f"{component.upper()}, ...) first in the same function"))
        for call in startupCalls:
            for match in re.finditer(r"\b" + re.escape(call) + r"\s*\(", code):
                if path in startupSites and any(site["call"] == call for _, site in startupSites[path]):
                    seenStartup.add((path, call))
                    continue
                findings.append(finding(path, line_of(code, match.start()), "third-party-site",
                                        f"'{call}' loads libraries itself and may be called only from the startup "
                                        f"files its entry lists in {COMPONENTS_FILE}"))
    for path in admitSites:
        if path not in seenAdmit:
            findings.append(finding(COMPONENTS_FILE, 1, "stale-site",
                                    f"listed site '{path}' has no dynamic_library::load call"))
    for path, sites in startupSites.items():
        for _, site in sites:
            if (path, site["call"]) not in seenStartup:
                findings.append(finding(COMPONENTS_FILE, 1, "stale-site",
                                        f"listed site '{path}' does not call {site['call']}"))
    return findings


def check_managed(repo: repository, components: dict) -> list[finding]:
    allowed = {path for entry in components["entries"] for path in entry.get("managed_sites", [])}
    findings: list[finding] = []
    used: set[str] = set()
    for path in shipped_managed_files(repo, components):
        code = blank_comments_and_strings(repo.text(path), csharp=True)
        for match in MANAGED_LOADER_PATTERN.finditer(code):
            if path in allowed:
                used.add(path)
                continue
            findings.append(finding(path, line_of(code, match.start()), "managed-loader",
                                    f"'{match.group(0).rstrip('( ')}' loads code outside the C# runtime's listed "
                                    f"files ({COMPONENTS_FILE})"))
    for path in sorted(allowed - used):
        findings.append(finding(COMPONENTS_FILE, 1, "stale-site", f"listed managed site '{path}' loads nothing"))
    return findings


def declared_dependencies(repo: repository) -> dict[str, tuple[str, int]]:
    declared: dict[str, tuple[str, int]] = {}
    for path in repo.files:
        if not path.startswith("third_party/") or not (path.endswith(".cmake") or path.endswith("CMakeLists.txt")):
            continue
        text = repo.text(path)
        for match in FETCH_DECLARE_PATTERN.finditer(text):
            declared.setdefault(match.group(1), (path, line_of(text, match.start(1))))
    return declared


def check_third_party(repo: repository, components: dict) -> list[finding]:
    findings: list[finding] = []
    classified = components["third_party"]["dependencies"]
    names = {entry["name"] for entry in components["entries"]}
    declared = declared_dependencies(repo)
    for dependency, (path, line) in sorted(declared.items()):
        if dependency not in classified:
            findings.append(finding(path, line, "third-party",
                                    f"dependency '{dependency}' is not classified in {COMPONENTS_FILE} "
                                    "(third_party.dependencies: does it load code at run time?)"))
    for dependency, classification in sorted(classified.items()):
        if dependency not in declared:
            findings.append(finding(COMPONENTS_FILE, 1, "third-party",
                                    f"classified dependency '{dependency}' is no longer declared"))
        loads = classification.get("loads_code")
        if not isinstance(loads, bool):
            findings.append(finding(COMPONENTS_FILE, 1, "third-party", f"'{dependency}' has no boolean loads_code"))
            continue
        entries = classification.get("entries", [])
        if loads and not entries:
            findings.append(finding(COMPONENTS_FILE, 1, "third-party",
                                    f"'{dependency}' loads code but names no allowlist entry"))
        for name in entries:
            if name not in names:
                findings.append(finding(COMPONENTS_FILE, 1, "third-party",
                                        f"'{dependency}' names '{name}', which is no entry"))
    return findings


def allowlist_rows(text: str) -> tuple[list[tuple[str, str, int]], bool]:
    """The rows (name, rest of the row, line) of the first table of CONVENTIONS.md section 9 and whether the section
    links runtime_components.json."""
    match = SECTION_9_PATTERN.search(text)
    if match is None:
        return [], False
    section = match.group(0)
    offset = match.start()
    rows: list[tuple[str, str, int]] = []
    inTable = False
    for index, line in enumerate(section.splitlines(keepends=False)):
        row = TABLE_ROW_PATTERN.match(line)
        if row is None:
            if inTable:
                break
            continue
        cells = [cell.strip() for cell in row.group("cells").split("|")]
        if not inTable:
            inTable = True
            continue
        if all(set(cell) <= set("-: ") for cell in cells):
            continue
        name = cells[0].strip("`* ")
        rows.append((name, " ".join(cells[1:]), line_of(text, offset) + index))
    return rows, "runtime_components.json" in section


def check_docs(repo: repository, components: dict) -> list[finding]:
    if not repo.exists(CONVENTIONS_FILE):
        return [finding(CONVENTIONS_FILE, 1, "docs", "the file does not exist")]
    rows, linked = allowlist_rows(repo.text(CONVENTIONS_FILE))
    findings: list[finding] = []
    if not linked:
        findings.append(finding(CONVENTIONS_FILE, 1, "docs", f"section 9 does not link {COMPONENTS_FILE}"))
    byName = {name: (rest, line) for name, rest, line in rows}
    for entry in components["entries"]:
        if entry["name"] not in byName:
            findings.append(finding(CONVENTIONS_FILE, 1, "docs",
                                    f"section 9's allowlist table has no row '{entry['name']}'"))
            continue
        rest, line = byName[entry["name"]]
        for library in entry.get("libraries", []):
            if library not in rest:
                findings.append(finding(CONVENTIONS_FILE, line, "docs",
                                        f"the row '{entry['name']}' does not name the library '{library}'"))
    names = {entry["name"] for entry in components["entries"]}
    for name, _, line in rows:
        if name not in names:
            findings.append(finding(CONVENTIONS_FILE, line, "docs",
                                    f"the allowlist row '{name}' is no entry of {COMPONENTS_FILE}"))
    return findings


#------------------------------------------------------------------------------
# Existing violations of the other three rules
#------------------------------------------------------------------------------

def count_violations(repo: repository, components: dict) -> dict[str, dict[str, int]]:
    counts: dict[str, dict[str, int]] = {"file_io": {}, "os_headers": {}, "graphics_api": {}}
    for path in shipped_cpp_files(repo, components):
        code = blank_comments_and_strings(repo.text(path))
        backend = BACKEND_FILE_PATTERN.search(path) is not None
        if not backend and not is_under(path, FILE_IO_ALLOWED):
            lines = {line_of(code, match.start()) for match in FILE_IO_PATTERN.finditer(code)}
            if lines:
                counts["file_io"][path] = len(lines)
        # Blanking keeps an angle-bracket #include as it is and empties one inside a comment.
        if not backend and not is_under(path, OS_HEADER_ALLOWED):
            lines = {line_of(code, match.start()) for match in OS_HEADER_PATTERN.finditer(code)}
            if lines:
                counts["os_headers"][path] = len(lines)
        if not is_under(path, GRAPHICS_API_ALLOWED):
            lines = {line_of(code, match.start()) for match in GRAPHICS_API_PATTERN.finditer(code)}
            if lines:
                counts["graphics_api"][path] = len(lines)
    return counts


def engine_modules(repo: repository) -> list[str]:
    match = ENGINE_MODULES_PATTERN.search(repo.text(ENGINE_MODULES_FILE))
    if match is None:
        return []
    body = re.sub(r"#[^\n]*", "", match.group("body"))
    return [name for name in body.split() if name != "editor"]


def unbudgeted_modules(repo: repository) -> tuple[list[str], list[finding]]:
    findings: list[finding] = []
    budgets = repo.json(BUDGETS_FILE)
    rows = {row["module"]: row for row in budgets["subsystems"]}
    modules = engine_modules(repo)
    for module in modules:
        if module not in rows:
            findings.append(finding(BUDGETS_FILE, 1, "memory-budget",
                                    f"engine module '{module}' has no row: state what it may allocate and the test "
                                    "or CI check that holds it"))
    for module, row in rows.items():
        if module not in modules:
            findings.append(finding(BUDGETS_FILE, 1, "memory-budget", f"row '{module}' is no engine module"))
        if row.get("budget") and not row.get("checked_by"):
            findings.append(finding(BUDGETS_FILE, 1, "memory-budget",
                                    f"row '{module}' states a budget but no test or CI check that holds it"))
    return sorted(module for module, row in rows.items() if not row.get("budget")), findings


def current_existing(repo: repository, components: dict) -> dict:
    counts = count_violations(repo, components)
    unbudgeted, _ = unbudgeted_modules(repo)
    return {"file_io": counts["file_io"], "os_headers": counts["os_headers"],
            "graphics_api": counts["graphics_api"], "unbudgeted": unbudgeted}


RULE_OF_KIND = {"file_io": "file-io", "os_headers": "os-header", "graphics_api": "graphics-api"}
WHAT_OF_KIND = {
    "file_io": "file IO outside core::vfs",
    "os_headers": "operating-system headers outside platform and core's system wrappers",
    "graphics_api": "graphics API headers outside rhi",
}


def check_existing(repo: repository, components: dict) -> list[finding]:
    findings: list[finding] = []
    listed = repo.json(EXISTING_FILE)
    counts = count_violations(repo, components)
    for kind, rule in RULE_OF_KIND.items():
        known = listed.get(kind, {})
        actual = counts[kind]
        for path, count in sorted(actual.items()):
            allowed = known.get(path, 0)
            if count > allowed:
                findings.append(finding(path, 1, rule,
                                        f"{count} line(s) of {WHAT_OF_KIND[kind]}, {allowed} listed in "
                                        f"{EXISTING_FILE}; new code follows docs/CONVENTIONS.md section 9"))
        for path, count in sorted(known.items()):
            if actual.get(path, 0) < count:
                findings.append(finding(EXISTING_FILE, 1, "stale",
                                        f"{kind} lists {count} line(s) in '{path}' but {actual.get(path, 0)} remain; "
                                        "lower the count"))
    unbudgeted, budgetFindings = unbudgeted_modules(repo)
    findings.extend(budgetFindings)
    knownUnbudgeted = set(listed.get("unbudgeted", []))
    for module in unbudgeted:
        if module not in knownUnbudgeted:
            findings.append(finding(BUDGETS_FILE, 1, "memory-budget",
                                    f"module '{module}' states no memory budget and is not an existing violation"))
    for module in sorted(knownUnbudgeted - set(unbudgeted)):
        findings.append(finding(EXISTING_FILE, 1, "stale",
                                f"unbudgeted lists '{module}', which now has a budget or no row"))
    return findings


#------------------------------------------------------------------------------
# Paths past Windows' classic limit
#------------------------------------------------------------------------------

def call_arguments(code: str, start: int) -> list[str]:
    """The arguments of the call whose '(' ends right before 'start', as text."""
    arguments: list[str] = []
    depth = 1
    begin = start
    for index in range(start, len(code)):
        character = code[index]
        if character in "([{":
            depth += 1
        elif character in ")]}":
            depth -= 1
            if depth == 0:
                arguments.append(code[begin:index].strip())
                break
        elif character == "," and depth == 1:
            arguments.append(code[begin:index].strip())
            begin = index + 1
    return arguments


def split_top_level(text: str, pattern: str) -> list[str]:
    """'text' cut at every match of 'pattern' that no bracket encloses."""
    parts: list[str] = []
    begin = 0
    for match in re.finditer(pattern, text):
        ahead = text[:match.start()]
        if sum(ahead.count(opening) for opening in "([{") == sum(ahead.count(closing) for closing in ")]}"):
            parts.append(text[begin:match.start()].strip())
            begin = match.end()
    return parts + [text[begin:].strip()]


def is_walk_over_native_root(expression: str, before: str) -> bool:
    """True when 'expression' is a directory iterator, or the name of one, whose entries all carry the long form."""
    made = re.match(r"(?:std\s*::\s*filesystem\s*::\s*)?(?:recursive_)?directory_iterator\s*[({]", expression)
    if made is not None:
        return is_native_argument(call_arguments(expression, made.end())[0], before, True)
    name = re.fullmatch(r"\w+", expression)
    opened = list(re.finditer(rf"directory_iterator\s+{expression}\s*[({{]", before)) if name is not None else []
    return bool(opened) and is_native_argument(call_arguments(before, opened[-1].end())[0],
                                               before[:opened[-1].start()], True)


def is_native_name(name: str, member: str | None, before: str, long: bool) -> bool:
    """is_native_argument() for a name, or for the path() of an entry with that name: what its last definition gives."""
    loops = [(match.start(), "loop", split_top_level(before[match.end():], r"\)")[0])
             for match in re.finditer(rf"\bfor\s*\([^;(){{}}]*\b{name}\s*:(?!:)\s*", before)]
    values = [(match.start(), "value", match.group(1).strip())
              for match in re.finditer(rf"\b{name}\s*=(?!=)\s*([^;]*);", before)]
    values += [(match.start(), "value", call_arguments(before, match.end())[0])
               for match in re.finditer(rf"\bpath\s+{name}\s*[({{]", before)]
    defined = max(loops + values, default=None)
    if defined is None:
        return False
    start, kind, value = defined
    if member == ".":
        walked = value if kind == "loop" else value.removeprefix("*").strip()
        return (kind == "loop" or value.startswith("*")) and is_walk_over_native_root(walked, before[:start])
    return kind == "value" and is_native_argument(value, before[:start], long)


def is_native_argument(argument: str, before: str, long: bool = False) -> bool:
    """True when 'argument' is a path in a form Windows takes: a native_path or native_walk_root call, a name that
    'before' (the function up to the call) sets to one, or an entry of a walk. With 'long' the path must carry the
    long form whatever its length, because more is appended to it: only native_walk_root gives that one."""
    chosen = split_top_level(argument, r"\?")
    if len(chosen) == 2:
        return all(is_native_argument(side, before, long) for side in split_top_level(chosen[1], r"(?<!:):(?!:)"))
    joined = split_top_level(argument, r"/")
    if len(joined) > 1:
        return is_native_argument(joined[0], before, True)
    call = NATIVE_CALL_PATTERN.match(argument)
    if call is not None:
        return call.group("walk") is not None or not long
    match = re.match(r"(\w+)(?:\s*(->|\.)\s*path\s*\(\s*\))?$", argument)
    if match is None:
        return False
    name, member = match.groups()
    if member == "->":
        return is_walk_over_native_root(name, before)
    return is_native_name(name, member, before, long)


def is_file_status(argument: str, before: str) -> bool:
    """True when 'argument' is a file_status, which names no file: the answer of a status call, or a name 'before'
    declares as one."""
    if STATUS_CALL_PATTERN.fullmatch(argument) is not None:
        return True
    if re.fullmatch(r"\w+", argument) is None:
        return False
    if re.search(rf"\bfile_status\s*&?\s*{argument}\b", before) is not None:
        return True
    given = list(re.finditer(rf"\bauto\s*&?\s*{argument}\s*=\s*([^;]*);", before))
    return bool(given) and STATUS_CALL_PATTERN.fullmatch(given[-1].group(1).strip()) is not None


def text_before_call(code: str, start: int) -> str:
    """The function around 'start', from its parameters to 'start'."""
    opening = enclosing_function_start(code, start)
    if opening < 0:
        return code[:start]
    header = max(code.rfind(mark, 0, opening) for mark in ";}{") + 1
    return code[header:start]


def member_streams(repo: repository) -> set[str]:
    """The file stream members the headers declare, which other files open by name."""
    return {name for path in repo.files if path.endswith(".h") and is_under(path, PLAIN_PATHS_ROOTS)
            for name in STREAM_PATTERN.findall(blank_comments_and_strings(repo.text(path))) if name.startswith("m")}


def plain_path_calls(repo: repository) -> list[tuple[str, int, str]]:
    """(file, line, text) of every call that hands a path to the system as it is."""
    found: list[tuple[str, int, str]] = []
    members = member_streams(repo)
    for path in repo.files:
        if not path.endswith(CPP_SUFFIXES) or not is_under(path, PLAIN_PATHS_ROOTS):
            continue
        if is_under(path, PLAIN_PATHS_ALLOWED) or BACKEND_FILE_PATTERN.search(path) is not None:
            continue
        text = repo.text(path)
        code = blank_comments_and_strings(text)
        calls = [(match.start(), match.end(), 2 if match.group("two") else 1)
                 for match in PATH_CALL_PATTERN.finditer(code)]
        for stream in members | set(STREAM_PATTERN.findall(code)):
            calls += [(match.start(), match.end(), 1) for match in re.finditer(rf"\b{stream}\s*\.\s*open\s*\(", code)]
        for stream in members:
            calls += [(match.start(), match.end(), 1)
                      for match in re.finditer(rf"(?<![\w.>]){stream}\s*[({{](?!\s*[)}}])", code)]
        for start, end, count in sorted(calls):
            arguments = call_arguments(code, end)
            if not arguments or not arguments[0]:
                continue
            before = text_before_call(code, start)
            if is_file_status(arguments[0], before):
                continue
            # weakly_canonical is wrong in either form: core::canonical_path takes its place.
            replaced = "weakly_canonical" in code[start:end]
            if replaced or not all(is_native_argument(argument, before) for argument in arguments[:count]):
                shown = " ".join(text[start:end].split()) + ", ".join(arguments[:count])
                found.append((path, line_of(code, start), " ".join(shown.split())))
        for match in PATH_ALIAS_PATTERN.finditer(code):
            found.append((path, line_of(code, match.start()), " ".join(match.group().split())))
    return found


def check_plain_paths(repo: repository) -> list[finding]:
    findings: list[finding] = []
    listed = {(row["file"], row["call"]): row.get("reason", "") for row in repo.json(PLAIN_PATHS_FILE)["calls"]}
    used: set[tuple[str, str]] = set()
    for path, line, call in plain_path_calls(repo):
        if (path, call) in listed:
            used.add((path, call))
            continue
        if "weakly_canonical" in call:
            problem = "loses its way in Windows' long form; use core::canonical_path"
        elif PATH_ALIAS_PATTERN.match(call) is not None:
            problem = "hides the file calls behind it from this check; write std:: names in full"
        else:
            problem = ("hands the system a path as it is, which Windows refuses past 260 characters; wrap it in "
                       "core::native_path")
        findings.append(finding(path, line, "plain-path",
                                f"'{call}' {problem}, or list the call with its reason in {PLAIN_PATHS_FILE}"))
    for (path, call), reason in listed.items():
        if not reason:
            findings.append(finding(PLAIN_PATHS_FILE, 1, "plain-path", f"'{call}' in '{path}' states no reason"))
        if (path, call) not in used:
            findings.append(finding(PLAIN_PATHS_FILE, 1, "stale", f"'{path}' has no call '{call}' any more; remove it"))
    return findings


#------------------------------------------------------------------------------
# Entry point
#------------------------------------------------------------------------------

def check_repository(repo: repository) -> list[finding]:
    for required in (COMPONENTS_FILE, EXISTING_FILE, BUDGETS_FILE, PLAIN_PATHS_FILE):
        if not repo.exists(required):
            return [finding(required, 1, "setup", "the file does not exist")]
    components = repo.json(COMPONENTS_FILE)
    findings: list[finding] = []
    findings.extend(check_entries(repo, components))
    findings.extend(check_loading(repo, components))
    findings.extend(check_managed(repo, components))
    findings.extend(check_third_party(repo, components))
    findings.extend(check_docs(repo, components))
    findings.extend(check_existing(repo, components))
    findings.extend(check_plain_paths(repo))
    return findings


def write_existing(repo: repository) -> None:
    components = repo.json(COMPONENTS_FILE)
    previous = repo.json(EXISTING_FILE) if repo.exists(EXISTING_FILE) else {}
    current = current_existing(repo, components)
    document = {"version": 1, "about": previous.get("about", [])}
    document.update(current)
    (repo.root / EXISTING_FILE).write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8", newline="\n")


def run_self_test() -> int:
    test = ROOT / "tools" / "tests" / "test_check_portability.py"
    specification = importlib.util.spec_from_file_location("test_check_portability", test)
    if specification is None or specification.loader is None:
        print(f"check_portability: cannot load {test}", file=sys.stderr)
        return EXIT_USAGE
    module = importlib.util.module_from_spec(specification)
    sys.modules[specification.name] = module
    specification.loader.exec_module(module)
    return int(module.main())


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", default=str(ROOT), help="the repository to check (default: this checkout)")
    parser.add_argument("--write-existing", action="store_true",
                        help=f"rewrite {EXISTING_FILE} from the tree instead of checking")
    parser.add_argument("--self-test", action="store_true", help="run the tool's own tests")
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    root = pathlib.Path(args.root)
    if not root.is_dir():
        print(f"check_portability: '{root}' is not a directory", file=sys.stderr)
        return EXIT_USAGE
    repo = repository(root)
    if args.write_existing:
        write_existing(repo)
        print(f"check_portability: wrote {EXISTING_FILE}")
        return EXIT_CLEAN
    findings = check_repository(repo)
    for item in findings:
        print(item)
    if findings:
        print(f"check_portability: {len(findings)} finding(s)")
        return EXIT_FINDINGS
    print("check_portability: the console-portability rules hold")
    return EXIT_CLEAN


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
