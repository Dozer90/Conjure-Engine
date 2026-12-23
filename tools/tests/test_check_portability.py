#!/usr/bin/env python3
"""Self-test for tools/check_portability.py (#222).

Each case builds a small repository in a temporary folder (the allowlist files, the gate header, CONVENTIONS.md
section 9, a third_party CMake list and the sources the case is about) and checks the findings: a listed loading site
and its admit call, a raw operating-system loader, a library's own startup entry point, the C# loaders, the
FetchContent classification, the table in CONVENTIONS.md, the existing-violation counts with their stale check,
the memory budgets and the calls that hand Windows a path in its usual form. The last case runs the checker over this
checkout, which must be clean. Runs as `python tools/check_portability.py --self-test` (the style-and-headers CI job);
no third-party test framework is needed.
"""

from __future__ import annotations

import importlib.util
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "check_portability.py"
REPOSITORY = HERE.parent.parent

GATE_HEADER = """#pragma once
namespace conjure::core {
    enum class runtime_component : u8 {
        GAME_MODULE = 0,
        WINDOW_SYSTEM = 1,
        COUNT = 2
    };
}
"""

COMPONENTS = {
    "version": 1,
    "shipped_code": {
        "roots": ["engine/src/", "engine/include/"],
        "not_shipped": ["engine/src/editor/"],
        "managed_roots": ["managed/Shipped/"],
    },
    "loader": {
        "files": ["engine/src/core/system/dynamic_library_windows.cpp"],
        "gate_header": "engine/include/conjure/core/runtime_loading.h",
        "gate_source": "engine/src/core/system/runtime_loading.cpp",
    },
    "entries": [
        {
            "name": "Game module", "component": "game_module", "loads": "modules", "identity": "hash",
            "export": "listed",
            "sites": [{"file": "engine/src/modules/module_loader.cpp", "call": "dynamic_library::load",
                       "gate": "admit"}],
            "managed_sites": ["managed/Shipped/Loader.cs"],
        },
        {
            "name": "GLFW window-system libraries", "component": "window_system", "loads": "X11",
            "identity": "system", "export": "listed", "libraries": ["libX11.so.6"],
            "sites": [{"file": "engine/src/platform/glfw_context.cpp", "call": "glfwInit", "gate": "startup"}],
        },
    ],
    "third_party": {"dependencies": {"glfw": {"loads_code": True, "entries": ["GLFW window-system libraries"]},
                                     "glm": {"loads_code": False}}},
}

CONVENTIONS = """# Conventions

## 9. Console portability

- Runtime-loaded components come from an allowlist kept in `tools/portability/runtime_components.json`.

  | Component | What it loads |
  |---|---|
  | Game module | the native modules |
  | GLFW window-system libraries | `libX11.so.6` |

- All file IO goes through `core::vfs`.

## 10. Next
"""

MODULE_LOADER = """#include "conjure/core/runtime_loading.h"
namespace conjure::modules {
    result<void> open_module_binary(const std::filesystem::path &binaryPath) {
        const result<void> admitted = runtime_loading::admit(runtime_component::GAME_MODULE, binaryPath);
        if (!admitted.has_value()) {
            return admitted;
        }
        auto loaded = core::dynamic_library::load(binaryPath);
        return {};
    }
}
"""


def base_files() -> dict[str, str]:
    return {
        "tools/portability/runtime_components.json": json.dumps(COMPONENTS),
        "tools/portability/existing_violations.json": json.dumps(
            {"version": 1, "file_io": {}, "os_headers": {}, "graphics_api": {}, "unbudgeted": []}),
        "tools/portability/memory_budgets.json": json.dumps(
            {"version": 1, "subsystems": [{"module": "core", "budget": "1 MiB of arenas",
                                           "checked_by": "tests/core/test_budget.cpp"}]}),
        "tools/portability/plain_path_calls.json": json.dumps({"version": 1, "calls": []}),
        "engine/CMakeLists.txt": "set(CONJURE_ENGINE_MODULES\n    core\n    editor\n)\n",
        "engine/include/conjure/core/runtime_loading.h": GATE_HEADER,
        "engine/src/core/system/runtime_loading.cpp": "void runtime_loading::set_enforced(bool on) noexcept {}\n",
        "engine/src/core/system/dynamic_library_windows.cpp":
          "result<dynamic_library> dynamic_library::load(const path &p) { return LoadLibraryExW(p.c_str()); }\n",
        "engine/src/modules/module_loader.cpp": MODULE_LOADER,
        "engine/src/platform/glfw_context.cpp": "void start() { glfwInit(); }\n",
        "managed/Shipped/Loader.cs": "class Loader { void Run() { Assembly.LoadFrom(path); } }\n",
        "third_party/CMakeLists.txt":
          "FetchContent_Declare(glfw GIT_REPOSITORY x)\nFetchContent_Declare(\n  glm\n  URL y)\n",
        "docs/CONVENTIONS.md": CONVENTIONS,
    }


def load_tool():
    specification = importlib.util.spec_from_file_location("check_portability", TOOL)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    # dataclasses look their module up in sys.modules while the class is created.
    sys.modules[specification.name] = module
    specification.loader.exec_module(module)
    return module


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def run(tool, changes: dict[str, str | None]) -> list:
    """The findings for the base repository with 'changes' applied (None removes a file)."""
    files = base_files()
    for path, text in changes.items():
        if text is None:
            files.pop(path, None)
        else:
            files[path] = text
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        for path, text in files.items():
            (root / path).parent.mkdir(parents=True, exist_ok=True)
            (root / path).write_text(text, encoding="utf-8", newline="\n")
        return tool.check_repository(tool.repository(root, sorted(files)))


def rules(findings) -> list[tuple[str, str, int]]:
    return [(item.rule, item.path, item.line) for item in findings]


def the_base_passes(tool) -> None:
    findings = run(tool, {})
    check(not findings, f"the fixture is clean: {[str(item) for item in findings]}")


def listed_sites_and_admit_calls(tool) -> None:
    unlisted = run(tool, {"engine/src/scripting/other.cpp": "void f() {\n    dynamic_library::load(p);\n}\n"})
    check(rules(unlisted) == [("unlisted-site", "engine/src/scripting/other.cpp", 2)],
          f"a load outside every listed site: {rules(unlisted)}")
    withoutAdmit = MODULE_LOADER.replace(
      "runtime_loading::admit(runtime_component::GAME_MODULE, binaryPath)", "check(binaryPath)")
    missing = run(tool, {"engine/src/modules/module_loader.cpp": withoutAdmit})
    check(rules(missing) == [("missing-admit", "engine/src/modules/module_loader.cpp", 8)],
          f"a listed load without its admit call: {rules(missing)}")
    wrongComponent = MODULE_LOADER.replace("GAME_MODULE", "WINDOW_SYSTEM")
    check([item.rule for item in run(tool, {"engine/src/modules/module_loader.cpp": wrongComponent})]
          == ["missing-admit"], "the admit call names the site's own component")
    inOtherFunction = ("void gate(const path &p) {\n    runtime_loading::admit(runtime_component::GAME_MODULE, p);\n}\n"
                       "void open(const path &p) {\n    if (p.empty()) {\n        return;\n    }\n"
                       "    dynamic_library::load(p);\n}\n")
    check(rules(run(tool, {"engine/src/modules/module_loader.cpp": inOtherFunction}))
          == [("missing-admit", "engine/src/modules/module_loader.cpp", 8)],
          "an admit call in another function does not count")
    atNamespaceScope = ("void gate(const path &p) {\n    runtime_loading::admit(runtime_component::GAME_MODULE, p);\n}\n"
                        "auto opened = [] { return dynamic_library::load(p); };\n")
    check(rules(run(tool, {"engine/src/modules/module_loader.cpp": atNamespaceScope}))
          == [("missing-admit", "engine/src/modules/module_loader.cpp", 4)],
          "a load in no function is reported, whatever admit calls come before it in the file")
    commented = "// dynamic_library::load(p) is not called here\nconst char *text = \"dynamic_library::load(\";\n"
    stale = run(tool, {"engine/src/modules/module_loader.cpp": commented})
    check(rules(stale) == [("stale-site", "tools/portability/runtime_components.json", 1)],
          f"comments and strings are no loads, and the listed site is stale: {rules(stale)}")
    editor = run(tool, {"engine/src/editor/plugin_host.cpp": "void f() { dynamic_library::load(p); }\n"})
    check(not editor, "the editor is not shipped code")


def raw_loaders_and_the_gate_switch(tool) -> None:
    raw = run(tool, {"engine/src/audio/backend.cpp": "void f() {\n    void *h = dlopen(\"libasound.so.2\", 0);\n}\n"})
    check(rules(raw) == [("raw-loader", "engine/src/audio/backend.cpp", 2)], f"dlopen outside the loader: {rules(raw)}")
    loadLibrary = run(tool, {"engine/src/core/system/other_windows.cpp": "HMODULE m = LoadLibraryW(L\"x.dll\");\n"})
    check([item.rule for item in loadLibrary] == ["raw-loader"], "a backend file other than the loader's is no loader")
    switch = run(tool, {"engine/src/engine/app.cpp": "void f() { core::runtime_loading::set_enforced(false); }\n"})
    check([item.rule for item in switch] == ["gate-off"], f"shipped code switching the gate off: {rules(switch)}")


def third_party_startup_sites(tool) -> None:
    elsewhere = run(tool, {"engine/src/platform/glfw_window.cpp": "void g() {\n\n    glfwInit();\n}\n"})
    check(rules(elsewhere) == [("third-party-site", "engine/src/platform/glfw_window.cpp", 3)],
          f"glfwInit outside its listed startup file: {rules(elsewhere)}")
    gone = run(tool, {"engine/src/platform/glfw_context.cpp": "void start() {}\n"})
    check([item.rule for item in gone] == ["stale-site"], f"a listed startup call that is gone: {rules(gone)}")


def managed_loaders(tool) -> None:
    other = run(tool, {"managed/Shipped/Plugins.cs": "class P {\n    void L() { NativeLibrary.Load(\"x\"); }\n}\n"})
    check(rules(other) == [("managed-loader", "managed/Shipped/Plugins.cs", 2)],
          f"NativeLibrary.Load outside the listed C# site: {rules(other)}")
    verbatim = run(tool, {"managed/Shipped/Text.cs": "class T { string s = @\"Assembly.LoadFrom(x)\"; }\n"})
    check(not verbatim, "a C# string is no call")
    tests = run(tool, {"managed/Tests/Loader.cs": "class T { void L() { Assembly.LoadFile(x); } }\n"})
    check(not tests, "C# outside the shipped roots is not checked")


def third_party_classification(tool) -> None:
    unclassified = run(tool, {"third_party/extra.cmake": "\nFetchContent_Declare(zlib URL z)\n"})
    check(rules(unclassified) == [("third-party", "third_party/extra.cmake", 2)],
          f"an unclassified dependency: {rules(unclassified)}")
    components = json.loads(base_files()["tools/portability/runtime_components.json"])
    components["third_party"]["dependencies"]["glfw"] = {"loads_code": True}
    components["third_party"]["dependencies"]["gone"] = {"loads_code": False}
    broken = run(tool, {"tools/portability/runtime_components.json": json.dumps(components)})
    messages = sorted(item.message for item in broken)
    check(len(broken) == 2 and any("no longer declared" in message for message in messages)
          and any("names no allowlist entry" in message for message in messages),
          f"a loading dependency names its entries and a classified one stays declared: {messages}")


def entries_match_the_gate_and_the_table(tool) -> None:
    header = GATE_HEADER.replace("COUNT = 2", "AUDIO_BACKEND = 2,\n        COUNT = 3")
    extra = run(tool, {"engine/include/conjure/core/runtime_loading.h": header})
    check([item.rule for item in extra] == ["components"], f"a runtime_component without an entry: {rules(extra)}")
    noRow = CONVENTIONS.replace("  | GLFW window-system libraries | `libX11.so.6` |\n", "")
    missingRow = run(tool, {"docs/CONVENTIONS.md": noRow})
    check([item.rule for item in missingRow] == ["docs"], f"an entry without a table row: {rules(missingRow)}")
    noLibrary = CONVENTIONS.replace("`libX11.so.6`", "X11")
    missingLibrary = run(tool, {"docs/CONVENTIONS.md": noLibrary})
    check(rules(missingLibrary) == [("docs", "docs/CONVENTIONS.md", 10)],
          f"a row that does not name its libraries: {rules(missingLibrary)}")
    extraRow = CONVENTIONS.replace("| Game module |", "| Plugins | anything |\n  | Game module |")
    check([item.rule for item in run(tool, {"docs/CONVENTIONS.md": extraRow})] == ["docs"],
          "a table row that is no entry")
    unlinked = CONVENTIONS.replace("kept in `tools/portability/runtime_components.json`", "kept in a file")
    check([item.rule for item in run(tool, {"docs/CONVENTIONS.md": unlinked})] == ["docs"],
          "section 9 links the list file")


def existing_violations_only_shrink(tool) -> None:
    io = ("void save() {\n    std::ofstream out(core::native_path(path));\n"
          "    std::filesystem::remove(core::native_path(old));\n}\n")
    new = run(tool, {"engine/src/scene/save.cpp": io})
    check(rules(new) == [("file-io", "engine/src/scene/save.cpp", 1)], f"new file IO outside vfs: {rules(new)}")
    listed = {"version": 1, "file_io": {"engine/src/scene/save.cpp": 2}, "os_headers": {}, "graphics_api": {},
              "unbudgeted": []}
    known = run(tool, {"engine/src/scene/save.cpp": io,
                       "tools/portability/existing_violations.json": json.dumps(listed)})
    check(not known, f"listed existing file IO: {rules(known)}")
    smaller = io.replace("    std::filesystem::remove(core::native_path(old));\n", "")
    stale = run(tool, {"engine/src/scene/save.cpp": smaller,
                       "tools/portability/existing_violations.json": json.dumps(listed)})
    check([item.rule for item in stale] == ["stale"], f"a listed count above the code: {rules(stale)}")
    vfs = run(tool, {"engine/src/core/vfs/native.cpp": io, "engine/src/core/jobs/pool_posix.cpp": io})
    check(not vfs, "core/vfs and the backend files do the file IO")
    header = run(tool, {"engine/src/core/jobs/name.cpp": "#include <windows.h>\n// #include <unistd.h>\n"})
    check(rules(header) == [("os-header", "engine/src/core/jobs/name.cpp", 1)], f"an OS header: {rules(header)}")
    graphics = run(tool, {"engine/src/renderer/pass.cpp": "#include <vulkan/vulkan.h>\n",
                          "engine/src/rhi/device.cpp": "#include <d3d12.h>\n"})
    check(rules(graphics) == [("graphics-api", "engine/src/renderer/pass.cpp", 1)],
          f"a graphics API header outside rhi: {rules(graphics)}")


def memory_budgets(tool) -> None:
    modules = "set(CONJURE_ENGINE_MODULES\n    core\n    ecs # the ECS\n    editor\n)\n"
    missing = run(tool, {"engine/CMakeLists.txt": modules})
    check([item.rule for item in missing] == ["memory-budget"], f"a module without a row: {rules(missing)}")
    rows = {"version": 1, "subsystems": [{"module": "core", "budget": "1 MiB", "checked_by": "a test"},
                                         {"module": "ecs", "budget": None, "checked_by": None}]}
    unlisted = run(tool, {"engine/CMakeLists.txt": modules, "tools/portability/memory_budgets.json": json.dumps(rows)})
    check([item.rule for item in unlisted] == ["memory-budget"], "a row without a budget must be listed")
    listed = {"version": 1, "file_io": {}, "os_headers": {}, "graphics_api": {}, "unbudgeted": ["ecs"]}
    known = run(tool, {"engine/CMakeLists.txt": modules, "tools/portability/memory_budgets.json": json.dumps(rows),
                       "tools/portability/existing_violations.json": json.dumps(listed)})
    check(not known, f"a listed unbudgeted module: {rules(known)}")
    rows["subsystems"][1] = {"module": "ecs", "budget": "64 MiB", "checked_by": None}
    unchecked = run(tool, {"engine/CMakeLists.txt": modules,
                           "tools/portability/memory_budgets.json": json.dumps(rows),
                           "tools/portability/existing_violations.json": json.dumps(listed)})
    check(sorted(item.rule for item in unchecked) == ["memory-budget", "stale"],
          f"a budget names its check, and the listed module is stale: {rules(unchecked)}")


def paths_take_the_form_windows_opens(tool) -> None:
    source = "engine/src/editor/files.cpp"      # the editor's code is checked too

    def lines(body: str, listed: list[dict] | None = None) -> list[tuple[str, int]]:
        changes = {source: "void f(const path &p) {\n" + body + "}\n"}
        if listed is not None:
            changes["tools/portability/plain_path_calls.json"] = json.dumps({"version": 1, "calls": listed})
        return [(item.rule, item.line) for item in run(tool, changes)]

    check(lines("    std::filesystem::exists(p, error);\n    std::ifstream stream(p);\n    std::ofstream out = {};\n"
                "    out.open(p);\n    std::filesystem::equivalent(core::native_path(p), q, error);\n"
                "    std::filesystem::directory_iterator walker(p, error);\n")
          == [("plain-path", 2), ("plain-path", 3), ("plain-path", 5), ("plain-path", 6), ("plain-path", 7)],
          "every call that hands the system a path as it is, the second of two included")
    check(not lines("    std::filesystem::exists(core::native_path(p / name), error);\n"
                    "    const path opened = core::native_path(p);\n    std::ifstream stream(opened);\n"
                    "    const path root = core::native_walk_root(p);\n"
                    "    std::filesystem::exists(root / name, error);\n"
                    "    std::filesystem::directory_iterator walker(root, error);\n"
                    "    std::filesystem::remove(walker->path(), error);\n"
                    "    const directory_entry &entry = *walker;\n    std::filesystem::remove(entry.path(), error);\n"
                    "    const std::filesystem::file_status status = std::filesystem::status(opened, error);\n"
                    "    std::filesystem::is_regular_file(status);\n    // std::filesystem::exists(p) is a comment\n"),
          "a wrapped path, a name set to one, a walk's entries, a status and a comment pass")
    check(lines("    const path opened = core::native_path(p);\n    std::filesystem::exists(opened / name, error);\n"
                "    std::filesystem::directory_iterator walker(opened, error);\n"
                "    std::filesystem::remove(walker->path(), error);\n")
          == [("plain-path", 3), ("plain-path", 5)],
          "what is appended to a short path can pass the limit: only native_walk_root covers it")
    refused = {
        "a name appended behind the call": "std::filesystem::exists(core::native_path(p) / name, error);",
        "a text appended behind the call": "std::ifstream stream(core::native_path(p) / \"a.json\");",
        "one side of a choice": "std::filesystem::exists(deep ? core::native_path(p) : p, error);",
        "a brace-initialised stream": "std::ifstream stream{p};",
        "a brace-initialised walk": "std::filesystem::directory_iterator walker{p};",
        "a walk from the short form": "for (const auto &entry : std::filesystem::directory_iterator("
                                      "core::native_path(p))) { std::filesystem::remove(entry.path()); }",
        "a name that is no file_status": "const path status = p; std::filesystem::is_regular_file(status);",
        "the library's own resolving": "std::filesystem::weakly_canonical(core::native_path(p), error);",
        "the C library": "std::FILE *file = std::fopen(name, mode);",
        "another name for the library": "namespace fs = std::filesystem;",
        "the library's names without it": "using namespace std::filesystem;",
        "one of its calls without it": "using std::filesystem::exists;",
        "another name for a stream": "using stream = std::ifstream;",
    }
    for what, body in refused.items():
        check(lines(f"    {body}\n") == [("plain-path", 2)], f"refused: {what}")
    accepted = {
        "the whole namespace": "std::filesystem::exists(conjure::core::native_path(p), error);",
        "a name in parentheses": "const path q(core::native_path(p)); std::filesystem::exists(q, error);",
        "a name in braces": "const path q{core::native_path(p / name)}; std::filesystem::exists(q, error);",
        "both sides of a choice": "std::filesystem::exists(b ? core::native_path(p) : core::native_path(q), error);",
        "braces": "std::ifstream stream{core::native_path(p)}; std::ofstream none{};",
        "a loop over a walk": "for (const auto &entry : std::filesystem::directory_iterator("
                              "core::native_walk_root(p))) { std::filesystem::remove(entry.path()); }",
        "a loop over a named walk": "std::filesystem::directory_iterator walker{core::native_walk_root(p)}; "
                                    "for (const auto &entry : walker) { std::filesystem::remove(entry.path()); }",
        "a status asked in place": "std::filesystem::exists(std::filesystem::status(core::native_path(p), error));",
    }
    for what, body in accepted.items():
        check(not lines(f"    {body}\n"), f"accepted: {what}")
    member = {"engine/src/editor/core/log.h": "class log { std::ofstream mStream = {}; };\n"}
    for body in ("void log::f() { mStream.open(p); }\n", "log::log(const path &p) : mStream(p) {}\n"):
        check([(item.rule, item.path) for item in run(tool, {**member, source: body})] == [("plain-path", source)],
              "a stream declared in a header and opened in another file")
    check(not run(tool, {**member, source: "void log::f() { mStream.open(core::native_path(p)); }\n"}),
          "such a stream opened in the form Windows takes")
    check(not run(tool, {"engine/src/core/vfs/native.cpp": "void f() { std::filesystem::exists(p); }\n",
                         "engine/src/engine/tool_windows.cpp": "void f() { std::filesystem::exists(p); }\n"}),
          "core/vfs and the platform backends make the form themselves")
    row = {"file": source, "call": "std::filesystem::exists(p", "reason": "a drive's root"}
    check(not lines("    std::filesystem::exists(p, error);\n", [row]), "a listed call passes")
    check(lines("    std::filesystem::exists(p, error);\n", [{**row, "reason": ""}]) == [("plain-path", 1)],
          "a listed call states its reason")
    check(lines("", [row]) == [("stale", 1)], "a listed call that is gone is stale")


def the_repository_is_clean(tool) -> None:
    findings = tool.check_repository(tool.repository(REPOSITORY))
    check(not findings, f"this checkout passes: {[str(item) for item in findings]}")


def main() -> int:
    tool = load_tool()
    cases = [
        ("the fixture repository passes", the_base_passes),
        ("a load is a listed site that asks admit first in the same function", listed_sites_and_admit_calls),
        ("raw loaders and the gate switch stay out of shipped code", raw_loaders_and_the_gate_switch),
        ("a library's own loading call stays in its listed startup file", third_party_startup_sites),
        ("the shipped C# loads code only in its listed file", managed_loaders),
        ("every FetchContent dependency is classified", third_party_classification),
        ("the entries match runtime_component and the CONVENTIONS.md table", entries_match_the_gate_and_the_table),
        ("existing violations are listed and only shrink", existing_violations_only_shrink),
        ("every engine module has a memory-budget row", memory_budgets),
        ("paths reach the system in a form Windows opens at any length", paths_take_the_form_windows_opens),
        ("the repository passes", the_repository_is_clean),
    ]
    failures: list[str] = []
    for title, case in cases:
        try:
            case(tool)
        except Exception as failure:
            failures.append(f"check_portability.py - {title}: {type(failure).__name__}: {failure}")
            continue
        print(f"ok: check_portability.py - {title}")
    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"portability.tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
