#!/usr/bin/env python3
"""Self-test for tools/check_dotnet_telemetry.py (#227).

Each case hands the checker CMake or workflow text written for it, the way the repository writes them, and checks
the findings: a dotnet command without the opt-out in every form the build uses (add_custom_command,
execute_process, add_test, an alias variable), the accepted prefix and `cmake -E env` forms, the definition of the
prefix, text that only mentions dotnet, and the workflow-level env. The last case runs the checker over this
checkout, which must be clean. Runs as `python tools/check_dotnet_telemetry.py --self-test` (the style-and-headers
CI job); no third-party test framework is needed.
"""

from __future__ import annotations

import importlib.util
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "check_dotnet_telemetry.py"
REPOSITORY = HERE.parent.parent

PREFIX_DEFINITION = """
set(CONJURE_DOTNET_COMMAND
    "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 "${CONJURE_DOTNET_EXECUTABLE}"
)
"""


def load_tool():
    specification = importlib.util.spec_from_file_location("check_dotnet_telemetry", TOOL)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    # dataclasses look their module up in sys.modules while the class is created.
    sys.modules[specification.name] = module
    specification.loader.exec_module(module)
    return module


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def lines_of(findings) -> list[tuple[str, int]]:
    return [(item.path, item.line) for item in findings]


def raw_dotnet_commands_are_reported(tool) -> None:
    text = PREFIX_DEFINITION + """
add_custom_command(
    OUTPUT stamp
    COMMAND "${CONJURE_DOTNET_EXECUTABLE}" build project.csproj
    VERBATIM
)
execute_process(COMMAND ${NetHost_DOTNET_EXECUTABLE} --version RESULT_VARIABLE result)
add_test(NAME managed.publish COMMAND dotnet publish project.csproj)
add_custom_target(format COMMAND "C:/Program Files/dotnet/dotnet.exe" format)
"""
    findings = tool.check_cmake_sources({"cmake/Example.cmake": text})
    check(lines_of(findings) == [("cmake/Example.cmake", 8), ("cmake/Example.cmake", 11),
                                 ("cmake/Example.cmake", 12), ("cmake/Example.cmake", 13)],
          f"the four raw dotnet commands are reported on their lines: {[str(item) for item in findings]}")
    check(all("CONJURE_DOTNET_COMMAND" in item.message for item in findings), "each finding names the prefix")


def the_prefix_and_env_forms_are_accepted(tool) -> None:
    text = PREFIX_DEFINITION + """
execute_process(COMMAND ${CONJURE_DOTNET_COMMAND} --version)
add_custom_command(OUTPUT stamp COMMAND ${CONJURE_DOTNET_COMMAND} build project.csproj
    COMMAND "${CMAKE_COMMAND}" -E touch stamp VERBATIM)
add_test(NAME a COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 "${CONJURE_DOTNET_EXECUTABLE}" test)
add_test(NAME b COMMAND ${CMAKE_COMMAND} -E env --unset=FOO DOTNET_CLI_TELEMETRY_OPTOUT=true -- dotnet test)
add_test(NAME c COMMAND "${CMAKE_COMMAND}" -E env FOO=1 "${PYTHON}" script.py)
"""
    findings = tool.check_cmake_sources({"CMakeLists.txt": text})
    check(not findings, f"the prefix and opted-out env commands pass: {[str(item) for item in findings]}")
    opted_in = """add_test(NAME a COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=0 dotnet test)
add_test(NAME b COMMAND "${CMAKE_COMMAND}" -E env DOTNET_NOLOGO=1 "${CONJURE_DOTNET_EXECUTABLE}" test)
"""
    findings = tool.check_cmake_sources({"tests/CMakeLists.txt": opted_in})
    check(lines_of(findings) == [("tests/CMakeLists.txt", 1), ("tests/CMakeLists.txt", 2)],
          f"an env that does not opt out is reported: {[str(item) for item in findings]}")


def the_prefix_definition_must_opt_out(tool) -> None:
    for definition in ('set(CONJURE_DOTNET_COMMAND "${CONJURE_DOTNET_EXECUTABLE}")\n',
                       'set(CONJURE_DOTNET_COMMAND "${CMAKE_COMMAND}" -E env DOTNET_NOLOGO=1 dotnet)\n',
                       'set(CONJURE_DOTNET_COMMAND "${CMAKE_COMMAND}" -E env DOTNET_CLI_TELEMETRY_OPTOUT=1)\n'):
        findings = tool.check_cmake_sources({"cmake/ConjureManaged.cmake": definition})
        check(lines_of(findings) == [("cmake/ConjureManaged.cmake", 1)],
              f"a definition without the opt-out or without dotnet is reported: {definition.strip()} -> "
              f"{[str(item) for item in findings]}")
    use = "execute_process(COMMAND ${CONJURE_DOTNET_COMMAND} --version)\n"
    findings = tool.check_cmake_sources({"managed/CMakeLists.txt": use})
    check(len(findings) == 1 and "no CMake file defines it" in findings[0].message,
          f"a use without any definition is reported: {[str(item) for item in findings]}")
    findings = tool.check_cmake_sources({"managed/CMakeLists.txt": use,
                                         "cmake/ConjureManaged.cmake": PREFIX_DEFINITION})
    check(not findings, "a definition in another file covers the use")


def mentions_and_aliases(tool) -> None:
    text = PREFIX_DEFINITION + """
# COMMAND "${CONJURE_DOTNET_EXECUTABLE}" build: a comment is no command.
#[[ COMMAND dotnet publish ]]
message(STATUS "COMMAND dotnet build runs here")
set(probeText [=[
add_custom_command(OUTPUT x COMMAND dotnet build)
]=])
add_test(NAME probe COMMAND "${CMAKE_COMMAND}" "-DNetHost_DOTNET_EXECUTABLE=${CONJURE_DOTNET_EXECUTABLE}" -P x.cmake)
set(engineTestDotnet "${NetHost_DOTNET_EXECUTABLE}")
set(secondAlias ${engineTestDotnet})
target_compile_definitions(tests PRIVATE "DOTNET=${engineTestDotnet}")
add_test(NAME aliased COMMAND "${secondAlias}" test)
"""
    findings = tool.check_cmake_sources({"tests/engine/CMakeLists.txt": text})
    check(lines_of(findings) == [("tests/engine/CMakeLists.txt", 16)],
          f"only the command run through an alias is reported: {[str(item) for item in findings]}")


def workflows_opt_out_at_the_top(tool) -> None:
    good = """name: CI
env:
  CONJURE_TEST_ALLOWED_SKIPS: golden
  DOTNET_CLI_TELEMETRY_OPTOUT: "1"
jobs:
  style:
    steps:
      - uses: actions/setup-dotnet@abc # v4
      - run: dotnet format --verify-no-changes x.csproj
"""
    check(not tool.check_workflow("ci.yml", good), "a workflow with the workflow-level opt-out passes")
    missing = good.replace('  DOTNET_CLI_TELEMETRY_OPTOUT: "1"\n', "")
    findings = tool.check_workflow("ci.yml", missing)
    check(lines_of(findings) == [("ci.yml", 7)], f"the first dotnet use is reported: {[str(i) for i in findings]}")
    job_only = missing.replace("  style:\n", "  style:\n    env:\n      DOTNET_CLI_TELEMETRY_OPTOUT: 1\n")
    check(len(tool.check_workflow("ci.yml", job_only)) == 1, "a job-level opt-out does not cover the workflow")
    overridden = good.replace("      - run: dotnet format", "      - env:\n          DOTNET_CLI_TELEMETRY_OPTOUT: '0'\n"
                                                           "        run: dotnet format")
    findings = tool.check_workflow("ci.yml", overridden)
    check(lines_of(findings) == [("ci.yml", 10)], f"a step that opts back in is reported: {[str(i) for i in findings]}")
    no_dotnet = "name: Docs\njobs:\n  build:\n    steps:\n      - run: python tools/docs.py check # dotnet format\n"
    check(not tool.check_workflow("docs.yml", no_dotnet), "a workflow that never runs dotnet needs nothing")


def the_repository_is_clean(tool) -> None:
    findings = tool.check_repository(REPOSITORY)
    check(not findings, f"this checkout passes: {[str(item) for item in findings]}")
    managed = (REPOSITORY / "cmake" / "ConjureManaged.cmake").read_text(encoding="utf-8")
    calls = tool.parse_cmake(managed)
    check(any(call.name == "set" and call.arguments and call.arguments[0].value == "CONJURE_DOTNET_COMMAND"
              for call in calls), "cmake/ConjureManaged.cmake defines CONJURE_DOTNET_COMMAND")


def main() -> int:
    tool = load_tool()
    cases = [
        ("a dotnet command without the opt-out is reported in every CMake form", raw_dotnet_commands_are_reported),
        ("the prefix and an opted-out cmake -E env are accepted", the_prefix_and_env_forms_are_accepted),
        ("the prefix definition must opt out and run dotnet", the_prefix_definition_must_opt_out),
        ("mentions are no commands and aliases are followed", mentions_and_aliases),
        ("a workflow that runs dotnet opts out in its workflow-level env", workflows_opt_out_at_the_top),
        ("the repository passes", the_repository_is_clean),
    ]
    failures: list[str] = []
    for title, case in cases:
        try:
            case(tool)
        except Exception as failure:
            failures.append(f"check_dotnet_telemetry.py - {title}: {type(failure).__name__}: {failure}")
            continue
        print(f"ok: check_dotnet_telemetry.py - {title}")
    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"dotnet_telemetry.tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
