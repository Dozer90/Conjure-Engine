#!/usr/bin/env python3
"""Mechanical style checks for the Conjure repository (docs/CONVENTIONS.md, docs/design/08_testing.md 5.1
and 7.3, docs/design/10_core.md 3).

Checks every C++ file under engine/, editor/, runtime/, tests/ and samples/ for:

  tabs                  indentation is four spaces, never a tab
  line-length           at most 120 columns
  crlf                  LF line endings only
  trailing-whitespace   no spaces or tabs at the end of a line
  pragma-once           every header starts its directives with #pragma once (no include guards)
  using-namespace       no `using namespace` directive at namespace or global scope in a header
  windows-macro         no enumerator (named or anonymous enum), constant (constexpr, or const with an
                        ALL_CAPS name) or #define named after a Windows macro (ERROR, DELETE, IN, ...)
  enum-class            every enumeration is an `enum class` (plain enums are tolerated only for names
                        ending in _flags, the style guide's optional flag form)
  include-order         unconditional #include directives come in the documented groups, each group
                        separated from the next by a blank line: own module headers (conjure/<module>/
                        for engine code, conjure/testing/ plus the helper headers next to the file for
                        tests), other Conjure headers (private engine/src headers included), third-party
                        headers, standard library and operating-system headers; Conjure headers use
                        quotes, everything else angle brackets
  third-party-include   public headers (engine/include) include only Conjure headers ("conjure/...") and C++
                        standard library headers (a bare name such as <vector>): third-party and operating-
                        system headers are rejected; glm in conjure/core/math/glm_types.h is the single exception
  doctest-include       test code includes doctest (<doctest/...> or a bare <doctest.h>, either quote style)
                        only through conjure/testing/doctest.h
  third-party-include-in-test
                        test code (tests/, headers included, also inside #if branches) includes no third-party
                        library header and tests through the public API (08_testing.md 5.1): a quoted or angle
                        include under THIRD_PARTY_INCLUDE_ROOTS, or an angle include the include-order rule
                        puts in the third-party group (a directory prefix outside SYSTEM_INCLUDE_DIRECTORIES,
                        or a known single-file library). doctest is left to doctest-include. Operating-system
                        headers are not third-party, but only those the rule can tell apart: Windows.h (in any
                        case) and the angle includes include-order puts in the system group (a bare name such
                        as <unistd.h>, or a SYSTEM_INCLUDE_DIRECTORIES prefix such as <sys/...>). The graphics-
                        API headers <d3d12*>, <dxgi*> and <vulkan/...> are reported, since tests reach them
                        through rhi, and an operating-system framework directory a test needs (<X11/...>,
                        <Cocoa/...>) must first be added to SYSTEM_INCLUDE_DIRECTORIES. Files that drive a
                        library directly, with their reason, are listed under "third_party_in_tests" in
                        tools/style_exceptions.json
  (all include rules)   read a directive (#include, and #if / #endif for include-order) only where the code with
                        comments and string literals blanked has one: a line inside a multi-line raw string literal
                        that looks like `#include <imgui.h>` or `#if` is text, not a directive. Lines are read as
                        the compiler splices them (a backslash at the end continues the directive), #include_next
                        and the %:include digraph are includes too, and an include through a macro names no header
                        (kit-only reports it; the other rules have nothing to judge)
  test-case-name        TEST_CASE names (also through TEST_CASE_TEMPLATE, TEST_CASE_FIXTURE and any
                        <PREFIX>_CASE("...") wrapper macro, comments excluded) follow "<type> - <behaviour>"
                        and contain no ';' or unbalanced '[' / ']' (doctest_discover_tests splits them as
                        a CMake list)
  subcase-return        a return must not keep doctest from discovering a later sibling SUBCASE, including
                        a sibling of an enclosing subcase and one of a loop's next round. A return before the
                        first SUBCASE skips the whole case and may stay. One from a lambda stays local to it.
  forbidden-in-tests    test code (tests/) creates no std::thread / std::jthread, never sleeps with
                        sleep_for, never reads a real clock (standard clocks, core::stopwatch, core::default_clock)
                        and never reads environment variables (getenv); files allowed to, with their reason,
                        are listed under "forbidden_in_tests" in tools/style_exceptions.json
  thread-outside-jobs   code that is not test code (engine/, editor/, runtime/, samples/) creates no std::thread
                        / std::jthread outside engine/src/core/jobs/ and engine/include/conjure/core/jobs/
                        (docs/CONVENTIONS.md 3, docs/design/10_core.md C4); it holds a jobs::dedicated_thread
                        instead. std::thread::id, std::thread::hardware_concurrency() and std::this_thread create
                        no thread and are not reported. std::async and the raw OS thread calls (pthread_create,
                        CreateThread, _beginthread, _beginthreadex) are reported in every folder, the two jobs
                        folders included
  lifecycle-spelling    identifiers spell the lifecycle words the British way (code sweep F623,
                        docs/reviews/code_sweep_2026-11-12_decisions.md): initialise, finalise and their forms
                        (UNINITIALISED, NOT_INITIALISED, initialisation). Identifiers are compared without case;
                        comments, string literals and #include targets are not read; the names other code owns
                        (std::initializer_list, GLFW_NOT_INITIALIZED, the Win32, Vulkan, Jolt and .NET hosting
                        names the engine calls) are listed in AMERICAN_LIFECYCLE_NAMES
  file-name             file names are snake_case
  kit-only              every editor source (each C++ file under engine/include/conjure/editor/, engine/src/editor/ and
                        editor/) draws with the widget kit alone and never reaches ImGui (docs/design/04b_editor_widget_
                        kit.md 3.16.7: after phase 4 the rule denies by default): no include of an ImGui header
                        (<imgui.h>, <imgui_internal.h>, any imgui*.h, imconfig.h, imstb_*.h or ImGuizmo.h that is no
                        repository header: conjure/renderer/imgui_renderer.h is followed as any other), no include
                        through a macro (it cannot be followed), no include, quoted or in angle brackets, of a
                        repository header that reaches one through its own includes (looked up as the compiler does: a
                        quoted one next to the including file first, then both kinds under engine/include and
                        engine/src; the shortest chain is reported), and no ImGui name in the code (ImGui::, an Im*
                        type such as ImVec2, an IM_* macro such as IM_COL32, an IMGUI_* macro such as
                        IMGUI_VERSION_NUM; comments, string literals and the text of raw string literals do not count).
                        The files that must reach ImGui (the kit's own sources, the shell that wraps ImGui, COMPAT
                        module code) are listed under "kit_only_exceptions" in tools/style_exceptions.json, each with
                        its reason: a C++ source's repository-relative path, or a folder's ending in '/' for every
                        source under it, inside the rule's folders and overlapping no other entry (a usage error
                        otherwise). On a whole-repository run an entry that matches no checked file (gone, a different
                        case, in a skipped folder) is reported, and so is one whose files no longer reach ImGui, so the
                        list stays as small as the code allows

With --tests-mirror-headers it also verifies that every engine/include/conjure/<module>/**/<name>.h
has a tests/<module>/**/test_<name>.cpp, every tests/support/include/conjure/testing/<name>.h a
tests/support/tests/test_<name>.cpp, every tests/support/engine/include/conjure/testing/<name>.h a
tests/support/tests/engine/test_<name>.cpp and every tests/benchmarks/include/conjure/bench/<name>.h a
tests/benchmarks/tests/test_<name>.cpp. The mapping is one-to-one (08_testing.md 5.1): when the stem occurs
more than once under the test root, the file in the header's own sub-directory counts (tests/core/math/
test_math.cpp for conjure/core/math/math.h); a test file must be listed in a CMakeLists.txt of its directory
or an ancestor up to the test root (tests/<module>, tests/support/tests, tests/support/tests/engine or
tests/benchmarks/tests; tests/CMakeLists.txt does not count), and may mirror one header only. Known exceptions
live in tools/style_exceptions.json.

Exit code 0 when clean, 1 when a finding was reported, 2 on usage errors (a path argument that does not
exist, lies outside --root, is not a C++ source or names no source at all; a malformed
tools/style_exceptions.json). Output is one `path:line: rule: message` per finding so editors and CI can link
to it.

Usage:
    python tools/check_style.py [--tests-mirror-headers] [--root <repo>] [paths...]
"""

from __future__ import annotations

import argparse
import collections
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

SCANNED_DIRECTORIES = ("engine", "editor", "runtime", "tests", "samples")
SOURCE_SUFFIXES = {".h", ".hpp", ".inl", ".cpp", ".c", ".cc"}
HEADER_SUFFIXES = {".h", ".hpp", ".inl"}
SKIPPED_DIRECTORY_NAMES = {"build", "_deps", "third_party", ".git", "__pycache__", "node_modules"}
MAX_LINE_LENGTH = 120

# Macros defined by the Windows headers that an enumerator or constant must never be named after
# (docs/CONVENTIONS.md 3). Lower-case entries are macros too (rpcndr.h, objbase.h, minwindef.h).
WINDOWS_MACRO_NAMES = {
    "ERROR", "DELETE", "IN", "OUT", "OPTIONAL", "TRUE", "FALSE", "NEAR", "FAR", "OPAQUE", "TRANSPARENT",
    "ABSOLUTE", "RELATIVE", "DOMAIN", "DIFFERENCE", "IGNORE", "INFINITE", "TEXT", "CONST", "VOID", "PASCAL",
    "CDECL", "WINAPI", "APIENTRY", "CALLBACK", "STRICT", "NULL", "MAX_PATH", "CREATE_NEW", "CREATE_ALWAYS",
    "OPEN_EXISTING", "OPEN_ALWAYS", "TRUNCATE_EXISTING", "FILE_BEGIN", "FILE_CURRENT", "FILE_END",
    "GENERIC_READ", "GENERIC_WRITE", "INPUT_KEYBOARD", "INPUT_MOUSE", "MOUSE_MOVED", "ALTERNATE", "WINDING",
    "WIN32", "interface", "small", "hyper", "min", "max", "far", "near", "pascal", "cdecl",
}

# Lifecycle words are British in identifiers (code sweep F623, docs/reviews/code_sweep_2026-11-12_decisions.md):
# initialise and finalise, as in application::initialise, audio_error::NOT_INITIALISED and
# script_host_status::UNINITIALISED. The pattern finds the American stem anywhere in an identifier and in any case
# (initialize, UNINITIALIZED, Finalizer, reinitialization).
AMERICAN_LIFECYCLE_PATTERN = re.compile(r"initializ|finaliz", re.IGNORECASE)
IDENTIFIER_TOKEN_PATTERN = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
# An #include directive names a file, not an identifier: <initializer_list> or a third-party header is not checked.
INCLUDE_LINE_PATTERN = re.compile(r"^[ \t]*#[ \t]*include\b[^\n]*", re.MULTILINE)
# Names other code owns, spelled the way their owner spells them. Each entry is one whole identifier: a Conjure name
# that merely contains one of them (my_initializer_list_view) is still reported.
AMERICAN_LIFECYCLE_NAMES = frozenset({
    # C++ standard library.
    "initializer_list", "uninitialized_copy", "uninitialized_copy_n", "uninitialized_fill", "uninitialized_fill_n",
    "uninitialized_move", "uninitialized_move_n", "uninitialized_default_construct",
    "uninitialized_default_construct_n", "uninitialized_value_construct", "uninitialized_value_construct_n",
    # GLFW, Vulkan and Jolt.
    "GLFW_NOT_INITIALIZED", "VK_ERROR_INITIALIZATION_FAILED", "AddBodiesFinalize",
    # Win32.
    "InitializeAcl", "InitializeSecurityDescriptor", "InitializeProcThreadAttributeList", "CoInitializeEx",
    "CoUninitialize",
    # .NET hosting (hostfxr.h). A Conjure name that re-spells one of the runtime's (hostfxr_api.h's host_status) is
    # Conjure's own and follows the rule.
    "hostfxr_initialize_parameters", "hostfxr_initialize_for_runtime_config",
    "hostfxr_initialize_for_dotnet_command_line", "hostfxr_initialize_for_runtime_config_fn",
    "hostfxr_initialize_for_dotnet_command_line_fn",
})

# Third-party include prefixes: the include-order rule requires angle brackets for them, and
# third-party-include-in-test reports them in test code (is_third_party_library). The public-header rule does not
# read this list; it accepts Conjure and standard library headers only (is_allowed_public_include).
THIRD_PARTY_INCLUDE_ROOTS = (
    "glm/", "yyjson", "stb_", "nvrhi", "Jolt/", "GLFW/", "imgui", "ImGuizmo", "miniaudio", "cgltf", "doctest",
    "nethost", "hostfxr", "coreclr", "vulkan/", "d3d12", "dxgi", "windows.h", "Windows.h",
    # libjxl's C API and the Highway headers its usage requirements put on the include path (third_party/jxl.cmake).
    "jxl/", "hwy/",
    # FreeType, included only by the conjure_freetype component (engine/src/text/freetype).
    "ft2build", "freetype/",
)
# Third-party single-file headers that are included without a directory prefix; everything else
# without a '/' in angle brackets is a standard library or operating-system header.
THIRD_PARTY_FLAT_HEADER_PREFIXES = (
    "yyjson", "stb_", "nvrhi", "imgui", "ImGuizmo", "miniaudio", "cgltf", "nethost", "hostfxr", "coreclr",
    "ft2build",
)
# Operating-system header directories: angle-bracket includes under these are system headers, not
# third-party ones, even though they carry a directory prefix.
SYSTEM_INCLUDE_DIRECTORIES = (
    "sys/", "netinet/", "arpa/", "net/", "linux/", "mach/", "mach-o/", "CoreFoundation/", "CoreServices/",
    "Foundation/", "AppKit/", "dispatch/", "os/", "objc/", "wrl/", "winrt/",
)
GLM_ALLOWED_HEADER = pathlib.PurePosixPath("engine/include/conjure/core/math/glm_types.h")
DOCTEST_ALLOWED_HEADERS = {
    pathlib.PurePosixPath("tests/support/include/conjure/testing/doctest.h"),
}
# The Win32 umbrella header sits in THIRD_PARTY_INCLUDE_ROOTS so that include-order demands angle brackets for
# it, but it is an operating-system header: third-party-include-in-test leaves it alone, as it leaves <unistd.h>,
# <fcntl.h> and <sys/...>. Compared without case, since Windows volumes ignore it. These are the only
# operating-system headers the rule exempts beyond the angle includes include_group puts in the system group (a bare
# name or a SYSTEM_INCLUDE_DIRECTORIES prefix): the graphics-API headers <d3d12*>, <dxgi*> and <vulkan/...> are
# reported, since tests reach them through rhi, and an operating-system framework directory a test needs (<X11/...>,
# <Cocoa/...>) must first be added to SYSTEM_INCLUDE_DIRECTORIES.
OPERATING_SYSTEM_HEADERS = frozenset({"windows.h"})

# Include groups in the documented order (docs/CONVENTIONS.md 2).
GROUP_OWN = 0
GROUP_CONJURE = 1
GROUP_THIRD_PARTY = 2
GROUP_SYSTEM = 3
GROUP_NAMES = {
    GROUP_OWN: "own module",
    GROUP_CONJURE: "other Conjure",
    GROUP_THIRD_PARTY: "third-party",
    GROUP_SYSTEM: "standard library / system",
}

# A std::thread / std::jthread object or type use. A nested name (std::thread::id,
# std::thread::hardware_concurrency) creates no thread, and std::this_thread is another name.
THREAD_PATTERN = re.compile(r"\bstd::(?:j)?thread\b(?!::)")
# The only directories whose code may create a thread (docs/CONVENTIONS.md 3, docs/design/10_core.md C4):
# the jobs area of core, which owns job_system and dedicated_thread.
THREAD_ALLOWED_DIRECTORIES = (
    pathlib.PurePosixPath("engine/src/core/jobs"),
    pathlib.PurePosixPath("engine/include/conjure/core/jobs"),
)
# Thread creation that does not spell the type: std::async (std::launch::async starts a thread and the default
# policy may) and the operating-system calls. No folder may use them: core::jobs itself creates its threads as
# std::thread / std::jthread objects.
UNOWNED_THREAD_PATTERN = re.compile(
    r"\b(std::async)\b|\b(pthread_create|CreateThread|_beginthread(?:ex)?)\s*\(")

# Constructs 08_testing.md 5.1 forbids in test code, with the reason shown to the author.
FORBIDDEN_IN_TESTS = (
    (THREAD_PATTERN, "std::thread: use core::jobs (job_system, dedicated_thread)"),
    (re.compile(r"\bsleep_for\s*\("), "sleep_for: wait on a condition or a bounded spin instead"),
    (re.compile(r"\b(?:steady|system|high_resolution)_clock::now\s*\("), "wall-clock read: inject a clock"),
    (re.compile(r"\bcore\s*::\s*(?:stopwatch\b|default_clock\s*\()"), "engine clock read: inject a clock"),
    (re.compile(r"(?<![A-Za-z0-9_])(?:std::)?getenv\s*\("), "environment variable read: only test_main reads them"),
)

# An include directive: '#' or its digraph '%:', then include or include_next (the compilers that know it).
INCLUDE_PATTERN = re.compile(r'^\s*(?:#|%:)\s*include(?:_next)?\s*([<"])([^>"]+)[>"]')
DIRECTIVE_PATTERN = re.compile(r"^\s*#\s*([a-z]+)")
TEST_CASE_MACRO = r'\b(?:TEST_CASE|TEST_CASE_TEMPLATE|TEST_CASE_FIXTURE|[A-Z][A-Z0-9_]*_CASE)'
TEST_CASE_PATTERN = re.compile(
    TEST_CASE_MACRO + r'\s*\(\s*'
    r'(?:[A-Za-z_][A-Za-z0-9_:]*\s*,\s*)?(R?")'
)
# Strings and comments have already been masked. Recognise subcase and lambda body openers before plain
# braces. A lambda may capture an indexed value, take parameters, and specify a trailing return type.
SUBCASE_TOKEN_PATTERN = re.compile(
    r"(?P<subcase>\b(?:DOCTEST_)?SUBCASE\s*\([^;{}]*\)\s*\{)"
    rf"|(?P<test>{TEST_CASE_MACRO}\s*\([^;{{}}]*\)\s*{{)"
    r"|(?P<callback>(?<![\w)\]])\[(?!\[)(?:[^\[\];]|\[[^\[\];]*\])*\]\s*"
    r"(?:<[^;{}]*>\s*)?(?:\([^;{}]*\)\s*)?(?:(?:mutable|constexpr|consteval|noexcept)\b\s*)*"
    r"(?:->[^;{}]+)?\{)"
    r"|\breturn\b|[{}]"
)
LOOP_HEAD_PATTERN = re.compile(r"\b(?:for|while)\s*$")
DO_PATTERN = re.compile(r"\bdo\s*$")
USING_NAMESPACE_PATTERN = re.compile(r"^\s*using\s+namespace\s+[A-Za-z_:][A-Za-z0-9_:]*\s*;")
# The enumeration name is optional: the enumerators of an anonymous enum collide with the macros just the same.
ENUM_PATTERN = re.compile(
    r"\benum\b\s*(?:(?:class|struct)\b\s*)?(?:[A-Za-z_][A-Za-z0-9_]*\s*)?(?::[^{;]+)?\{", re.MULTILINE)
PLAIN_ENUM_PATTERN = re.compile(r"\benum\s+(?!class\b|struct\b)([A-Za-z_][A-Za-z0-9_]*)?\s*(?::[^{;]+)?\{")
CONSTANT_PATTERN = re.compile(
    r"\b(?P<keyword>constexpr|const)\s+(?:[A-Za-z_:][A-Za-z0-9_:<>,\s]*?\s+)?\b(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*=")
CONSTANT_NAME_PATTERN = re.compile(r"[A-Z][A-Z0-9_]*")
DEFINE_PATTERN = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_][A-Za-z0-9_]*)", re.MULTILINE)
IDENTIFIER_PATTERN = re.compile(r"^\s*([A-Za-z_][A-Za-z0-9_]*)")
FILE_NAME_PATTERN = re.compile(r"^[a-z0-9_]+\.[a-z]+$")
# The kit-only rule (docs/design/04b_editor_widget_kit.md 3.16.7): an ImGui header by its file name (imgui.h,
# imgui_internal.h, imgui_stdlib.h, imconfig.h, the imstb_*.h it ships, ImGuizmo.h, also under a directory) where the
# include names no repository header (conjure/renderer/imgui_renderer.h is the engine's own, followed as any), and the
# names of ImGui's API: its namespace, its Im-prefixed types and functions (ImVec2, ImDrawList, ImHashStr), its IM_
# macros (IM_COL32, IM_ASSERT) and its IMGUI_ macros (IMGUI_VERSION_NUM, IMGUI_CHECKVERSION).
IMGUI_HEADER_PATTERN = re.compile(r"(?:^|/)(?:imgui|imguizmo|imconfig|imstb_)[^/]*\.h$", re.IGNORECASE)
IMGUI_NAME_PATTERN = re.compile(r"\bImGui::|\bIm[A-Z][A-Za-z0-9_]*|\bIM_[A-Z0-9_]+\b|\bIMGUI_[A-Z0-9_]+\b")
# The include directories of a module (cmake/ConjureModule.cmake) in which the kit-only rule looks up an include; a
# quoted include is looked up next to the including file first, as the compiler does.
KIT_ONLY_INCLUDE_ROOTS = ("engine/include", "engine/src")
# The folders whose every C++ source the kit-only rule covers (the editor's public headers, its libraries and its
# executable), unless tools/style_exceptions.json lists the file under kit_only_exceptions.
KIT_ONLY_SCOPE = (
    pathlib.PurePosixPath("engine/include/conjure/editor"),
    pathlib.PurePosixPath("engine/src/editor"),
    pathlib.PurePosixPath("editor"),
)
# What every kit-only finding in a covered file ends with: how to comply, and where the allowed exceptions are listed.
KIT_ONLY_ADVICE = (
    "an editor source draws with the widget kit alone (conjure/editor/kit/kit.h); a file that must reach ImGui is "
    "listed under kit_only_exceptions in tools/style_exceptions.json with its reason")
# An #include directive on a line whose comments and string literals are blanked (so the text of a raw string literal
# is not one), and a directive whose target is a macro rather than a <header> or "header".
INCLUDE_DIRECTIVE_PATTERN = re.compile(r"^\s*(?:#|%:)\s*include(?:_next)?\b")
MACRO_INCLUDE_PATTERN = re.compile(r"^\s*(?:#|%:)\s*include(?:_next)?\s+([A-Za-z_][A-Za-z0-9_]*)")

# Raw string literals (R"delimiter(...)delimiter"): encoding prefixes longest first, the longest delimiter
# the standard allows and the characters a delimiter may not contain.
RAW_STRING_PREFIXES = ("u8R", "uR", "UR", "LR", "R")
MAX_RAW_DELIMITER_LENGTH = 16
RAW_DELIMITER_EXCLUDED = frozenset(" ()\\\t\v\f\n")


class usage_error(Exception):
    """A bad command line or a malformed tools/style_exceptions.json: reported on stderr with exit code 2."""


class exception_use:
    """An exception table of tools/style_exceptions.json (path -> reason) and what one run did with it: 'seen'
    holds the entries the rule met (their file or header was checked), 'needed' those whose file still did what
    the entry allows. Only third_party_in_tests fills 'needed'; forbidden_in_tests and tests_mirror_headers report
    an entry only when it was never seen."""

    def __init__(self, table: dict[str, str]) -> None:
        self.table = table
        self.seen: set[str] = set()
        self.needed: set[str] = set()

    def covers(self, key: str) -> bool:
        """True when the table lists 'key', which is then marked seen."""
        if key not in self.table:
            return False
        self.seen.add(key)
        return True

    def unseen(self) -> list[str]:
        """The entries the run never met, sorted."""
        return sorted(set(self.table) - self.seen)

    def unneeded(self) -> list[str]:
        """The entries the run met whose file no longer needed them, sorted."""
        return sorted(self.seen - self.needed)


class finding:
    """One reported problem."""

    def __init__(self, path: pathlib.Path, line: int, rule: str, message: str) -> None:
        self.path = path
        self.line = line
        self.rule = rule
        self.message = message

    def format(self, root: pathlib.Path) -> str:
        try:
            shown = self.path.resolve().relative_to(root.resolve()).as_posix()
        except ValueError:
            shown = self.path.as_posix()
        return f"{shown}:{self.line}: {self.rule}: {self.message}"


def is_identifier_character(character: str) -> bool:
    return character.isalnum() or character == "_"


def is_digit_separator(text: str, index: int) -> bool:
    """True when the apostrophe at 'index' is a C++14 digit separator (1'000, 0xFFFF'FFFFull) rather than the
    start of a character literal: the run of letters, digits, '_', '.' and apostrophes right before it starts
    with a digit. An encoding prefix (u8'a', L'x', u'x') starts with a letter, so it still opens a literal."""
    start = index
    while start > 0 and (is_identifier_character(text[start - 1]) or text[start - 1] in ".'"):
        start -= 1
    return start < index and text[start].isdigit()


def raw_string_end(text: str, index: int) -> tuple[int, bool] | None:
    """(end offset, terminated) of the raw string literal (R"delimiter(...)delimiter") whose opening quote is
    at 'index', or None when that quote does not open one. An unterminated raw string runs to the end."""
    prefix = next((candidate for candidate in RAW_STRING_PREFIXES if text.endswith(candidate, 0, index)), None)
    if prefix is None:
        return None
    before = index - len(prefix) - 1
    if before >= 0 and is_identifier_character(text[before]):
        return None
    limit = min(len(text), index + 2 + MAX_RAW_DELIMITER_LENGTH)
    open_index = index + 1
    while open_index < limit and text[open_index] not in RAW_DELIMITER_EXCLUDED:
        open_index += 1
    if open_index >= limit or text[open_index] != "(":
        return None
    closing = ")" + text[index + 1:open_index] + '"'
    close_index = text.find(closing, open_index + 1)
    if close_index < 0:
        return len(text), False
    return close_index + len(closing), True


def literal_end(text: str, index: int) -> tuple[int, bool]:
    """(end offset, terminated) of the ordinary string or character literal opening at 'index'. It ends at its
    closing quote, at an unescaped newline (so a stray quote cannot swallow the lines after it) or at the end
    of the text; a backslash-newline continues it."""
    quote = text[index]
    end = index + 1
    length = len(text)
    while end < length and text[end] != quote and text[end] != "\n":
        end += 2 if text[end] == "\\" else 1
    if end < length and text[end] == quote:
        return end + 1, True
    return min(end, length), False


def blank_literal(span: str, terminated: bool) -> str:
    """The literal 'span' with its opening quote, its closing quote (when terminated) and every newline kept
    and everything else replaced by spaces, so offsets and line numbers survive."""
    closing = span[-1] if terminated and len(span) >= 2 else ""
    body = span[1:len(span) - len(closing)]
    return span[:1] + "".join("\n" if character == "\n" else " " for character in body) + closing


def strip_comments(text: str, keep_strings: bool = False) -> str:
    """Replaces comments (and, unless keep_strings is set, string and character literals) with spaces of the
    same length, keeping every newline, so that line numbers and offsets are preserved while regexes no longer
    see commented-out code or text inside literals. Raw strings are one literal and digit separators are
    code."""
    result: list[str] = []
    index = 0
    length = len(text)
    while index < length:
        char = text[index]
        if text.startswith("//", index):
            end = text.find("\n", index)
            end = length if end < 0 else end
            result.append(" " * (end - index))
            index = end
        elif text.startswith("/*", index):
            end = text.find("*/", index + 2)
            end = length if end < 0 else end + 2
            result.append("".join("\n" if c == "\n" else " " for c in text[index:end]))
            index = end
        elif char == "'" and is_digit_separator(text, index):
            result.append(char)
            index += 1
        elif char in "\"'":
            raw = raw_string_end(text, index) if char == '"' else None
            end, terminated = raw if raw is not None else literal_end(text, index)
            span = text[index:end]
            result.append(span if keep_strings else blank_literal(span, terminated))
            index = end
        else:
            result.append(char)
            index += 1
    return "".join(result)


def line_of(text: str, offset: int) -> int:
    return text.count("\n", 0, offset) + 1


def iter_source_files(root: pathlib.Path, explicit: list[str]) -> list[pathlib.Path]:
    """Every C++ source to check: the files and directories named on the command line (relative to the root),
    or the scanned directories of the whole repository. Raises usage_error for a path that does not exist,
    lies outside the root or is not a C++ source, and when the named paths hold no source at all."""
    if explicit:
        files: list[pathlib.Path] = []
        resolved_root = root.resolve()
        for entry in explicit:
            path = pathlib.Path(entry)
            path = path if path.is_absolute() else root / path
            if not path.exists():
                raise usage_error(f"{entry} does not exist")
            if not path.resolve().is_relative_to(resolved_root):
                raise usage_error(f"{entry} is outside the repository root {root}")
            if path.is_dir():
                files.extend(collect(path))
            elif path.suffix in SOURCE_SUFFIXES:
                files.append(path)
            else:
                raise usage_error(
                    f"{entry} is not a C++ source file (accepted: {', '.join(sorted(SOURCE_SUFFIXES))})")
        if not files:
            raise usage_error("no C++ source file under the given paths")
        return sorted(set(files))

    files = []
    for name in SCANNED_DIRECTORIES:
        directory = root / name
        if directory.is_dir():
            files.extend(collect(directory))
    return sorted(set(files))


def collect(directory: pathlib.Path) -> list[pathlib.Path]:
    files: list[pathlib.Path] = []
    for path in directory.rglob("*"):
        if any(part in SKIPPED_DIRECTORY_NAMES for part in path.relative_to(directory).parts):
            continue
        if path.is_file() and path.suffix in SOURCE_SUFFIXES:
            files.append(path)
    return files


def relative_posix(root: pathlib.Path, path: pathlib.Path) -> pathlib.PurePosixPath:
    return pathlib.PurePosixPath(path.resolve().relative_to(root.resolve()).as_posix())


def check_file(
    root: pathlib.Path,
    path: pathlib.Path,
    forbidden_exceptions: exception_use,
    third_party_exceptions: exception_use,
    kit_only: kit_only_rule | None = None,
) -> list[finding]:
    findings: list[finding] = []
    raw = path.read_bytes()
    if b"\r" in raw:
        first = raw.split(b"\r", 1)[0].count(b"\n") + 1
        findings.append(finding(path, first, "crlf", "CRLF line ending; the repository uses LF"))
    text = raw.decode("utf-8", errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    relative = relative_posix(root, path)
    is_header = path.suffix in HEADER_SUFFIXES
    is_test_code = relative.parts[:1] == ("tests",)

    if not FILE_NAME_PATTERN.match(path.name):
        findings.append(finding(path, 1, "file-name", f"'{path.name}' is not snake_case"))

    lines = text.split("\n")
    for number, line in enumerate(lines, start=1):
        if "\t" in line:
            findings.append(finding(path, number, "tabs", "tab character; indent with four spaces"))
        if len(line) > MAX_LINE_LENGTH:
            findings.append(finding(path, number, "line-length", f"{len(line)} columns, maximum is {MAX_LINE_LENGTH}"))
        if line != line.rstrip(" \t"):
            findings.append(finding(path, number, "trailing-whitespace", "trailing whitespace"))

    code = strip_comments(text)
    code_lines = code.split("\n")
    # Include targets and TEST_CASE names are string literals: those rules read a copy that keeps them.
    literal_code = strip_comments(text, keep_strings=True)
    literal_lines = literal_code.split("\n")

    if is_header:
        check_pragma_once(path, code_lines, findings)
        for number, line in enumerate(code_lines, start=1):
            if USING_NAMESPACE_PATTERN.match(line):
                findings.append(finding(path, number, "using-namespace", "using-namespace directive in a header"))

    check_windows_macro_names(path, code, findings)
    check_lifecycle_spelling(path, code, findings)
    check_enum_class(path, code, findings)
    if kit_only is not None:
        kit_only.check_file(path, relative, code_lines, literal_lines, findings)
    check_includes(path, relative, code_lines, literal_lines, findings)
    check_include_order(path, relative, code_lines, literal_lines, findings)
    if is_test_code and not is_header:
        check_test_case_names(path, code, literal_code, findings)
    if is_test_code:
        check_subcase_returns(path, code, findings)
        check_third_party_in_test(path, relative, code_lines, literal_lines, third_party_exceptions, findings)
        if not forbidden_exceptions.covers(relative.as_posix()):
            check_forbidden_in_tests(path, code, findings)
    else:
        in_jobs_area = any(relative.is_relative_to(directory) for directory in THREAD_ALLOWED_DIRECTORIES)
        check_thread_outside_jobs(path, code, in_jobs_area, findings)
    return findings


def include_spelling(target: str, quoted: bool) -> str:
    """An include target as written: "target" or <target>."""
    return f"\"{target}\"" if quoted else f"<{target}>"


def case_name(code: str, index: int) -> str:
    """Join the visible parts of a C++ test name, including literals after a macro such as CONJURE_GOLDEN_BACKEND."""
    parts: list[str] = []
    while index < len(code):
        if code.startswith('R"', index):
            raw = raw_string_end(code, index + 1)
            if raw is None or not raw[1]:
                break
            end = raw[0]
            opening = code.index("(", index + 2, end)
            # R"tag( and )tag" enclose the body. Neither delimiter belongs to the name.
            parts.append(code[opening + 1:end - (opening - index)])
        elif code[index] == '"':
            end, terminated = literal_end(code, index)
            if not terminated:
                break
            parts.append(code[index + 1:end - 1].replace("\\\n", ""))
        elif parts and (macro := IDENTIFIER_TOKEN_PATTERN.match(code, index)):
            end = macro.end()
        else:
            break
        index = end
        while index < len(code) and (code[index].isspace() or code.startswith("\\\n", index)):
            index += 2 if code[index] == "\\" else 1
    return "".join(parts)


def check_test_case_names(path: pathlib.Path, code: str, literals: str, findings: list[finding]) -> None:
    # Find the macro outside comments and literals, then read its name at the same offset in the unmasked copy.
    for match in TEST_CASE_PATTERN.finditer(code):
        name = case_name(literals, match.start(1))
        line = line_of(code, match.start(1))
        if " - " not in name:
            findings.append(finding(
                path, line, "test-case-name", f"'{name}' does not follow \"<type> - <behaviour>\""))
        if ";" in name or name.count("[") != name.count("]"):
            findings.append(finding(
                path, line, "test-case-name",
                f"'{name}' contains ';' or unbalanced brackets, which break CTest discovery"))


def opens_loop(code: str, brace: int) -> bool:
    """Whether the '{' at this offset opens the body of a for, while or do."""
    end = brace
    while end > 0 and code[end - 1].isspace():
        end -= 1
    if end == 0 or code[end - 1] != ")":
        return DO_PATTERN.search(code, max(0, end - 16), end) is not None
    depth = 0
    while end > 0:
        end -= 1
        depth += (code[end] == ")") - (code[end] == "(")
        if depth == 0:
            break
    return LOOP_HEAD_PATTERN.search(code, max(0, end - 32), end) is not None


class subcase_level:
    """The SUBCASEs directly in one test case, subcase or lambda body. The blocks in that body share the object."""

    def __init__(self) -> None:
        self.opened = False
        self.pending: set[int] = set()      # returns that hide the next SUBCASE of this level


class subcase_scope:
    """One pair of braces: a test case, a subcase, a lambda ("callback"), a loop, another block, or "outer" code."""

    def __init__(self, kind: str, level: subcase_level) -> None:
        self.kind = kind
        self.level = level
        self.returns: set[int] = set()      # of a loop: every return in it that leaves the test case
        self.repeats = False                # of a loop: it opens a SUBCASE in each round


def check_subcase_returns(path: pathlib.Path, code: str, findings: list[finding]) -> None:
    """A return after a SUBCASE of the same run hides each SUBCASE that would follow it, in the text or in a loop."""
    if "SUBCASE" not in code or "return" not in code:
        return

    # Save returns at each enclosing level that has opened a SUBCASE until we see another one there. The same
    # return can hide siblings at more than one level. Report it once at its own line.
    scopes = [subcase_scope("outer", subcase_level())]
    hidden: set[int] = set()
    for token in SUBCASE_TOKEN_PATTERN.finditer(code):
        if token[0] == "}":
            if len(scopes) > 1:
                closed = scopes.pop()
                if closed.repeats:
                    hidden.update(closed.returns)
        elif token[0] == "return":
            for scope in reversed(scopes):
                if scope.kind == "loop":
                    scope.returns.add(token.start())
                if scope.level.opened:
                    scope.level.pending.add(token.start())
                if scope.kind in ("callback", "test"):
                    break
        elif token.lastgroup is None and scopes[-1].kind != "outer":
            # A loop or conditional around a subcase adds no level to doctest's tree.
            kind = "loop" if opens_loop(code, token.start()) else "block"
            scopes.append(subcase_scope(kind, scopes[-1].level))
        else:
            if token.lastgroup == "subcase":
                level = scopes[-1].level
                hidden.update(level.pending)
                level.pending.clear()
                level.opened = True
                for scope in reversed(scopes):
                    if scope.level is not level:
                        break
                    scope.repeats = scope.kind == "loop"
            scopes.append(subcase_scope(token.lastgroup or "outer", subcase_level()))
    for offset in sorted(hidden):
        findings.append(finding(
            path, line_of(code, offset), "subcase-return",
            "return hides a later SUBCASE, or one of the loop's next round, from doctest. Guard the code after it "
            "instead."))


def check_forbidden_in_tests(path: pathlib.Path, code: str, findings: list[finding]) -> None:
    for pattern, message in FORBIDDEN_IN_TESTS:
        for match in pattern.finditer(code):
            findings.append(finding(
                path, line_of(code, match.start()), "forbidden-in-tests",
                f"{message} (08_testing.md 5.1; list the file in tools/style_exceptions.json with a reason "
                f"when the design allows it)"))


def check_thread_outside_jobs(path: pathlib.Path, code: str, in_jobs_area: bool, findings: list[finding]) -> None:
    """Test code has its own rule (forbidden-in-tests) with an exception table; this one has no exceptions.

    The two jobs folders of core may name std::thread / std::jthread (in_jobs_area); std::async and the raw
    operating-system thread calls are reported there as well.
    """
    if not in_jobs_area:
        for match in THREAD_PATTERN.finditer(code):
            findings.append(finding(
                path, line_of(code, match.start()), "thread-outside-jobs",
                f"{match.group(0)} outside core::jobs: hold a core::jobs::dedicated_thread or use the job_system "
                f"(docs/CONVENTIONS.md 3, 10_core.md C4)"))
    for match in UNOWNED_THREAD_PATTERN.finditer(code):
        name = match.group(1) or match.group(2)
        findings.append(finding(
            path, line_of(code, match.start()), "thread-outside-jobs",
            f"{name} creates a thread that core::jobs does not own: hold a core::jobs::dedicated_thread or use "
            f"the job_system (docs/CONVENTIONS.md 3, 10_core.md C4)"))


def check_pragma_once(path: pathlib.Path, code_lines: list[str], findings: list[finding]) -> None:
    for number, line in enumerate(code_lines, start=1):
        stripped = line.strip()
        if not stripped:
            continue
        if stripped.startswith("#pragma once"):
            return
        findings.append(finding(path, number, "pragma-once", "header does not start with #pragma once"))
        return
    findings.append(finding(path, 1, "pragma-once", "header has no #pragma once"))


def check_enum_class(path: pathlib.Path, code: str, findings: list[finding]) -> None:
    for match in PLAIN_ENUM_PATTERN.finditer(code):
        name = match.group(1) or "<anonymous>"
        if name.endswith("_flags"):
            continue
        findings.append(finding(
            path, line_of(code, match.start()), "enum-class",
            f"enum '{name}' is not an enum class (docs/CONVENTIONS.md 3)"))


def check_windows_macro_names(path: pathlib.Path, code: str, findings: list[finding]) -> None:
    for match in ENUM_PATTERN.finditer(code):
        body_start = match.end()
        depth = 1
        index = body_start
        while index < len(code) and depth > 0:
            if code[index] == "{":
                depth += 1
            elif code[index] == "}":
                depth -= 1
            index += 1
        body = code[body_start:index - 1]
        offset = body_start
        for enumerator in body.split(","):
            identifier = IDENTIFIER_PATTERN.match(enumerator)
            if identifier and identifier.group(1) in WINDOWS_MACRO_NAMES:
                findings.append(finding(
                    path, line_of(code, offset + identifier.start(1)), "windows-macro",
                    f"enumerator '{identifier.group(1)}' is a Windows macro name"))
            offset += len(enumerator) + 1

    for match in CONSTANT_PATTERN.finditer(code):
        name = match.group("name")
        if name not in WINDOWS_MACRO_NAMES:
            continue
        # docs/CONVENTIONS.md 1: a constexpr name is a constant, but `const float near = 1.0f;` is a local
        # variable (camelCase); only an ALL_CAPS const name is a constant.
        if match.group("keyword") == "const" and not CONSTANT_NAME_PATTERN.fullmatch(name):
            continue
        findings.append(finding(
            path, line_of(code, match.start("name")), "windows-macro",
            f"constant '{name}' is a Windows macro name"))

    for match in DEFINE_PATTERN.finditer(code):
        name = match.group(1)
        if name in WINDOWS_MACRO_NAMES:
            findings.append(finding(
                path, line_of(code, match.start(1)), "windows-macro",
                f"macro '{name}' redefines a Windows macro name"))


def check_lifecycle_spelling(path: pathlib.Path, code: str, findings: list[finding]) -> None:
    """Reports every identifier of 'code' (comments and literals already blanked) that spells initialise or
    finalise the American way, unless it is a name other code owns (AMERICAN_LIFECYCLE_NAMES). The target of an
    #include directive is a file name and is not read."""
    identifiers = INCLUDE_LINE_PATTERN.sub(lambda directive: " " * len(directive.group(0)), code)
    for match in IDENTIFIER_TOKEN_PATTERN.finditer(identifiers):
        name = match.group(0)
        if not AMERICAN_LIFECYCLE_PATTERN.search(name) or name in AMERICAN_LIFECYCLE_NAMES:
            continue
        findings.append(finding(
            path, line_of(identifiers, match.start()), "lifecycle-spelling",
            f"'{name}' spells a lifecycle word the American way: identifiers use initialise / finalise "
            f"(code sweep F623, docs/reviews/code_sweep_2026-11-12_decisions.md); a name another library owns goes "
            f"in AMERICAN_LIFECYCLE_NAMES"))


def spliced_lines(code_lines: list[str], literal_lines: list[str]) -> list[tuple[int, str, str]]:
    """(line, code, literal) of each logical line of a file: a line whose code ends in a backslash goes on with the
    next one, as the compiler splices them before it reads a directive (translation phase 2), numbered by its first
    physical line. Where a line ends in a backslash is read from the code (code_lines), and both copies are joined
    there, so they stay aligned."""
    lines: list[tuple[int, str, str]] = []
    index = 0
    while index < len(code_lines):
        number = index + 1
        code = code_lines[index]
        literal = literal_lines[index] if index < len(literal_lines) else ""
        while code.endswith("\\") and index + 1 < len(code_lines):
            index += 1
            code = code[:-1] + code_lines[index]
            literal = (literal[:-1] if literal.endswith("\\") else literal) + (
                literal_lines[index] if index < len(literal_lines) else "")
        lines.append((number, code, literal))
        index += 1
    return lines


def include_directives(code_lines: list[str], literal_lines: list[str]) -> list[tuple[int, str, str]]:
    """(line, delimiter, target) of each #include directive of a file: '<' or '"' with the header it names, or '' with
    the macro that names it. A line is a directive only where the code with comments and string literals blanked
    (code_lines) has one, so an "#include" in the text of a raw string literal is not; the target is read from the copy
    that keeps the literals (literal_lines). The lines are read spliced (spliced_lines), so a directive broken over
    lines by a backslash is one, and #include_next and the %:include digraph are directives too."""
    directives: list[tuple[int, str, str]] = []
    for number, code_line, literal_line in spliced_lines(code_lines, literal_lines):
        if not INCLUDE_DIRECTIVE_PATTERN.match(code_line):
            continue
        named = INCLUDE_PATTERN.match(literal_line)
        if named:
            directives.append((number, named.group(1), named.group(2)))
            continue
        macro = MACRO_INCLUDE_PATTERN.match(code_line)
        if macro:
            directives.append((number, "", macro.group(1)))
    return directives


def is_normalised_path(key: str) -> bool:
    """True for a repository-relative path written as the checker writes the files it checks: forward slashes, no '.'
    or '..' part, nothing before the first folder and no empty part."""
    path = pathlib.PurePosixPath(key)
    return ("\\" not in key and ":" not in key and key != "" and not path.is_absolute() and path.as_posix() == key
            and not any(part in (".", "..") for part in path.parts))


def is_normalised_source_path(key: str) -> bool:
    """True for a repository-relative path of a C++ source written as the checker writes the files it checks."""
    return is_normalised_path(key) and pathlib.PurePosixPath(key).suffix in SOURCE_SUFFIXES


def in_kit_only_scope(relative: pathlib.PurePosixPath) -> bool:
    """True for a path inside one of the folders the kit-only rule covers (KIT_ONLY_SCOPE)."""
    return any(relative.is_relative_to(folder) for folder in KIT_ONLY_SCOPE)


class kit_only_rule:
    """The kit-only rule over one run (docs/design/04b_editor_widget_kit.md 3.16.7): it covers every C++ source under
    KIT_ONLY_SCOPE but the exceptions (a file's path, or a folder's ending in '/', mapped to the reason the file must
    reach ImGui). It keeps the exceptions that covered a checked file and those that covered one reaching ImGui, so
    that an exception matching no checked file, and one no longer needed, can be reported; and, read once per run,
    each repository header's includes and how it reaches ImGui."""

    def __init__(self, root: pathlib.Path, exceptions: dict[str, str]) -> None:
        self.root = root
        self.exceptions = exceptions
        self.folders = tuple(sorted(entry for entry in exceptions if entry.endswith("/")))
        self.matched: set[str] = set()
        self.needed: set[str] = set()
        self.includes: dict[pathlib.Path, list[tuple[str, str, pathlib.Path | None]]] = {}
        self.reach: dict[pathlib.Path, str | None] = {}

    def exception_of(self, relative: pathlib.PurePosixPath) -> str | None:
        """The exception that covers a file: its own entry, or the folder entry it lies under; None for none."""
        key = relative.as_posix()
        if key in self.exceptions:
            return key
        return next((folder for folder in self.folders if key.startswith(folder)), None)

    def check_file(
        self,
        path: pathlib.Path,
        relative: pathlib.PurePosixPath,
        code_lines: list[str],
        literal_lines: list[str],
        findings: list[finding],
    ) -> None:
        """The rule for one file of the run: nothing outside the scope; for a covered file, its findings; for an
        excepted one, no finding, but whether its exception matched a file and was needed."""
        if not in_kit_only_scope(relative):
            return
        exception = self.exception_of(relative)
        found: list[finding] = []
        self.check(path, code_lines, literal_lines, found)
        if exception is None:
            findings.extend(found)
            return
        self.matched.add(exception)
        if found:
            self.needed.add(exception)

    def unmatched(self) -> list[str]:
        """The exceptions no checked file matched: a file that is gone, a path whose case differs from the file's, or a
        file in a folder the checker skips. Meaningful on a whole-repository run only."""
        return sorted(set(self.exceptions) - self.matched)

    def unneeded(self) -> list[str]:
        """The exceptions whose files all draw without ImGui now, so the rule could cover them. Meaningful on a
        whole-repository run only."""
        return sorted(self.matched - self.needed)

    def check(
        self,
        path: pathlib.Path,
        code_lines: list[str],
        literal_lines: list[str],
        findings: list[finding],
    ) -> None:
        """The rule's findings for one file: its ImGui includes, its includes through a macro (which cannot be
        followed), the repository headers it includes that reach ImGui, and ImGui names in its code (code_lines has
        comments and string literals blanked; literal_lines keeps the include targets)."""
        for number, delimiter, target in include_directives(code_lines, literal_lines):
            if not delimiter:
                findings.append(finding(
                    path, number, "kit-only",
                    f"includes through the macro {target}, which this rule cannot follow: name each header; "
                    f"{KIT_ONLY_ADVICE}"))
                continue
            shown = f"<{target}>" if delimiter == "<" else f"\"{target}\""
            resolved = self.resolve(path, delimiter, target)
            if resolved is None and IMGUI_HEADER_PATTERN.search(target):
                findings.append(finding(path, number, "kit-only", f"includes {shown}; {KIT_ONLY_ADVICE}"))
                continue
            if resolved is None:
                continue
            chain = self.reach_of_imgui(resolved)
            if chain is not None:
                findings.append(finding(
                    path, number, "kit-only",
                    f"includes {shown}, which reaches ImGui ({target} -> {chain}); take ImGui-free helpers "
                    f"(editor/ui/ui_common.h); {KIT_ONLY_ADVICE}"))
        for number, line in enumerate(code_lines, start=1):
            if INCLUDE_DIRECTIVE_PATTERN.match(line):
                continue
            match = IMGUI_NAME_PATTERN.search(line)
            if match:
                findings.append(finding(
                    path, number, "kit-only", f"uses ImGui ({match.group(0).rstrip(':')}); {KIT_ONLY_ADVICE}"))

    def resolve(self, including: pathlib.Path, delimiter: str, target: str) -> pathlib.Path | None:
        """The repository header an include names, looked up as the compiler does: a quoted include next to the
        including file first, then either kind under the module include roots (engine/include, engine/src). None for a
        header that is none of them (a standard, third-party or generated one)."""
        bases = [self.root / directory for directory in KIT_ONLY_INCLUDE_ROOTS]
        if delimiter == '"':
            bases.insert(0, including.parent)
        for base in bases:
            candidate = base / target
            if candidate.is_file():
                return candidate.resolve()
        return None

    def header_includes(self, header: pathlib.Path) -> list[tuple[str, str, pathlib.Path | None]]:
        """(delimiter, target, the repository header it resolves to) of each include of a header, read once per run. A
        macro include has no delimiter and resolves to nothing: a followed header may include through a macro (the
        scripting API's table does), and what it names is unknown here."""
        if header not in self.includes:
            text = header.read_text(encoding="utf-8", errors="replace")
            code_lines = strip_comments(text).split("\n")
            literal_lines = strip_comments(text, keep_strings=True).split("\n")
            self.includes[header] = [
                (delimiter, target, self.resolve(header, delimiter, target) if delimiter else None)
                for _, delimiter, target in include_directives(code_lines, literal_lines)
            ]
        return self.includes[header]

    def reach_of_imgui(self, header: pathlib.Path) -> str | None:
        """How a repository header reaches ImGui through its includes, as the shortest chain of include targets
        ("editor/ui/deeper.h -> imgui.h"), or None when it does not.

        A breadth-first search from the header itself, so the answer does not depend on what was checked before, and
        an include cycle simply ends where it closes. Where a header's includes resolve depends on that header alone,
        so a search that finds nothing proves the same of every header it visited: all of them are cached as not
        reaching, and later searches skip them. A chain is cached for the header it starts from only."""
        if header in self.reach:
            return self.reach[header]
        previous: dict[pathlib.Path, tuple[pathlib.Path, str] | None] = {header: None}
        queue = collections.deque([header])
        found: tuple[pathlib.Path, str] | None = None
        while queue and found is None:
            current = queue.popleft()
            for delimiter, target, resolved in self.header_includes(current):
                if delimiter and resolved is None and IMGUI_HEADER_PATTERN.search(target):
                    found = (current, target)
                    break
                if resolved is None or resolved in previous:
                    continue
                if resolved in self.reach and self.reach[resolved] is None:
                    continue
                previous[resolved] = (current, target)
                queue.append(resolved)

        if found is None:
            for visited in previous:
                self.reach[visited] = None
            return None

        including, target = found
        steps = [target]
        step = previous[including]
        while step is not None:
            including, target = step
            steps.append(target)
            step = previous[including]
        chain = " -> ".join(reversed(steps))
        self.reach[header] = chain
        return chain


def check_includes(
    path: pathlib.Path,
    relative: pathlib.PurePosixPath,
    code_lines: list[str],
    literal_lines: list[str],
    findings: list[finding],
) -> None:
    """The third-party-include and doctest-include rules over the file's #include directives (include_directives(), so
    the text of a raw string literal is not one). An include through a macro names no header these rules can judge."""
    is_public_header = relative.parts[:2] == ("engine", "include")
    is_test_code = relative.parts[:1] == ("tests",)
    for number, delimiter, target in include_directives(code_lines, literal_lines):
        if not delimiter:
            continue
        quoted = delimiter == '"'
        if is_public_header and not is_allowed_public_include(target, quoted, relative):
            findings.append(finding(
                path, number, "third-party-include",
                f"public header includes {include_spelling(target, quoted)}; public headers include only Conjure "
                f"and C++ standard library headers (glm only through conjure/core/math/glm_types.h)"))
        if is_test_code and is_doctest_include(target) and relative not in DOCTEST_ALLOWED_HEADERS:
            findings.append(finding(
                path, number, "doctest-include",
                f"include \"conjure/testing/doctest.h\" instead of {include_spelling(target, quoted)}"))


def is_doctest_include(target: str) -> bool:
    """True for an include of doctest itself: a header under doctest/ or the bare single-file doctest.h."""
    return target.startswith("doctest/") or target == "doctest.h"


def is_third_party_library(target: str, quoted: bool) -> bool:
    """True when an include in test code names a third-party library header (08_testing.md 5.1): any include under
    THIRD_PARTY_INCLUDE_ROOTS, or an angle include that include_group puts in the third-party group (a directory
    prefix outside SYSTEM_INCLUDE_DIRECTORIES, or a known single-file library). Conjure headers, doctest (the
    doctest-include rule's) and operating-system headers are not; a quoted include outside the roots is a helper
    next to the file or a private engine header."""
    if target.startswith("conjure/") or is_doctest_include(target):
        return False
    if target.lower() in OPERATING_SYSTEM_HEADERS:
        return False
    if target.startswith(THIRD_PARTY_INCLUDE_ROOTS):
        return True
    if quoted:
        return False
    return include_group(target, False, None) == GROUP_THIRD_PARTY


def check_third_party_in_test(
    path: pathlib.Path,
    relative: pathlib.PurePosixPath,
    code_lines: list[str],
    literal_lines: list[str],
    exceptions: exception_use,
    findings: list[finding],
) -> None:
    """Reports every third-party library include of a test file (include_directives(), so the text of a raw string
    literal is none), conditional ones included (a library reached only under #if is still reached); an include
    through a macro names no header to judge. A file listed under "third_party_in_tests" reports none; it is marked
    seen, and needed when it still includes one, so that main can report an entry that has gone stale."""
    key = relative.as_posix()
    excepted = exceptions.covers(key)
    for number, delimiter, target in include_directives(code_lines, literal_lines):
        if not delimiter:
            continue
        quoted = delimiter == '"'
        if not is_third_party_library(target, quoted):
            continue
        if excepted:
            exceptions.needed.add(key)
            continue
        findings.append(finding(
            path, number, "third-party-include-in-test",
            f"test code includes the third-party header {include_spelling(target, quoted)}; test through the public "
            f"API (08_testing.md 5.1), or list the file under \"third_party_in_tests\" in tools/style_exceptions.json "
            f"with a reason when it drives the library directly"))


def is_allowed_public_include(target: str, quoted: bool, relative: pathlib.PurePosixPath) -> bool:
    """True for an include a public header may carry (docs/CONVENTIONS.md 2): a Conjure header, a bare C++
    standard library name (<vector>, <cstdint>), or glm inside conjure/core/math/glm_types.h. Everything else
    is rejected, so a third-party or operating-system header needs no list entry to be caught. A Conjure header
    in angle brackets is left to the include-order rule."""
    if target.startswith("conjure/"):
        return True
    if quoted:
        return False
    if target.startswith("glm/"):
        return relative == GLM_ALLOWED_HEADER
    return "/" not in target and "." not in target


def own_module(relative: pathlib.PurePosixPath) -> str | None:
    """The module whose headers count as "own" for a file: conjure/<module>/ for engine code, the
    executable's name for editor/ and runtime/, the test support headers (conjure/testing/) for tests."""
    parts = relative.parts
    if parts[:3] == ("engine", "include", "conjure") and len(parts) > 4:
        return parts[3]
    if parts[:2] == ("engine", "src") and len(parts) > 3:
        return parts[2]
    if parts[:1] in (("editor",), ("runtime",)):
        return parts[0]
    if parts[:1] == ("tests",):
        return "testing"
    return None


def include_group(target: str, quoted: bool, own: str | None) -> int:
    if target.startswith("conjure/"):
        module = target.split("/")[1] if "/" in target[len("conjure/"):] else ""
        return GROUP_OWN if module == own else GROUP_CONJURE
    if quoted:
        # "core/jobs/thread_name.h" is a private Conjure header reached through engine/src: its first
        # component is the module. A bare "math_test.h" is a helper next to the file, so the file's own.
        if "/" not in target:
            return GROUP_OWN
        return GROUP_OWN if target.split("/")[0] == own else GROUP_CONJURE
    if target.startswith(SYSTEM_INCLUDE_DIRECTORIES):
        return GROUP_SYSTEM
    if "/" in target or target.startswith(THIRD_PARTY_FLAT_HEADER_PREFIXES):
        return GROUP_THIRD_PARTY
    return GROUP_SYSTEM


def check_include_order(
    path: pathlib.Path,
    relative: pathlib.PurePosixPath,
    code_lines: list[str],
    literal_lines: list[str],
    findings: list[finding],
) -> None:
    """Only unconditional includes (preprocessor depth 0) take part: platform switches legitimately
    pick different system headers per branch. The conditionals are read on code_lines and the includes are
    include_directives(), so neither can come from the text of a raw string literal; an include through a macro
    names no header to order."""
    own = own_module(relative)
    includes = {
        number: (delimiter, target)
        for number, delimiter, target in include_directives(code_lines, literal_lines)
        if delimiter
    }
    depth = 0
    highest_group = -1
    highest_target = ""
    previous: tuple[int, int, str] | None = None   # (line, group, target) of the previous include
    for number, line in enumerate(code_lines, start=1):
        directive = DIRECTIVE_PATTERN.match(line)
        if directive and directive.group(1) in ("if", "ifdef", "ifndef"):
            depth += 1
            continue
        if directive and directive.group(1) == "endif":
            depth = max(depth - 1, 0)
            continue
        if number not in includes or depth > 0:
            continue

        delimiter, target = includes[number]
        quoted = delimiter == '"'
        if target.startswith("conjure/") and not quoted:
            findings.append(finding(
                path, number, "include-order", f"Conjure header <{target}> must be included with quotes"))
        if quoted and target.startswith(THIRD_PARTY_INCLUDE_ROOTS):
            findings.append(finding(
                path, number, "include-order", f"third-party header \"{target}\" must use angle brackets"))

        group = include_group(target, quoted, own)
        if group < highest_group:
            findings.append(finding(
                path, number, "include-order",
                f"{GROUP_NAMES[group]} header {target} comes after the {GROUP_NAMES[highest_group]} header "
                f"{highest_target}; order is own module, other Conjure, third-party, standard library"))
        elif previous is not None and previous[0] == number - 1 and previous[1] != group:
            findings.append(finding(
                path, number, "include-order",
                f"separate the {GROUP_NAMES[group]} includes from the {GROUP_NAMES[previous[1]]} includes "
                f"with a blank line"))

        if group > highest_group:
            highest_group = group
            highest_target = target
        previous = (number, group, target)


def load_exceptions(root: pathlib.Path) -> dict[str, dict[str, str]]:
    """The parsed tools/style_exceptions.json (empty when absent); usage_error when it is malformed."""
    path = root / "tools" / "style_exceptions.json"
    if not path.exists():
        return {}
    try:
        with path.open(encoding="utf-8") as stream:
            data = json.load(stream)
    except ValueError as error:
        raise usage_error(f"{path}: {error}") from error
    if not isinstance(data, dict):
        raise usage_error(f"{path}: expected a JSON object")
    return data


def exception_table(exceptions: dict[str, dict[str, str]], key: str) -> dict[str, str]:
    """One table of style_exceptions.json (path -> reason); usage_error when it is not one."""
    table = exceptions.get(key, {})
    if not isinstance(table, dict) or not all(isinstance(value, str) for value in table.values()):
        raise usage_error(f"tools/style_exceptions.json: {key} must map paths to reasons")
    return table


def kit_only_exceptions_table(exceptions: dict[str, dict[str, str]]) -> dict[str, str]:
    """The kit_only_exceptions table of style_exceptions.json (path -> reason); usage_error when it is not a table, when
    an entry is neither a C++ source's nor a folder's ('/' at its end) repository-relative path written as the checker
    writes the files it checks (it could never match one), lies outside the rule's folders, is one of them or lies
    under another entry's folder (two entries would cover one file), and for the 'kit_only' table of the migration,
    which listed the covered files where the rule now covers every editor source."""
    if "kit_only" in exceptions:
        raise usage_error(
            "tools/style_exceptions.json: 'kit_only' listed the files the kit-only rule covered during the migration; "
            "the rule now covers every editor source, and 'kit_only_exceptions' lists the files allowed to reach ImGui")
    table = exception_table(exceptions, "kit_only_exceptions")
    scope = ", ".join(f"{folder}/" for folder in KIT_ONLY_SCOPE)
    for key in table:
        folder = key.endswith("/")
        written = is_normalised_path(key[:-1]) if folder else is_normalised_source_path(key)
        if not written:
            raise usage_error(
                f"tools/style_exceptions.json: kit_only_exceptions entry '{key}' must be the repository-relative path "
                f"of a C++ source, or of a folder ending in '/', with forward slashes and no '.' or '..' part")
        path = pathlib.PurePosixPath(key[:-1] if folder else key)
        if not in_kit_only_scope(path) or path in KIT_ONLY_SCOPE:
            raise usage_error(
                f"tools/style_exceptions.json: kit_only_exceptions entry '{key}' must lie inside one of the folders "
                f"the kit-only rule covers ({scope}), and not be one of them")
        container = next((other for other in table if other != key and other.endswith("/") and key.startswith(other)),
                         None)
        if container is not None:
            raise usage_error(
                f"tools/style_exceptions.json: kit_only_exceptions entry '{key}' lies under the entry '{container}'; "
                f"list each file once")
    return table


def mirrored_headers(root: pathlib.Path) -> list[tuple[pathlib.Path, pathlib.Path, str, tuple[str, ...]]]:
    """(header, test root, exception key, the header's sub-directory below its module) of every header that
    needs a test file."""
    pairs: list[tuple[pathlib.Path, pathlib.Path, str, tuple[str, ...]]] = []

    include_root = root / "engine" / "include" / "conjure"
    if include_root.is_dir():
        for header in sorted(include_root.rglob("*.h")):
            parts = header.relative_to(include_root).parts
            pairs.append((header, root / "tests" / parts[0], header.relative_to(root / "engine" / "include").as_posix(),
                          parts[1:-1]))

    support_root = root / "tests" / "support" / "include" / "conjure" / "testing"
    if support_root.is_dir():
        for header in sorted(support_root.glob("*.h")):
            pairs.append((header, root / "tests" / "support" / "tests",
                          header.relative_to(root / "tests" / "support" / "include").as_posix(), ()))

    # The engine-level support library (tests/support/engine) mirrors its headers into its own self-test
    # directory; the key carries the "engine/" prefix so an exception can name either library's header.
    engine_support_root = root / "tests" / "support" / "engine" / "include" / "conjure" / "testing"
    if engine_support_root.is_dir():
        for header in sorted(engine_support_root.glob("*.h")):
            pairs.append((header, root / "tests" / "support" / "tests" / "engine",
                          "engine/" + header.relative_to(root / "tests" / "support" / "engine" / "include").as_posix(),
                          ()))

    # The benchmark harness (tests/benchmarks/include/conjure/bench) has its self-tests in tests/benchmarks/tests.
    bench_root = root / "tests" / "benchmarks" / "include" / "conjure" / "bench"
    if bench_root.is_dir():
        for header in sorted(bench_root.glob("*.h")):
            pairs.append((header, root / "tests" / "benchmarks" / "tests", f"bench/{header.name}", ()))
    return pairs


def is_listed_in_cmake(test_file: pathlib.Path, test_root: pathlib.Path, listings: dict[pathlib.Path, str]) -> bool:
    """True when a CMakeLists.txt in the test file's directory or an ancestor up to 'test_root' names it, so the
    file is built. 'listings' caches the text of every CMakeLists.txt read."""
    name = re.compile(rf"(?<![\w.-]){re.escape(test_file.name)}(?![\w.])")
    directory = test_file.parent
    while True:
        listing = directory / "CMakeLists.txt"
        if listing not in listings:
            listings[listing] = listing.read_text(encoding="utf-8", errors="replace") if listing.is_file() else ""
        if name.search(listings[listing]):
            return True
        if directory == test_root or directory == directory.parent:
            return False
        directory = directory.parent


def check_tests_mirror_headers(root: pathlib.Path, exceptions: exception_use) -> list[finding]:
    """One test file per public header (08_testing.md 5.1): test_<stem>.cpp under the header's test root, in
    the header's sub-directory when the stem occurs more than once, listed in a CMakeLists.txt and mirroring no
    other header."""
    findings: list[finding] = []
    listings: dict[pathlib.Path, str] = {}
    claimed: dict[pathlib.Path, str] = {}
    for header, test_root, key, sub_directory in mirrored_headers(root):
        expected = f"test_{header.stem}.cpp"
        if exceptions.covers(key):
            continue
        shown_root = test_root.relative_to(root).as_posix()
        candidates = sorted(test_root.rglob(expected)) if test_root.is_dir() else []
        if not candidates:
            findings.append(finding(
                header, 1, "tests-mirror-headers",
                f"no {shown_root}/**/{expected} for this header "
                f"(add it or list the header in tools/style_exceptions.json with a reason)"))
            continue
        test_file = candidates[0]
        if len(candidates) > 1:
            test_file = test_root.joinpath(*sub_directory, expected)
            if test_file not in candidates:
                findings.append(finding(
                    header, 1, "tests-mirror-headers",
                    f"several {expected} under {shown_root}; keep the test in the header's sub-directory "
                    f"({'/'.join((shown_root, *sub_directory, expected))})"))
                continue
        shown_test = test_file.relative_to(root).as_posix()
        if not is_listed_in_cmake(test_file, test_root, listings):
            findings.append(finding(
                header, 1, "tests-mirror-headers", f"{shown_test} is not listed in any CMakeLists.txt"))
            continue
        first = claimed.setdefault(test_file, key)
        if first != key:
            findings.append(finding(
                header, 1, "tests-mirror-headers",
                f"{shown_test} already mirrors {first}; one test file per public header (08_testing.md 5.1)"))

    for key in exceptions.unseen():
        findings.append(finding(
            root / "tools" / "style_exceptions.json", 1, "tests-mirror-headers",
            f"exception '{key}' names a header that does not exist; remove it"))
    return findings


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tests-mirror-headers", action="store_true",
                        help="also check that every public header has a test file")
    parser.add_argument("--root", default=str(ROOT), help="repository root (default: the parent of tools/)")
    parser.add_argument("paths", nargs="*", help="files or directories to check (default: the whole repository)")
    args = parser.parse_args(argv)

    root = pathlib.Path(args.root).resolve()
    if not root.is_dir():
        print(f"check_style: {root} is not a directory", file=sys.stderr)
        return 2

    try:
        exceptions = load_exceptions(root)
        forbidden_exceptions = exception_use(exception_table(exceptions, "forbidden_in_tests"))
        mirror_exceptions = exception_use(exception_table(exceptions, "tests_mirror_headers"))
        third_party_exceptions = exception_use(exception_table(exceptions, "third_party_in_tests"))
        kit_only = kit_only_rule(root, kit_only_exceptions_table(exceptions))
        files = iter_source_files(root, args.paths)
    except usage_error as error:
        print(f"check_style: {error}", file=sys.stderr)
        return 2

    findings: list[finding] = []
    for path in files:
        findings.extend(check_file(root, path, forbidden_exceptions, third_party_exceptions, kit_only))

    exceptions_path = root / "tools" / "style_exceptions.json"
    # An entry whose file was checked and includes no third-party header is stale on any run; one whose file was
    # never checked is only detectable on a whole-repository run.
    for key in third_party_exceptions.unneeded():
        findings.append(finding(
            exceptions_path, 1, "third-party-include-in-test",
            f"exception '{key}' names a file that includes no third-party header; remove it"))
    if not args.paths:
        for key in forbidden_exceptions.unseen():
            findings.append(finding(
                exceptions_path, 1, "forbidden-in-tests",
                f"exception '{key}' names a file that does not exist; remove it"))
        for key in third_party_exceptions.unseen():
            findings.append(finding(
                exceptions_path, 1, "third-party-include-in-test",
                f"exception '{key}' names no C++ source under tests/; remove it"))
        for key in kit_only.unmatched():
            findings.append(finding(
                exceptions_path, 1, "kit-only",
                f"kit_only_exceptions entry '{key}' matches no checked C++ source (the file is gone, the case of its "
                f"path differs or it lies in a folder the checker skips); name the file exactly or remove the entry"))
        for key in kit_only.unneeded():
            subject = "no source under it reaches" if key.endswith("/") else "the file no longer reaches"
            findings.append(finding(
                exceptions_path, 1, "kit-only",
                f"kit_only_exceptions entry '{key}' is not needed: {subject} ImGui; remove the entry, so that the "
                f"rule covers it"))

    if args.tests_mirror_headers:
        findings.extend(check_tests_mirror_headers(root, mirror_exceptions))

    for item in sorted(findings, key=lambda f: (f.path.as_posix(), f.line, f.rule)):
        print(item.format(root))

    summary = f"check_style: {len(files)} files, {len(findings)} finding(s)"
    print(summary)
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
