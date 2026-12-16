#!/usr/bin/env python3
"""Write or check the C# API model, docs/generated/csharp_api.json, from the built C# SDK.

    python tools/docs.py csharp              # build the SDK and the model tool, rewrite the model
    python tools/docs.py csharp --check      # report drift without writing (exit 1 when the model is stale)
    python tools/csharp_api_model.py --assembly <bin/managed/Conjure.Managed.dll>
        --assembly <bin/managed/Conjure.Ui.dll> --check
                                             # check against an SDK a build tree already built (the CTest
                                             # entry docs.csharp_model_up_to_date, managed/CMakeLists.txt)

The model tool (tools/csharp_api, a .NET project with no package references) reads the SDK's assemblies
(ASSEMBLIES: Conjure.Managed.dll and Conjure.Ui.dll, which holds the types both game code and UI code use) by
reflection, without running their code, each with the .xml beside it. The documented types are the public types of
NAMESPACES in any of them, the user-facing exceptions of EXTRA_TYPES, and every public type their declarations use.
The model is named after the first assembly; a type from another one names its own (its "assembly" key).
`python tools/docs.py regenerate` then renders the model into the C# API reference pages (tools/docs_csharp.py).
Every dotnet command runs with DOTNET_CLI_TELEMETRY_OPTOUT=1. Outputs go under --build-dir (default
build/csharp_api), never into the source tree.
"""

from __future__ import annotations

import argparse
import difflib
import os
import pathlib
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MODEL = ROOT / "docs" / "generated" / "csharp_api.json"
SDK_PROJECT = ROOT / "managed" / "Conjure.Managed" / "Conjure.Managed.csproj"
TOOL_PROJECT = ROOT / "tools" / "csharp_api" / "Conjure.ApiModel.csproj"
# The SDK's assemblies, the model's own first; a build of SDK_PROJECT lays the others out beside it.
ASSEMBLIES = ("Conjure.Managed.dll", "Conjure.Ui.dll")
# The namespaces game makers write against. Conjure.Interop and Conjure.Runtime hold the engine's hosting plumbing:
# public only for the native host, so only the types the namespaces below use from there are documented.
NAMESPACES = ("Conjure", "Conjure.Components", "Conjure.Dod")
# Exceptions the SDK throws at scripts, which its comments name but no declaration uses.
EXTRA_TYPES = ("Conjure.Interop.AssetNotLoadedException", "Conjure.Interop.ConjureNativeException",
               "Conjure.Interop.EntityNotAliveException")
# How many lines of the difference --check prints.
DIFF_LINES = 40


def dotnet_environment() -> dict[str, str]:
    environment = dict(os.environ)
    environment.update({"DOTNET_CLI_TELEMETRY_OPTOUT": "1", "DOTNET_NOLOGO": "1",
                        "DOTNET_SKIP_FIRST_TIME_EXPERIENCE": "1"})
    return environment


def run(command: list[str]) -> None:
    print("+", " ".join(command), flush=True)
    result = subprocess.run(command, cwd=ROOT, env=dotnet_environment(), stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, text=True)
    if result.returncode != 0:
        sys.stdout.write(result.stdout)
        raise SystemExit(f"csharp_api_model: command failed with exit code {result.returncode}")


def build(dotnet: str, project: pathlib.Path, artifacts: pathlib.Path) -> None:
    run([dotnet, "build", str(project), "-c", "Release", "--artifacts-path", str(artifacts), "--nologo",
         "-clp:NoSummary", "-v:q"])


def model_command(dotnet: str, tool: pathlib.Path, assemblies: list[pathlib.Path], output: pathlib.Path) -> list[str]:
    command = [dotnet, str(tool)]
    for assembly in assemblies:
        command += ["--assembly", str(assembly)]
    command += ["--output", str(output)]
    for name in NAMESPACES:
        command += ["--namespace", name]
    for name in EXTRA_TYPES:
        command += ["--type", name]
    return command


def difference(expected: str, actual: str) -> list[str]:
    """The first DIFF_LINES lines of a unified diff from the committed model to the fresh one."""
    lines = list(difflib.unified_diff(expected.splitlines(), actual.splitlines(), "committed", "built", lineterm=""))
    return lines[:DIFF_LINES] + ([f"... {len(lines) - DIFF_LINES} more line(s)"] if len(lines) > DIFF_LINES else [])


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", action="store_true", help="report drift without writing")
    parser.add_argument("--assembly", type=pathlib.Path, action="append",
                        help="a built SDK assembly, its .xml beside it; once per assembly, Conjure.Managed.dll first "
                             "(default: build the SDK)")
    parser.add_argument("--build-dir", type=pathlib.Path, default=ROOT / "build" / "csharp_api",
                        help="where the builds and the fresh model go (default build/csharp_api)")
    parser.add_argument("--dotnet", help="the dotnet program (default: dotnet on PATH)")
    args = parser.parse_args(argv)
    dotnet = args.dotnet or shutil.which("dotnet")
    if dotnet is None:
        parser.error("dotnet is not on PATH; the model needs the .NET SDK that builds the C# SDK")
    work = args.build_dir.resolve()
    assemblies = [path.resolve() for path in args.assembly or []]
    if not assemblies:
        build(dotnet, SDK_PROJECT, work / "sdk")
        assemblies = [work / "sdk" / "bin" / "Conjure.Managed" / "release" / name for name in ASSEMBLIES]
    for assembly in assemblies:
        if not assembly.is_file() or not assembly.with_suffix(".xml").is_file():
            parser.error(f"{assembly} and the .xml beside it must exist")
    build(dotnet, TOOL_PROJECT, work / "tool")
    tool = work / "tool" / "bin" / "Conjure.ApiModel" / "release" / "Conjure.ApiModel.dll"
    fresh = work / "csharp_api.json"
    run(model_command(dotnet, tool, assemblies, fresh))
    actual = fresh.read_text(encoding="utf-8")
    expected = MODEL.read_text(encoding="utf-8") if MODEL.is_file() else ""
    relative = MODEL.relative_to(ROOT).as_posix()
    if args.check:
        if actual == expected:
            print(f"docs.csharp_model: {relative} is up to date")
            return 0
        print("\n".join(difference(expected, actual)))
        print(f"docs.csharp_model: {relative} is stale; run python tools/docs.py csharp, then "
              "python tools/docs.py regenerate")
        return 1
    if actual != expected:
        MODEL.parent.mkdir(parents=True, exist_ok=True)
        MODEL.write_text(actual, encoding="utf-8", newline="\n")
        print(f"Wrote {relative}; run python tools/docs.py regenerate to refresh the C# API reference pages")
    else:
        print(f"{relative} is up to date")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
