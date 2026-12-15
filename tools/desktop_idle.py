#!/usr/bin/env python3
"""Says whether a desktop run may start now: an editor soak (tools/editor_soak.py) or a docs picture run
(tools/docs_screenshots.py), both of which move the real pointer and type on the real keyboard.

The owner's rule (2026-12-16): such a run starts only when both of the repository's self-hosted runners are idle
(busy=false in GitHub's list of them) and nobody has touched the mouse or keyboard for IDLE_SECONDS. Check it just
before each start, since either can change in a minute. A run's own input counts as input: a run started right after
another waits its IDLE_SECONDS too.

    python -I tools/desktop_idle.py

Prints what it saw, then its verdict with the reason (the verdict alone when it could not look). Exit 0: a run may
start. 1: it must wait (a runner is busy, or input came too recently). 2: it cannot tell (no Windows input clock, gh
missing, failing or slow, an answer it cannot read, or fewer than RUNNERS runners listed). A run starts only on 0, so
anything the tool cannot see keeps the desktop untouched. Needs gh signed in with access to the repository's runners.
Standard library only.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import math
import subprocess
import sys
from typing import Callable

REPO = "Dozer90/Conjure-Engine"
IDLE_SECONDS = 300.0  # the owner's 5 minutes with no input
RUNNERS = 2  # the rule names both runners: fewer listed is a list the tool cannot vouch for
GH_TIMEOUT_SECONDS = 60.0

MAY_START, MUST_WAIT, CANNOT_TELL = 0, 1, 2


class Unknown(Exception):
    """What the tool cannot see; its message says why, and the verdict is CANNOT_TELL."""


def elapsed_seconds(tick: int, last: int) -> float:
    """Seconds from 'last' to 'tick' on Windows' 32-bit millisecond clock, modulo 2**32: the clock wraps every 49.7
    days, and a wrap between the two readings is no jump."""
    return ((tick - last) & 0xFFFFFFFF) / 1000.0


def idle_seconds() -> float:
    """Seconds since this Windows session last had mouse or keyboard input (GetLastInputInfo); Unknown elsewhere."""
    if sys.platform != "win32":
        raise Unknown("no Windows input clock here: desktop runs are Windows runs")
    import ctypes.wintypes  # Windows only

    class LastInputInfo(ctypes.Structure):
        _fields_ = [("cbSize", ctypes.wintypes.UINT), ("dwTime", ctypes.wintypes.DWORD)]

    info = LastInputInfo(ctypes.sizeof(LastInputInfo), 0)
    if not ctypes.windll.user32.GetLastInputInfo(ctypes.byref(info)):
        raise Unknown("GetLastInputInfo failed")
    return elapsed_seconds(ctypes.windll.kernel32.GetTickCount(), info.dwTime)  # the clock dwTime uses


def parse_runners(text: str) -> list[dict]:
    """The runners in gh's answer to repos/<REPO>/actions/runners, each {"name", "status", "busy"}; Unknown when the
    answer is not that list, so that a changed or partial answer never reads as idle."""
    try:
        data = json.loads(text)
    except ValueError as error:
        raise Unknown(f"gh's answer is no JSON: {error}") from error
    runners = data.get("runners") if isinstance(data, dict) else None
    if not isinstance(runners, list):
        raise Unknown("gh's answer has no list of runners")
    found = []
    for runner in runners:
        if not isinstance(runner, dict) or not isinstance(runner.get("name"), str) \
                or not isinstance(runner.get("status"), str) or not isinstance(runner.get("busy"), bool):
            raise Unknown(f"a runner in gh's answer has no name, status or true/false busy: {runner!r:.200}")
        found.append({"name": runner["name"], "status": runner["status"], "busy": runner["busy"]})
    return found


def read_runners(run: Callable = subprocess.run) -> list[dict]:
    """The repository's self-hosted runners, through gh; Unknown when gh is missing, fails or takes too long."""
    try:
        answer = run(["gh", "api", f"repos/{REPO}/actions/runners"], capture_output=True, text=True,
                     timeout=GH_TIMEOUT_SECONDS)
    except FileNotFoundError as error:
        raise Unknown("gh is not installed or not on PATH") from error
    except subprocess.TimeoutExpired as error:
        raise Unknown(f"gh gave no answer in {GH_TIMEOUT_SECONDS:g} s") from error
    if answer.returncode != 0:
        said = " ".join((answer.stderr or answer.stdout or "").split())[:200]
        raise Unknown(f"gh failed (exit {answer.returncode}): {said}")
    return parse_runners(answer.stdout)


def decide(idle: float, runners: list[dict]) -> tuple[int, str]:
    """The verdict and its reason, from the seconds with no input and the runners' list."""
    if len(runners) < RUNNERS:
        return CANNOT_TELL, f"{len(runners)} runner(s) listed, and the rule names {RUNNERS}"
    busy = [runner["name"] for runner in runners if runner["busy"]]
    if busy:
        return MUST_WAIT, "busy: " + ", ".join(busy)
    if idle < IDLE_SECONDS:
        # Down and up: a wait never reads as "300 s ago; 0 s to go".
        return MUST_WAIT, f"input {math.floor(idle)} s ago; {math.ceil(IDLE_SECONDS - idle)} s to go"
    return MAY_START, f"every runner idle and no input for {math.floor(idle)} s"


def main(argv: list[str] | None = None, idle: Callable[[], float] = idle_seconds,
         runners: Callable[[], list[dict]] = read_runners) -> int:
    argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                            formatter_class=argparse.RawDescriptionHelpFormatter).parse_args(argv)
    try:
        seconds = idle()  # input first: gh's answer takes a second, the runners' state is the slower to change
        found = runners()
    except Unknown as error:
        print(f"CANNOT TELL: {error}")
        return CANNOT_TELL
    print(f"input idle {math.floor(seconds)} s (needs {IDLE_SECONDS:.0f}); runners: "
          + (", ".join(f"{runner['name']} {runner['status']} busy={runner['busy']}" for runner in found) or "none"))
    verdict, reason = decide(seconds, found)
    print({MAY_START: "MAY START", MUST_WAIT: "WAIT", CANNOT_TELL: "CANNOT TELL"}[verdict] + f": {reason}")
    return verdict


if __name__ == "__main__":
    sys.exit(main())
