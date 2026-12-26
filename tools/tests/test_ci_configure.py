#!/usr/bin/env python3
"""Self-test for tools/ci_configure.py: only a busy download host makes it configure again.

A small Python program stands in for CMake; nothing here uses the network or waits. The last cases read ci.yml.
Runs in the style-and-headers job and as the CTest entry `ci.configure`; no third-party test framework is needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import pathlib
import re
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "ci_configure.py"
REPOSITORY = HERE.parent.parent

specification = importlib.util.spec_from_file_location("ci_configure", TOOL)
assert specification is not None and specification.loader is not None
tool = importlib.util.module_from_spec(specification)
sys.modules["ci_configure"] = tool
specification.loader.exec_module(tool)

BUSY = "  The requested URL returned error: 503"
# Prints the answer of this attempt from the list it is given, "<exit code>|<text on standard error>", and counts.
STAND_IN = """
import pathlib, sys
count = pathlib.Path(sys.argv[1])
number = int(count.read_text()) if count.exists() else 0
count.write_text(str(number + 1))
code, text = sys.argv[2:][min(number, len(sys.argv) - 3)].split("|")
print("attempt", number + 1, flush=True)
print(text, file=sys.stderr)
sys.exit(int(code))
"""


def run(*answers: str) -> tuple[int, int, list[float], str, str]:
    """Returns the exit code, the attempts, the pauses, the log and what was printed."""
    with tempfile.TemporaryDirectory() as folder:
        count = pathlib.Path(folder, "count")
        log = pathlib.Path(folder, "configure.log")
        pauses: list[float] = []
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            code = tool.configure([sys.executable, "-I", "-c", STAND_IN, str(count), *answers], log, pauses.append)
        return code, int(count.read_text()), pauses, log.read_text(encoding="utf-8"), printed.getvalue()


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def test_a_configure_that_works_runs_once() -> None:
    code, attempts, pauses, log, printed = run("0|done")
    check((code, attempts, pauses) == (0, 1, []), f"{code} {attempts} {pauses}")
    check("attempt 1\n" in log and "done\n" in log, f"both streams belong in the log: {log!r}")
    check(log == printed, "the log is what the step shows")


def test_a_busy_host_is_asked_again() -> None:
    code, attempts, pauses, log, printed = run(f"1|{BUSY}", f"1|{BUSY}", "0|done")
    check((code, attempts, pauses) == (0, 3, [20.0, 40.0]), f"{code} {attempts} {pauses}")
    check("attempt 3" in log and "attempt 1" not in log, f"the log is the last attempt's: {log!r}")
    check("Attempt 2 of 4 follows in 20 s." in printed, printed)


def test_a_host_that_stays_busy_fails() -> None:
    code, attempts, pauses, _, _ = run(f"7|{BUSY}")
    check((code, attempts, pauses) == (7, 4, [20.0, 40.0, 80.0]), f"{code} {attempts} {pauses}")


def test_every_other_failure_is_final() -> None:
    for text in ("CMake Error: no compiler", "The requested URL returned error: 404", "error: 503 files"):
        code, attempts, pauses, _, _ = run(f"1|{text}", "0|done")
        check((code, attempts, pauses) == (1, 1, []), f"{text}: {code} {attempts} {pauses}")


def test_a_warning_about_a_busy_host_is_no_failure() -> None:
    code, attempts, _, _, _ = run(f"0|{BUSY}")
    check((code, attempts) == (0, 1), f"{code} {attempts}")


def test_too_many_requests_counts_as_busy() -> None:
    _, attempts, _, _, _ = run("1|The requested URL returned error: 429", "0|done")
    check(attempts == 2, str(attempts))


def test_ci_configures_through_it() -> None:
    text = (REPOSITORY / ".github/workflows/ci.yml").read_text(encoding="utf-8")
    direct = re.findall(r"^.*\bcmake --preset\b.*$", text, re.MULTILINE)
    check(not direct, f"these steps of ci.yml configure without it: {direct}")
    check(text.count(" tools/ci_configure.py ") == 3, "the Windows, Linux, and style jobs configure through it")


def main() -> int:
    tests = [value for name, value in sorted(globals().items()) if name.startswith("test_")]
    failed = 0
    for test in tests:
        name = test.__name__.removeprefix("test_")
        try:
            test()
            print(f"ok: {name}")
        except AssertionError as error:
            failed += 1
            print(f"FAILED: {name}: {error}")
    print(f"{len(tests) - failed} of {len(tests)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
