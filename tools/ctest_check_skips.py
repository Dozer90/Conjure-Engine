#!/usr/bin/env python3
"""Skip discipline for CI (docs/design/08_testing.md D12, 3.2, 7.3).

A test that cannot run on a machine exits with 77 (SKIP_RETURN_CODE), which CTest reports as *Not Run*
instead of a failure. On a developer machine that is the right outcome; on a CI runner that was set up
for the test (the .NET SDK is installed, the window tests are tagged) a skip hides a broken set-up. This
tool reads the JUnit reports `ctest --output-junit` wrote (one per ctest run of the job: the preset run and
the label run). Only exit 77 with the precondition of an allowed name tag or label is expected. The test
prints the precondition in system-out. Labels come from cmake_labels or, for reports without that property,
`ctest --show-only=json-v1` (pass --config on a multi-configuration tree).

    python tools/ctest_check_skips.py --build-dir build/<preset> --junit build/<preset>/junit.xml \\
        --junit build/<preset>/junit_labels.xml --allow-tag window --allow-tag downloaded --allow-tag audio_device

    CONJURE_TEST_ALLOWED_SKIPS=golden          # labels whose skips are expected (comma separated); CI
                                               # sets `golden` for software adapter skips on pull requests

The bracketed tags name the preconditions. A `[window]` test needs a real display and a `[downloaded]` test
needs the optional test assets. A `[gpu]` case needs a software adapter (D3D12 WARP or software Vulkan).
CI permits the tag on Linux and requires those cases to run on Windows. An `[audio_device]` test needs a
playback endpoint, which a service account may lack. CI installs the SDK and never allows a `[dotnet]` skip.

A test carrying CTest's DISABLED property (status="disabled" in the report, no <skipped> marker) is always
unexpected, whatever its labels and tags: no test is skipped or disabled (AGENTS.md 6).

Exit code 0 when every skip is allowed (or there is none), 1 when a skip is not, 2 on usage errors
(missing files, unreadable JUnit or JSON). --self-test runs the matcher over embedded fixtures and, when
ctest is on the PATH, reads a generated CTestTestfile.cmake through `ctest --show-only=json-v1` so a schema
change of CTest is caught. When the checkout's .github/workflows is there, it also checks that every set of
--allow-tag arguments the workflows pass is the tag policy of its workflow, job and runner (pull request, nightly,
Distribution or golden; Windows or Linux), and that no skip check runs in a workflow or on a runner no policy covers.
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as element_tree

EXIT_CLEAN = 0
EXIT_UNEXPECTED_SKIPS = 1
EXIT_USAGE = 2

ALLOWED_LABELS_VARIABLE = "CONJURE_TEST_ALLOWED_SKIPS"
NAME_TAG = re.compile(r"\[([A-Za-z0-9_]+)\]")
DISABLED_REASON = "disabled (CTest DISABLED property)"
# require_precondition in tests/support/src/test_environment.cpp writes one line, then exits immediately.
PRECONDITION = re.compile(r"^skipped: precondition ([A-Z0-9_]+) not met(?: \([^\r\n]*\))?\r?$", re.MULTILINE)
TAG_PRECONDITIONS = {
    "window": {"REAL_WINDOW"},
    "downloaded": {"DOWNLOADED_ASSETS"},
    "audio_device": {"AUDIO_DEVICE"},
    "gpu": {"SOFTWARE_GPU_ADAPTER", "SOFTWARE_VULKAN_ADAPTER"},
    "dotnet": {"DOTNET_RUNTIME"},
}
LABEL_PRECONDITIONS = {**TAG_PRECONDITIONS, "golden": {"SOFTWARE_GPU_ADAPTER"}}


class skipped_test:
    def __init__(self, name: str, labels: list[str], reason: str, disabled: bool, precondition: str | None) -> None:
        self.name = name
        self.labels = labels
        self.reason = reason
        self.disabled = disabled
        self.precondition = precondition

    def tags(self) -> set[str]:
        return {match.group(1).lower() for match in NAME_TAG.finditer(self.name)}


#------------------------------------------------------------------------------
# Parsing
#------------------------------------------------------------------------------

def collect_skips(junit_text: str, labels_text: str) -> list[skipped_test]:
    """Read every skip, including disabled tests and set-up failures without a skipped element."""
    root = element_tree.fromstring(junit_text)
    labels_by_name = parse_labels(labels_text)
    skipped: list[skipped_test] = []
    for testcase in root.iter("testcase"):
        marker = testcase.find("skipped")
        status = testcase.get("status")
        if marker is None and status not in ("disabled", "notrun"):
            continue
        name = testcase.get("name", "")
        listed = testcase.find("properties/property[@name='cmake_labels']")
        labels = (labels_by_name.get(name, []) if listed is None
                  else [label for label in listed.get("value", "").split(";") if label])
        output = testcase.findtext("system-out", "")
        precondition = None
        if status == "disabled":
            reason = DISABLED_REASON
        elif marker is None:
            reason = output.strip().split("\n", 1)[0] or "not run without a skip marker"
        else:
            reason = marker.get("message", "") or (marker.text or "").strip()
            if reason == "SKIP_RETURN_CODE=77":
                matches = PRECONDITION.findall(output)
                if len(matches) == 1:
                    precondition = matches[0]
                    reason = f"precondition {precondition} not met"
                else:
                    reason += " without a unique precondition in system-out"
        skipped.append(skipped_test(name, labels, reason, status == "disabled", precondition))
    return skipped


def parse_labels(text: str) -> dict[str, list[str]]:
    """Test name -> labels from `ctest --show-only=json-v1`."""
    document = json.loads(text)
    labels_by_name: dict[str, list[str]] = {}
    for test in document.get("tests", []):
        labels: list[str] = []
        for entry in test.get("properties", []):
            if entry.get("name") == "LABELS":
                value = entry.get("value", [])
                labels = list(value) if isinstance(value, list) else [str(value)]
        labels_by_name[test.get("name", "")] = labels
    return labels_by_name


def collect_skips_of_reports(junit_texts: list[str], labels_text: str) -> list[skipped_test]:
    """The skips of several JUnit reports (one ctest run each) against one label listing."""
    skips: list[skipped_test] = []
    for junit_text in junit_texts:
        skips.extend(collect_skips(junit_text, labels_text))
    return skips


#------------------------------------------------------------------------------
# Policy
#------------------------------------------------------------------------------

def unexpected_skips(skips: list[skipped_test], allowed_labels: set[str], allowed_tags: set[str]) -> list[skipped_test]:
    lowered_labels = {label.lower() for label in allowed_labels if label}
    lowered_tags = {tag.lower() for tag in allowed_tags if tag}
    unexpected: list[skipped_test] = []
    for skip in skips:
        if skip.precondition is None:
            unexpected.append(skip)
            continue
        labels = {label.lower() for label in skip.labels} & lowered_labels
        if any(skip.precondition in LABEL_PRECONDITIONS.get(label, ()) for label in labels):
            continue
        if any(skip.precondition in TAG_PRECONDITIONS.get(tag, ()) for tag in skip.tags() & lowered_tags):
            continue
        unexpected.append(skip)
    return unexpected


def allowed_labels_from_environment(environment: dict[str, str]) -> set[str]:
    raw = environment.get(ALLOWED_LABELS_VARIABLE, "")
    return {part.strip() for part in raw.split(",") if part.strip()}


#------------------------------------------------------------------------------
# Running
#------------------------------------------------------------------------------

def show_only_json(build_dir: pathlib.Path, config: str | None = None) -> str | None:
    command = ["ctest", "--test-dir", str(build_dir), "--show-only=json-v1"]
    if config:
        command.extend(["-C", config])
    completed = subprocess.run(command, capture_output=True, text=True, errors="replace")
    if completed.returncode != 0:
        print(f"ctest_check_skips: {' '.join(command)} failed ({completed.returncode}): {completed.stderr.strip()}",
              file=sys.stderr)
        return None
    return completed.stdout


def run_check(
    build_dir: pathlib.Path, junits: list[pathlib.Path], allowed_labels: set[str], allowed_tags: set[str],
    config: str | None = None,
) -> int:
    for junit in junits:
        if not junit.is_file():
            print(f"ctest_check_skips: JUnit report {junit} does not exist (run ctest with --output-junit)",
                  file=sys.stderr)
            return EXIT_USAGE
    if not build_dir.is_dir():
        print(f"ctest_check_skips: {build_dir} is not a directory", file=sys.stderr)
        return EXIT_USAGE
    labels_text = show_only_json(build_dir, config)
    if labels_text is None:
        return EXIT_USAGE
    try:
        junit_texts = [junit.read_text(encoding="utf-8", errors="replace") for junit in junits]
        skips = collect_skips_of_reports(junit_texts, labels_text)
    except (element_tree.ParseError, json.JSONDecodeError) as failure:
        print(f"ctest_check_skips: cannot read the reports: {failure}", file=sys.stderr)
        return EXIT_USAGE

    unexpected = unexpected_skips(skips, allowed_labels, allowed_tags)
    print(
        f"ctest_check_skips: {len(skips)} skipped or disabled test(s) in {len(junits)} report(s), "
        f"{len(unexpected)} unexpected "
        f"(allowed labels: {', '.join(sorted(allowed_labels)) or 'none'}; allowed tags: "
        f"{', '.join(sorted(allowed_tags)) or 'none'})"
    )
    for skip in unexpected:
        labels = ", ".join(skip.labels) or "no labels"
        print(f"  {skip.name} [{labels}]: {skip.reason or 'skipped'}")
    if unexpected:
        print(
            "ctest_check_skips: only exit 77 with the precondition of an allowed tag or label is expected "
            "(docs/design/08_testing.md D12). Check the set-up and the test's system-out. "
            "A disabled test is never allowed.",
            file=sys.stderr,
        )
        return EXIT_UNEXPECTED_SKIPS
    return EXIT_CLEAN


#------------------------------------------------------------------------------
# Self-test
#------------------------------------------------------------------------------

SELF_TEST_JUNIT = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="all" tests="8" failures="0" disabled="1" skipped="6" hostname="ci" time="1.0">
  <testcase name="platform.backend_conformance - title round trips&lt;glfw [window]&gt;" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>[doctest] run with "--help" for options
skipped: precondition REAL_WINDOW not met (test_window.cpp:24)
</system-out>
  </testcase>
  <testcase name="audio.decoder - [downloaded] ogg decodes" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition DOWNLOADED_ASSETS not met (test_audio.cpp:10)</system-out>
  </testcase>
  <testcase name="scripting.host - starts [dotnet]" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition DOTNET_RUNTIME not met (test_host.cpp:8)</system-out>
  </testcase>
  <testcase name="golden.pbr_spheres - matches the reference" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition SOFTWARE_GPU_ADAPTER not met (test_golden.cpp:4)</system-out>
  </testcase>
  <testcase name="rhi.device - creates on the software adapter [gpu]" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition SOFTWARE_GPU_ADAPTER not met (test_device.cpp:6)</system-out>
  </testcase>
  <testcase name="audio.miniaudio_backend - opens the default device [audio_device]" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition AUDIO_DEVICE not met (test_backend.cpp:28)</system-out>
  </testcase>
  <testcase name="core_math.vec3 - kept off [window]" classname="all" time="0" status="disabled"/>
  <testcase name="core_math.vec3 - adds" classname="all" time="0.0" status="run"/>
</testsuite>
"""

# The label run of a job (ctest -L "downloaded|process") writes its own report: a process case that exits 77.
SELF_TEST_JUNIT_LABEL_RUN = """<?xml version="1.0" encoding="UTF-8"?>
<testsuite name="all" tests="2" failures="0" disabled="0" skipped="1" hostname="ci" time="1.0">
  <testcase name="editor.editor_process - runs a command file [process]" classname="all" time="0.0">
    <skipped message="SKIP_RETURN_CODE=77"/>
    <system-out>skipped: precondition LOOPBACK_TCP not met (test_process.cpp:7)</system-out>
  </testcase>
  <testcase name="runtime.distribution_symbols" classname="all" time="0.0"/>
</testsuite>
"""

SELF_TEST_LABELS = json.dumps({
    "tests": [
        {"name": "platform.backend_conformance - title round trips<glfw [window]>",
         "properties": [{"name": "LABELS", "value": ["unit", "platform"]}]},
        {"name": "audio.decoder - [downloaded] ogg decodes",
         "properties": [{"name": "LABELS", "value": ["unit", "audio", "downloaded"]}]},
        {"name": "scripting.host - starts [dotnet]",
         "properties": [{"name": "LABELS", "value": ["unit", "scripting", "dotnet"]}]},
        {"name": "golden.pbr_spheres - matches the reference",
         "properties": [{"name": "LABELS", "value": ["golden"]}]},
        {"name": "rhi.device - creates on the software adapter [gpu]",
         "properties": [{"name": "LABELS", "value": ["unit", "rhi"]}]},
        {"name": "audio.miniaudio_backend - opens the default device [audio_device]",
         "properties": [{"name": "LABELS", "value": ["unit", "audio"]}]},
        {"name": "editor.editor_process - runs a command file [process]",
         "properties": [{"name": "LABELS", "value": ["unit", "editor", "process"]}]},
        {"name": "runtime.distribution_symbols", "properties": [{"name": "LABELS", "value": ["process", "runtime"]}]},
        {"name": "core_math.vec3 - kept off [window]",
         "properties": [{"name": "LABELS", "value": ["unit", "golden"]}, {"name": "DISABLED", "value": True}]},
        {"name": "core_math.vec3 - adds", "properties": [{"name": "LABELS", "value": ["unit", "core_math"]}]},
    ]
})

# A minimal CTestTestfile.cmake: `ctest --show-only=json-v1` over it exercises the real schema parse_labels reads.
SELF_TEST_CTEST_FILE = """add_test(probe.one "cmake" "-E" "true")
set_tests_properties(probe.one PROPERTIES LABELS "unit;probe" TIMEOUT 10)
add_test(probe.two "cmake" "-E" "true")
if(CTEST_CONFIGURATION_TYPE STREQUAL "Development")
    set_tests_properties(probe.one PROPERTIES LABELS "golden")
endif()
"""

# The pull-request tag policies of .github/workflows/ci.yml per leg: the Linux legs have no D3D12 WARP adapter, so
# their [gpu] cases skip. A macOS leg, once a macOS runner exists, has none either; until runner_of_labels names that
# runner, the workflow policy scan reports its skip check as uncovered.
PR_TAGS_WINDOWS = {"window", "downloaded", "audio_device"}
PR_TAGS_POSIX = PR_TAGS_WINDOWS | {"gpu"}

# The tag policies of the nightly test runs (full-matrix-nightly, full-matrix-nightly-linux, linux-clang-tsan,
# unity-build and renderer-off-linux in .github/workflows/nightly.yml): no label is allowed and the downloaded cases
# must run.
NIGHTLY_TAGS_WINDOWS = {"window", "audio_device"}
NIGHTLY_TAGS_LINUX = NIGHTLY_TAGS_WINDOWS | {"gpu"}

# The tag policies of the Distribution unit suite (distribution-export and distribution-export-linux in
# .github/workflows/nightly.yml, docs/design/08_testing.md D16): no label is allowed, and [downloaded] may skip
# because the jobs fetch no assets.
DISTRIBUTION_TAGS_WINDOWS = {"window", "audio_device", "downloaded"}
DISTRIBUTION_TAGS_LINUX = DISTRIBUTION_TAGS_WINDOWS | {"gpu"}

# The tag policy of the golden-image runs (golden-d3d12-warp and golden-vulkan-lavapipe in
# .github/workflows/nightly.yml, docs/design/08_testing.md 6.2): no label and no tag is allowed on either runner,
# because every golden case must run. A golden job's skip check therefore passes no --allow-tag at all; one that does
# is reported.
GOLDEN_TAGS: set[str] = set()

# Which of the policies above a skip check in .github/workflows must pass (expected_tag_policy): ci.yml passes the
# pull-request policy, a nightly.yml job whose id starts with DISTRIBUTION_JOB_PREFIX the Distribution policy, one
# whose id starts with GOLDEN_JOB_PREFIX the golden policy (no tag) and every other nightly.yml job the nightly policy,
# each in the variant of the job's runner. The runner is read from the job's runs-on labels: Windows or Linux. Several
# policies are equal sets (PR_TAGS_POSIX is DISTRIBUTION_TAGS_LINUX), so a set is checked against the policy of its own
# workflow, job and runner, not against the list of policies.
DISTRIBUTION_JOB_PREFIX = "distribution-export"
GOLDEN_JOB_PREFIX = "golden-"
RUNNER_WINDOWS = "windows"
RUNNER_LINUX = "linux"

# The spellings argparse takes: "--allow-tag gpu", "--allow-tag=gpu", either quoted.
ALLOW_TAG_ARGUMENT = re.compile(r"--allow-tag(?:\s+|=)[\"']?([A-Za-z0-9_]+)")
WORKFLOW_TOP_LEVEL_KEY = re.compile(r"^[A-Za-z_]")
WORKFLOW_JOBS_KEY = re.compile(r"^jobs:\s*(?:#.*)?$")
WORKFLOW_JOB_ID = re.compile(r"^  ([A-Za-z0-9_-]+):\s*(?:#.*)?$")
WORKFLOW_RUNS_ON = re.compile(r"^\s+runs-on:\s*(.+?)\s*$")
WORKFLOWS_DIRECTORY = pathlib.Path(__file__).resolve().parent.parent / ".github" / "workflows"

# Workflow fixtures for the policy scan. In the nightly one: a set that names a tag twice, a Windows set with gpu, a
# Windows set with downloaded in the = spelling, a set in a comment, an upper-case tag (the check lower-cases both
# sides, so GPU allows [gpu]), a Linux set without audio_device, a job whose runs-on follows its steps, a golden job
# whose skip check passes no tag, a golden job whose skip check passes the nightly Linux set, and a job on a runner
# no policy covers. In the pull-request one: a Windows leg with the Linux set, and a Linux leg with the nightly set.
SELF_TEST_NIGHTLY_WORKFLOW = """name: Nightly
env:
  CONJURE_TEST_ALLOWED_SKIPS: ""
jobs:
  full-matrix-nightly:
    runs-on: [self-hosted, Windows, X64]
    strategy:
      matrix:
        include:
          - skip-tags: --allow-tag window --allow-tag audio_device --allow-tag window
          - skip-tags: --allow-tag window --allow-tag audio_device --allow-tag gpu
          - skip-tags: --allow-tag window --allow-tag=audio_device --allow-tag 'downloaded'
  linux-clang-tsan:
    runs-on: [self-hosted, Linux, X64]
    steps:
      # check --allow-tag window: a comment passes no policy
      - run: check --allow-tag=window --allow-tag audio_device --allow-tag GPU
      - run: check --allow-tag window --allow-tag gpu
  distribution-export-linux:
    steps:
      - run: check --allow-tag window --allow-tag audio_device --allow-tag downloaded --allow-tag gpu
    runs-on: [self-hosted, Linux, X64]
  golden-d3d12-warp:
    runs-on: [self-hosted, Windows, X64]
    steps:
      - run: check --junit junit_golden.xml
  golden-vulkan-lavapipe:
    runs-on: [self-hosted, Linux, X64]
    steps:
      - run: check --junit junit_golden.xml --allow-tag window --allow-tag audio_device --allow-tag gpu
  macos-debug:
    runs-on: [self-hosted, macOS, ARM64]
    steps:
      - run: check --allow-tag window --allow-tag audio_device
"""

SELF_TEST_CI_WORKFLOW = """jobs:
  build-test:
    runs-on: [self-hosted, Windows, X64]
    strategy:
      matrix:
        include:
          - skip-tags: --allow-tag window --allow-tag downloaded --allow-tag audio_device
          - skip-tags: --allow-tag window --allow-tag downloaded --allow-tag audio_device --allow-tag gpu
  build-test-linux:
    runs-on: [self-hosted, Linux, X64]
    strategy:
      matrix:
        include:
          - skip-tags: --allow-tag window --allow-tag downloaded --allow-tag audio_device --allow-tag gpu
          - skip-tags: --allow-tag window --allow-tag audio_device --allow-tag gpu
"""

SELF_TEST_OTHER_WORKFLOW = """jobs:
  release:
    runs-on: [self-hosted, Windows, X64]
    steps:
      - run: check --allow-tag window --allow-tag downloaded --allow-tag audio_device
"""


def runner_of_labels(runs_on: str) -> str | None:
    """RUNNER_WINDOWS or RUNNER_LINUX for a runs-on value that names that label, None for any other runner."""
    labels = {label.lower() for label in re.split(r"[\s,\[\]\"']+", runs_on) if label}
    if "windows" in labels:
        return RUNNER_WINDOWS
    if "linux" in labels:
        return RUNNER_LINUX
    return None


def expected_tag_policy(workflow_name: str, job: str, runner: str | None) -> set[str] | None:
    """The --allow-tag set a skip check of `job` in the workflow file `workflow_name` on `runner` must pass, or None
    when no policy covers that workflow or runner."""
    if runner is None:
        return None
    if workflow_name == "ci.yml":
        windows, linux = PR_TAGS_WINDOWS, PR_TAGS_POSIX
    elif workflow_name == "nightly.yml" and job.startswith(DISTRIBUTION_JOB_PREFIX):
        windows, linux = DISTRIBUTION_TAGS_WINDOWS, DISTRIBUTION_TAGS_LINUX
    elif workflow_name == "nightly.yml" and job.startswith(GOLDEN_JOB_PREFIX):
        windows, linux = GOLDEN_TAGS, GOLDEN_TAGS
    elif workflow_name == "nightly.yml":
        windows, linux = NIGHTLY_TAGS_WINDOWS, NIGHTLY_TAGS_LINUX
    else:
        return None
    return windows if runner == RUNNER_WINDOWS else linux


class tag_policy_finding:
    def __init__(self, line: int, job: str, runner: str | None, tags: set[str], expected: set[str] | None) -> None:
        self.line = line
        self.job = job
        self.runner = runner
        self.tags = tags
        self.expected = expected

    def describe(self) -> str:
        expected = ", ".join(sorted(self.expected)) if self.expected else "no policy covers this workflow and runner"
        return (f"line {self.line} (job {self.job or 'none'} on {self.runner or 'an unknown runner'}): "
                f"{', '.join(sorted(self.tags))}; expected {expected}")


def misplaced_tag_policies(workflow_name: str, workflow_text: str) -> list[tag_policy_finding]:
    """Every line of a workflow whose --allow-tag set differs from the policy of its workflow, job and runner
    (expected_tag_policy). Tags are lower-cased as unexpected_skips does. A line without --allow-tag and a comment
    line pass no policy and are not examined. A job's runs-on may stand anywhere in the job."""
    lines = workflow_text.splitlines()
    job_of_line: list[str] = []
    runner_of_job: dict[str, str | None] = {}
    in_jobs = False
    job = ""
    for line in lines:
        job_match = WORKFLOW_JOB_ID.match(line)
        runs_on_match = WORKFLOW_RUNS_ON.match(line)
        if WORKFLOW_TOP_LEVEL_KEY.match(line):
            in_jobs = WORKFLOW_JOBS_KEY.match(line) is not None
            job = ""
        elif in_jobs and job_match is not None:
            job = job_match.group(1)
            runner_of_job[job] = None
        elif job and runs_on_match is not None:
            runner_of_job[job] = runner_of_labels(runs_on_match.group(1))
        job_of_line.append(job)

    findings: list[tag_policy_finding] = []
    for number, line in enumerate(lines, start=1):
        if line.lstrip().startswith("#"):
            continue
        tags = {match.group(1).lower() for match in ALLOW_TAG_ARGUMENT.finditer(line)}
        if not tags:
            continue
        job = job_of_line[number - 1]
        runner = runner_of_job.get(job)
        expected = expected_tag_policy(workflow_name, job, runner)
        if tags != expected:
            findings.append(tag_policy_finding(number, job, runner, tags, expected))
    return findings


def self_test_workflow_policies(expect) -> None:
    """Checks the policy scan on fixtures, then every --allow-tag set of the checkout's workflows."""
    def summary(findings: list[tag_policy_finding]) -> list[tuple[str, list[str]]]:
        return [(finding.job, sorted(finding.tags)) for finding in findings]

    nightly = summary(misplaced_tag_policies("nightly.yml", SELF_TEST_NIGHTLY_WORKFLOW))
    expect("the nightly policy scan reports a Windows gpu or downloaded set, a short Linux set, a golden job's tags "
           "and an unknown runner, and passes a golden job without tags",
           nightly == [
               ("full-matrix-nightly", ["audio_device", "gpu", "window"]),
               ("full-matrix-nightly", ["audio_device", "downloaded", "window"]),
               ("linux-clang-tsan", ["gpu", "window"]),
               ("golden-vulkan-lavapipe", ["audio_device", "gpu", "window"]),
               ("macos-debug", ["audio_device", "window"]),
           ],
           str(nightly))

    pull_request = summary(misplaced_tag_policies("ci.yml", SELF_TEST_CI_WORKFLOW))
    expect("the pull-request policy scan reports the Windows leg with gpu and the Linux leg without downloaded",
           pull_request == [
               ("build-test", ["audio_device", "downloaded", "gpu", "window"]),
               ("build-test-linux", ["audio_device", "gpu", "window"]),
           ],
           str(pull_request))

    other = summary(misplaced_tag_policies("release.yml", SELF_TEST_OTHER_WORKFLOW))
    expect("a skip check in a workflow no policy covers is reported",
           other == [("release", ["audio_device", "downloaded", "window"])], str(other))

    workflows = sorted(WORKFLOWS_DIRECTORY.glob("*.yml")) if WORKFLOWS_DIRECTORY.is_dir() else []
    if not workflows:
        print(f"self-test note: {WORKFLOWS_DIRECTORY} holds no workflow; the workflow policy case did not run")
        return
    for workflow in workflows:
        findings = misplaced_tag_policies(workflow.name, workflow.read_text(encoding="utf-8", errors="replace"))
        expect(f"every --allow-tag set of {workflow.name} is the policy of its job and runner", not findings,
               "; ".join(finding.describe() for finding in findings))


def self_test_skip_reasons(expect) -> None:
    """Exercise real CTest skip markers and the separate diagnostic printed by require_precondition."""
    marker = '<skipped message="SKIP_RETURN_CODE=77"/>'
    window = 'skipped: precondition REAL_WINDOW not met (test_window.cpp:2)'
    gpu = 'skipped: precondition SOFTWARE_GPU_ADAPTER not met (test_device.cpp:4)'
    dotnet = 'skipped: precondition DOTNET_RUNTIME not met (test_host.cpp:3)'

    def report(name: str, output: str, skipped: str = marker, labels: str = "") -> str:
        return (f'<testsuite><testcase name="{name}" status="notrun">{skipped}'
                f'<properties><property name="cmake_labels" value="{labels}"/></properties>'
                f'<system-out>{output}</system-out></testcase></testsuite>')

    def unexpected(text: str) -> list[skipped_test]:
        return unexpected_skips(collect_skips(text, SELF_TEST_LABELS), {"golden"}, PR_TAGS_POSIX)

    expect("a [window] case that skipped for DOTNET_RUNTIME is unexpected",
           len(unexpected(report("case [window]", dotnet))) == 1)
    dotnet_skip = collect_skips(report("case [dotnet]", dotnet, labels="unit;dotnet"), SELF_TEST_LABELS)
    expect("a local dotnet tag allows DOTNET_RUNTIME", not unexpected_skips(dotnet_skip, set(), {"dotnet"}))
    expect("a local dotnet label allows DOTNET_RUNTIME", not unexpected_skips(dotnet_skip, {"dotnet"}, set()))
    expect("a [gpu] skip may name a software Vulkan adapter",
           not unexpected(report("case [gpu]", gpu.replace("GPU", "VULKAN"))))
    expect("an allowed label cannot excuse the wrong precondition",
           len(unexpected(report("case", dotnet, labels="unit;golden"))) == 1)
    expect("the report's cmake_labels take precedence over the listing",
           not unexpected(report("case", gpu, labels="unit;golden"))
           and len(unexpected(report("golden.pbr_spheres - matches the reference", gpu, labels="unit"))) == 1)
    for output in ("", "prefix " + window, window + "\n" + dotnet):
        expect("missing, quoted or conflicting reasons are unexpected",
               len(unexpected(report("case [window]", output))) == 1, output)
    for failure in ("Unable to find executable", "Required file not found", "Failed test dependencies"):
        expect(f"{failure} is unexpected despite an allowed tag or label",
               len(unexpected(report("case [window]", window, f'<skipped message="{failure}"/>', "golden"))) == 1)
    expect("a notrun without a skip marker is unexpected",
           len(unexpected(report("case [window]", "Unable to find executable", ""))) == 1)


def self_test_ctest_schema(expect) -> None:
    """Runs `ctest --show-only=json-v1` on a generated test file and checks the schema parse_labels expects."""
    if shutil.which("ctest") is None:
        print("self-test note: ctest is not on the PATH; the --show-only=json-v1 schema case did not run")
        return
    with tempfile.TemporaryDirectory(prefix="ctest_check_skips_") as directory:
        build_dir = pathlib.Path(directory)
        (build_dir / "CTestTestfile.cmake").write_text(SELF_TEST_CTEST_FILE, encoding="utf-8")
        text = show_only_json(build_dir)
        expect("ctest --show-only=json-v1 runs over a generated CTestTestfile.cmake", text is not None)
        if text is None:
            return
        labels = parse_labels(text)
        # CTest sorts the LABELS it reports, so the order is not the one the test file wrote.
        expect("parse_labels reads LABELS from the real schema",
               sorted(labels.get("probe.one", [])) == ["probe", "unit"], str(labels))
        expect("a test without labels is listed with none", labels.get("probe.two") == [], str(labels))
        report = build_dir / "junit.xml"
        report.write_text(
            '<testsuite><testcase name="probe.one" status="notrun"><skipped message="SKIP_RETURN_CODE=77"/>'
            '<system-out>skipped: precondition SOFTWARE_GPU_ADAPTER not met (probe.cpp:1)</system-out>'
            '</testcase></testsuite>', encoding="utf-8")
        try:
            result = main(["--build-dir", directory, "--junit", str(report), "--config", "Development",
                           "--allow-label", "golden"])
        except SystemExit as failure:
            result = failure.code
        expect("--config selects the label list for the configuration that ran", result == EXIT_CLEAN)


def run_self_test() -> int:
    failures = 0
    cases = 0

    def expect(title: str, condition: bool, detail: str = "") -> None:
        nonlocal failures, cases
        cases += 1
        if condition:
            print(f"self-test ok: {title}")
        else:
            failures += 1
            print(f"self-test FAILED: {title}{(': ' + detail) if detail else ''}")

    skips = collect_skips(SELF_TEST_JUNIT, SELF_TEST_LABELS)
    expect("six skipped cases and one disabled case are read from the JUnit report", len(skips) == 7, str(len(skips)))
    expect("labels are joined by name", skips[1].labels == ["unit", "audio", "downloaded"], str(skips[1].labels))
    expect("name tags are extracted", skips[0].tags() == {"window"}, str(skips[0].tags()))

    none_allowed = unexpected_skips(skips, set(), set())
    expect("without allowances every skip is unexpected", len(none_allowed) == 7, str(len(none_allowed)))

    disabled_name = "core_math.vec3 - kept off [window]"
    pull_request_posix = unexpected_skips(skips, {"golden"}, PR_TAGS_POSIX)
    expect("the Linux and macOS pull-request policy leaves only the dotnet skip and the disabled case",
           [skip.name for skip in pull_request_posix] == ["scripting.host - starts [dotnet]", disabled_name],
           str([skip.name for skip in pull_request_posix]))

    pull_request_windows = unexpected_skips(skips, {"golden"}, PR_TAGS_WINDOWS)
    expect("the Windows pull-request policy flags the dotnet and the gpu skip (WARP exists there) and the disabled "
           "case",
           sorted(skip.name for skip in pull_request_windows)
           == [disabled_name, "rhi.device - creates on the software adapter [gpu]", "scripting.host - starts [dotnet]"],
           str([skip.name for skip in pull_request_windows]))

    dotnet_name = "scripting.host - starts [dotnet]"
    golden_name = "golden.pbr_spheres - matches the reference"
    gpu_name = "rhi.device - creates on the software adapter [gpu]"
    downloaded_name = "audio.decoder - [downloaded] ogg decodes"
    nightly_linux = unexpected_skips(skips, set(), NIGHTLY_TAGS_LINUX)
    expect("the Linux nightly policy flags the downloaded, dotnet, golden and disabled cases",
           sorted(skip.name for skip in nightly_linux)
           == sorted([disabled_name, downloaded_name, dotnet_name, golden_name]),
           str([skip.name for skip in nightly_linux]))

    nightly_windows = unexpected_skips(skips, set(), NIGHTLY_TAGS_WINDOWS)
    expect("the Windows nightly policy flags the gpu skip too (WARP exists there)",
           sorted(skip.name for skip in nightly_windows)
           == sorted([disabled_name, downloaded_name, dotnet_name, golden_name, gpu_name]),
           str([skip.name for skip in nightly_windows]))

    # The workflow policy scan lower-cases the tags it reads, so the check must treat --allow-tag GPU as gpu too.
    upper_case = [skip.name for skip in unexpected_skips(skips, set(), {"GPU"})]
    expect("an upper-case --allow-tag allows the lower-case name tag", gpu_name not in upper_case, str(upper_case))

    distribution_windows = unexpected_skips(skips, set(), DISTRIBUTION_TAGS_WINDOWS)
    expect("the Windows Distribution policy allows the downloaded skip and flags the dotnet, golden, gpu and "
           "disabled cases",
           sorted(skip.name for skip in distribution_windows)
           == sorted([disabled_name, dotnet_name, golden_name, gpu_name]),
           str([skip.name for skip in distribution_windows]))

    distribution_linux = unexpected_skips(skips, set(), DISTRIBUTION_TAGS_LINUX)
    expect("the Linux Distribution policy allows the gpu skip too and flags the dotnet, golden and disabled cases",
           sorted(skip.name for skip in distribution_linux)
           == sorted([disabled_name, dotnet_name, golden_name]),
           str([skip.name for skip in distribution_linux]))

    disabled = [skip for skip in unexpected_skips(skips, {"golden"}, {"window"}) if skip.name == disabled_name]
    expect("ctest_check_skips - a DISABLED test is unexpected even with an allowed label and tag",
           len(disabled) == 1 and disabled[0].disabled and disabled[0].reason == DISABLED_REASON,
           str([(skip.name, skip.reason) for skip in disabled]))

    both_runs = collect_skips_of_reports([SELF_TEST_JUNIT, SELF_TEST_JUNIT_LABEL_RUN], SELF_TEST_LABELS)
    expect("the label run's report is examined too", len(both_runs) == 8, str(len(both_runs)))
    process_skip = unexpected_skips(both_runs, {"golden"}, PR_TAGS_POSIX)
    expect("a process case that exited 77 is unexpected",
           "editor.editor_process - runs a command file [process]" in [skip.name for skip in process_skip],
           str([skip.name for skip in process_skip]))

    labels = allowed_labels_from_environment({ALLOWED_LABELS_VARIABLE: "golden, slow,"})
    expect("the environment variable is split on commas", labels == {"golden", "slow"}, str(labels))
    expect("an absent variable allows nothing", allowed_labels_from_environment({}) == set())

    for option, value in (("--allow-tag", "golden"), ("--allow-label", "dotnett"),
                          (ALLOWED_LABELS_VARIABLE, "unknown_label")):
        environment = dict(os.environ)
        environment[ALLOWED_LABELS_VARIABLE] = value if option == ALLOWED_LABELS_VARIABLE else ""
        command = [sys.executable, "-I", __file__, "--build-dir", ".", "--junit", "."]
        if option != ALLOWED_LABELS_VARIABLE:
            command.extend([option, value])
        result = subprocess.run(command, env=environment, capture_output=True, text=True, errors="replace")
        expect(f"{option} names an unmapped value before opening reports",
               result.returncode == EXIT_USAGE and option in result.stderr and value in result.stderr, result.stderr)

    self_test_skip_reasons(expect)
    self_test_ctest_schema(expect)
    self_test_workflow_policies(expect)

    print(f"ctest_check_skips: self-test {cases} case(s), {failures} failure(s)")
    return EXIT_UNEXPECTED_SKIPS if failures else EXIT_CLEAN


#------------------------------------------------------------------------------
# Entry point
#------------------------------------------------------------------------------

def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build-dir", default=None, help="the configured build directory ctest ran in")
    parser.add_argument("--config", help="the configuration passed to ctest -C on a multi-configuration tree")
    parser.add_argument("--junit", action="append", default=[], metavar="FILE",
                        help="a report ctest --output-junit wrote (repeatable: one per ctest run of the job)")
    parser.add_argument("--allow-label", action="append", default=[], metavar="LABEL",
                        help=f"allow a label's matching precondition in addition to {ALLOWED_LABELS_VARIABLE} "
                             f"({', '.join(sorted(LABEL_PRECONDITIONS))})")
    parser.add_argument("--allow-tag", action="append", default=[], metavar="TAG",
                        help=f"allow a case-name tag's matching precondition ({', '.join(sorted(TAG_PRECONDITIONS))})")
    parser.add_argument("--self-test", action="store_true", help="run the matcher over embedded reports")
    args = parser.parse_args(argv)

    environment_labels = allowed_labels_from_environment(dict(os.environ))
    for option, values, known in (("--allow-tag", args.allow_tag, TAG_PRECONDITIONS),
                                  ("--allow-label", args.allow_label, LABEL_PRECONDITIONS),
                                  (ALLOWED_LABELS_VARIABLE, sorted(environment_labels), LABEL_PRECONDITIONS)):
        for value in values:
            if value.lower() not in known:
                print(f"ctest_check_skips: {option} has no precondition for {value!r}", file=sys.stderr)
                return EXIT_USAGE

    if args.self_test:
        return run_self_test()
    if not args.build_dir or not args.junit:
        parser.print_usage(sys.stderr)
        print("ctest_check_skips: pass --build-dir and --junit, or --self-test", file=sys.stderr)
        return EXIT_USAGE
    allowed_labels = environment_labels | set(args.allow_label)
    junits = [pathlib.Path(junit) for junit in args.junit]
    return run_check(pathlib.Path(args.build_dir), junits, allowed_labels, set(args.allow_tag), args.config)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
