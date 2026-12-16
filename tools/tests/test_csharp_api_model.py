#!/usr/bin/env python3
"""Self-test for tools/csharp_api_model.py.

Checks the command the script gives the model tool for several SDK assemblies, and that a missing assembly or a
missing .xml beside one stops the run before any build, naming the file. The model tool itself runs in the CTest
entry docs.csharp_model_up_to_date. Runs as the CTest entry `docs.csharp_model_tool`; no third-party test framework
is needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "csharp_api_model.py"


def load_tool():
    spec = importlib.util.spec_from_file_location("csharp_api_model", TOOL)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def options(command: list[str], name: str) -> list[str]:
    return [command[index + 1] for index, value in enumerate(command) if value == name]


def command_names_every_assembly_in_order(tool) -> None:
    managed = pathlib.Path("sdk") / "Conjure.Managed.dll"
    ui = pathlib.Path("sdk") / "Conjure.Ui.dll"
    command = tool.model_command("dotnet", pathlib.Path("model.dll"), [managed, ui], pathlib.Path("out.json"))
    check(command[:2] == ["dotnet", "model.dll"], f"the tool runs first: {command}")
    check(options(command, "--assembly") == [str(managed), str(ui)], f"both assemblies, Managed first: {command}")
    check(options(command, "--output") == ["out.json"], f"one output: {command}")
    check(options(command, "--namespace") == list(tool.NAMESPACES), f"every namespace: {command}")
    check(options(command, "--type") == list(tool.EXTRA_TYPES), f"every extra type: {command}")


def run_main(tool, arguments: list[str]) -> tuple[int, str]:
    errors = io.StringIO()
    with contextlib.redirect_stderr(errors):
        try:
            code = tool.main(arguments)
        except SystemExit as stop:
            code = stop.code if isinstance(stop.code, int) else 1
    return code, errors.getvalue()


def missing_xml_stops_before_any_build(tool) -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        managed = root / "Conjure.Managed.dll"
        ui = root / "Conjure.Ui.dll"
        for path in (managed, managed.with_suffix(".xml"), ui):
            path.write_bytes(b"stand-in")
        # A dotnet that cannot start: reaching a build would fail differently from the check under test.
        code, errors = run_main(tool, ["--check", "--assembly", str(managed), "--assembly", str(ui),
                                       "--dotnet", str(root / "no-such-dotnet"), "--build-dir", str(root / "work")])
        check(code == 2, f"a usage error: {code} {errors}")
        check(str(ui.resolve()) in errors and ".xml" in errors, f"names the assembly without its .xml: {errors}")
        check(not (root / "work").exists(), "nothing was built")

        ui.unlink()
        code, errors = run_main(tool, ["--check", "--assembly", str(managed), "--assembly", str(ui),
                                       "--dotnet", str(root / "no-such-dotnet"), "--build-dir", str(root / "work")])
        check(code == 2 and str(ui.resolve()) in errors, f"names the missing assembly: {code} {errors}")


def main() -> int:
    tool = load_tool()
    cases = [command_names_every_assembly_in_order, missing_xml_stops_before_any_build]
    failed = 0
    for case in cases:
        try:
            case(tool)
            print(f"ok   {case.__name__}")
        except AssertionError as error:
            failed += 1
            print(f"FAIL {case.__name__}: {error}")
    print(f"{len(cases) - failed}/{len(cases)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
