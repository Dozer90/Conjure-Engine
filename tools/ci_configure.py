#!/usr/bin/env python3
"""Configures a tree in ci.yml and asks again when a host the dependencies come from was busy.

A fresh tree downloads every pinned dependency, and one "503" from a host fails the configure of a whole job. CMake
asks again after a lost connection, but not after such an answer. This runs CMake again, up to ATTEMPTS times with a
pause between, only when its output holds such an answer; what was already downloaded stays. Every other failure is
final at once.

Usage: python -I tools/ci_configure.py [--log <file>] -- <arguments of cmake>
--log keeps the output of the last attempt. The exit code is CMake's.
Tests: python -I tools/tests/test_ci_configure.py
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys
import time
from collections.abc import Callable, Sequence

ATTEMPTS = 4
PAUSE_SECONDS = 20.0    # doubled after every attempt
# As curl words it, inside the log CMake prints for a failed download.
BUSY = re.compile(r"The requested URL returned error: (?:429|5\d\d)\b")


def attempt(command: Sequence[str]) -> tuple[int, str]:
    """Runs the command once, shows its output as it comes, and returns its exit code with that output."""
    lines: list[str] = []
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as process:
        assert process.stdout is not None
        for raw in process.stdout:
            line = raw.decode("utf-8", errors="replace").replace("\r\n", "\n")
            lines.append(line)
            sys.stdout.write(line)
            sys.stdout.flush()
    return process.returncode, "".join(lines)


def configure(command: Sequence[str], log: pathlib.Path | None = None,
              pause: Callable[[float], None] = time.sleep) -> int:
    seconds = PAUSE_SECONDS
    for number in range(1, ATTEMPTS + 1):
        code, text = attempt(command)
        if log is not None:
            log.write_text(text, encoding="utf-8", newline="\n")
        if code == 0 or number == ATTEMPTS or not BUSY.search(text):
            return code
        print(f"A download host was busy. Attempt {number + 1} of {ATTEMPTS} follows in {seconds:.0f} s.", flush=True)
        pause(seconds)
        seconds *= 2.0
    raise AssertionError("the loop returns")


def main(arguments: Sequence[str]) -> int:
    parser = argparse.ArgumentParser(description="Configures a tree, again after a busy download host.")
    parser.add_argument("--log", type=pathlib.Path)
    parser.add_argument("cmake", nargs="+", metavar="ARGUMENT", help="arguments of cmake, after --")
    options = parser.parse_args(arguments)
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    return configure(["cmake", *options.cmake], options.log)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
