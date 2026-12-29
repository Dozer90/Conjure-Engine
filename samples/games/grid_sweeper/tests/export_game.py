"""Export a private copy and run the packaged game without the editor or source project."""

import json
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory


def main(editor: Path, player_dir: Path) -> None:
    sample = Path(__file__).resolve().parents[1]
    with TemporaryDirectory(prefix="grid_sweeper_") as directory:
        root = Path(directory).resolve()
        project = root / "project"
        shutil.copytree(sample / "assets", project / "assets", ignore=shutil.ignore_patterns("bin", "obj"))
        for name in ("Grid Sweeper.cnjr", "Game.csproj"):
            shutil.copy2(sample / name, project / name)
        output = root / "export"
        commands = root / "commands.json"
        replies = root / "replies.json"
        request = {
            "id": "export",
            "cmd": "project.export",
            "args": {"directory": output.as_posix(), "distributionDirectory": player_dir.as_posix()},
        }
        commands.write_text(json.dumps([request]), encoding="utf-8")
        subprocess.run(
            [editor, "--headless", "--dotnet", "--audio", "off", "--project", project, "--trust-project",
             "--user-config", root / "settings", "--trust-store", root / "trust.json",
             "--exec", commands, "--out", replies],
            cwd=root, timeout=420, check=True,
        )
        messages = [json.loads(line) for line in replies.read_text(encoding="utf-8").splitlines()]
        reply, = [message for message in messages if message.get("id") == "export"]
        if not reply["ok"]:
            raise RuntimeError(reply)
        startup = reply["result"]["startupCheck"]
        if (startup["status"] != "passed" or startup["frames"] != 60
                or startup["scene"] != "loaded" or startup["scripts"] != "started"):
            raise RuntimeError(reply)
        player = Path(reply["result"]["runtimePath"]).resolve(strict=True)
        if player.parent != output.resolve():
            raise RuntimeError(f"Expected the game under {output}, got {player}")
        project.rename(root / "source")
        log = root / "player.log"
        subprocess.run(
            [player, "--project", output, "--headless", "--scripting", "--frames", "120",
             "--log-level", "info", "--log-file", log],
            cwd=output, timeout=120, check=True,
        )
        text = log.read_text(encoding="utf-8")
        if "Grid Sweeper · Title" not in text or "shutting down after 120 frame(s)" not in text:
            raise RuntimeError(f"The exported game did not run its title for 120 frames.\n{text}")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
