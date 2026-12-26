#!/usr/bin/env python3
"""Decides whether a push to main changes only documentation, so that ci.yml can leave its builds out.

The `changes` job of .github/workflows/ci.yml runs it before the build jobs. It compares the pushed commit with the
last commit of main whose round was green and full, which means every job in FULL_ROUND_JOBS ran and succeeded. The
commit before would not do: a documentation push after a red, cancelled or replaced round would hide the code of that
round, and a green documentation round has built nothing.

The builds are left out only when every path that differs is in DOCUMENTATION. Every other answer is "run the builds":
another event than a push to main, a forced push, no full round in reach, a failed lookup, a range that is not a
straight line from that round to the pushed commit, an empty range, and any error of this script.

DOCUMENTATION is an allowlist. A path belongs there only when nothing reads it in the build jobs that
style-and-headers does not check as well, because style-and-headers is the job that always runs. A check that reads
documentation and is registered with CTest alone has to join style-and-headers, or the path stays out.

Output: `builds=skip` or `builds=run` in the file GITHUB_OUTPUT names, and the reason on standard output and in the
file GITHUB_STEP_SUMMARY names. The exit code is 0 for either answer.

Usage (in the job; everything comes from the environment GitHub Actions sets, and GITHUB_TOKEN):
    python3 -I tools/ci_changes.py
Tests: python -I tools/tests/test_ci_changes.py
"""

from __future__ import annotations

import dataclasses
import json
import os
import pathlib
import re
import subprocess
import sys
import urllib.parse
import urllib.request
from collections.abc import Callable, Iterable, Mapping

ROOT = pathlib.Path(__file__).resolve().parent.parent
WORKFLOW = "ci.yml"
BRANCH = "main"

# The jobs of a full round, by the names ci.yml gives them (the tests hold the two equal).
FULL_ROUND_JOBS = frozenset({
    "windows-msvc-debug", "windows-msvc-dev", "linux-gcc-debug", "linux-clang-sanitize", "style-and-headers",
})
# How many green rounds are looked at for a full one. A longer row of documentation rounds ends with a full round.
ROUNDS_LOOKED_AT = 30
REQUEST_SECONDS = 30
GIT_SECONDS = 300
COMMIT = re.compile(r"[0-9a-f]{40}")


@dataclasses.dataclass(frozen=True)
class Entry:
    """One kind of documentation: the files below a folder with one of the endings, but none below `without`."""

    folder: str
    endings: tuple[str, ...]
    reason: str
    without: tuple[str, ...] = ()

    def holds(self, path: str) -> bool:
        return (path.startswith(self.folder) and path.endswith(self.endings)
                and not path.startswith(self.without or ("\0",)))


# Left out on purpose, because a build job reads them and style-and-headers does not:
#   docs/generated/                      the editor, bindings and scripting tests, generate_native_api.py --check and
#                                        csharp_api_model.py --check
#   docs/assets/brand/                   generate_brand_icons.py --check draws the editor's icon from the drawings
#   docs/assets/licenses/                CMake puts them into the third-party notices of every package
#   THIRD_PARTY_NOTICES.md               third_party_notices.py --check
#   .claude/skills/editor-ai-control/    generated from the editor's protocol and its help text
#   engine/content/README.md             CMake lists the folder the engine ships
#   samples/ and tests/                  tests, benchmarks and the export smoke open or copy whole folders of them
#   docs/CODE_STYLE.cpp and tools/       code; tools/docs_content/ below is the exception
DOCUMENTATION = (
    Entry("docs/", (".md",),
          "pages, design notes and reviews: only check_docs.py, the documentation tools, generate_agent_skills.py and "
          "mkdocs read them, all in style-and-headers",
          without=("docs/generated/", "docs/assets/brand/", "docs/assets/licenses/")),
    Entry("docs/api/images/", (".jxl",),
          "the pictures of the Create pages: only docs_pictures.py and mkdocs read them"),
    Entry("docs/assets/diagrams/", (".svg",), "the diagrams of the site: only mkdocs and its tools read them"),
    Entry("docs/assets/icons/", (".svg",), "the callout icons of the site: only mkdocs and its tools read them"),
    Entry("docs/assets/stylesheets/", (".css",), "the look of the site: only mkdocs and its tools read it"),
    Entry("docs/assets/javascripts/", (".js",), "the scripts of the site: only mkdocs and its tools read them"),
    Entry("mkdocs.yml", ("mkdocs.yml",), "the site's configuration: only mkdocs and the documentation tools read it"),
    Entry("tools/docs_content/", (".md",), "hand-written parts of handbook pages: only regenerate_docs.py reads them"),
    Entry("engine/src/", ("/README.md",),
          "module introductions: only check_docs.py and regenerate_docs.py read them; no build lists them"),
    Entry("README.md", ("README.md",), "the repository's front page: only check_docs.py reads it"),
    Entry("AGENTS.md", ("AGENTS.md",), "read by agents, checked by generate_agent_skills.py"),
    Entry("CLAUDE.md", ("CLAUDE.md",), "one line that names AGENTS.md"),
    Entry(".claude/skills/", ("/SKILL.md",), "read by agents, checked by generate_agent_skills.py",
          without=(".claude/skills/editor-ai-control/",)),
)


@dataclasses.dataclass(frozen=True)
class Decision:
    skip_builds: bool
    reason: str


class LookupFailed(Exception):
    """The range could not be worked out; the builds run."""


def is_documentation(path: str) -> bool:
    return any(entry.holds(path) for entry in DOCUMENTATION)


def judge(paths: Iterable[str]) -> Decision:
    """The answer for the paths that differ."""
    changed = sorted(set(paths))
    if not changed:
        return Decision(False, "nothing differs from the last full round, so nothing shows this is documentation")
    other = [path for path in changed if not is_documentation(path)]
    if other:
        more = f" and {len(other) - 1} more" if len(other) > 1 else ""
        return Decision(False, f"not documentation: {other[0]}{more}")
    return Decision(True, f"only documentation differs ({len(changed)} files)")


# ---- GitHub ---------------------------------------------------------------------------------------------------------

Api = Callable[[str], dict]


def github_api(environment: Mapping[str, str]) -> Api:
    """Reads one path below this repository's address of the GitHub API."""
    base = f"{environment['GITHUB_API_URL']}/repos/{environment['GITHUB_REPOSITORY']}/"
    headers = {"Accept": "application/vnd.github+json", "Authorization": f"Bearer {environment['GITHUB_TOKEN']}",
               "X-GitHub-Api-Version": "2022-11-28", "User-Agent": "ci-changes"}

    def read(path: str) -> dict:
        request = urllib.request.Request(base + path, headers=headers)
        with urllib.request.urlopen(request, timeout=REQUEST_SECONDS) as response:
            return json.load(response)

    return read


def is_full(jobs: Iterable[dict]) -> bool:
    """True when every job of a full round ran and succeeded; a job that was left out is "skipped"."""
    succeeded = {job["name"] for job in jobs if job["conclusion"] == "success"}
    return FULL_ROUND_JOBS <= succeeded


def last_full_round(api: Api) -> str:
    """The commit of the newest green full round of a push to main."""
    query = urllib.parse.urlencode({"branch": BRANCH, "event": "push", "status": "success",
                                    "per_page": ROUNDS_LOOKED_AT})
    for run in api(f"actions/workflows/{WORKFLOW}/runs?{query}")["workflow_runs"]:
        # The query asks for these already; an answer that ignores it must not decide.
        if (run["conclusion"], run["event"], run["head_branch"]) != ("success", "push", BRANCH):
            continue
        if is_full(api(f"actions/runs/{int(run['id'])}/jobs?per_page=100")["jobs"]):
            commit = run["head_sha"]
            if not COMMIT.fullmatch(commit):
                raise LookupFailed("GitHub named no commit for the last full round")
            return commit
    raise LookupFailed(f"no full round among the last {ROUNDS_LOOKED_AT} green ones")


# ---- git ------------------------------------------------------------------------------------------------------------

def git(root: pathlib.Path, *arguments: str) -> bytes:
    done = subprocess.run(["git", *arguments], cwd=root, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          timeout=GIT_SECONDS, check=False)
    if done.returncode != 0:
        raise LookupFailed(f"git {arguments[0]} failed: {done.stderr.decode(errors='replace').strip()[-300:]}")
    return done.stdout


def changed_paths(root: pathlib.Path, base: str, head: str) -> list[str]:
    """The paths that differ between two commits. A renamed file counts with its old and its new path."""
    try:
        git(root, "cat-file", "-e", f"{base}^{{commit}}")
    except LookupFailed:
        # The job checks out one commit; the other one comes alone too, without the history between them.
        git(root, "fetch", "--no-tags", "--depth=1", "origin", base)
    listed = git(root, "diff", "--no-renames", "--no-ext-diff", "--name-only", "-z", base, head, "--")
    return [os.fsdecode(path) for path in listed.split(b"\0") if path]


# ---- The decision ---------------------------------------------------------------------------------------------------

def decide(environment: Mapping[str, str], event: Mapping[str, object], api: Api, root: pathlib.Path) -> Decision:
    if environment.get("GITHUB_EVENT_NAME") != "push" or environment.get("GITHUB_REF") != f"refs/heads/{BRANCH}":
        return Decision(False, f"only a push to {BRANCH} may leave the builds out")
    if event.get("forced") is not False:
        return Decision(False, "a forced push, or one that does not say whether it is")
    head = environment.get("GITHUB_SHA", "")
    if not COMMIT.fullmatch(head):
        return Decision(False, "the pushed commit is unknown")
    base = last_full_round(api)
    if base != head:
        status = api(f"compare/{base}...{head}?per_page=1")["status"]
        if status != "ahead":
            return Decision(False, f"the push does not follow the last full round {base[:9]} (it is {status})")
    decision = judge(changed_paths(root, base, head))
    return dataclasses.replace(decision, reason=f"{decision.reason}; compared with the full round of {base[:9]}")


def append(environment: Mapping[str, str], variable: str, text: str) -> None:
    if environment.get(variable):
        with open(environment[variable], "a", encoding="utf-8", newline="\n") as file:
            file.write(text)


def run(environment: Mapping[str, str], make_api: Callable[[Mapping[str, str]], Api] = github_api,
        root: pathlib.Path = ROOT) -> Decision:
    """Decides, and writes the answer where the workflow reads it."""
    try:
        event = json.loads(pathlib.Path(environment["GITHUB_EVENT_PATH"]).read_text(encoding="utf-8"))
        decision = decide(environment, event, make_api(environment), root)
    except Exception as error:  # noqa: BLE001 - whatever went wrong, the safe answer is to run the builds
        decision = Decision(False, f"the lookup failed ({type(error).__name__}: {error})")
    # One line, and no "::" a file name could turn into a workflow command.
    reason = " ".join(decision.reason.split()).replace("::", ": :")
    line = f"The builds {'are left out' if decision.skip_builds else 'run'}: {reason}"
    print(line)
    append(environment, "GITHUB_STEP_SUMMARY", line + "\n")
    append(environment, "GITHUB_OUTPUT", f"builds={'skip' if decision.skip_builds else 'run'}\n")
    return decision


if __name__ == "__main__":
    run(os.environ)
    sys.exit(0)
