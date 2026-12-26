#!/usr/bin/env python3
"""Self-test for tools/ci_changes.py: which pushes to main may leave the builds of ci.yml out.

Every case builds a small git repository in a temporary directory and answers the GitHub requests itself, so nothing
here uses the network. The last cases read this repository: the job names of ci.yml, the condition of its build jobs,
and the documentation CMake reads.
Runs in the style-and-headers job and as the CTest entry `ci.changes`; no third-party test framework is needed.
"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "ci_changes.py"
REPOSITORY = HERE.parent.parent


def load_tool():
    specification = importlib.util.spec_from_file_location("ci_changes", TOOL)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    sys.modules["ci_changes"] = module
    specification.loader.exec_module(module)
    return module


tool = load_tool()


def check(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


class Project:
    """A repository with one commit, and the rounds GitHub would list for it, newest first."""

    def __init__(self, folder: pathlib.Path):
        self.root = folder / "repository"
        self.root.mkdir()
        self.folder = folder
        self.runs: list[dict] = []
        self.jobs: dict[int, list[dict]] = {}
        self.status = "ahead"
        self.forced: object = False
        self.requests: list[str] = []
        self.git("init", "-q", "-b", "main")
        self.write("engine/src/a.cpp", "int a;\n")
        self.write("docs/api/page.md", "A page\n" * 20)
        self.write("docs/handbook/old.md", "An old page\n" * 20)
        self.first = self.commit()

    def git(self, *arguments: str, root: pathlib.Path | None = None) -> str:
        fixed = ["-c", "user.name=Test", "-c", "user.email=test@example.invalid", "-c", "commit.gpgsign=false",
                 "-c", "core.autocrlf=false"]
        return subprocess.run(["git", *fixed, *arguments], cwd=root or self.root, check=True, text=True,
                              capture_output=True).stdout.strip()

    def write(self, path: str, text: str) -> None:
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(text, encoding="utf-8")

    def commit(self) -> str:
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", "change")
        return self.git("rev-parse", "HEAD")

    def round(self, commit: str, conclusion: str = "success", builds: str = "success", **other: str) -> None:
        """Adds a round, newer than the ones before it."""
        number = len(self.runs) + 1
        self.runs.insert(0, {"id": number, "head_sha": commit, "conclusion": conclusion, "event": "push",
                             "head_branch": "main", **other})
        self.jobs[number] = [{"name": name, "conclusion": "success" if name == "style-and-headers" else builds}
                             for name in sorted(tool.FULL_ROUND_JOBS)]

    def api(self, path: str) -> dict:
        self.requests.append(path)
        if path.startswith("actions/workflows/"):
            return {"workflow_runs": self.runs}
        if path.startswith("actions/runs/"):
            return {"jobs": self.jobs[int(path.split("/")[2])]}
        if path.startswith("compare/"):
            return {"status": self.status}
        raise AssertionError(f"unexpected request {path}")

    def decide(self, head: str | None = None, root: pathlib.Path | None = None, make_api=None, **environment: str):
        """Runs the tool as the job does; returns whether the builds are left out, and the reason."""
        event = self.folder / "event.json"
        event.write_text(json.dumps({} if self.forced is None else {"forced": self.forced}), encoding="utf-8")
        output = self.folder / "output.txt"
        summary = self.folder / "summary.txt"
        output.write_text("", encoding="utf-8")
        summary.write_text("", encoding="utf-8")
        values = {"GITHUB_EVENT_NAME": "push", "GITHUB_REF": "refs/heads/main",
                  "GITHUB_SHA": head or self.git("rev-parse", "HEAD"), "GITHUB_EVENT_PATH": str(event),
                  "GITHUB_OUTPUT": str(output), "GITHUB_STEP_SUMMARY": str(summary), **environment}
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            decision = tool.run(values, make_api or (lambda _: self.api), root or self.root)
        written = output.read_text(encoding="utf-8")
        check(written == ("builds=skip\n" if decision.skip_builds else "builds=run\n"),
              f"the output holds the one answer: {written!r}")
        check(len(printed.getvalue().splitlines()) == 1, "the reason is one line")
        check(summary.read_text(encoding="utf-8") == printed.getvalue(), "the summary holds the printed reason")
        return decision


def expect(decision, skip: bool, words: str) -> None:
    check(decision.skip_builds == skip and words in decision.reason,
          f"expected {'skip' if skip else 'run'} with {words!r}, got {decision}")


# ---- What changed ---------------------------------------------------------------------------------------------------

def documentation_only(project: Project) -> None:
    project.round(project.first)
    project.write("docs/api/page.md", "Another text\n")
    project.write("engine/src/ecs/README.md", "The ECS\n")
    project.commit()
    project.write("docs/api/images/tour/new \u00e4 picture.jxl", "picture")
    project.commit()
    expect(project.decide(), True, "only documentation differs (3 files)")
    check(any("branch=main" in path and "event=push" in path and "status=success" in path
              for path in project.requests), "only green rounds of pushes to main are asked for")


def documentation_and_code(project: Project) -> None:
    project.round(project.first)
    project.write("engine/src/a.cpp", "int b;\n")
    project.commit()
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    expect(project.decide(), False, "not documentation: engine/src/a.cpp")


def renamed_files(project: Project) -> None:
    project.round(project.first)
    project.git("mv", "docs/handbook/old.md", "docs/handbook/new.md")
    renamed = project.commit()
    expect(project.decide(), True, "(2 files)")
    project.round(renamed)
    project.git("mv", "docs/handbook/new.md", "samples.md")
    moved_out = project.commit()
    expect(project.decide(), False, "samples.md")
    project.round(moved_out)
    # The new path alone would look like documentation; the code that is gone must count.
    project.git("mv", "engine/src/a.cpp", "docs/a.md")
    project.commit()
    expect(project.decide(), False, "engine/src/a.cpp")


def deleted_files(project: Project) -> None:
    project.round(project.first)
    project.git("rm", "-q", "docs/handbook/old.md")
    gone = project.commit()
    expect(project.decide(), True, "(1 files)")
    project.round(gone)
    project.git("rm", "-q", "engine/src/a.cpp")
    project.commit()
    expect(project.decide(), False, "engine/src/a.cpp")


def empty_range(project: Project) -> None:
    project.round(project.first)
    expect(project.decide(), False, "nothing differs")
    project.commit()
    expect(project.decide(), False, "nothing differs")


# ---- Which round is compared ----------------------------------------------------------------------------------------

def no_green_round(project: Project) -> None:
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    expect(project.decide(), False, "no full round")
    project.round(project.first, conclusion="failure", builds="failure")
    expect(project.decide(), False, "no full round")


def red_round_in_between(project: Project) -> None:
    project.round(project.first)
    project.write("engine/src/a.cpp", "int broken\n")
    red = project.commit()
    for conclusion in ("failure", "cancelled"):
        project.round(red, conclusion=conclusion, builds=conclusion)
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    expect(project.decide(), False, "engine/src/a.cpp")


def documentation_round_is_not_full(project: Project) -> None:
    project.round(project.first)
    project.write("docs/api/page.md", "Another text\n")
    documentation = project.commit()
    project.round(documentation, builds="skipped")
    project.write("docs/api/page.md", "A third text\n")
    project.write("docs/index.md", "Start\n")
    project.commit()
    expect(project.decide(), True, f"compared with the full round of {project.first[:9]}")
    # A green round that built nothing although code changed must not become the base.
    project.write("engine/src/a.cpp", "int b;\n")
    unbuilt = project.commit()
    project.round(unbuilt, builds="skipped")
    project.write("docs/index.md", "Begin\n")
    project.commit()
    expect(project.decide(), False, "engine/src/a.cpp")


def a_missing_job_is_not_full(project: Project) -> None:
    project.round(project.first)
    project.jobs[1] = project.jobs[1][1:]
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    expect(project.decide(), False, "no full round")


def rounds_of_other_events_do_not_count(project: Project) -> None:
    project.round(project.first, event="pull_request")
    project.round(project.first, head_branch="topic")
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    expect(project.decide(), False, "no full round")


# ---- When the answer is always to build -----------------------------------------------------------------------------

def other_events_build(project: Project) -> None:
    project.round(project.first)
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    for name, ref in (("workflow_dispatch", "refs/heads/main"), ("pull_request", "refs/pull/7/merge"),
                      ("push", "refs/heads/topic"), ("push", "refs/tags/main")):
        expect(project.decide(GITHUB_EVENT_NAME=name, GITHUB_REF=ref), False, "only a push to main")
    check(not project.requests, "another event asks GitHub nothing")


def forced_and_unconnected_pushes_build(project: Project) -> None:
    project.round(project.first)
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    for forced in (True, None):
        project.forced = forced
        expect(project.decide(), False, "a forced push")
    project.forced = False
    for status in ("diverged", "behind"):
        project.status = status
        expect(project.decide(), False, f"it is {status}")


def failed_lookups_build(project: Project) -> None:
    project.write("docs/api/page.md", "Another text\n")
    project.commit()

    def offline(_):
        raise OSError("no connection\n::error::x")

    expect(project.decide(make_api=lambda _: offline), False, "the lookup failed (OSError")
    expect(project.decide(make_api=lambda _: lambda path: {}), False, "the lookup failed (KeyError")
    expect(project.decide(make_api=lambda _: lambda path: []), False, "the lookup failed (TypeError")
    expect(project.decide(make_api=tool.github_api), False, "the lookup failed (KeyError")
    expect(project.decide(GITHUB_EVENT_PATH=str(project.folder / "none.json")), False, "the lookup failed")
    expect(project.decide(GITHUB_SHA="main"), False, "the pushed commit is unknown")
    project.round("--output=x")
    expect(project.decide(), False, "GitHub named no commit")
    project.round("0" * 40)
    expect(project.decide(), False, "git fetch failed")


def one_commit_checkout(project: Project) -> None:
    """The job has the pushed commit alone; the tool fetches the other one."""
    project.round(project.first)
    project.write("docs/api/page.md", "Another text\n")
    project.commit()
    project.write("docs/index.md", "Start\n")
    head = project.commit()
    checkout = project.folder / "checkout"
    project.git("clone", "-q", "--depth=1", project.root.as_uri(), str(checkout), root=project.folder)
    check(project.git("rev-list", "--count", "HEAD", root=checkout) == "1", "the checkout has one commit")
    expect(project.decide(head=head, root=checkout), True, "(2 files)")


# ---- This repository ------------------------------------------------------------------------------------------------

def the_allowlist(_: Project) -> None:
    for path in ("docs/index.md", "docs/api/a.md", "docs/design/08_testing.md", "docs/api/images/tour/a.jxl",
                 "docs/assets/stylesheets/conjure-docs.css", "mkdocs.yml", "README.md", "AGENTS.md", "CLAUDE.md",
                 "engine/src/ecs/README.md", ".claude/skills/write-docs/SKILL.md", "tools/docs_content/engine/a.md"):
        check(tool.is_documentation(path), f"{path} is documentation")
    for path in ("docs/generated/editor_protocol.json", "docs/generated/notes.md", "docs/CODE_STYLE.cpp",
                 "docs/assets/brand/icon/conjure-icon-16.svg", "docs/assets/licenses/lunr.txt",
                 "THIRD_PARTY_NOTICES.md", ".claude/skills/editor-ai-control/SKILL.md", "engine/content/README.md",
                 "samples/feature_test/README.md", "tests/assets/README.md", "engine/src/ecs/world.cpp",
                 "engine/src/ecs/NOTREADME.md", ".github/workflows/ci.yml", "tools/check_docs.py",
                 "mkdocs.yml/evil.cpp", "README.md.in", "other/docs/a.md", "Docs/a.md", "docs/a.MD"):
        check(not tool.is_documentation(path), f"{path} is not documentation")
    for entry in tool.DOCUMENTATION:
        check(bool(entry.reason) and (REPOSITORY / entry.folder).exists(), f"{entry.folder} exists and has a reason")


def cmake_reads_no_documentation(_: Project) -> None:
    """A path below docs/ that CMake reads, or hands to a test, is not in the allowlist."""
    listed = subprocess.run(["git", "ls-files", "-z", "*CMakeLists.txt", "*.cmake"], cwd=REPOSITORY, check=True,
                            capture_output=True).stdout.decode("utf-8")
    found = set()
    for name in filter(None, listed.split("\0")):
        for line in (REPOSITORY / name).read_text(encoding="utf-8").splitlines():
            code = line.split("#", 1)[0]
            if "LICENSE_FILES" in code:
                found.update(re.findall(r"\.\./(docs/[\w./-]+)", code))
            found.update(re.findall(r"SOURCE_DIR\}/(docs/[\w./-]+)", code))
    check({"docs/generated/editor_protocol.json", "docs/assets/licenses/lunr.txt"} <= found,
          f"the search finds the readers it is for: {sorted(found)}")
    for path in sorted(found):
        check(not tool.is_documentation(path), f"CMake reads {path}: take it out of DOCUMENTATION")


def the_workflow_fits(_: Project) -> None:
    text = (REPOSITORY / ".github/workflows/ci.yml").read_text(encoding="utf-8")
    jobs = dict(re.findall(r"^  ([\w-]+):\n((?:(?:    .*)?\n)+)", text[text.index("\njobs:\n") + 7:], re.MULTILINE))
    check(set(jobs) == {"changes", "build-test", "build-test-linux", "style-and-headers"},
          f"the jobs of ci.yml are the known ones: {sorted(jobs)}")
    names = {"style-and-headers"}
    for job in ("build-test", "build-test-linux"):
        names.update(re.findall(r"^          - name: (\S+)$", jobs[job], re.MULTILINE))
        check("    needs: changes\n" in jobs[job], f"{job} waits for the decision")
        check("    if: ${{ !cancelled() && needs.changes.outputs.builds != 'skip' }}\n" in jobs[job],
              f"{job} runs unless the answer is to skip")
    check(names == tool.FULL_ROUND_JOBS, f"FULL_ROUND_JOBS names the jobs of ci.yml: {sorted(names)}")
    check("needs:" not in jobs["style-and-headers"] and "\n    if:" not in jobs["style-and-headers"],
          "style-and-headers always runs")
    for command in ("tools/tests/test_ci_changes.py", "tools/generate_agent_skills.py --check",
                    "tools/check_docs.py", "tools/regenerate_docs.py --check", "mkdocs build --strict"):
        check(command in jobs["style-and-headers"], f"style-and-headers runs {command}")
    check("if: ${{ steps.decide.outputs.builds == 'skip' }}" in jobs["changes"]
          and "python3 -I tools/check_docs.py" in jobs["changes"],
          "without the builds, the links are still checked on Linux, where the case of a name counts")
    check(text.count("actions: read") == 1 and "actions: read" in jobs["changes"],
          "only the changes job may read the rounds")
    check(": write" not in text, "nothing in ci.yml may write")


CASES = (documentation_only, documentation_and_code, renamed_files, deleted_files, empty_range, no_green_round,
         red_round_in_between, documentation_round_is_not_full, a_missing_job_is_not_full,
         rounds_of_other_events_do_not_count, other_events_build, forced_and_unconnected_pushes_build,
         failed_lookups_build, one_commit_checkout, the_allowlist, cmake_reads_no_documentation, the_workflow_fits)


def main() -> int:
    # The variables of a job this test runs in must not reach git or the tool.
    for name in [name for name in os.environ if name.startswith("GIT_")]:
        del os.environ[name]
    failures = 0
    for case in CASES:
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
            try:
                case(Project(pathlib.Path(folder)))
                print(f"ok: {case.__name__}")
            except (AssertionError, subprocess.CalledProcessError) as error:
                failures += 1
                print(f"FAILED: {case.__name__}: {error}")
    print(f"{len(CASES) - failures} of {len(CASES)} cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
