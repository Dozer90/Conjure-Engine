#!/usr/bin/env python3
"""Self-test for tools/desktop_idle.py, the gate every desktop run passes before it starts.

The verdict, gh's answer, gh's failures and the clock's wrap are tested on any OS with stand-ins: a list of runners,
a fake subprocess.run and given tick counts. The real input clock is read only on Windows, where desktop runs are.
Every case that cannot see something must give CANNOT_TELL (2), never MAY_START (0). Standard library only; runs in
CI's Tool self-tests step.
"""

from __future__ import annotations

import contextlib
import io
import json
import pathlib
import subprocess
import sys
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import desktop_idle as idle  # noqa: E402


def runner(name: str, busy: bool = False, status: str = "online") -> dict:
    return {"name": name, "status": status, "busy": busy}


def answer(runners: list, **extra) -> str:
    return json.dumps({"total_count": len(runners), "runners": runners, **extra})


class Finished:
    """What subprocess.run returns."""

    def __init__(self, returncode: int = 0, stdout: str = "", stderr: str = "") -> None:
        self.returncode, self.stdout, self.stderr = returncode, stdout, stderr


class DecideTests(unittest.TestCase):

    def test_idle_runners_and_five_quiet_minutes_may_start(self) -> None:
        self.assertEqual(idle.decide(300.0, [runner("a"), runner("b")])[0], idle.MAY_START)
        self.assertEqual(idle.decide(86400.0, [runner("a"), runner("b"), runner("c")])[0], idle.MAY_START)

    def test_input_under_five_minutes_ago_waits_with_the_time_to_go(self) -> None:
        verdict, reason = idle.decide(299.6, [runner("a"), runner("b")])
        self.assertEqual(verdict, idle.MUST_WAIT)
        self.assertEqual(reason, "input 299 s ago; 1 s to go")  # never "300 s ago; 0 s to go" for a wait
        self.assertEqual(idle.decide(0.0, [runner("a"), runner("b")]), (idle.MUST_WAIT, "input 0 s ago; 300 s to go"))

    def test_a_busy_runner_waits_and_is_named_whatever_the_input(self) -> None:
        self.assertEqual(idle.decide(9999.0, [runner("a"), runner("b", busy=True)]), (idle.MUST_WAIT, "busy: b"))
        self.assertEqual(idle.decide(0.0, [runner("a", busy=True), runner("b", busy=True)]),
                         (idle.MUST_WAIT, "busy: a, b"))

    def test_fewer_runners_than_the_rule_names_cannot_tell(self) -> None:
        self.assertEqual(idle.decide(9999.0, [runner("a")]),
                         (idle.CANNOT_TELL, "1 runner(s) listed, and the rule names 2"))
        self.assertEqual(idle.decide(9999.0, [])[0], idle.CANNOT_TELL)

    def test_an_offline_runner_that_is_not_busy_runs_nothing(self) -> None:
        self.assertEqual(idle.decide(9999.0, [runner("a", status="offline"), runner("b")])[0], idle.MAY_START)


class RunnersTests(unittest.TestCase):

    def test_gh_s_answer_gives_each_runner_s_name_status_and_busy(self) -> None:
        text = answer([{**runner("pc", busy=True), "id": 7, "labels": []}, runner("wsl", status="offline")])
        self.assertEqual(idle.parse_runners(text), [runner("pc", busy=True), runner("wsl", status="offline")])

    def test_an_answer_that_is_not_the_runners_list_cannot_tell(self) -> None:
        cases = {"no JSON": "<html>", "no list": json.dumps({"runners": None}), "a list": json.dumps([runner("a")]),
                 "a message": json.dumps({"message": "Not Found"}), "no dict": answer(["pc"]),
                 "no busy": answer([{"name": "pc", "status": "online"}]),
                 "busy as text": answer([{**runner("pc"), "busy": "false"}]),
                 "busy as 0": answer([{**runner("pc"), "busy": 0}]),
                 "no name": answer([{"status": "online", "busy": False}]),
                 "status null": answer([{**runner("pc"), "status": None}])}
        for case, text in cases.items():
            with self.subTest(case), self.assertRaises(idle.Unknown):
                idle.parse_runners(text)

    def test_gh_is_asked_for_the_repository_s_runners_with_a_time_limit(self) -> None:
        asked = []

        def run(command, **options):
            asked.append((command, options))
            return Finished(stdout=answer([runner("a"), runner("b")]))

        self.assertEqual(idle.read_runners(run), [runner("a"), runner("b")])
        self.assertEqual(asked, [(["gh", "api", "repos/Dozer90/Conjure-Engine/actions/runners"],
                                  {"capture_output": True, "text": True, "timeout": idle.GH_TIMEOUT_SECONDS})])

    def test_gh_missing_failing_or_slow_cannot_tell_and_says_why(self) -> None:
        def missing(command, **options):
            raise FileNotFoundError(command[0])

        def slow(command, **options):
            raise subprocess.TimeoutExpired(command, options["timeout"])

        def refused(command, **options):
            return Finished(1, stderr="gh: Must have admin rights to Repository. (HTTP 403)\n")

        cases = {missing: "gh is not installed or not on PATH", slow: "gh gave no answer in 60 s",
                 refused: "gh failed (exit 1): gh: Must have admin rights to Repository. (HTTP 403)"}
        for run, reason in cases.items():
            with self.subTest(reason), self.assertRaises(idle.Unknown) as caught:
                idle.read_runners(run)
            self.assertEqual(str(caught.exception), reason)


class ClockTests(unittest.TestCase):

    def test_the_tick_clock_s_wrap_is_no_jump(self) -> None:
        self.assertEqual(idle.elapsed_seconds(301_000, 1_000), 300.0)
        self.assertEqual(idle.elapsed_seconds(5, 0xFFFFFFFF - 994), 1.0)  # the clock wrapped between the two
        self.assertEqual(idle.elapsed_seconds(2 ** 32 + 2_000, 1_000), 1.0)  # a tick wider than 32 bits is cut

    def test_the_input_clock_is_read_on_windows_and_unknown_elsewhere(self) -> None:
        if sys.platform == "win32":
            # A session with no input of its own (a service's, perhaps a hosted runner's) may refuse the clock: then
            # the tool cannot tell, which is the promise; it never raises anything else.
            try:
                seconds = idle.idle_seconds()
            except idle.Unknown as error:
                self.assertEqual(str(error), "GetLastInputInfo failed")
            else:
                self.assertIsInstance(seconds, float)
                self.assertGreaterEqual(seconds, 0.0)
                self.assertLess(seconds, 2 ** 32 / 1000.0)
        with unittest.mock.patch.object(idle.sys, "platform", "linux"), self.assertRaises(idle.Unknown) as caught:
            idle.idle_seconds()
        self.assertEqual(str(caught.exception), "no Windows input clock here: desktop runs are Windows runs")


class MainTests(unittest.TestCase):

    def run_main(self, idle_time, runners, argv=()) -> tuple[int, list[str]]:
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            code = idle.main(list(argv), idle_time, runners)
        return code, printed.getvalue().splitlines()

    def test_it_prints_what_it_saw_and_its_verdict(self) -> None:
        code, lines = self.run_main(lambda: 412.4, lambda: [runner("pc"), runner("wsl", status="offline")])
        self.assertEqual(code, 0)
        self.assertEqual(lines, ["input idle 412 s (needs 300); runners: pc online busy=False, wsl offline busy=False",
                                 "MAY START: every runner idle and no input for 412 s"])
        code, lines = self.run_main(lambda: 412.4, lambda: [runner("pc", busy=True), runner("wsl")])
        self.assertEqual((code, lines[1]), (1, "WAIT: busy: pc"))
        code, lines = self.run_main(lambda: 412.4, lambda: [])
        self.assertEqual((code, lines), (2, ["input idle 412 s (needs 300); runners: none",
                                             "CANNOT TELL: 0 runner(s) listed, and the rule names 2"]))

    def test_what_it_cannot_see_is_cannot_tell_never_may_start(self) -> None:
        def blind():
            raise idle.Unknown("GetLastInputInfo failed")

        def no_gh():
            raise idle.Unknown("gh is not installed or not on PATH")

        self.assertEqual(self.run_main(blind, lambda: [runner("a"), runner("b")]),
                         (2, ["CANNOT TELL: GetLastInputInfo failed"]))
        self.assertEqual(self.run_main(lambda: 9999.0, no_gh), (2, ["CANNOT TELL: gh is not installed or not on PATH"]))

    def test_it_takes_no_arguments(self) -> None:
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as caught:
            self.run_main(lambda: 9999.0, lambda: [runner("a"), runner("b")], ["--seconds", "10"])
        self.assertEqual(caught.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
