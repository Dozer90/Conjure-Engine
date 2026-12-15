#!/usr/bin/env python3
"""Self-test of the self-hosted runners' job-started hook (tools/runner_hooks/job_started.sh and job_started.ps1).

Runs the hook of this host's system in its check mode on fake event files, in an environment without a GITHUB_*,
RUNNER_*, ACTIONS_* or CONJURE_RUNNER_* variable of the process that runs the test (a real Actions job's never reach a
case), and asserts what it allows and refuses: an allowed actor's push, the triggering actor before the actor, a pull
request from the repository itself, and a refusal for everything else, a missing or unreadable payload and an empty
allow-list included. Then, outside the check mode, under a disposable program named Runner.Worker (cmd.exe copied on
Windows, a link to Python elsewhere): a refusal stops it, also with one launcher between them, an allowed job leaves it
running, and a refusal with no Runner.Worker within the hook's reach says so and exits 1. That last chain is exactly as
deep as the hooks walk, so the walk never reaches the process that runs the test or, in CI, the real worker. On Windows
the .ps1 runs (bash there may not be Git's) with every PowerShell there is; elsewhere the .sh, and the .ps1 too where
pwsh is installed. Each starts as the runner starts it: bash -e <path>, and <shell> -command ". '<path>'" (here without
the profile, and past the execution policy, which is the host's). Runs as the CTest entry `ci.runner_hook`; no
third-party test framework is needed.
"""

from __future__ import annotations

import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
HOOKS = HERE.parent / "runner_hooks"
REPOSITORY = "Owner/Conjure"
REFUSED = "Refused by the runner's job-started hook"
ALLOWED = "The runner's job-started hook allows this job"
STOPPED = "Stopped the runner's worker process"
NO_WORKER = "was not stopped: no Runner.Worker process is among the hook's"
WENT_ON = "the worker went on, exit code"
HOOK_EXIT = "the hook exited with"
# Runs the command after its label and prints the label and the command's exit code: a launcher between the worker
# and the hook that shows the hook's exit code.
RECORDER = ("import subprocess, sys; code = subprocess.run(sys.argv[2:]).returncode; "
            "print(sys.argv[1], code, flush=True)")
JOB_PREFIXES = ("GITHUB_", "RUNNER_", "ACTIONS_", "CONJURE_RUNNER_")

PUSH = json.dumps({"ref": "refs/heads/main"})
MISSING = None


def pull_request(head_repository: str | None) -> str:
    """A pull_request* payload whose head repository is <head_repository>, or null."""
    repository = {"full_name": head_repository} if head_repository is not None else None
    return json.dumps({"pull_request": {"head": {"repo": repository}}})


# (title, the variables a case changes (None removes one), the payload (MISSING: no file), and None when the job runs
# or the words its refusal must give: a check another one would back up must still be the one that refuses).
OFF_LIST = "may not run jobs"
NO_ONE = "names no one"
FORK = "comes from"
UNREADABLE = "cannot be read"
NO_FILE = "no event file"
ANY_REASON = ""
CASES: list[tuple[str, dict[str, str | None], str | None, str | None]] = [
    ("an allowed actor's push runs", {}, PUSH, None),
    ("logins compare without regard to case", {"GITHUB_ACTOR": "OWNER"}, PUSH, None),
    ("every login of the list counts", {"GITHUB_ACTOR": "helper"}, PUSH, None),
    ("an actor off the list is refused", {"GITHUB_ACTOR": "stranger"}, PUSH, OFF_LIST),
    ("a login that starts with an allowed one is refused", {"GITHUB_ACTOR": "owner2"}, PUSH, OFF_LIST),
    ("a login that an allowed one starts with is refused", {"GITHUB_ACTOR": "own"}, PUSH, OFF_LIST),
    ("an actor never matches two logins of the list", {"GITHUB_ACTOR": "owner helper"}, PUSH, OFF_LIST),
    ("a bot login is matched as it is written",
     {"CONJURE_RUNNER_ALLOWED_ACTORS": "dependabot[bot]", "GITHUB_ACTOR": "dependabot[bot]"}, PUSH, None),
    ("a bot login's brackets are no pattern, though a file in the folder matches it",
     {"CONJURE_RUNNER_ALLOWED_ACTORS": "dependabot[bot]", "GITHUB_ACTOR": "dependabotb"}, PUSH, OFF_LIST),
    ("the triggering actor counts before the actor", {"GITHUB_TRIGGERING_ACTOR": "stranger"}, PUSH, OFF_LIST),
    ("an allowed triggering actor reruns another's job",
     {"GITHUB_TRIGGERING_ACTOR": "owner", "GITHUB_ACTOR": "stranger"}, PUSH, None),
    ("a job no actor triggered is refused", {"GITHUB_ACTOR": None}, PUSH, "no actor triggered"),
    ("an empty allow-list is refused", {"CONJURE_RUNNER_ALLOWED_ACTORS": ""}, PUSH, NO_ONE),
    ("a missing allow-list is refused", {"CONJURE_RUNNER_ALLOWED_ACTORS": None}, PUSH, NO_ONE),
    ("an allow-list of separators only is refused", {"CONJURE_RUNNER_ALLOWED_ACTORS": " , ,"}, PUSH, NO_ONE),
    ("a pull request from the repository runs", {"GITHUB_EVENT_NAME": "pull_request"}, pull_request(REPOSITORY), None),
    ("repository names compare without regard to case",
     {"GITHUB_EVENT_NAME": "pull_request"}, pull_request(REPOSITORY.lower()), None),
    ("a pull request from a fork is refused, its author allowed or not",
     {"GITHUB_EVENT_NAME": "pull_request"}, pull_request("someone/Conjure"), FORK),
    ("a pull request whose head repository is gone is refused",
     {"GITHUB_EVENT_NAME": "pull_request"}, pull_request(None), FORK),
    ("pull_request_target from a fork is refused",
     {"GITHUB_EVENT_NAME": "pull_request_target"}, pull_request("someone/Conjure"), FORK),
    ("a review of a fork's pull request is refused",
     {"GITHUB_EVENT_NAME": "pull_request_review"}, pull_request("someone/Conjure"), FORK),
    ("a pull request event whose payload names no pull request is refused", {"GITHUB_EVENT_NAME": "pull_request"},
     PUSH, FORK),
    ("a missing event file is refused", {}, MISSING, NO_FILE),
    ("an unset GITHUB_EVENT_PATH is refused", {"GITHUB_EVENT_PATH": None}, PUSH, NO_FILE),
    # Windows PowerShell 5.1 throws on the |, which only the outer catch handles; elsewhere there is no such file.
    ("an event path that Windows cannot hold is refused", {"GITHUB_EVENT_PATH": "<scratch>/x|y.json"}, PUSH,
     ANY_REASON),
    ("a payload that is not JSON is refused", {}, "{not json", UNREADABLE),
    ("a payload that is not one object is refused", {}, "[{}]", UNREADABLE),
    ("an unset GITHUB_REPOSITORY is refused", {"GITHUB_REPOSITORY": None}, PUSH, "GITHUB_REPOSITORY is not set"),
    ("an unset GITHUB_EVENT_NAME is refused", {"GITHUB_EVENT_NAME": None}, PUSH, "GITHUB_EVENT_NAME is not set"),
]


def hooks() -> list[tuple[str, list[str], list[str]]]:
    """(name, command, the command in check mode) of each hook this host runs: the .ps1 with every PowerShell there
    is (the runner takes pwsh when it finds it, Windows PowerShell otherwise)."""
    found = []
    for shell in ("pwsh", "powershell") if os.name == "nt" else ("pwsh",):
        program = shutil.which(shell)
        if program is not None:
            start = [program, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command"]
            source = f". '{HOOKS / 'job_started.ps1'}'"
            found.append((f"job_started.ps1 ({shell})", start + [source], start + [f"{source} -Check"]))
    if os.name != "nt":
        bash = shutil.which("bash")
        if bash is not None:
            command = [bash, "-e", str(HOOKS / "job_started.sh")]
            found.append(("job_started.sh", command, command + ["--check"]))
    return found


def ancestor_levels() -> int:
    """The number of ancestor levels both hooks search for the worker: the scripts must agree on it."""
    shell = re.search(r"^ANCESTOR_LEVELS=(\d+)$", (HOOKS / "job_started.sh").read_text(encoding="utf-8"), re.M)
    power = re.search(r"^\$AncestorLevels = (\d+)$", (HOOKS / "job_started.ps1").read_text(encoding="utf-8"), re.M)
    if not shell or not power or shell.group(1) != power.group(1):
        raise AssertionError("job_started.sh and job_started.ps1 search different numbers of ancestor levels")
    return int(shell.group(1))


def job_environment(scratch: pathlib.Path, changes: dict[str, str | None], payload: str | None) -> dict[str, str]:
    """The base job of the cases, changed by <changes> (<scratch> in a value is the scratch folder), with <payload> as
    its event file in <scratch>."""
    environment = {name: value for name, value in os.environ.items() if not name.upper().startswith(JOB_PREFIXES)}
    event_path = scratch / "event.json"
    event_path.unlink(missing_ok=True)
    if payload is not None:
        event_path.write_text(payload, encoding="utf-8")
    environment.update({
        "CONJURE_RUNNER_ALLOWED_ACTORS": "owner, helper",
        "GITHUB_ACTOR": "owner",
        "GITHUB_REPOSITORY": REPOSITORY,
        "GITHUB_EVENT_NAME": "push",
        "GITHUB_EVENT_PATH": str(event_path),
    })
    for name, value in changes.items():
        if value is None:
            environment.pop(name, None)
        else:
            environment[name] = value.replace("<scratch>", str(scratch))
    return environment


def run(command: list[str] | str, scratch: pathlib.Path, environment: dict[str, str]) -> subprocess.CompletedProcess:
    """Runs <command> in <scratch>, which holds a file that dependabot[bot] would match as a pattern."""
    (scratch / "dependabotb").touch()
    return subprocess.run(command, cwd=scratch, env=environment, capture_output=True, text=True, timeout=60,
                          check=False)


def fake_worker(scratch: pathlib.Path) -> pathlib.Path:
    """A disposable program named Runner.Worker: cmd.exe copied on Windows, elsewhere a link to this Python (a process
    takes the name of the link it was started by)."""
    if os.name == "nt":
        worker = scratch / "Runner.Worker.exe"
        if not worker.exists():
            shutil.copyfile(pathlib.Path(os.environ["SystemRoot"]) / "System32" / "cmd.exe", worker)
    else:
        worker = scratch / "Runner.Worker"
        if not worker.exists():
            worker.symlink_to(sys.executable)
    return worker


def under_worker(worker: pathlib.Path, command: list[str]) -> list[str] | str:
    """<worker> running <command>, then printing WENT_ON and its exit code unless it was stopped."""
    if os.name == "nt":
        return f'"{worker}" /d /v:on /s /c "{subprocess.list2cmdline(command)} & echo {WENT_ON} !errorlevel!"'
    return [str(worker), "-I", "-c", RECORDER, WENT_ON, *command]


def recorded(command: list[str]) -> list[str]:
    """A launcher running <command> and printing HOOK_EXIT and its exit code."""
    return [sys.executable, "-I", "-c", RECORDER, HOOK_EXIT, *command]


def stop_cases(command: list[str], scratch: pathlib.Path, levels: int) -> list[tuple[str, list[str] | str,
                                                                                        dict[str, str], list[str],
                                                                                        list[str], bool]]:
    """(title, command, environment, words the output holds, words it lacks, whether the outer process exits 0) of
    the cases outside the check mode."""
    worker = fake_worker(scratch)
    refused = job_environment(scratch, {"GITHUB_ACTOR": "stranger"}, PUSH)
    beyond_reach = command
    for _ in range(levels):
        beyond_reach = recorded(beyond_reach)
    return [
        ("a refusal stops the Runner.Worker that started the hook", under_worker(worker, command), refused,
         [REFUSED, STOPPED], [WENT_ON, NO_WORKER], False),
        ("a refusal stops the Runner.Worker above a launcher, and the hook exits 1",
         under_worker(worker, recorded(command)), refused, [REFUSED, STOPPED, f"{HOOK_EXIT} 1"], [WENT_ON, NO_WORKER],
         False),
        ("an allowed job leaves its Runner.Worker running", under_worker(worker, command),
         job_environment(scratch, {}, PUSH), [ALLOWED, f"{WENT_ON} 0"], [REFUSED, STOPPED], True),
        ("a refusal with no Runner.Worker within reach says so and exits 1", beyond_reach,
         job_environment(scratch, {"GITHUB_ACTOR": "stranger"}, PUSH), [REFUSED, NO_WORKER, f"{HOOK_EXIT} 1"],
         [STOPPED], True),
    ]


def main() -> int:
    found = hooks()
    if not found:
        print("FAIL: no shell here runs a job-started hook")
        return 1
    try:
        levels = ancestor_levels()
    except AssertionError as failure:
        print(f"FAIL: {failure}")
        return 1
    failures: list[str] = []
    passed = 0
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        scratch = pathlib.Path(folder)
        for name, command, check_command in found:
            for title, changes, payload, reason in CASES:
                result = run(check_command, scratch, job_environment(scratch, changes, payload))
                expected = 0 if reason is None else 1
                problems = []
                if result.returncode != expected:
                    problems.append(f"exit code {result.returncode}, expected {expected}")
                if reason is None and ALLOWED not in result.stdout:
                    problems.append("no allow line")
                if reason is not None and f"{REFUSED}: " not in result.stderr:
                    problems.append("no refusal line")
                if reason is not None and reason not in result.stderr:
                    problems.append(f"the refusal does not say '{reason}'")
                if STOPPED in result.stderr or NO_WORKER in result.stderr:
                    problems.append("the check mode looked for the worker")
                if problems:
                    failures.append(f"{name} - {title}: {'; '.join(problems)}\n{result.stdout}{result.stderr}")
                    continue
                passed += 1
                print(f"ok: {name} - {title}")

            for title, outer, environment, present, absent, outer_succeeds in stop_cases(command, scratch, levels):
                result = run(outer, scratch, environment)
                output = result.stdout + result.stderr
                problems = [f"no '{word}'" for word in present if word not in output]
                problems += [f"'{word}'" for word in absent if word in output]
                if (result.returncode == 0) != outer_succeeds:
                    problems.append(f"the outer process exited with {result.returncode}")
                if problems:
                    failures.append(f"{name} - {title}: {'; '.join(problems)}\n{output}")
                    continue
                passed += 1
                print(f"ok: {name} - {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"ci.runner_hook: {passed} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
