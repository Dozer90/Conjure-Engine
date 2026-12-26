"""Puts one prepared fault at a time into the sources, builds, runs the tests that touch it, and puts it back.

usage: prove.py <tree> <shard> <shards>   (from the repository root)

A fault that leaves every test green shows a rule that no test holds. Reads faults.json ([name, file, old, new]) and
suites.json beside this script, and writes results-<shard>.json.
"""
import json
import re
import subprocess as sp
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TREE, SHARD, SHARDS = Path(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
SUITES = json.loads((HERE / "suites.json").read_text(encoding="utf-8"))
BIN = (TREE / "bin").resolve()
LIMIT = 900
results = HERE / f"results-{SHARD}.json"
done = {}


def build(targets):
    ran = sp.run(["cmake", "--build", str(TREE), "--target", *targets], capture_output=True, text=True, errors="replace")
    return ran.returncode, ran.stdout + ran.stderr


def shards(parts):
    out = []
    for exe, args, *size in parts:
        if not size:
            out.append((exe, args))
            continue
        total, pieces = size
        step = -(-total // pieces)
        for index in range(pieces):
            last = 99999 if index == pieces - 1 else (index + 1) * step
            out.append((exe, [*args, f"--first={index * step + 1}", f"--last={last}"]))
    return out


def run_all(parts, stop):
    logs = HERE / "logs"
    logs.mkdir(exist_ok=True)
    running, red, began = [], [], time.time()
    waiting = list(enumerate(parts))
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
            if code:
                text = item[2].read_text(encoding="utf-8", errors="replace")
                names = list(dict.fromkeys(re.findall(r"^TEST CASE:\s+(.*?)\s*$", text, re.M)))
                red += names or [f"exit {code} without a named case"]
        if time.time() - began > LIMIT and running:
            red.append("TIME LIMIT")
            break
        time.sleep(0.05)
    for item in running:
        item[0].kill()
        item[0].wait()
        item[1].close()
    return red


def check(path, stop=True):
    which = next((key for key in SUITES if key != "default" and path.startswith(key)), "default")
    code, text = build(SUITES[which]["targets"])
    if code:
        lines = [line.strip()[:200] for line in text.splitlines() if "error" in line]
        return ["DOES NOT BUILD: " + " / ".join(lines)[:600]], True
    return run_all(shards(SUITES[which]["parts"]), stop), False


def save():
    results.write_text(json.dumps(done, ensure_ascii=False, indent=1), encoding="utf-8")


faults = json.loads((HERE / "faults.json").read_text(encoding="utf-8"))
mine = [fault for index, fault in enumerate(faults) if index % SHARDS == SHARD - 1]
needed = {next((key for key in SUITES if key != "default" and path.startswith(key)), "default") for _, path, _, _ in mine}
for which in sorted(needed):
    red, _ = check("" if which == "default" else which, stop=False)
    done[f"<unchanged {which}>"] = red
    print("unchanged", which, red, flush=True)
save()
if any(done.values()):
    sys.exit("the unchanged sources already fail")
green = []
for name, path, old, new in mine:
    began, file = time.time(), Path(path)
    before = file.read_bytes()
    text = before.decode("utf-8").replace("\r\n", "\n")
    if text.count(old) != 1:
        done[name] = None
        print("SKIPPED", name, flush=True)
        continue
    file.write_bytes(text.replace(old, new).encode("utf-8"))
    red, broken = check(path)
    file.write_bytes(before)
    done[name] = red
    save()
    word = "BUILD" if broken else "RED  " if red else "GREEN"
    if word == "GREEN":
        green.append(name)
    print(word, name, f"{time.time() - began:.0f} s", (red or [""])[0][:140], flush=True)
save()
print("without a red test:", green or "none", flush=True)
