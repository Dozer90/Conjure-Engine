#!/usr/bin/env python3
"""Self-test for tools/check_style.py (docs/design/08_testing.md 7.3).

Builds small fake repositories in a temporary directory, runs the checker's main() over them with its output
captured and asserts that each rule fires exactly when it should. Runs as the CTest entry `style.check_tool`;
no third-party test framework is needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
CHECKER = HERE.parent / "check_style.py"


def load_checker():
    specification = importlib.util.spec_from_file_location("check_style", CHECKER)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def write(root: pathlib.Path, relative: str, text: str) -> pathlib.Path:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    return path


class run_result:
    def __init__(self, code: int, findings: list[str], errors: str) -> None:
        self.code = code
        self.findings = findings
        self.errors = errors

    def of_rule(self, rule: str) -> list[str]:
        return [line for line in self.findings if f": {rule}: " in line]


def run(checker, root: pathlib.Path, *arguments: str) -> run_result:
    output = io.StringIO()
    errors = io.StringIO()
    with contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
        code = checker.main(["--root", str(root), *arguments])
    findings = [line for line in output.getvalue().splitlines() if not line.startswith("check_style:")]
    return run_result(code, findings, errors.getvalue())


#------------------------------------------------------------------------------
# strip_comments
#------------------------------------------------------------------------------

def digit_separator_is_code(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp", "const unsigned long long BITS = 0xFFFF'FFFFull;\nstd::thread worker;\n")
    result = run(checker, root, "tests/foo/test_bar.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("forbidden-in-tests")]
    assert lines == ["2"], result.findings


def raw_string_keeps_later_code(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_raw.cpp", "const char *PATTERN = R\"x(a \" b)x\";\nstd::thread worker;\n")
    result = run(checker, root, "tests/foo/test_raw.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("forbidden-in-tests")]
    assert lines == ["2"], result.findings


def literal_newlines_kept(checker, root: pathlib.Path) -> None:
    text = "auto text = R\"(line one\nline two\nline three)\";\nint after = 0;\nchar quote = 'a;\nint next = 1;\n"
    for keep_strings in (False, True):
        stripped = checker.strip_comments(text, keep_strings=keep_strings)
        assert len(stripped) == len(text), (keep_strings, len(stripped), len(text))
        assert stripped.split("\n")[3] == "int after = 0;", stripped.split("\n")
        # An unterminated character literal ends at the end of its line.
        assert stripped.split("\n")[5] == "int next = 1;", stripped.split("\n")
    assert "line two" not in checker.strip_comments(text)


def adjacent_case_names(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_names.cpp",
          'TEST_CASE("thing - protects the tail "\n'
          '          "against ;") {}\n'
          'TEST_CASE_FIXTURE(fixture, "fixture - name " /* gap */ "[open") {}\n'
          'TEST_CASE_TEMPLATE("type" " - split [tag" "]", T, int) {}\n'
          'WRAPPED_CASE("wrapper - escaped \\"quote\\" " R"tag(raw; [tag])tag") {}\n'
          'TEST_CASE("good - name" * doctest::description("unrelated ; [")) {}\n'
          'TEST_CASE("ok - name " // "ignored ;"\n'
          '          "continued") {}\n'
          'TEST_CASE("golden - scene on " CONJURE_GOLDEN_BACKEND " keeps ; and [open") {}\n')
    result = run(checker, root)
    errors = result.of_rule("test-case-name")
    assert [line.split(":")[1] for line in errors] == ["1", "3", "5", "9"], result.findings
    assert "thing - protects the tail against ;" in errors[0], errors
    assert "fixture - name [open" in errors[1], errors
    assert "raw; [tag]" in errors[2], errors
    assert "keeps ; and [open" in errors[3], errors
    assert result.code == 1, result.code


def enum_after_digit_separator(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "int value = 1'000;\nenum class late { TRUE };\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("windows-macro")]
    assert lines == ["2"], result.findings


def subcase_return_hides_siblings(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_paths.cpp",
          'TEST_CASE("paths - an exit can hide a sibling at either level") {\n'
          '    SUBCASE("outer") {\n'
          '        if (blocked[0]) { return; }\n'
          '        SUBCASE("nested") { return; }\n'
          '        SUBCASE("last nested") { return; }\n'
          '    }\n'
          '    for (const auto &name : names) { SUBCASE(name.c_str()) { return; } }\n'
          '    SUBCASE("last") {\n'
          '        SUBCASE("one") { return; }\n'
          '        SUBCASE("two") { return; }\n'
          '    }\n'
          '}\n')
    result = run(checker, root)
    assert result.code == 1, result.errors
    lines = [line.split(":")[1] for line in result.of_rule("subcase-return")]
    assert lines == ["3", "4", "5", "7", "9"], result.findings


def subcase_return_between_siblings(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_paths.cpp",
          'TEST_CASE("paths - an exit between two siblings hides the second at any level") {\n'
          '    SUBCASE("outer") {\n'
          '        SUBCASE("nested") {}\n'
          '        if (blocked) { return; }\n'
          '        SUBCASE("last nested") {}\n'
          '    }\n'
          '}\n'
          'TEST_CASE("paths - the test case itself") {\n'
          '    SUBCASE("first") {}\n'
          '    if (!available) {\n'
          '        return;\n'
          '    }\n'
          '    SUBCASE("last") {}\n'
          '    if (done) { return; }\n'
          '}\n'
          'TEST_CASE("paths - a subcase behind a condition is a sibling too") {\n'
          '    if (available) {\n'
          '        SUBCASE("first") { return; }\n'
          '    }\n'
          '    SUBCASE("last") {}\n'
          '}\n')
    result = run(checker, root)
    assert result.code == 1, result.errors
    lines = [line.split(":")[1] for line in result.of_rule("subcase-return")]
    assert lines == ["4", "11", "18"], result.findings


def subcase_return_in_loop(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_paths.cpp",
          'TEST_CASE("paths - an exit hides the next round") {\n'
          '    for (const auto &name : names(folder(1))) {\n'
          '        SUBCASE(name.c_str()) {\n'
          '            for (const int part : parts) { if (part < 0) { return; } }\n'
          '        }\n'
          '    }\n'
          '}\n'
          'TEST_CASE("paths - an exit before the subcase of a later round") {\n'
          '    while (next()) {\n'
          '        if (broken) { return; }\n'
          '        SUBCASE(name()) {}\n'
          '    }\n'
          '}\n'
          'TEST_CASE("paths - an exit after the subcase") {\n'
          '    do {\n'
          '        SUBCASE(name()) {}\n'
          '        if (broken) { return; }\n'
          '    } while (next());\n'
          '}\n'
          'TEST_CASE("paths - an exit of the outer loop only") {\n'
          '    for (const auto &group : groups) {\n'
          '        if (group.empty()) { return; }\n'
          '        for (const auto &name : group) {\n'
          '            SUBCASE(name.c_str()) {}\n'
          '        }\n'
          '    }\n'
          '}\n')
    result = run(checker, root)
    assert result.code == 1, result.errors
    lines = [line.split(":")[1] for line in result.of_rule("subcase-return")]
    assert lines == ["4", "10", "17", "22"], result.findings


def subcase_return_that_hides_nothing(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_paths.cpp",
          'TEST_CASE("paths - the whole case is left out on purpose") {\n'
          '    if (!available) { return; }\n'
          '    for (const int part : parts) { if (part < 0) { return; } }\n'
          '    SUBCASE("first") {}\n'
          '    SUBCASE("last") {\n'
          '        for (const int part : parts) { if (part < 0) { return; } }\n'
          '    }\n'
          '    for (const int part : parts) { if (part < 0) { return; } }\n'
          '}\n'
          'TEST_CASE("paths - a lambda in a loop returns to it") {\n'
          '    for (const auto &name : names) {\n'
          '        SUBCASE(name.c_str()) { check([&] { return name.size(); }); }\n'
          '    }\n'
          '}\n')
    result = run(checker, root)
    assert result.code == 0, result.findings


def subcase_return_in_lambda_or_last_branch(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_paths.cpp",
          'TEST_CASE("paths - the caller reaches its sibling") {\n'
          '    SUBCASE("first") {\n'
          '        const auto retry = [&]() noexcept { if (done) { return; } };\n'
          '        [] { return; }();\n'
          '        auto read = [x = data[0]](int n) mutable -> int { return x += n; };\n'
          '        // return;\n'
          '        log(R"(} return; {)");\n'
          '    }\n'
          '    SUBCASE("last") { return; }\n'
          '    /* SUBCASE("comment") {} */\n'
          '}\n'
          'TEST_CASE("paths - independent") { SUBCASE("only") {} }\n')
    result = run(checker, root)
    assert result.code == 0, result.findings


#------------------------------------------------------------------------------
# third-party-include
#------------------------------------------------------------------------------

def non_standard_angle_includes(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/bar.h",
          "#pragma once\n\n#include <spdlog/spdlog.h>\n#include <entt/entt.hpp>\n#include <vk_mem_alloc.h>\n")
    result = run(checker, root, "engine/include/conjure/foo/bar.h")
    assert len(result.of_rule("third-party-include")) == 3, result.findings


def standard_and_glm_allowed(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/core/math/glm_types.h",
          "#pragma once\n\n#include <glm/glm.hpp>\n\n#include <cstdint>\n")
    write(root, "engine/include/conjure/foo/bar.h",
          "#pragma once\n\n#include \"conjure/core/math/glm_types.h\"\n\n#include <string_view>\n#include <vector>\n")
    result = run(checker, root, "engine/include")
    assert not result.of_rule("third-party-include"), result.findings


def glm_outside_glm_types(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/bar.h", "#pragma once\n\n#include <glm/vec3.hpp>\n")
    result = run(checker, root, "engine/include/conjure/foo/bar.h")
    assert len(result.of_rule("third-party-include")) == 1, result.findings


def quoted_non_conjure_include(checker, root: pathlib.Path) -> None:
    # spdlog is on no third-party list: only the allow-list rejects it.
    write(root, "engine/include/conjure/foo/bar.h", "#pragma once\n\n#include \"spdlog/spdlog.h\"\n")
    result = run(checker, root, "engine/include/conjure/foo/bar.h")
    assert len(result.of_rule("third-party-include")) == 1, result.findings


def raw_string_text_is_not_an_include(checker, root: pathlib.Path) -> None:
    # The text of a raw string in a public header and in test code holds includes the rules would report; only the
    # real directives after them are reported.
    write(root, "engine/include/conjure/foo/bar.h",
          "#pragma once\n\nconst char *SAMPLE = R\"(\n#include <spdlog/spdlog.h>\n#include \"spdlog/spdlog.h\"\n"
          ")\";\n\n#include <entt/entt.hpp>\n")
    write(root, "tests/foo/test_bar.cpp",
          "const char *SAMPLE = R\"x(\n#include <doctest/doctest.h>\n)x\";\n\n#include <doctest/doctest.h>\n")
    result = run(checker, root, "engine/include/conjure/foo/bar.h", "tests/foo/test_bar.cpp")
    reported = [line.split(": ")[0] for line in result.of_rule("third-party-include")]
    assert reported == ["engine/include/conjure/foo/bar.h:8"], result.findings
    reported = [line.split(": ")[0] for line in result.of_rule("doctest-include")]
    assert reported == ["tests/foo/test_bar.cpp:5"], result.findings
    assert not result.of_rule("include-order"), result.findings


#------------------------------------------------------------------------------
# include-order
#------------------------------------------------------------------------------

def raw_string_text_takes_no_part_in_include_order(checker, root: pathlib.Path) -> None:
    # Line 9 sits inside a real #if, which the raw string's #endif must not close; the raw string's include on line 13
    # would be out of order and its #if would hide line 17, which is out of order and the one finding.
    write(root, "engine/src/foo/bar.cpp",
          "#include \"conjure/foo/bar.h\"\n\n#include <vector>\n\n"
          "#if defined(CONJURE_SAMPLE)\nconst char *SAMPLE = R\"(\n#endif\n)\";\n"
          "#include \"conjure/core/log.h\"\n#endif\n\n"
          "const char *OTHER = R\"(\n#include \"conjure/core/log.h\"\n#if 0\n)\";\n\n"
          "#include \"conjure/core/types.h\"\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("include-order")]
    assert lines == ["17"], result.findings
    assert "other Conjure header conjure/core/types.h comes after" in result.of_rule("include-order")[0], \
        result.findings


def quoted_jpeg_xl_headers(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "#include \"jxl/decode.h\"\n#include \"hwy/base.h\"\n\n#include <jxl/encode.h>\n\n#include <vector>\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    quoted = [line for line in result.of_rule("include-order") if "must use angle brackets" in line]
    assert [line.split(":")[1] for line in quoted] == ["1", "2"], result.findings


def freetype_headers_are_third_party(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "#include \"bar.h\"\n\n#include <ft2build.h>\n#include <freetype/freetype.h>\n\n#include <cstddef>\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert not result.of_rule("include-order"), result.findings
    write(root, "engine/src/foo/baz.cpp",
          "#include \"ft2build.h\"\n#include \"freetype/ftmodapi.h\"\n\n#include <cstddef>\n")
    result = run(checker, root, "engine/src/foo/baz.cpp")
    quoted = [line for line in result.of_rule("include-order") if "must use angle brackets" in line]
    assert [line.split(":")[1] for line in quoted] == ["1", "2"], result.findings


#------------------------------------------------------------------------------
# third-party-include-in-test and doctest-include
#------------------------------------------------------------------------------

def reported_lines(result: run_result, rule: str, relative: str) -> list[str]:
    """The line numbers of the findings of 'rule' in the file 'relative', in output order."""
    return [line.split(":")[1] for line in result.of_rule(rule) if line.startswith(f"{relative}:")]


def third_party_in_test_reported(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp",
          "#include \"conjure/testing/doctest.h\"\n"     # 1
          "\n"
          "#include <nvrhi/nvrhi.h>\n"                   # 3: a root with a directory
          "#include <imgui.h>\n"                         # 4: a single-file library
          "#include <imgui_internal.h>\n"                # 5
          "#include <stb_image_write.h>\n"               # 6
          "#include <Jolt/Jolt.h>\n"                     # 7
          "#include <spdlog/spdlog.h>\n"                 # 8: on no list, but a directory prefix is third-party
          "#include <d3d12.h>\n"                         # 9: a graphics API, reached through rhi
          "#include <vulkan/vulkan.h>\n"                 # 10
          "#include \"imgui.h\"\n"                       # 11: quoted, still a library
          "#if CONJURE_BUILD_EDITOR\n"
          "    #include <ImGuizmo.h>\n"                  # 13: a conditional include still reaches the library
          "#endif\n")
    write(root, "tests/foo/foo_test_support.h", "#pragma once\n\n#include <jxl/decode.h>\n")
    result = run(checker, root)
    assert reported_lines(result, "third-party-include-in-test", "tests/foo/test_bar.cpp") == [
        "3", "4", "5", "6", "7", "8", "9", "10", "11", "13"], result.findings
    assert reported_lines(result, "third-party-include-in-test", "tests/foo/foo_test_support.h") == ["3"], \
        result.findings
    assert result.code == 1, result.code
    # The message names the include as written and the table that would allow it.
    messages = {line.split(":")[1]: line for line in result.of_rule("third-party-include-in-test")
                if line.startswith("tests/foo/test_bar.cpp:")}
    assert "the third-party header <spdlog/spdlog.h>;" in messages["8"], messages["8"]
    assert "\"third_party_in_tests\" in tools/style_exceptions.json" in messages["8"], messages["8"]
    assert "the third-party header \"imgui.h\";" in messages["11"], messages["11"]


def third_party_in_test_leaves_other_headers(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp",
          "#include \"conjure/testing/doctest.h\"\n"
          "#include \"bar_test_support.h\"\n"
          "\n"
          "#include \"conjure/core/types.h\"\n"
          "#include \"core/jobs/thread_name.h\"\n"
          "\n"
          "#include <cstdint>\n"
          "#include <vector>\n"
          "#if CONJURE_PLATFORM_WINDOWS\n"
          "    #include <Windows.h>\n"
          "    #include <windows.h>\n"
          "    #include <winsock2.h>\n"
          "#else\n"
          "    #include <fcntl.h>\n"
          "    #include <sys/socket.h>\n"
          "    #include <netinet/in.h>\n"
          "    #include <unistd.h>\n"
          "#endif\n"
          "// #include <imgui.h>\n"
          "/* #include <nvrhi/nvrhi.h> */\n"
          # A source held in a multi-line raw string: its include line is text, not a directive.
          "const char *SOURCE = R\"(\n#include <imgui.h>\n)\";\n")
    result = run(checker, root, "tests/foo/test_bar.cpp")
    assert not result.of_rule("third-party-include-in-test"), result.findings


def third_party_outside_tests_not_this_rule(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "#include <imgui.h>\n#include <nvrhi/nvrhi.h>\n")
    write(root, "editor/src/ui/panel.cpp", "#include <imgui.h>\n")
    result = run(checker, root)
    assert not result.of_rule("third-party-include-in-test"), result.findings


def third_party_in_test_exception(checker, root: pathlib.Path) -> None:
    write(root, "tests/rhi/test_null_device.cpp", "#include <nvrhi/nvrhi.h>\n")
    write(root, "tests/rhi/test_other.cpp", "#include <nvrhi/nvrhi.h>\n")
    write(root, "tools/style_exceptions.json",
          "{ \"third_party_in_tests\": {"
          " \"tests/rhi/test_null_device.cpp\": \"the null device is an NVRHI device\" } }")
    # The exception covers its own file only, on a whole-repository run and on a run over the file.
    for arguments in ((), ("tests/rhi",), ("tests/rhi/test_null_device.cpp",)):
        result = run(checker, root, *arguments)
        reported = [line.split(":")[0] for line in result.of_rule("third-party-include-in-test")]
        expected = [] if arguments == ("tests/rhi/test_null_device.cpp",) else ["tests/rhi/test_other.cpp"]
        assert reported == expected, (arguments, result.findings)


def third_party_in_test_stale_exception(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp", "#include <vector>\n")
    write(root, "tests/foo/test_needed.cpp", "#include <imgui.h>\n")
    write(root, "tools/style_exceptions.json",
          "{ \"third_party_in_tests\": {"
          " \"tests/foo/test_bar.cpp\": \"used to include ImGui\","
          " \"tests/foo/test_needed.cpp\": \"drives ImGui\","
          " \"tests/foo/test_gone.cpp\": \"deleted since\" } }")
    result = run(checker, root)
    stale = sorted(line.split(": ", 2)[2] for line in result.of_rule("third-party-include-in-test"))
    assert stale == [
        "exception 'tests/foo/test_bar.cpp' names a file that includes no third-party header; remove it",
        "exception 'tests/foo/test_gone.cpp' names no C++ source under tests/; remove it",
    ], result.findings
    assert all(line.startswith("tools/style_exceptions.json:1:") for line in result.of_rule(
        "third-party-include-in-test")), result.findings

    # A run over some paths knows the files it checked, not the ones it skipped.
    result = run(checker, root, "tests/foo/test_bar.cpp")
    stale = [line.split(": ", 2)[2] for line in result.of_rule("third-party-include-in-test")]
    assert stale == [
        "exception 'tests/foo/test_bar.cpp' names a file that includes no third-party header; remove it",
    ], result.findings
    result = run(checker, root, "tests/foo/test_needed.cpp")
    assert not result.of_rule("third-party-include-in-test"), result.findings


def doctest_include_spellings(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp",
          "#include <doctest/doctest.h>\n#include <doctest.h>\n#include \"doctest/doctest.h\"\n"
          "#include \"doctest.h\"\n#include \"conjure/testing/doctest.h\"\n")
    write(root, "tests/support/include/conjure/testing/doctest.h", "#pragma once\n\n#include <doctest/doctest.h>\n")
    result = run(checker, root)
    assert reported_lines(result, "doctest-include", "tests/foo/test_bar.cpp") == ["1", "2", "3", "4"], \
        result.findings
    # Each message names the include as written, delimiters included.
    endings = [line.split("instead of ")[1] for line in result.of_rule("doctest-include")]
    assert endings == ["<doctest/doctest.h>", "<doctest.h>", "\"doctest/doctest.h\"", "\"doctest.h\""], \
        result.findings
    assert not result.of_rule("third-party-include-in-test"), result.findings
    assert not reported_lines(result, "doctest-include", "tests/support/include/conjure/testing/doctest.h"), \
        result.findings


def raw_string_lines_are_no_directives(checker, root: pathlib.Path) -> None:
    # Every include rule reads the same preprocessor lines: a line of a multi-line raw string that looks like a
    # directive is text. The unmatched #if in the first string must not hide the includes after it either.
    write(root, "tests/foo/test_bar.cpp",
          "#include \"conjure/testing/doctest.h\"\n"     # 1
          "\n"
          "const char *GUARD = R\"(\n#if 1\n)\";\n"      # 3-5
          "const char *SOURCE = R\"(\n"                  # 6
          "#include <vector>\n"                          # 7
          "#include \"conjure/core/types.h\"\n"          # 8: would break the include order
          "#include <doctest/doctest.h>\n"               # 9: would be a doctest include
          "#include <imgui.h>\n"                         # 10: would be a third-party include
          ")\";\n"
          "\n"
          "#include <vector>\n"                          # 13
          "#include \"conjure/core/types.h\"\n")         # 14: a real include-order finding
    write(root, "engine/include/conjure/foo/bar.h",
          "#pragma once\n\nconst char *SOURCE = R\"(\n#include <spdlog/spdlog.h>\n)\";\n")
    result = run(checker, root)
    for rule in ("doctest-include", "third-party-include-in-test", "third-party-include"):
        assert not result.of_rule(rule), (rule, result.findings)
    assert reported_lines(result, "include-order", "tests/foo/test_bar.cpp") == ["14"], result.findings
    assert not reported_lines(result, "include-order", "engine/include/conjure/foo/bar.h"), result.findings


def regression_third_party_in_tests(checker, root: pathlib.Path) -> None:
    # Code sweep F546: 08_testing.md 5.1 forbade third-party headers in tests, yet nothing reported the 18
    # files that included NVRHI, Dear ImGui or stb_image_write.
    write(root, "tests/editor/ui/test_gizmo_controller.cpp",
          "#include \"conjure/testing/doctest.h\"\n\n#include <imgui.h>\n")
    result = run(checker, root)
    reported = [line.split(": ")[0] for line in result.of_rule("third-party-include-in-test")]
    assert reported == ["tests/editor/ui/test_gizmo_controller.cpp:3"], result.findings
    assert result.code == 1, result.code


#------------------------------------------------------------------------------
# windows-macro
#------------------------------------------------------------------------------

def anonymous_enums_checked(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "enum { ERROR, DELETE };\nenum : int { IN };\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert len(result.of_rule("windows-macro")) == 3, result.findings


def all_caps_const_checked(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "static const int NEAR = 1;\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert len(result.of_rule("windows-macro")) == 1, result.findings


def camel_case_const_local_is_variable(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "float clip() {\n    const float near = 1.0f;\n    return near;\n}\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert not result.of_rule("windows-macro"), result.findings


def define_of_macro_name(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "#define FAR 1\n#define CONJURE_FAR 2\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert len(result.of_rule("windows-macro")) == 1, result.findings


#------------------------------------------------------------------------------
# lifecycle-spelling
#------------------------------------------------------------------------------

def american_lifecycle_identifiers_reported(checker, root: pathlib.Path) -> None:
    text = (
        "enum class status : unsigned char { UNINITIALIZED, READY };\n"   # 1: an enumerator
        "int initialize(int value);\n"                                     # 2: a function
        "constexpr int NOT_INITIALIZED = 16;\n"                            # 3: a constant
        "void Finalize();\n"                                               # 4: any case
        "bool mReinitialized = false;\n"                                   # 5: the stem inside a longer name
        "#define CONJURE_FINALIZE_STEP 1\n"                                # 6: a macro
        "int my_initializer_list_view = 0;\n"                              # 7: contains an owned name only
        "enum class host_status : unsigned { SUCCESS_HOST_ALREADY_INITIALIZED = 1 };\n"   # 8: re-spells another's
    )
    # Engine and test code follow the same rule.
    for relative in ("engine/src/foo/bar.cpp", "tests/foo/test_bar.cpp"):
        write(root, relative, text)
        result = run(checker, root, relative)
        lines = reported_lines(result, "lifecycle-spelling", relative)
        assert lines == ["1", "2", "3", "4", "5", "6", "7", "8"], (relative, result.findings)
        assert result.code == 1, (relative, result.code)


def british_and_owned_lifecycle_names_allowed(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "#include <initializer_list>\n"
          "#include <memory>\n"
          "\n"
          "enum class status : unsigned char { UNINITIALISED, NOT_INITIALISED, READY };\n"
          "int initialise(std::initializer_list<int> values);\n"
          "void finalise_initialisation(int *first, int *last, int *out) {\n"
          "    std::uninitialized_copy(first, last, out);\n"
          "}\n"
          "int describe(int code) { return code == GLFW_NOT_INITIALIZED ? 1 : 0; }\n"
          "void open() { InitializeAcl(nullptr, 0, 0); }\n"
          "// initialize and finalize in a comment are prose\n"
          "const char *NAME = \"NOT_INITIALIZED\";\n"
          "const char *RAW = R\"(finalize)\";\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert not result.of_rule("lifecycle-spelling"), result.findings


def regression_american_lifecycle_names(checker, root: pathlib.Path) -> None:
    # The three names of the finding, as scripting spelled them beside application::initialise.
    write(root, "engine/include/conjure/scripting/script_host.h",
          "#pragma once\n"
          "\n"
          "enum class script_host_status : unsigned char { UNINITIALIZED, READY, DISABLED };\n"
          "enum class script_error : unsigned short { NOT_INITIALIZED = 16 };\n"
          "class script_host {\n"
          "    public:\n"
          "        virtual int initialize(int config) = 0;\n"
          "};\n")
    result = run(checker, root, "engine/include/conjure/scripting/script_host.h")
    findings = result.of_rule("lifecycle-spelling")
    assert len(findings) == 3, result.findings
    for name in ("'UNINITIALIZED'", "'NOT_INITIALIZED'", "'initialize'"):
        assert any(name in line for line in findings), (name, findings)


#------------------------------------------------------------------------------
# thread-outside-jobs
#------------------------------------------------------------------------------

def thread_outside_jobs_reported(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "int value = 0;\nstd::thread worker;\nstd::jthread other;\n")
    write(root, "engine/include/conjure/foo/bar.h", "#pragma once\n\nstruct bar {\n    std::thread mThread;\n};\n")
    write(root, "editor/src/main.cpp", "std::vector<std::thread> pool;\n")
    write(root, "runtime/src/main.cpp", "auto reader = std::jthread([] {});\n")
    result = run(checker, root)
    reported = sorted(line.split(": ")[0] for line in result.of_rule("thread-outside-jobs"))
    assert reported == [
        "editor/src/main.cpp:1", "engine/include/conjure/foo/bar.h:4", "engine/src/foo/bar.cpp:2",
        "engine/src/foo/bar.cpp:3", "runtime/src/main.cpp:1",
    ], result.findings
    assert result.code == 1, result.code


def thread_in_jobs_allowed(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/core/jobs/dedicated_thread.cpp", "std::jthread thread;\nstd::vector<std::thread> pool;\n")
    write(root, "engine/src/core/jobs/detail/worker.cpp", "std::thread worker;\n")
    write(root, "engine/include/conjure/core/jobs/dedicated_thread.h", "#pragma once\n\nstd::jthread mThread;\n")
    result = run(checker, root)
    assert not result.of_rule("thread-outside-jobs"), result.findings

    # Only the two jobs folders are allowed: a folder that merely starts with the name, the jobs folder of
    # another module and the other core areas are not.
    write(root, "engine/src/core/jobs_extra/pool.cpp", "std::thread worker;\n")
    write(root, "engine/src/foo/jobs/pool.cpp", "std::thread worker;\n")
    write(root, "engine/src/core/system/process.cpp", "std::thread reader;\n")
    write(root, "engine/include/conjure/core/system/process.h", "#pragma once\n\nstd::thread mReader;\n")
    result = run(checker, root)
    assert len(result.of_rule("thread-outside-jobs")) == 4, result.findings


def thread_names_that_create_no_thread(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "std::thread::id owner = std::this_thread::get_id();\n"
          "unsigned count = std::thread::hardware_concurrency();\n"
          "void wait() { std::this_thread::yield(); }\n"
          "my::thread worker;\nstd::threading value;\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    assert not result.of_rule("thread-outside-jobs"), result.findings


def thread_in_comment_or_string(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "// std::thread is confined to core::jobs\n/* std::jthread too */\n"
          "const char *TEXT_LINE = \"std::thread worker;\";\nstd::thread real;\n")
    result = run(checker, root, "engine/src/foo/bar.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("thread-outside-jobs")]
    assert lines == ["4"], result.findings


def thread_in_tests_is_the_other_rule(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_bar.cpp", "std::thread worker;\n")
    write(root, "tests/foo/test_allowed.cpp", "std::thread worker;\n")
    write(root, "tools/style_exceptions.json",
          "{ \"forbidden_in_tests\": { \"tests/foo/test_allowed.cpp\": \"the area sits below core::jobs\" } }")
    result = run(checker, root)
    assert not result.of_rule("thread-outside-jobs"), result.findings
    forbidden = result.of_rule("forbidden-in-tests")
    assert len(forbidden) == 1 and forbidden[0].startswith("tests/foo/test_bar.cpp:1:"), result.findings


def engine_clocks_in_tests(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_timing.cpp",
          "const core::stopwatch watch = {};\n"
          "auto started = conjure::core::stopwatch{};\n"
          "auto now = core::default_clock().now_seconds();\n"
          "auto &source = ::conjure::core :: default_clock ();\n"
          "core::manual_clock manual = {};\n"
          "auto injected = manual.now_seconds();\n"
          "// core::stopwatch watch = {};\n"
          "const char *TEXT = \"core::default_clock()\";\n"
          "core::stopwatch_info info = {};\n"
          "auto other = score::default_clock();\n")
    write(root, "engine/src/foo/timing.cpp", "core::stopwatch watch(core::default_clock());\n")
    result = run(checker, root)
    reported = [line.split(": ")[0] for line in result.of_rule("forbidden-in-tests")]
    assert reported == [f"tests/foo/test_timing.cpp:{line}" for line in (1, 2, 3, 4)], result.findings
    assert result.code == 1, result.code


def engine_clock_exception_covers_only_its_header(checker, root: pathlib.Path) -> None:
    helper = "#pragma once\n\nvoid wait(core::clock &clock = conjure::core::default_clock());\n"
    write(root, "tests/foo/wait.h", helper)
    write(root, "tests/bar/wait.h", helper)
    write(root, "tools/style_exceptions.json",
          json.dumps({"forbidden_in_tests": {"tests/foo/wait.h": "fallback clock for a paced wait"}}))
    result = run(checker, root)
    reported = [line.split(": ")[0] for line in result.of_rule("forbidden-in-tests")]
    assert reported == ["tests/bar/wait.h:3"], result.findings


def forbidden_in_tests_stale_exception(checker, root: pathlib.Path) -> None:
    write(root, "tests/foo/test_allowed.cpp", "std::thread worker;\n")
    write(root, "tools/style_exceptions.json",
          "{ \"forbidden_in_tests\": { \"tests/foo/test_allowed.cpp\": \"the area sits below core::jobs\","
          " \"tests/foo/test_gone.cpp\": \"deleted since\" } }")
    result = run(checker, root)
    assert result.of_rule("forbidden-in-tests") == [
        "tools/style_exceptions.json:1: forbidden-in-tests: exception 'tests/foo/test_gone.cpp' names a file that "
        "does not exist; remove it"], result.findings
    # A run over some paths cannot tell a missing file from one it skipped.
    result = run(checker, root, "tests/foo/test_allowed.cpp")
    assert not result.of_rule("forbidden-in-tests"), result.findings


def thread_created_without_the_type_reported(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "auto pending = std::async(std::launch::async, [] {});\n"
          "int started = pthread_create(&handle, nullptr, &entry, nullptr);\n")
    write(root, "editor/src/main.cpp", "HANDLE reader = ::CreateThread (nullptr, 0, &entry, nullptr, 0, nullptr);\n")
    write(root, "runtime/src/main.cpp",
          "auto first = _beginthread(&entry, 0, nullptr);\n"
          "auto second = _beginthreadex(nullptr, 0, &entry, nullptr, 0, nullptr);\n")
    # No folder is allowed these, the jobs folders included: core::jobs creates std::thread / std::jthread objects.
    write(root, "engine/src/core/jobs/job_system.cpp", "std::jthread worker;\nauto pending = std::async([] {});\n")
    write(root, "engine/include/conjure/core/jobs/pool.h",
          "#pragma once\n\nint start() { return pthread_create(nullptr, nullptr, nullptr, nullptr); }\n")
    result = run(checker, root)
    # Each finding is "<path>:<line>: thread-outside-jobs: <name> creates a thread ...".
    reported = sorted(line.split(" creates a thread ")[0] for line in result.of_rule("thread-outside-jobs"))
    assert reported == [
        "editor/src/main.cpp:1: thread-outside-jobs: CreateThread",
        "engine/include/conjure/core/jobs/pool.h:3: thread-outside-jobs: pthread_create",
        "engine/src/core/jobs/job_system.cpp:2: thread-outside-jobs: std::async",
        "engine/src/foo/bar.cpp:1: thread-outside-jobs: std::async",
        "engine/src/foo/bar.cpp:2: thread-outside-jobs: pthread_create",
        "runtime/src/main.cpp:1: thread-outside-jobs: _beginthread",
        "runtime/src/main.cpp:2: thread-outside-jobs: _beginthreadex",
    ], result.findings
    assert result.code == 1, result.code


def thread_call_names_that_create_no_thread(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp",
          "// std::async and pthread_create( are not used here\n"
          "const char *TEXT_LINE = \"CreateThread(_beginthreadex(\";\n"
          "auto value = std::async_value;\nint named = my_pthread_create(nullptr);\n"
          "auto work = CreateThreadpoolWork(&entry, nullptr, nullptr);\nvoid on_begin_thread();\n"
          "auto pending = my::async([] {});\nauto entry = &pthread_create;\n")
    # Test code has its own rule, which does not look for these.
    write(root, "tests/foo/test_bar.cpp", "auto pending = std::async([] {});\nint started = pthread_create();\n")
    result = run(checker, root)
    assert not result.of_rule("thread-outside-jobs"), result.findings
    assert not result.of_rule("forbidden-in-tests"), result.findings


#------------------------------------------------------------------------------
# tests-mirror-headers
#------------------------------------------------------------------------------

HEADER = "#pragma once\n"
TEST_FILE = "#include \"conjure/testing/doctest.h\"\n"


def one_test_file_two_headers(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/a/types.h", HEADER)
    write(root, "engine/include/conjure/foo/b/types.h", HEADER)
    write(root, "tests/foo/test_types.cpp", TEST_FILE)
    write(root, "tests/foo/CMakeLists.txt", "conjure_add_test_module(foo SOURCES test_types.cpp)\n")
    result = run(checker, root, "--tests-mirror-headers")
    mirror = result.of_rule("tests-mirror-headers")
    assert len(mirror) == 1 and "already mirrors conjure/foo/a/types.h" in mirror[0], result.findings


def sub_directory_test_wins(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/a/types.h", HEADER)
    write(root, "engine/include/conjure/foo/b/types.h", HEADER)
    write(root, "tests/foo/a/test_types.cpp", TEST_FILE)
    write(root, "tests/foo/b/test_types.cpp", TEST_FILE)
    write(root, "tests/foo/CMakeLists.txt", "add_subdirectory(a)\nadd_subdirectory(b)\n")
    write(root, "tests/foo/a/CMakeLists.txt", "conjure_add_test_module(foo_a SOURCES test_types.cpp)\n")
    write(root, "tests/foo/b/CMakeLists.txt", "conjure_add_test_module(foo_b SOURCES test_types.cpp)\n")
    result = run(checker, root, "--tests-mirror-headers")
    assert not result.of_rule("tests-mirror-headers"), result.findings

    # A third header of that stem with no test in its own sub-directory cannot borrow one of the others.
    write(root, "engine/include/conjure/foo/c/types.h", HEADER)
    result = run(checker, root, "--tests-mirror-headers")
    mirror = result.of_rule("tests-mirror-headers")
    assert len(mirror) == 1 and "several test_types.cpp" in mirror[0], result.findings


def unlisted_test_file(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/widget.h", HEADER)
    write(root, "tests/foo/test_widget.cpp", TEST_FILE)
    write(root, "tests/foo/CMakeLists.txt", "conjure_add_test_module(foo SOURCES test_other_widget.cpp)\n")
    result = run(checker, root, "--tests-mirror-headers")
    mirror = result.of_rule("tests-mirror-headers")
    assert len(mirror) == 1 and "not listed in any CMakeLists.txt" in mirror[0], result.findings


def benchmark_headers_mirrored(checker, root: pathlib.Path) -> None:
    write(root, "tests/benchmarks/include/conjure/bench/runner.h", HEADER)
    result = run(checker, root, "--tests-mirror-headers")
    mirror = result.of_rule("tests-mirror-headers")
    assert len(mirror) == 1 and "tests/benchmarks/tests/**/test_runner.cpp" in mirror[0], result.findings

    write(root, "tests/benchmarks/tests/test_runner.cpp", TEST_FILE)
    write(root, "tests/benchmarks/tests/CMakeLists.txt",
          "conjure_add_test_module(benchmarks SOURCES test_runner.cpp)\n")
    result = run(checker, root, "--tests-mirror-headers")
    assert not result.of_rule("tests-mirror-headers"), result.findings


def mirror_stale_exception(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/foo/widget.h", HEADER)
    write(root, "tools/style_exceptions.json",
          "{ \"tests_mirror_headers\": { \"conjure/foo/widget.h\": \"tested through its owner\","
          " \"conjure/foo/gone.h\": \"deleted since\" } }")
    result = run(checker, root, "--tests-mirror-headers")
    assert result.of_rule("tests-mirror-headers") == [
        "tools/style_exceptions.json:1: tests-mirror-headers: exception 'conjure/foo/gone.h' names a header that "
        "does not exist; remove it"], result.findings


#------------------------------------------------------------------------------
# Usage errors
#------------------------------------------------------------------------------

def missing_path(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "int value = 0;\n")
    result = run(checker, root, "engine/src/foo/missing.cpp")
    assert result.code == 2 and "does not exist" in result.errors, (result.code, result.errors)


def path_outside_root(checker, root: pathlib.Path) -> None:
    repository = root / "repository"
    write(repository, "engine/src/foo/bar.cpp", "int value = 0;\n")
    outside = write(root, "elsewhere/bar.cpp", "int value = 0;\n")
    result = run(checker, repository, str(outside))
    assert result.code == 2 and "outside" in result.errors, (result.code, result.errors)


def non_source_argument(checker, root: pathlib.Path) -> None:
    write(root, "docs/readme.md", "# Readme\n")
    result = run(checker, root, "docs/readme.md")
    assert result.code == 2 and "not a C++ source file" in result.errors, (result.code, result.errors)


def no_source_under_paths(checker, root: pathlib.Path) -> None:
    write(root, "docs/readme.md", "# Readme\n")
    result = run(checker, root, "docs")
    assert result.code == 2 and "no C++ source file" in result.errors, (result.code, result.errors)


def malformed_exceptions(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/foo/bar.cpp", "int value = 0;\n")
    write(root, "tools/style_exceptions.json", "{ \"forbidden_in_tests\": ")
    result = run(checker, root)
    assert result.code == 2 and "style_exceptions.json" in result.errors, (result.code, result.errors)

    for table in ("forbidden_in_tests", "tests_mirror_headers", "third_party_in_tests"):
        for value in ("[\"tests/a.cpp\"]", "{ \"tests/a.cpp\": 1 }", "\"tests/a.cpp\""):
            write(root, "tools/style_exceptions.json", f"{{ \"{table}\": {value} }}")
            result = run(checker, root)
            assert result.code == 2 and f"{table} must map paths to reasons" in result.errors, \
                (table, value, result.code, result.errors)


#------------------------------------------------------------------------------
# kit-only
#------------------------------------------------------------------------------

def kit_only_table_text(*keys: str) -> str:
    return json.dumps({"kit_only_exceptions": {key: "must reach ImGui" for key in keys}})


def kit_only_imgui_includes(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n#include <ImGuizmo.h>\n#include <imgui.h>\n"
          "#include <imgui_internal.h>\n\n#include <vector>\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert [line.split(":")[1] for line in found] == ["3", "4", "5"], result.findings
    assert found[1] == (
        "engine/src/editor/ui/migrated.cpp:4: kit-only: includes <imgui.h>; an editor source draws with the widget kit "
        "alone (conjure/editor/kit/kit.h); a file that must reach ImGui is listed under kit_only_exceptions in "
        "tools/style_exceptions.json with its reason"), found


def kit_only_imgui_names(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/editor/ui/migrated.cpp",
          "void draw() {\n"
          "    ImGui::Button(\"x\");\n"
          "    const ImVec2 size = {};\n"
          "    const unsigned colour = IM_COL32(1, 2, 3, 4);\n"
          "    // ImGui::Text in a comment is not a call\n"
          "    const char *text = \"ImGui::Text in a string\";\n"
          "    const int Image = 0;\n"
          "    kit::button(\"ok\", {});\n"
          "}\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    lines = [line.split(":")[1] for line in result.of_rule("kit-only")]
    assert lines == ["2", "3", "4"], result.findings


def kit_only_reaches_through_includes(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/src/editor/ui/clean.h", "#pragma once\n\n#include \"conjure/editor/ui/migrated.h\"\n")
    write(root, "engine/src/editor/ui/deeper.h", "#pragma once\n\n#include <imgui.h>\n")
    write(root, "engine/src/editor/ui/helper.h", "#pragma once\n\n#include \"editor/ui/deeper.h\"\n")
    write(root, "engine/src/editor/ui/loop_a.h", "#pragma once\n\n#include \"loop_b.h\"\n")
    write(root, "engine/src/editor/ui/loop_b.h", "#pragma once\n\n#include \"loop_a.h\"\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n#include \"editor/ui/clean.h\"\n"
          "#include \"editor/ui/helper.h\"\n#include \"editor/ui/loop_a.h\"\n#include \"generated/missing.h\"\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert len(found) == 1, result.findings
    assert ":4: kit-only:" in found[0] and "editor/ui/helper.h -> editor/ui/deeper.h -> imgui.h" in found[0], found


def kit_only_denies_by_default(checker, root: pathlib.Path) -> None:
    # Every C++ source under the editor's three folders is covered without being listed: a panel, a core file, a
    # public header naming an ImGui type and the executable. Sources outside them are not: the renderer's ImGui
    # backend, a test, a folder whose name only starts like the editor's, and a non-source file.
    write(root, "engine/src/editor/ui/legacy.cpp",
          "#include <imgui.h>\n\nvoid draw() {\n    ImGui::Button(\"x\");\n}\n")
    write(root, "engine/src/editor/core/model.cpp", "#include \"editor/ui/support.h\"\n")
    write(root, "engine/src/editor/ui/support.h", "#pragma once\n\n#include <imgui_internal.h>\n")
    write(root, "engine/include/conjure/editor/ui/panel.h", "#pragma once\n\nstruct ImDrawList;\n")
    write(root, "editor/src/main.cpp", "int main() {\n    return IMGUI_VERSION_NUM;\n}\n")
    write(root, "engine/src/renderer/imgui_backend.cpp",
          "#include <imgui.h>\n\nvoid draw() {\n    ImGui::Render();\n}\n")
    write(root, "tests/editor/ui/test_panel.cpp", "#include <imgui.h>\n")
    write(root, "engine/src/editorial/notes.cpp", "#include <imgui.h>\n")
    write(root, "engine/src/editor/ui/notes.md", "#include <imgui.h>\n")
    result = run(checker, root)
    found = sorted(f"{line.split(':')[0]}:{line.split(':')[1]}" for line in result.of_rule("kit-only"))
    assert found == [
        "editor/src/main.cpp:2",
        "engine/include/conjure/editor/ui/panel.h:3",
        "engine/src/editor/core/model.cpp:1",
        "engine/src/editor/ui/legacy.cpp:1",
        "engine/src/editor/ui/legacy.cpp:4",
        "engine/src/editor/ui/support.h:3",
    ], result.findings
    assert result.code == 1, result.code


def kit_only_exceptions_may_reach_imgui(checker, root: pathlib.Path) -> None:
    # An excepted file, and every source at any depth under an excepted folder, may reach ImGui; a file beside the
    # folder whose path only starts like it is covered.
    write(root, "tools/style_exceptions.json",
          kit_only_table_text("engine/src/editor/kit/", "engine/src/editor/ui/bridge.cpp"))
    write(root, "engine/src/editor/kit/widget.cpp",
          "#include <imgui.h>\n\nvoid draw() {\n    ImGui::Button(\"x\");\n}\n")
    write(root, "engine/src/editor/kit/text/atlas.cpp", "#include <imstb_rectpack.h>\n")
    write(root, "engine/src/editor/kit/layout.cpp", "int value = 0;\n")
    write(root, "engine/src/editor/ui/bridge.cpp", "#include <ImGuizmo.h>\n")
    write(root, "engine/src/editor/kitchen.cpp", "#include <imgui.h>\n")
    result = run(checker, root)
    assert [line.split(":")[0] for line in result.of_rule("kit-only")] == ["engine/src/editor/kitchen.cpp"], \
        result.findings
    # Named on the command line, an excepted file is still excepted.
    result = run(checker, root, "engine/src/editor/kit/widget.cpp", "engine/src/editor/ui/bridge.cpp")
    assert result.of_rule("kit-only") == [] and result.code == 0, result.findings


def kit_only_unneeded_exception(checker, root: pathlib.Path) -> None:
    # An exception whose file, or every file under whose folder, no longer reaches ImGui is reported on a
    # whole-repository run, so the list stays as small as the code allows; a run over named paths cannot tell.
    write(root, "tools/style_exceptions.json", kit_only_table_text(
        "engine/src/editor/kit/", "engine/src/editor/ui/bridge.cpp", "engine/src/editor/ui/needed.cpp",
        "engine/src/editor/views/"))
    write(root, "engine/src/editor/kit/layout.cpp", "int value = 0;\n")
    write(root, "engine/src/editor/kit/text/runs.cpp", "int runs = 0;\n")
    write(root, "engine/src/editor/ui/bridge.cpp", "#include \"conjure/editor/kit/kit.h\"\n")
    write(root, "engine/src/editor/ui/needed.cpp", "#include \"editor/ui/support.h\"\n")
    write(root, "engine/src/editor/ui/support.h", "#pragma once\n\n#include <imgui.h>\n")
    write(root, "engine/src/editor/views/list.cpp", "int rows = 0;\n")
    write(root, "engine/src/editor/views/table.cpp", "unsigned colour = IM_COL32(0, 0, 0, 255);\n")
    result = run(checker, root)
    found = result.of_rule("kit-only")
    stale = sorted(line for line in found if line.startswith("tools/style_exceptions.json:1:"))
    assert stale == [
        "tools/style_exceptions.json:1: kit-only: kit_only_exceptions entry 'engine/src/editor/kit/' is not needed: no "
        "source under it reaches ImGui; remove the entry, so that the rule covers it",
        "tools/style_exceptions.json:1: kit-only: kit_only_exceptions entry 'engine/src/editor/ui/bridge.cpp' is not "
        "needed: the file no longer reaches ImGui; remove the entry, so that the rule covers it",
    ], result.findings
    # support.h is covered and reaches ImGui itself; the needed exceptions are not reported.
    assert [line.split(":")[0] for line in found if line not in stale] == ["engine/src/editor/ui/support.h"], found
    result = run(checker, root, "engine/src/editor/kit/layout.cpp", "engine/src/editor/ui/bridge.cpp")
    assert result.of_rule("kit-only") == [], result.findings


def kit_only_unmatched_exception(checker, root: pathlib.Path) -> None:
    # A well-formed exception that matches no checked file is reported on a whole-repository run: a file in a folder
    # the checker skips, a path whose case differs from the file's, a file that is gone, an empty folder.
    write(root, "engine/src/editor/ui/migrated.cpp", "#include <imgui.h>\n")
    write(root, "engine/src/editor/build/generated.cpp", "#include <imgui.h>\n")
    write(root, "engine/src/editor/ui/bridge.cpp", "#include <imgui.h>\n")
    unmatched = (
        "engine/src/editor/build/generated.cpp", "engine/src/editor/ui/Migrated.cpp", "engine/src/editor/ui/gone.cpp",
        "engine/src/editor/empty/",
    )
    write(root, "tools/style_exceptions.json", kit_only_table_text("engine/src/editor/ui/bridge.cpp", *unmatched))
    result = run(checker, root)
    found = result.of_rule("kit-only")
    stale = [line for line in found if line.startswith("tools/style_exceptions.json:1:")]
    assert len(stale) == len(unmatched), result.findings
    for key in unmatched:
        assert any(f"'{key}' matches no checked C++ source" in line for line in stale), (key, stale)
    assert [line.split(":")[0] for line in found if line not in stale] == ["engine/src/editor/ui/migrated.cpp"], found
    # A run over named paths cannot tell a stale exception from a file outside them.
    result = run(checker, root, "engine/src/editor/ui/bridge.cpp")
    assert result.of_rule("kit-only") == [] and result.code == 0, result.findings


def kit_only_malformed_exceptions(checker, root: pathlib.Path) -> None:
    write(root, "engine/src/editor/ui/migrated.cpp", "int value = 0;\n")
    write(root, "engine/src/editor/kit/widget.cpp", "#include <imgui.h>\n")
    # Not written as the checker writes the files it checks, so it could never match one.
    for key in (
        "./engine/src/editor/ui/migrated.cpp", "engine\\src\\editor\\ui\\migrated.cpp",
        "engine/src/editor/ui/../ui/migrated.cpp", "/engine/src/editor/ui/migrated.cpp",
        "engine//src/editor/ui/migrated.cpp", "engine/src/editor/ui/notes.md", "engine/src/editor/kit",
        "engine/src/editor//kit/", "engine/src/editor/./kit/", "/",
    ):
        write(root, "tools/style_exceptions.json", kit_only_table_text(key))
        result = run(checker, root)
        assert result.code == 2 and f"kit_only_exceptions entry '{key}' must be" in result.errors, \
            (key, result.code, result.errors)
    # Outside the rule's folders, where it would change nothing, or one of them, which would switch it off there.
    for key in ("engine/src/renderer/imgui_backend.cpp", "tests/editor/ui/", "engine/src/editor/", "editor/",
                "engine/include/conjure/editor/", "engine/include/conjure/"):
        write(root, "tools/style_exceptions.json", kit_only_table_text(key))
        result = run(checker, root)
        assert result.code == 2 and "must lie inside one of the folders the kit-only rule covers" in result.errors, \
            (key, result.code, result.errors)
    # Two entries covering one file.
    for keys in (("engine/src/editor/kit/", "engine/src/editor/kit/widget.cpp"),
                 ("engine/src/editor/kit/text/", "engine/src/editor/kit/")):
        write(root, "tools/style_exceptions.json", kit_only_table_text(*keys))
        result = run(checker, root)
        assert result.code == 2 and "lies under the entry 'engine/src/editor/kit/'" in result.errors, \
            (keys, result.code, result.errors)
    # A list for a table, and the migration's kit_only table, which listed the covered files.
    write(root, "tools/style_exceptions.json", "{ \"kit_only_exceptions\": [\"engine/src/editor/kit/\"] }")
    result = run(checker, root)
    assert result.code == 2 and "must map paths to reasons" in result.errors, (result.code, result.errors)
    write(root, "tools/style_exceptions.json",
          json.dumps({"kit_only": {"engine/src/editor/ui/migrated.cpp": "migrated to the kit"}}))
    result = run(checker, root)
    assert result.code == 2 and "'kit_only' listed the files the kit-only rule covered" in result.errors, \
        (result.code, result.errors)
    # Well formed: the run goes on.
    write(root, "tools/style_exceptions.json", kit_only_table_text("engine/src/editor/kit/"))
    result = run(checker, root)
    assert result.code == 0 and result.of_rule("kit-only") == [], (result.code, result.findings, result.errors)


def kit_only_follows_angle_includes(checker, root: pathlib.Path) -> None:
    # Angle brackets search the module include roots, as the compiler does: a repository header found there is
    # followed like a quoted one, and so are the angle includes of the headers it reaches.
    write(root, "engine/src/editor/ui/ui_support.h", "#pragma once\n\n#include <imgui.h>\n")
    write(root, "engine/src/editor/ui/ui_common.h", "#pragma once\n\n#include <vector>\n")
    write(root, "engine/include/conjure/editor/ui/wrapper.h", "#pragma once\n\n#include <editor/ui/ui_support.h>\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include <editor/ui/ui_support.h>\n#include <conjure/editor/ui/wrapper.h>\n"
          "#include <editor/ui/ui_common.h>\n#include <vector>\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert [line.split(":")[1] for line in found] == ["1", "2"], result.findings
    expected = "includes <editor/ui/ui_support.h>, which reaches ImGui (editor/ui/ui_support.h -> imgui.h)"
    assert expected in found[0], found
    assert "(conjure/editor/ui/wrapper.h -> editor/ui/ui_support.h -> imgui.h)" in found[1], found


def kit_only_cycle_reaching_imgui(checker, root: pathlib.Path) -> None:
    # a.h and b.h include each other and a.h includes ImGui; both are excepted. Two covered files enter the cycle at
    # different headers; both are reported whatever else the run checks, the second one first or after the first.
    write(root, "tools/style_exceptions.json",
          kit_only_table_text("engine/src/editor/ui/a.h", "engine/src/editor/ui/b.h"))
    write(root, "engine/src/editor/ui/a.h", "#pragma once\n\n#include \"b.h\"\n\n#include <imgui.h>\n")
    write(root, "engine/src/editor/ui/b.h", "#pragma once\n\n#include \"a.h\"\n")
    write(root, "engine/src/editor/ui/first.cpp", "#include \"a.h\"\n")
    write(root, "engine/src/editor/ui/second.cpp", "#include \"b.h\"\n")
    chains = {
        "engine/src/editor/ui/first.cpp": "(a.h -> imgui.h)",
        "engine/src/editor/ui/second.cpp": "(b.h -> a.h -> imgui.h)",
    }
    for arguments in ((), ("engine/src/editor/ui/second.cpp",), ("engine/src/editor/ui/first.cpp",)):
        result = run(checker, root, *arguments)
        found = result.of_rule("kit-only")
        expected = [path for path in sorted(chains) if not arguments or path in arguments]
        assert [line.split(":")[0] for line in found] == expected, (arguments, result.findings)
        for line in found:
            assert chains[line.split(":")[0]] in line, (arguments, line)


def kit_only_raw_string_text_is_not_an_include(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/src/editor/ui/deeper.h", "#pragma once\n\n#include <imgui.h>\n")
    # A header whose only "include" of ImGui is the text of a raw string does not reach it.
    write(root, "engine/src/editor/ui/sample.h",
          "#pragma once\n\nconst char *SAMPLE = R\"(\n#include <imgui.h>\n)\";\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n#include \"editor/ui/sample.h\"\n\n"
          "const char *CODE = R\"code(\n#include <imgui.h>\n#include \"editor/ui/deeper.h\"\n"
          "ImGui::Text(\"x\");\n)code\";\n"
          "#include \"editor/ui/deeper.h\"\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp", "engine/src/editor/ui/sample.h")
    found = result.of_rule("kit-only")
    assert [f"{line.split(':')[0]}:{line.split(':')[1]}" for line in found] == [
        "engine/src/editor/ui/migrated.cpp:10"], result.findings


def kit_only_macros_and_all_imgui_headers(checker, root: pathlib.Path) -> None:
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n"
          "#include <imconfig.h>\n"
          "#include <imstb_textedit.h>\n\n"
          "#define KIT_HEADER <imgui.h>\n"
          "#include KIT_HEADER\n\n"
          "const int VERSION = IMGUI_VERSION_NUM;\n"
          "void check() {\n    IMGUI_CHECKVERSION();\n}\n"
          "const int CONJURE_IMGUI_LIKE = 0;\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert [line.split(":")[1] for line in found] == ["3", "4", "7", "9", "11"], result.findings
    assert "includes through the macro KIT_HEADER, which this rule cannot follow" in found[2], found


def kit_only_repository_header_named_like_imgui(checker, root: pathlib.Path) -> None:
    # The engine's own conjure/renderer/imgui_renderer.h matches the ImGui file names but is a repository header: it is
    # followed as any other, so it passes while it reaches no ImGui header, and one of its kind that does is reported
    # with its chain. A followed header's include of such a header is followed too.
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/include/conjure/renderer/imgui_renderer.h", "#pragma once\n\n#include <vector>\n")
    write(root, "engine/src/renderer/imgui_backend.h", "#pragma once\n\n#include <imgui.h>\n")
    write(root, "engine/src/renderer/passes.h", "#pragma once\n\n#include \"renderer/imgui_backend.h\"\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n#include \"conjure/renderer/imgui_renderer.h\"\n"
          "#include \"renderer/imgui_backend.h\"\n#include \"renderer/passes.h\"\n\n"
          "void draw(renderer::imgui_renderer *backend) {\n    (void) backend->imgui();\n}\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert [line.split(":")[1] for line in found] == ["4", "5"], result.findings
    assert "(renderer/imgui_backend.h -> imgui.h)" in found[0], found
    assert "(renderer/passes.h -> renderer/imgui_backend.h -> imgui.h)" in found[1], found


def kit_only_spliced_next_and_digraph_includes(checker, root: pathlib.Path) -> None:
    # Every compiler splices a backslash-newline before it reads a directive, so an include broken over two lines is
    # one; #include_next and the %: digraph name a header as well. Each is reported in a covered file, and a header
    # that reaches ImGui through one of them is followed, so a covered file including it is reported with the chain.
    write(root, "engine/include/conjure/editor/ui/migrated.h", "#pragma once\n")
    write(root, "engine/src/support/spliced.h", "#pragma once\n\n#include \\\n<imgui.h>\n")
    write(root, "engine/src/editor/ui/migrated.cpp",
          "#include \"conjure/editor/ui/migrated.h\"\n\n"
          "#include \\\n<imgui.h>\n"
          "#include_next <imgui_internal.h>\n"
          "%:include <imconfig.h>\n"
          "#  include \\\n  \"imgui.h\"\n"
          "#include \"support/spliced.h\"\n")
    result = run(checker, root, "engine/src/editor/ui/migrated.cpp")
    found = result.of_rule("kit-only")
    assert [line.split(":")[1] for line in found] == ["3", "5", "6", "7", "9"], result.findings
    assert "(support/spliced.h -> imgui.h)" in found[4], found
    assert spliced_includes_keep_their_lines(checker), "a spliced directive moved the lines after it"


def spliced_includes_keep_their_lines(checker) -> bool:
    code = ["#include \\", "<vector>", "int value = 0;", "#include <string>"]
    return checker.include_directives(code, code) == [(1, "<", "vector"), (4, "<", "string")]


CASES = [
    ("strip_comments - a digit separator does not start a character literal", digit_separator_is_code),
    ("strip_comments - a raw string holding a quote keeps the code after it", raw_string_keeps_later_code),
    ("strip_comments - newlines inside literals are kept", literal_newlines_kept),
    ("test-case-name - adjacent literals form one CTest name", adjacent_case_names),
    ("subcase-return - an exit hides siblings of the subcase or an ancestor", subcase_return_hides_siblings),
    ("subcase-return - an exit between two siblings hides the second", subcase_return_between_siblings),
    ("subcase-return - an exit in a loop hides the subcases of its next rounds", subcase_return_in_loop),
    ("subcase-return - an exit with no subcase left to hide is allowed", subcase_return_that_hides_nothing),
    ("subcase-return - lambdas and the last branch may return", subcase_return_in_lambda_or_last_branch),
    ("windows-macro - an enum after a digit separator is still checked", enum_after_digit_separator),
    ("third-party-include - any non-standard angle include in a public header is reported",
     non_standard_angle_includes),
    ("third-party-include - standard headers and glm in glm_types.h are allowed", standard_and_glm_allowed),
    ("third-party-include - glm outside glm_types.h is reported", glm_outside_glm_types),
    ("third-party-include - a quoted non-Conjure include in a public header is reported", quoted_non_conjure_include),
    ("third-party-include-in-test - every library include in test code is reported, conditional and quoted ones too",
     third_party_in_test_reported),
    ("third-party-include-in-test - Conjure, helper, standard and operating-system headers are not reported",
     third_party_in_test_leaves_other_headers),
    ("third-party-include-in-test - code outside tests/ is not checked", third_party_outside_tests_not_this_rule),
    ("third-party-include-in-test - a file listed under third_party_in_tests is not reported",
     third_party_in_test_exception),
    ("third-party-include-in-test - an entry naming a missing file or one without a library include is stale",
     third_party_in_test_stale_exception),
    ("doctest-include - doctest/ and a bare doctest.h are reported in either quote style", doctest_include_spellings),
    ("include rules - a directive-like line inside a multi-line raw string is text",
     raw_string_lines_are_no_directives),
    ("regression - code sweep F546 a third-party include in a test is reported", regression_third_party_in_tests),
    ("include-order - a quoted libjxl or Highway header must use angle brackets", quoted_jpeg_xl_headers),
    ("include-order - FreeType's ft2build.h and freetype/ headers are third-party and use angle brackets",
     freetype_headers_are_third_party),
    ("third-party-include - an include in the text of a raw string literal is not one, nor for doctest-include",
     raw_string_text_is_not_an_include),
    ("include-order - an include or a conditional in the text of a raw string literal takes no part",
     raw_string_text_takes_no_part_in_include_order),
    ("windows-macro - enumerators of anonymous enums are checked", anonymous_enums_checked),
    ("windows-macro - an ALL_CAPS const constant is checked", all_caps_const_checked),
    ("windows-macro - a camelCase const local is a variable, not a constant", camel_case_const_local_is_variable),
    ("windows-macro - a #define of a Windows macro name is reported", define_of_macro_name),
    ("lifecycle-spelling - an American initialize or finalize in any identifier is reported",
     american_lifecycle_identifiers_reported),
    ("lifecycle-spelling - British names, names other libraries own, includes, comments and strings are allowed",
     british_and_owned_lifecycle_names_allowed),
    ("regression - code sweep F623 scripting's American lifecycle names are reported",
     regression_american_lifecycle_names),
    ("thread-outside-jobs - a std::thread or std::jthread in engine, editor or runtime code is reported",
     thread_outside_jobs_reported),
    ("thread-outside-jobs - the two jobs folders of core are the only allowed places", thread_in_jobs_allowed),
    ("thread-outside-jobs - std::thread::id, hardware_concurrency and std::this_thread are not reported",
     thread_names_that_create_no_thread),
    ("thread-outside-jobs - a comment or a string literal is not reported", thread_in_comment_or_string),
    ("thread-outside-jobs - test code is left to forbidden-in-tests and its exception table",
     thread_in_tests_is_the_other_rule),
    ("forbidden-in-tests - reports core::stopwatch and core::default_clock() in test code", engine_clocks_in_tests),
    ("forbidden-in-tests - a fallback clock exception covers only the named header",
     engine_clock_exception_covers_only_its_header),
    ("forbidden-in-tests - an entry naming a missing file is stale on a whole-repository run",
     forbidden_in_tests_stale_exception),
    ("thread-outside-jobs - std::async and the raw OS thread calls are reported in every folder",
     thread_created_without_the_type_reported),
    ("thread-outside-jobs - a name that only resembles a thread call, a comment and a string are not reported",
     thread_call_names_that_create_no_thread),
    ("tests-mirror-headers - one test file cannot mirror two headers", one_test_file_two_headers),
    ("tests-mirror-headers - the test in the header's sub-directory wins", sub_directory_test_wins),
    ("tests-mirror-headers - a test file no CMakeLists.txt lists does not count", unlisted_test_file),
    ("tests-mirror-headers - benchmark harness headers need a test file", benchmark_headers_mirrored),
    ("tests-mirror-headers - an entry naming a missing header is stale", mirror_stale_exception),
    ("check_style - a missing path argument is a usage error", missing_path),
    ("check_style - a path outside --root is a usage error", path_outside_root),
    ("check_style - a non-source file argument is a usage error", non_source_argument),
    ("check_style - paths that match no source file are a usage error", no_source_under_paths),
    ("check_style - malformed style_exceptions.json is a usage error", malformed_exceptions),
    ("kit-only - an editor source's ImGui includes are reported", kit_only_imgui_includes),
    ("kit-only - ImGui names in an editor source's code are reported, comments and strings are not",
     kit_only_imgui_names),
    ("kit-only - a repository header that reaches ImGui through its includes is reported with the chain",
     kit_only_reaches_through_includes),
    ("kit-only - every source under the editor's folders is covered unless excepted, no other source is",
     kit_only_denies_by_default),
    ("kit-only - an excepted file, and any source under an excepted folder, may reach ImGui",
     kit_only_exceptions_may_reach_imgui),
    ("kit-only - an exception no longer needed is reported on a whole-repository run", kit_only_unneeded_exception),
    ("kit-only - an exception matching no checked file is reported on a whole-repository run",
     kit_only_unmatched_exception),
    ("kit-only - a malformed, out-of-scope or overlapping exception and the migration's table are usage errors",
     kit_only_malformed_exceptions),
    ("kit-only - an angle-bracket include of a repository header is followed like a quoted one",
     kit_only_follows_angle_includes),
    ("kit-only - an include cycle that reaches ImGui is reported from every header, whatever was checked first",
     kit_only_cycle_reaching_imgui),
    ("kit-only - an include in the text of a raw string literal is not an include",
     kit_only_raw_string_text_is_not_an_include),
    ("kit-only - includes through a macro, imconfig.h, imstb_*.h and IMGUI_ macros are reported",
     kit_only_macros_and_all_imgui_headers),
    ("kit-only - a repository header named like an ImGui header is followed, not refused by its name",
     kit_only_repository_header_named_like_imgui),
    ("kit-only - a line-spliced include, #include_next and the %: digraph are includes, in a followed header too",
     kit_only_spliced_next_and_digraph_includes),
]


def main() -> int:
    checker = load_checker()
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="check_style_") as directory:
        for index, (title, case) in enumerate(CASES):
            root = pathlib.Path(directory) / f"case_{index:02d}"
            root.mkdir()
            try:
                case(checker, root)
            except (Exception, SystemExit) as failure:
                failures.append(f"{title}: {type(failure).__name__}: {failure}")
                continue
            print(f"ok: {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"style.check_tool: {len(CASES)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
