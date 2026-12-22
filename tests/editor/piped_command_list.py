"""Pipes a whole command list into a headless --ai-stdio editor before it reads one byte of the output (#356).

A script that writes its list, closes the pipe and only then reads is the simplest use of --ai-stdio. While it still
writes, nobody reads the editor's output: the pipe fills and the editor's main thread waits in its write. The thread
that reads the commands must go on without it, or the script and the editor wait for each other for ever.

    python -I piped_command_list.py <conjure_editor>

A case of its own, not one of test_editor_process.cpp: core::process gives a child no input to write to. The exit code
is 0 when every request was answered in order and the editor quit with 0.
"""

import json
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time

# Both far beyond the few seconds a run takes: the watchdog ends an editor that hangs, so the case fails with a message.
WATCHDOG_SECONDS = 120
REQUESTS = 4000
# More than the commands can hide in: the pipe holds 64 KiB at most, the reader's buffers a few KiB.
LIST_BYTES = 300 * 1024
# An output pipe that holds this much holds the start of the first answer, which is longer than any pipe here: the
# editor's main thread is then inside the write of it. Windows gives an anonymous pipe 4 KiB, Linux 64 KiB.
BLOCKED_BYTES = 4096 if os.name == "nt" else 32 * 1024
PIPE_BYTES = 64 * 1024


def waiting_bytes(stream) -> int:
    """How many bytes wait in the pipe, without reading any."""
    if os.name == "nt":
        import ctypes
        import msvcrt
        from ctypes import wintypes

        available = wintypes.DWORD(0)
        handle = wintypes.HANDLE(msvcrt.get_osfhandle(stream.fileno()))
        ok = ctypes.windll.kernel32.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None)
        return available.value if ok else 0
    import array
    import fcntl
    import termios

    available = array.array("i", [0])
    fcntl.ioctl(stream.fileno(), termios.FIONREAD, available)
    return available[0]


def request(identifier: int, command: str, arguments: dict) -> bytes:
    return (json.dumps({"id": identifier, "cmd": command, "args": arguments}) + "\n").encode("utf-8")


def run(editor: str, folder: pathlib.Path) -> list[str]:
    """Runs the session and returns what is wrong with it."""
    project = folder / "project"
    (project / "assets").mkdir(parents=True)
    (project / "project.json").write_text(
        json.dumps({"schema_version": 1, "name": "piped", "assets_root": "assets"}), encoding="utf-8"
    )
    # editor.schema answers the whole command catalogue, a line longer than the output pipe.
    first = request(0, "editor.schema", {})
    rest = request(1, "scene.new", {"name": "piped", "path": "scenes/piped.scene.json"}) + b"".join(
        request(identifier, "entity.create", {"name": f"piped_{identifier}_{'x' * 40}"})
        for identifier in range(2, REQUESTS)
    )
    assert len(rest) > LIST_BYTES

    log_path = folder / "stderr.txt"
    hung = threading.Event()
    with open(log_path, "wb") as log:
        process = subprocess.Popen(
            [
                editor, "--headless", "--project", str(project), "--trust-project",
                "--trust-store", str(folder / "trusted_projects.json"), "--user-config", str(folder / "config"),
                "--ai-stdio",
            ],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, bufsize=0,
        )

        def give_up() -> None:
            hung.set()
            process.kill()

        watchdog = threading.Timer(WATCHDOG_SECONDS, give_up)
        watchdog.start()
        stage = "waiting for the first answer to fill the output pipe"
        output = b""
        try:
            process.stdin.write(first)
            while waiting_bytes(process.stdout) < BLOCKED_BYTES and process.poll() is None:
                time.sleep(0.01)
            stage = f"writing the other {len(rest)} bytes of the list with the output pipe full"
            view = memoryview(rest)
            while view:
                view = view[process.stdin.write(view):]
            process.stdin.close()
            stage = "reading the answers"
            chunks = []
            while chunk := process.stdout.read(1 << 16):
                chunks.append(chunk)
            output = b"".join(chunks)
            stage = "waiting for the editor to end"
            process.wait()
        except OSError as error:
            if not hung.is_set():
                return [f"{error} while {stage}", log_path.read_text(encoding="utf-8", errors="replace")[-2000:]]
        finally:
            watchdog.cancel()
            process.kill()
            process.wait()
            process.stdout.close()
    if hung.is_set():
        return [f"the editor and the script waited for each other for {WATCHDOG_SECONDS} s, while {stage}"]

    problems = []
    lines = output.splitlines()
    messages = [json.loads(line) for line in lines]
    answers = [message for message in messages if "event" not in message]
    longest = max((len(line) for line in lines), default=0)
    if longest <= PIPE_BYTES:
        problems.append(f"the longest line has {longest} bytes and fits into a pipe: the case proves nothing")
    if [answer.get("id") for answer in answers] != list(range(REQUESTS)):
        problems.append(f"{len(answers)} answers to {REQUESTS} requests, or not in the order they were sent")
    failed = [answer for answer in answers if not answer.get("ok")]
    if failed:
        problems.append(f"{len(failed)} requests failed, the first: {failed[0]}")
    if process.returncode != 0:
        problems.append(f"the editor exited with {process.returncode}")
    return problems


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    with tempfile.TemporaryDirectory(prefix="conjure_piped_", ignore_cleanup_errors=True) as folder:
        problems = run(sys.argv[1], pathlib.Path(folder))
    for problem in problems:
        print(f"FAILED: {problem}")
    if not problems:
        print(f"{REQUESTS} requests piped in before the first byte of output was read: all answered, exit code 0")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
