#!/usr/bin/env python3
"""Self-test for the preset resolution and the step launching of tools/build.py.

Resolves the presets of the real CMakePresets.json and of a fake CMakeUserPresets.json in a temporary
directory, and asserts what tools/build.py would hand to `cmake --preset`, `cmake --build --preset` and
`ctest --preset`. Runs as the CTest entry `build.driver_tool`; no third-party test framework is needed.
"""

from __future__ import annotations

import _thread
import importlib.util
import json
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
DRIVER = HERE.parent / "build.py"
REPOSITORY = HERE.parent.parent


def load_driver():
    specification = importlib.util.spec_from_file_location("conjure_build_driver", DRIVER)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def repository_presets(driver, temporary: pathlib.Path) -> dict:
    """The presets of the committed CMakePresets.json alone (a developer's CMakeUserPresets.json is left out)."""
    root = temporary / "repository"
    root.mkdir()
    shutil.copyfile(REPOSITORY / "CMakePresets.json", root / "CMakePresets.json")
    return driver.load_presets(root)


def expect_value_error(action, needles: list[str]) -> None:
    try:
        action()
    except ValueError as error:
        message = str(error)
        missing = [needle for needle in needles if needle not in message]
        assert not missing, f"message {message!r} lacks {missing}"
        return
    raise AssertionError("no ValueError was raised")


def build_preset_resolves(driver, presets: dict) -> None:
    resolved = driver.resolve_presets("windows-vs-debug", presets, need_build=True)
    assert resolved == ("windows-vs", "windows-vs-debug", "windows-vs-debug", "Debug"), resolved


def build_preset_without_test_preset(driver, presets: dict) -> None:
    resolved = driver.resolve_presets("windows-vs-dev", presets, need_build=True)
    assert resolved == ("windows-vs", "windows-vs-dev", None, "Development"), resolved


def configure_preset_rejected(driver, presets: dict) -> None:
    expect_value_error(lambda: driver.resolve_presets("windows-vs", presets, need_build=True),
                       ["windows-vs", "windows-vs-debug", "windows-vs-dev"])
    resolved = driver.resolve_presets("windows-vs", presets, need_build=False)
    assert resolved == ("windows-vs", None, None, None), resolved


def single_config_resolves(driver, presets: dict) -> None:
    resolved = driver.resolve_presets("linux-gcc-debug", presets, need_build=True)
    assert resolved == ("linux-gcc-debug", "linux-gcc-debug", "linux-gcc-debug", None), resolved


def unknown_preset_rejected(driver, presets: dict) -> None:
    expect_value_error(lambda: driver.resolve_presets("no-such-preset", presets, need_build=True),
                       ["unknown preset 'no-such-preset'"])
    # Hidden presets are building blocks, not something to pass to --preset.
    expect_value_error(lambda: driver.resolve_presets("base", presets, need_build=False), ["unknown preset 'base'"])


def write_user_presets(root: pathlib.Path, document: object) -> None:
    shutil.copyfile(REPOSITORY / "CMakePresets.json", root / "CMakePresets.json")
    (root / "CMakeUserPresets.json").write_text(json.dumps(document), encoding="utf-8")


def user_presets_resolve(driver, temporary: pathlib.Path) -> None:
    root = temporary / "user"
    root.mkdir()
    write_user_presets(root, {
        "version": 8,
        "buildPresets": [{"name": "mine", "configurePreset": "linux-gcc-debug"}],
    })
    presets = driver.load_presets(root)
    resolved = driver.resolve_presets("mine", presets, need_build=True)
    assert resolved == ("linux-gcc-debug", "mine", None, None), resolved


def inherited_fields_resolve(driver, temporary: pathlib.Path) -> None:
    root = temporary / "inherited"
    root.mkdir()
    write_user_presets(root, {
        "version": 8,
        "buildPresets": [
            {"name": "vs-base", "hidden": True, "configurePreset": "windows-vs"},
            {"name": "vs-release-ish", "hidden": True, "inherits": "vs-base", "configuration": "Development"},
            {"name": "mine-vs", "inherits": ["unrelated", "vs-release-ish"]},
            {"name": "unrelated", "hidden": True, "jobs": 4},
        ],
    })
    presets = driver.load_presets(root)
    resolved = driver.resolve_presets("mine-vs", presets, need_build=True)
    assert resolved == ("windows-vs", "mine-vs", None, "Development"), resolved
    expect_value_error(lambda: driver.resolve_presets("windows-vs", presets, need_build=True),
                       ["mine-vs", "windows-vs-debug", "windows-vs-dev"])


def malformed_user_presets_rejected(driver, temporary: pathlib.Path) -> None:
    root = temporary / "malformed"
    root.mkdir()
    shutil.copyfile(REPOSITORY / "CMakePresets.json", root / "CMakePresets.json")
    (root / "CMakeUserPresets.json").write_text("{ not json", encoding="utf-8")
    expect_value_error(lambda: driver.load_presets(root), ["CMakeUserPresets.json"])


# Prints the processes attached to the console of the process running it, one id a line (its own first).
CONSOLE_LIST = """
import ctypes, os
ids = (ctypes.c_uint32 * 64)()
count = ctypes.windll.kernel32.GetConsoleProcessList(ids, 64)
print(os.getpid())
for index in range(count):
    print(ids[index])
"""


def step_runs_on_its_own_console(driver) -> None:
    """A step and what it starts share a console that is not this process's: the terminal that started build.py
    can go away without its steps' programs failing to start (0xc0000142, one error dialog each)."""
    if platform.system() != "Windows":
        return
    process = driver.spawn([sys.executable, "-c", CONSOLE_LIST], dict(os.environ), stdout=subprocess.PIPE)
    output, _ = process.communicate(timeout=60)
    assert process.returncode == 0, process.returncode
    child, *attached = (int(line) for line in output.decode().split())
    assert child in attached, (child, attached)
    assert os.getpid() not in attached, attached


# A step that runs until stopped: says it is up, then sleeps.
SLEEPER = "import time; print('up', flush=True); time.sleep(120)"
# Python, ended by Ctrl+Break (which it leaves to the system), exits with STATUS_CONTROL_C_EXIT.
STATUS_CONTROL_C_EXIT = 0xC000013A


def start_sleeper(driver) -> subprocess.Popen:
    process = driver.spawn([sys.executable, "-c", SLEEPER], dict(os.environ), stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL)
    assert process.stdout is not None
    assert process.stdout.readline().strip() == b"up"
    return process


def end_sleeper(process: subprocess.Popen) -> None:
    """A case's sleeper never outlives it: one left running would hold ctest's pipe open."""
    if process.poll() is None:
        process.kill()
        process.wait(timeout=30)


def interrupt_stops_a_step(driver) -> None:
    """Ctrl+C in the terminal does not reach a step's own console: interrupt() sends Ctrl+Break there, and the step
    stops, even when it inherited an ignored Ctrl+C from the shell that started build.py."""
    if platform.system() != "Windows":
        return
    process = start_sleeper(driver)
    try:
        started = time.monotonic()
        assert driver.interrupt(process)
        returncode = process.wait(timeout=30)
        assert returncode & 0xFFFFFFFF == STATUS_CONTROL_C_EXIT, hex(returncode & 0xFFFFFFFF)
        assert time.monotonic() - started < 30
    finally:
        end_sleeper(process)


def run_stops_its_step_on_ctrl_c(driver) -> None:
    """Ctrl+C while run() waits raises KeyboardInterrupt at once (a wait without a timeout would not wake for it
    until the step ended) and stops the step first."""
    if platform.system() != "Windows":
        return
    stopped: list[subprocess.Popen] = []
    original_stop = driver.stop

    def recording_stop(process: subprocess.Popen) -> None:
        stopped.append(process)
        original_stop(process)

    driver.stop = recording_stop
    timer = threading.Timer(2.0, _thread.interrupt_main)
    started = time.monotonic()
    try:
        timer.start()
        driver.run([sys.executable, "-c", "import time; time.sleep(120)"], dict(os.environ))
        raise AssertionError("run() returned instead of raising KeyboardInterrupt")
    except KeyboardInterrupt:
        pass
    finally:
        timer.cancel()
        driver.stop = original_stop
        for process in stopped:
            end_sleeper(process)
    assert time.monotonic() - started < 40, time.monotonic() - started
    assert len(stopped) == 1, stopped
    returncode = stopped[0].returncode
    assert returncode is not None and returncode & 0xFFFFFFFF == STATUS_CONTROL_C_EXIT, returncode
    assert driver.running_step is None


def console_close_reaches_the_step(driver) -> None:
    """Closing the terminal (and Ctrl+Break there) is passed on to the running step, which no longer shares the
    terminal's console; Ctrl+C is left to Python."""
    if platform.system() != "Windows":
        return
    process = start_sleeper(driver)
    try:
        driver.running_step = process
        assert driver.on_console_event(0) is False
        time.sleep(1.0)
        assert process.poll() is None, "Ctrl+C reached the step through on_console_event"
        assert driver.on_console_event(driver.CTRL_CLOSE_EVENT) is False
        returncode = process.wait(timeout=30)
        assert returncode & 0xFFFFFFFF == STATUS_CONTROL_C_EXIT, hex(returncode & 0xFFFFFFFF)
    finally:
        driver.running_step = None
        end_sleeper(process)


def main() -> int:
    driver = load_driver()
    failures: list[str] = []
    with tempfile.TemporaryDirectory(prefix="build_driver_") as directory:
        temporary = pathlib.Path(directory)
        presets = repository_presets(driver, temporary)
        cases = [
            ("build.py - a build preset resolves to its configure preset and configuration",
             lambda: build_preset_resolves(driver, presets)),
            ("build.py - a multi-config build preset without a test preset has none",
             lambda: build_preset_without_test_preset(driver, presets)),
            ("build.py - a configure preset without a build preset of its name is rejected with the choices",
             lambda: configure_preset_rejected(driver, presets)),
            ("build.py - single-config presets resolve to themselves",
             lambda: single_config_resolves(driver, presets)),
            ("build.py - an unknown preset is rejected",
             lambda: unknown_preset_rejected(driver, presets)),
            ("build.py - presets of CMakeUserPresets.json are resolved",
             lambda: user_presets_resolve(driver, temporary)),
            ("build.py - a build preset inheriting its configurePreset and configuration resolves them",
             lambda: inherited_fields_resolve(driver, temporary)),
            ("build.py - a malformed CMakeUserPresets.json is reported by name",
             lambda: malformed_user_presets_rejected(driver, temporary)),
            ("build.py - a step runs on a console of its own, not this process's (Windows)",
             lambda: step_runs_on_its_own_console(driver)),
            ("build.py - interrupt() stops a step on its own console (Windows)",
             lambda: interrupt_stops_a_step(driver)),
            ("build.py - Ctrl+C while run() waits stops the step and raises at once (Windows)",
             lambda: run_stops_its_step_on_ctrl_c(driver)),
            ("build.py - a console close reaches the running step, Ctrl+C does not (Windows)",
             lambda: console_close_reaches_the_step(driver)),
        ]
        for title, case in cases:
            try:
                case()
            except Exception as failure:
                failures.append(f"{title}: {type(failure).__name__}: {failure}")
                continue
            print(f"ok: {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"build.driver_tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
