"""Writes the command list document anew with a built editor, then runs the programs the change touches."""
import json
import re
import shutil
import subprocess as sp
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
TREE = Path(sys.argv[1])
BIN = (TREE / "bin").resolve()
EDITOR = "conjure_editor_tests"
OTHERS = ["conjure_core_json_tests", "conjure_core_vfs_tests", "conjure_ecs_tests", "conjure_scene_tests",
  "conjure_scripting_tests", "conjure_assets_tests", "conjure_bindings_tests", "conjure_engine_tests",
  "conjure_platform_tests"]
built = sp.run(["cmake", "--build", str(TREE), "--target", EDITOR, *OTHERS], capture_output=True, text=True,
  errors="replace")
if built.returncode:
    sys.exit(built.stdout[-8000:] + built.stderr[-2000:])
update = [str(BIN / EDITOR), "--test-case=*every command has a schema*", "--conjure-update-golden"]
print(sp.run(update, cwd=BIN, capture_output=True, text=True, errors="replace").stdout[-600:], flush=True)
shutil.copy("docs/generated/editor_protocol.json", HERE / "results-protocol.json")
for step in (["tools/generate_agent_skills.py"], ["tools/docs.py", "csharp"], ["tools/regenerate_docs.py"],
  ["tools/regenerate_docs.py"]):
    ran = sp.run([sys.executable, *step], capture_output=True, text=True, errors="replace")
    print(step, ran.returncode, (ran.stdout + ran.stderr)[-500:], flush=True)
sp.run(["git", "add", "-A", "docs", "mkdocs.yml", ".claude", ".agents"], capture_output=True)
patch = sp.run(["git", "diff", "--cached", "--binary"], capture_output=True).stdout
(HERE / "results-regenerated.json").write_bytes(patch)
print(sp.run(["git", "diff", "--cached", "--stat"], capture_output=True, text=True).stdout[-1500:], flush=True)
runs = [[name] for name in OTHERS]
runs += [[EDITOR, f"--first={i * 530 + 1}", f"--last={99999 if i == 7 else (i + 1) * 530}"] for i in range(8)]
found = {}
while runs:
    batch, runs = runs[:4], runs[4:]
    going = []
    for args in batch:
        out = open(HERE / f"{'_'.join(args).replace('=', '')}.log", "w+", encoding="utf-8", errors="replace")
        going.append((args, out, sp.Popen([str(BIN / args[0]), *args[1:]], cwd=BIN, stdout=out, stderr=sp.STDOUT)))
    for args, out, process in going:
        try:
            code = process.wait(timeout=1500)
        except sp.TimeoutExpired:
            process.kill()
            code = "time limit"
        out.seek(0)
        text = out.read()
        found[" ".join(args)] = {"code": code, "failed": sorted(set(re.findall(r"^TEST CASE:\s+(.*?)\s*$", text, re.M)))}
        print(" ".join(args), code, text[-220:].strip().splitlines()[-3:], flush=True)
        for block in re.findall(r"^TEST CASE:.*?(?=^={20}|\Z)", text, re.M | re.S):
            print(block[:2500], flush=True)
(HERE / "results-tests.json").write_text(json.dumps(found, indent=1), encoding="utf-8")
