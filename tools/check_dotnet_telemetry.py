#!/usr/bin/env python3
"""The .NET CLI telemetry check (#227): no dotnet command the build or CI runs may send usage data.

The editor and the exporter give every dotnet command they start DOTNET_CLI_TELEMETRY_OPTOUT=1
(engine/src/engine/dotnet_sdk.cpp, export_commands.cpp, engine/src/scripting/managed_build.cpp, each with its own
test). This tool covers the two other places that run dotnet:

  CMake files    every tracked CMakeLists.txt and *.cmake. A COMMAND (add_custom_command, execute_process,
                 add_test, add_custom_target) whose program is dotnet must start with ${CONJURE_DOTNET_COMMAND},
                 the prefix cmake/ConjureManaged.cmake defines as `cmake -E env DOTNET_CLI_TELEMETRY_OPTOUT=1 ...
                 dotnet`, or be such a `${CMAKE_COMMAND} -E env` itself with DOTNET_CLI_TELEMETRY_OPTOUT=1 among its
                 assignments. A program is dotnet when it is `${CONJURE_DOTNET_EXECUTABLE}`,
                 `${NetHost_DOTNET_EXECUTABLE}`, any other `${..._DOTNET_EXECUTABLE}`, a variable set from one of
                 those (`set(x "${CONJURE_DOTNET_EXECUTABLE}")`), or a literal `dotnet` / `dotnet.exe` (a path ending
                 in one included). Every definition of CONJURE_DOTNET_COMMAND must carry the opt-out, and a file
                 that uses the prefix needs a definition somewhere in the repository.
  Workflows      every .github/workflows/*.yml that runs dotnet (the setup-dotnet action or a `dotnet` command in
                 a step) sets DOTNET_CLI_TELEMETRY_OPTOUT to 1 in its workflow-level env, and no job or step env
                 sets it to anything else.

Comments, quoted text and bracket arguments that only mention dotnet are not commands and are not reported.

Exit code 0 when clean, 1 when a finding was reported, 2 on usage errors. Output is one `path:line: message` per
finding.

Usage:
    python tools/check_dotnet_telemetry.py [--root <repo>]     check the repository
    python tools/check_dotnet_telemetry.py --self-test         run tools/tests/test_check_dotnet_telemetry.py
"""

from __future__ import annotations

import argparse
import dataclasses
import importlib.util
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

EXIT_CLEAN = 0
EXIT_FINDINGS = 1
EXIT_USAGE = 2

OPT_OUT_VARIABLE = "DOTNET_CLI_TELEMETRY_OPTOUT"
OPT_OUT_VALUES = ("1", "true")
PREFIX_VARIABLE = "CONJURE_DOTNET_COMMAND"

# Directories never searched: build trees, the git directory, Python caches.
SKIPPED_DIRECTORIES = ("build", "out", ".git", "__pycache__", "node_modules")

DOTNET_VARIABLE_PATTERN = re.compile(r"^\$\{(?P<name>[A-Za-z0-9_]*DOTNET_EXECUTABLE)\}$")
VARIABLE_PATTERN = re.compile(r"^\$\{(?P<name>[A-Za-z0-9_]+)\}$")
LITERAL_DOTNET_PATTERN = re.compile(r"(?:^|[/\\])dotnet(?:\.exe)?$", re.IGNORECASE)


@dataclasses.dataclass(frozen=True)
class finding:
    path: str
    line: int
    message: str

    def __str__(self) -> str:
        return f"{self.path}:{self.line}: {self.message}"


@dataclasses.dataclass(frozen=True)
class token:
    value: str
    line: int
    quoted: bool


@dataclasses.dataclass(frozen=True)
class cmake_call:
    name: str
    line: int
    arguments: list[token]


#------------------------------------------------------------------------------
# CMake reading
#------------------------------------------------------------------------------

def _bracket_close(text: str, index: int) -> tuple[str, int] | None:
    """For a bracket opener `[=*[` at index, returns its closing sequence and the index after the opener."""
    match = re.match(r"\[(=*)\[", text[index:])
    if match is None:
        return None
    return "]" + match.group(1) + "]", index + match.end()


def parse_cmake(text: str) -> list[cmake_call]:
    """Splits CMake source into command invocations with their arguments; comments are dropped."""
    calls: list[cmake_call] = []
    index = 0
    line = 1
    length = len(text)
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            index += 1
            continue
        if character.isspace():
            index += 1
            continue
        if character == "#":
            index, line = _skip_comment(text, index, line)
            continue
        match = re.match(r"[A-Za-z_][A-Za-z0-9_]*", text[index:])
        if match is None:
            index += 1
            continue
        name = match.group(0)
        callLine = line
        index += match.end()
        while index < length and text[index] in " \t":
            index += 1
        if index >= length or text[index] != "(":
            continue
        arguments, index, line = _read_arguments(text, index + 1, line)
        calls.append(cmake_call(name.lower(), callLine, arguments))
    return calls


def _skip_comment(text: str, index: int, line: int) -> tuple[int, int]:
    bracket = _bracket_close(text, index + 1)
    if bracket is not None:
        closing, start = bracket
        end = text.find(closing, start)
        end = len(text) if end < 0 else end + len(closing)
        return end, line + text.count("\n", index, end)
    end = text.find("\n", index)
    return (len(text) if end < 0 else end), line


def _read_arguments(text: str, index: int, line: int) -> tuple[list[token], int, int]:
    arguments: list[token] = []
    depth = 0
    length = len(text)
    while index < length:
        character = text[index]
        if character == "\n":
            line += 1
            index += 1
            continue
        if character.isspace():
            index += 1
            continue
        if character == "#":
            index, line = _skip_comment(text, index, line)
            continue
        if character == "(":
            depth += 1
            index += 1
            continue
        if character == ")":
            if depth == 0:
                return arguments, index + 1, line
            depth -= 1
            index += 1
            continue
        if character == '"':
            end = index + 1
            while end < length and text[end] != '"':
                end += 2 if text[end] == "\\" else 1
            value = text[index + 1:end]
            arguments.append(token(value, line, True))
            line += value.count("\n")
            index = end + 1
            continue
        bracket = _bracket_close(text, index)
        if bracket is not None:
            closing, start = bracket
            end = text.find(closing, start)
            end = length if end < 0 else end
            value = text[start:end]
            arguments.append(token(value, line, True))
            line += value.count("\n")
            index = end + len(closing)
            continue
        end = index
        while end < length and not text[end].isspace() and text[end] not in '()"#':
            end += 1
        if end == index:
            index += 1
            continue
        arguments.append(token(text[index:end], line, False))
        index = end
    return arguments, index, line


def dotnet_aliases(calls_by_file: dict[str, list[cmake_call]]) -> set[str]:
    """Variables set to a dotnet program anywhere in the repository (`set(x "${CONJURE_DOTNET_EXECUTABLE}")`)."""
    aliases: set[str] = set()
    changed = True
    while changed:
        changed = False
        for calls in calls_by_file.values():
            for call in calls:
                if call.name != "set" or len(call.arguments) < 2:
                    continue
                name = call.arguments[0].value
                if name == PREFIX_VARIABLE or name in aliases:
                    continue
                if is_dotnet_program(call.arguments[1].value, aliases):
                    aliases.add(name)
                    changed = True
    return aliases


def is_dotnet_program(value: str, aliases: set[str]) -> bool:
    if DOTNET_VARIABLE_PATTERN.match(value):
        return True
    variable = VARIABLE_PATTERN.match(value)
    if variable is not None:
        return variable.group("name") in aliases
    return LITERAL_DOTNET_PATTERN.search(value) is not None


def _env_assignments(arguments: list[token], start: int) -> tuple[dict[str, str], int]:
    """Reads the `NAME=VALUE` and `--unset=NAME` arguments of `cmake -E env` from start; returns them and the index
    of the program."""
    assignments: dict[str, str] = {}
    index = start
    while index < len(arguments):
        value = arguments[index].value
        if value == "--":
            return assignments, index + 1
        if value.startswith("--unset="):
            assignments[value[len("--unset="):]] = ""
            index += 1
            continue
        if value.startswith("--modify"):
            index += 1
            continue
        if "=" in value and not value.startswith("$"):
            name, _, assigned = value.partition("=")
            assignments[name] = assigned
            index += 1
            continue
        return assignments, index
    return assignments, index


def check_cmake_calls(path: str, calls: list[cmake_call], aliases: set[str]) -> list[finding]:
    findings: list[finding] = []
    for call in calls:
        if call.name == "set" and call.arguments and call.arguments[0].value == PREFIX_VARIABLE:
            envStart = _env_start(call.arguments, 1)
            assignments, program = ({}, 0) if envStart < 0 else _env_assignments(call.arguments, envStart)
            optedOut = assignments.get(OPT_OUT_VARIABLE, "").lower() in OPT_OUT_VALUES
            if not optedOut or program >= len(call.arguments) or not is_dotnet_program(
              call.arguments[program].value, aliases
            ):
                findings.append(finding(path, call.line,
                                        f"{PREFIX_VARIABLE} must be `${{CMAKE_COMMAND}} -E env "
                                        f"{OPT_OUT_VARIABLE}=1 ... <dotnet>`"))
            continue
        arguments = call.arguments
        for index, argument in enumerate(arguments):
            if argument.quoted or argument.value != "COMMAND" or index + 1 >= len(arguments):
                continue
            program = arguments[index + 1]
            if program.value == f"${{{PREFIX_VARIABLE}}}":
                continue
            if is_dotnet_program(program.value, aliases):
                findings.append(finding(path, program.line,
                                        f"'{program.value}' runs dotnet without the telemetry opt-out; start the "
                                        f"command with ${{{PREFIX_VARIABLE}}} (cmake/ConjureManaged.cmake)"))
                continue
            envStart = _env_start(arguments, index + 1)
            if envStart < 0:
                continue
            assignments, programIndex = _env_assignments(arguments, envStart)
            if programIndex >= len(arguments):
                continue
            wrapped = arguments[programIndex]
            if not is_dotnet_program(wrapped.value, aliases):
                continue
            if assignments.get(OPT_OUT_VARIABLE, "").lower() not in OPT_OUT_VALUES:
                findings.append(finding(path, wrapped.line,
                                        f"'cmake -E env' runs dotnet without {OPT_OUT_VARIABLE}=1"))
    return findings


def _env_start(arguments: list[token], programIndex: int) -> int:
    """The index after `${CMAKE_COMMAND} -E env` when the program at programIndex is one, else -1."""
    if programIndex + 2 >= len(arguments):
        return -1
    program = arguments[programIndex].value
    if program not in ("${CMAKE_COMMAND}", "cmake"):
        return -1
    if arguments[programIndex + 1].value != "-E" or arguments[programIndex + 2].value != "env":
        return -1
    return programIndex + 3


def check_cmake_sources(sources: dict[str, str]) -> list[finding]:
    """sources maps a repository-relative path to the text of a CMake file."""
    calls_by_file = {path: parse_cmake(text) for path, text in sources.items()}
    aliases = dotnet_aliases(calls_by_file)
    findings: list[finding] = []
    defined = any(call.name == "set" and call.arguments and call.arguments[0].value == PREFIX_VARIABLE
                  for calls in calls_by_file.values() for call in calls)
    for path in sorted(calls_by_file):
        calls = calls_by_file[path]
        findings.extend(check_cmake_calls(path, calls, aliases))
        if defined:
            continue
        for call in calls:
            uses = [argument for argument in call.arguments if f"${{{PREFIX_VARIABLE}}}" in argument.value]
            if uses:
                findings.append(finding(path, uses[0].line,
                                        f"${{{PREFIX_VARIABLE}}} is used but no CMake file defines it"))
    return findings


#------------------------------------------------------------------------------
# Workflows
#------------------------------------------------------------------------------

WORKFLOW_DOTNET_PATTERNS = (
    re.compile(r"uses:\s*actions/setup-dotnet@"),
    re.compile(r"(?:^|[\s;&|(])dotnet(?:\.exe)?\s+[A-Za-z-]"),
)
WORKFLOW_OPT_OUT_PATTERN = re.compile(r"^(?P<indent>\s*)" + OPT_OUT_VARIABLE + r"\s*:\s*(?P<value>.*?)\s*$")


def _strip_yaml_comment(line: str) -> str:
    quote = ""
    for index, character in enumerate(line):
        if quote:
            if character == quote:
                quote = ""
            continue
        if character in "\"'":
            quote = character
            continue
        if character == "#" and (index == 0 or line[index - 1].isspace()):
            return line[:index]
    return line


def _yaml_scalar(value: str) -> str:
    value = value.strip()
    if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
        return value[1:-1]
    return value


def check_workflow(path: str, text: str) -> list[finding]:
    lines = [_strip_yaml_comment(line) for line in text.splitlines()]
    runsDotnet = 0
    for number, line in enumerate(lines, start=1):
        if any(pattern.search(line) for pattern in WORKFLOW_DOTNET_PATTERNS):
            runsDotnet = number
            break
    findings: list[finding] = []
    topLevelValue: str | None = None
    inTopLevelEnv = False
    for number, line in enumerate(lines, start=1):
        if not line.strip():
            continue
        if not line[0].isspace():
            inTopLevelEnv = line.rstrip() == "env:"
            continue
        match = WORKFLOW_OPT_OUT_PATTERN.match(line)
        if match is None:
            continue
        value = _yaml_scalar(match.group("value"))
        if inTopLevelEnv:
            topLevelValue = value
        if value.lower() not in OPT_OUT_VALUES:
            findings.append(finding(path, number, f"{OPT_OUT_VARIABLE} is set to '{value}'; it must stay 1"))
    if runsDotnet and (topLevelValue is None or topLevelValue.lower() not in OPT_OUT_VALUES):
        findings.append(finding(path, runsDotnet,
                                f"the workflow runs dotnet but its workflow-level env does not set "
                                f"{OPT_OUT_VARIABLE}: \"1\""))
    return findings


#------------------------------------------------------------------------------
# Repository walk
#------------------------------------------------------------------------------

def tracked_files(root: pathlib.Path) -> list[str]:
    """Repository-relative paths with '/' separators: git's tracked files and the untracked ones it does not ignore
    when root is a checkout (as tools/check_portability.py lists them, so a new file fails here before it is added),
    else a walk."""
    try:
        completed = subprocess.run(["git", "-C", str(root), "ls-files", "-z", "--cached", "--others",
                                    "--exclude-standard"], capture_output=True, check=False)
    except OSError:
        completed = None
    if completed is not None and completed.returncode == 0:
        listed = [path for path in completed.stdout.decode("utf-8").split("\0") if path]
        return [path for path in listed if (root / path).is_file()]
    files: list[str] = []
    for directory, subdirectories, names in os.walk(root):
        subdirectories[:] = [name for name in subdirectories
                             if name not in SKIPPED_DIRECTORIES and not name.startswith("build")]
        for name in names:
            files.append(pathlib.Path(directory, name).relative_to(root).as_posix())
    return files


def is_cmake_file(path: str) -> bool:
    name = path.rsplit("/", 1)[-1]
    return name == "CMakeLists.txt" or name.endswith(".cmake")


def is_workflow_file(path: str) -> bool:
    return path.startswith(".github/workflows/") and path.endswith((".yml", ".yaml"))


def check_repository(root: pathlib.Path) -> list[finding]:
    files = tracked_files(root)
    cmakeSources: dict[str, str] = {}
    findings: list[finding] = []
    for path in files:
        file = root / path
        if not file.is_file():
            continue
        if is_cmake_file(path):
            cmakeSources[path] = file.read_text(encoding="utf-8", errors="replace")
        elif is_workflow_file(path):
            findings.extend(check_workflow(path, file.read_text(encoding="utf-8", errors="replace")))
    findings.extend(check_cmake_sources(cmakeSources))
    return findings


#------------------------------------------------------------------------------
# Entry point
#------------------------------------------------------------------------------

def run_self_test() -> int:
    test = ROOT / "tools" / "tests" / "test_check_dotnet_telemetry.py"
    specification = importlib.util.spec_from_file_location("test_check_dotnet_telemetry", test)
    if specification is None or specification.loader is None:
        print(f"check_dotnet_telemetry: cannot load {test}", file=sys.stderr)
        return EXIT_USAGE
    module = importlib.util.module_from_spec(specification)
    specification.loader.exec_module(module)
    return int(module.main())


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--root", default=str(ROOT), help="the repository to check (default: this checkout)")
    parser.add_argument("--self-test", action="store_true", help="run the tool's own tests")
    args = parser.parse_args(argv)
    if args.self_test:
        return run_self_test()
    root = pathlib.Path(args.root)
    if not root.is_dir():
        print(f"check_dotnet_telemetry: '{root}' is not a directory", file=sys.stderr)
        return EXIT_USAGE
    findings = check_repository(root)
    for item in findings:
        print(item)
    if findings:
        print(f"check_dotnet_telemetry: {len(findings)} finding(s)")
        return EXIT_FINDINGS
    print("check_dotnet_telemetry: no dotnet command without the telemetry opt-out")
    return EXIT_CLEAN


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
