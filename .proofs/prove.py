"""Puts one prepared fault at a time into the sources, builds, runs the tests that should notice it, and puts it back.

usage: prove.py <tree> <shard> <shards>   (from the repository root)

A fault that leaves every test green shows a rule that no test holds. A test that is red without a fault proves
nothing: it is left out, and a fault with no other test is written as "red before". Reads faults.json beside this script, a list of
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
    # The unchanged run takes every list of the shard once; a fault runs only its own.
    limit = LIMIT if stop else 4 * LIMIT
    logs = HERE / "logs"
    logs.mkdir(exist_ok=True)
    running, red, empty, began = [], [], [], time.time()
    each = {}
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
                each[int(item[2].stem)] = names or [f"exit {code} without a named case: {text[-200:]}"]
                red += each[int(item[2].stem)]
            elif re.search(r"test cases:\s+0 \|", text):
                empty.append(item[2].name)
        if time.time() - began > limit and running:
            red.append("TIME LIMIT")
            for item in running:
                each[int(item[2].stem)] = ["TIME LIMIT"]
            break
        time.sleep(0.05)
    for item in running:
        item[0].kill()
        item[0].wait()
        item[1].close()
    return (red, empty) if stop else (each, empty)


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
each, empty = run_all(wanted, False)
bad = [wanted[number] for number in each] + [wanted[int(name.split('.')[0])] for name in empty]
done["<unchanged>"] = {json.dumps(wanted[number]): names for number, names in each.items()}
done["<without a case>"] = [wanted[int(name.split('.')[0])] for name in empty]
print("unchanged:", done["<unchanged>"] or "all green", "| without a case:", done["<without a case>"], flush=True)
save()
green = []
for fault in mine:
    began, name = time.time(), fault["name"]
    tests = [test for test in fault["tests"] if test not in bad]
    if not tests:
        done[name] = "red before"
        print("BASE ", name, flush=True)
        continue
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
    code, text = build(sorted({test[0] for test in tests}))
    if code:
        lines = [line.strip()[:200] for line in text.splitlines() if "error" in line]
        red, word = ["DOES NOT BUILD: " + " / ".join(lines)[:600]], "BUILD"
    else:
        red, _ = run_all(tests, True)
        word = "RED  " if red else "GREEN"
    for path, data in before.items():
        Path(path).write_bytes(data)
    done[name] = red
    save()
    if word == "GREEN":
        green.append(name)
    print(word, name, f"{time.time() - began:.0f} s", (red or [""])[0][:140], flush=True)
print("without a red test:", green or "none", flush=True)
