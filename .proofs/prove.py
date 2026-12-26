"""Puts one prepared fault at a time into the sources, builds, runs the tests that should notice it, and puts it back.

usage: prove.py <tree> <shard> <shards>   (from the repository root)

A fault that leaves every test green shows a rule that no test holds. Reads faults.json beside this script, a list of
{name, edits: [[file, old, new]], tests: [[program, [arguments]]]}, and writes results-<shard>.json.
"""
import json
import re
import subprocess as sp
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TREE, SHARD, SHARDS = Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
BIN = (TREE / "bin").resolve()
LIMIT = 900
results = HERE / f"results-{SHARD}.json"
done = {}


def build(targets):
    ran = sp.run(["cmake", "--build", str(TREE), "--target", *targets], capture_output=True, text=True, errors="replace")
    return ran.returncode, ran.stdout + ran.stderr


def run_all(tests, stop):
    logs = HERE / "logs"
    logs.mkdir(exist_ok=True)
    running, red, empty, began = [], [], [], time.time()
    waiting = list(enumerate(tests))
    while (waiting or running) and not (red and stop):
        while waiting and len(running) < 4:
            number, (exe, args) = waiting.pop(0)
            log = logs / f"{number}.log"
            out = open(log, "w", encoding="utf-8")
            extra = ["--abort-after=1"] if stop else []
            running.append((sp.Popen([str(BIN / exe), *args, *extra], cwd=BIN, stdout=out, stderr=sp.STDOUT), out, log))
        for item in list(running):
            code = item[0].poll()
            if code is None:
                continue
            item[1].close()
            running.remove(item)
            text = item[2].read_text(encoding="utf-8", errors="replace")
            if code:
                names = list(dict.fromkeys(re.findall(r"^TEST CASE:\s+(.*?)\s*$", text, re.M)))
                red += names or [f"exit {code} without a named case: {text[-200:]}"]
            elif re.search(r"test cases:\s+0 \|", text):
                empty.append(item[2].name)
        if time.time() - began > LIMIT and running:
            red.append("TIME LIMIT")
            break
        time.sleep(0.05)
    for item in running:
        item[0].kill()
        item[0].wait()
        item[1].close()
    return red, empty


def save():
    results.write_text(json.dumps(done, ensure_ascii=False, indent=1), encoding="utf-8")


faults = json.loads((HERE / "faults.json").read_text(encoding="utf-8"))
mine = [fault for index, fault in enumerate(faults) if index % SHARDS == SHARD - 1]
wanted = []
for fault in mine:
    wanted += [test for test in fault["tests"] if test not in wanted]
code, text = build(sorted({test[0] for test in wanted}))
if code:
    sys.exit("the unchanged sources do not build\n" + text[-6000:])
red, empty = run_all(wanted, False)
done["<unchanged>"] = red
print("unchanged:", red or "all green", "| without a case:", [wanted[int(name.split('.')[0])] for name in empty], flush=True)
save()
if red:
    sys.exit("the unchanged sources already fail")
green = []
for fault in mine:
    began, name = time.time(), fault["name"]
    before = {path: Path(path).read_bytes() for path, _, _ in fault["edits"]}
    after = {path: data.decode("utf-8").replace("\r\n", "\n") for path, data in before.items()}
    if any(after[path].count(old) != 1 for path, old, _ in fault["edits"]):
        done[name] = None
        print("SKIP ", name, flush=True)
        continue
    for path, old, new in fault["edits"]:
        after[path] = after[path].replace(old, new)
    for path, data in after.items():
        Path(path).write_bytes(data.encode("utf-8"))
    code, text = build(sorted({test[0] for test in fault["tests"]}))
    if code:
        lines = [line.strip()[:200] for line in text.splitlines() if "error" in line]
        red, word = ["DOES NOT BUILD: " + " / ".join(lines)[:600]], "BUILD"
    else:
        red, _ = run_all(fault["tests"], True)
        word = "RED  " if red else "GREEN"
    for path, data in before.items():
        Path(path).write_bytes(data)
    done[name] = red
    save()
    if word == "GREEN":
        green.append(name)
    print(word, name, f"{time.time() - began:.0f} s", (red or [""])[0][:140], flush=True)
print("without a red test:", green or "none", flush=True)
