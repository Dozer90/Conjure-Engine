#!/usr/bin/env python3
"""Self-test for tools/generate_agent_skills.py (04_editor.md D15, code sweep W5-SKILLS-AGENTS-A and -E).

Every case builds a fake repository in a temporary directory (a small protocol dump, an editor_options.cpp with a
HELP_TEXT, a SKILL.md with every generated region, and the files the reference rules read: an AGENTS.md, the other
code-lane skills and write-docs, an ARCHITECTURE.md with its section 10, two design notes, a CONVENTIONS.md, a
CMakePresets.json and two workflows, all of them keeping every rule) and runs the tool on it: generate and --check
end to end, the regions and commands.md following the dump, the type notation, the notes of nested and top-level
schemas, the Markdown escaping, the malformed inputs, schema keywords and marker lines it refuses without writing
anything, the three rules for the hand-written text of the editor skill and the seven reference rules. Files are
written as bytes so that the line ends are LF on every platform. Runs as the CTest entry `agents.skills_tool`;
standard library only.
"""

from __future__ import annotations

import contextlib
import copy
import io
import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import generate_agent_skills as tool  # noqa: E402  (the tools folder is put on the path just above)


def command(name: str, flags: list[str], args: dict | None = None, result: dict | None = None,
            summary: str = "Does one thing.") -> dict:
    return {"name": name, "summary": summary, "flags": flags, "owner": "editor",
            "args": args if args is not None else {"type": "object"},
            "result": result if result is not None else {"type": "object"}}


ENTITY_ARGS = {"type": "object", "properties": {"entity": {"type": "string", "description": "guid or path"}},
               "required": ["entity"]}

BASE_PROTOCOL = {
    "protocolVersion": 1,
    "commands": [
        command("asset.delete", ["mutates", "requires_project", "on_disk"]),
        command("editor.schema", ["read_only"]),
        command("entity.get", ["read_only", "requires_scene"], ENTITY_ARGS,
                {"type": "object", "properties": {"guid": {"type": "string"}}}),
        command("editor.layout.reset", ["requires_project"]),
        command("prefab.apply", ["mutates", "async", "sync_in_batch", "on_disk"], ENTITY_ARGS),
        command("project.info", ["read_only"]),
        command("view.screenshot", ["async", "not_in_batch"]),
    ],
    "events": ["selection.changed", "log", "play.state"],
    "errorCodes": ["INVALID_ARGS", "ENTITY_NOT_FOUND", "BUSY"],
    "schemaHash": "0123456789abcdef",
}

HELP_SOURCE = """namespace {
        constexpr std::string_view HELP_TEXT =
          "conjure_editor [options]\\n"
          "\\n"
          "  --project <dir>          open the project in <dir> (\\"project.json\\")\\n"
          "  --headless               no window; a continuation line follows\\n"
          "                           --not-a-flag on a continuation line\\n"
          "  --help                   print this text\\n"
          "\\n"
          "Exit codes: 0 ok.\\n";
}
"""
# HELP_SOURCE with one more flag, --export, that HAND_TEXT has no row for.
HELP_SOURCE_WITH_EXPORT = HELP_SOURCE.replace(
    '"  --help ','"  --export <dir>           export\\n"\n          "  --help ')


def begin(identifier: str) -> str:
    return f"<!-- BEGIN GENERATED {identifier} (python tools/generate_agent_skills.py) -->"


def end(identifier: str) -> str:
    return f"<!-- END GENERATED {identifier} -->"


def region(identifier: str, body: str = "") -> str:
    return begin(identifier) + "\n" + (body + "\n" if body else "") + end(identifier) + "\n"


HAND_TEXT = """# Drive the editor

Start it:

| Flag | Meaning |
|---|---|
| `--project <dir>` | the project |
| `--headless` | no window |

Flags: `mutates`, `requires_project`, `requires_scene`, `read_only`, `on_disk`, `async`, `sync_in_batch`,
`not_in_batch`. Ask `editor.schema {"command":"entity.get"}`; `entity.*` and `project.json` and
`transform.position.x` are fine, and so is the event `selection.changed`.

```bash
`entity.inside_a_fence` is code, not prose
```

"""


# The front matter skill_text puts before the hand-written text of the editor skill (reference rule 6).
SKILL_FRONT_MATTER = "---\nname: editor-ai-control\ndescription: Drive the editor.\n---\n\n"


def skill_text(hand: str = HAND_TEXT, regions: dict[str, str] | None = None) -> str:
    bodies = regions or {}
    return (SKILL_FRONT_MATTER + hand
            + "".join(region(identifier, bodies.get(identifier, "")) + "\n" for identifier in tool.REGIONS))


def skill_path(name: str) -> str:
    return f"{tool.SKILLS_DIRECTORY}/{name}/SKILL.md"


def lane_skill(name: str, references: str | None = None, heading: str = tool.DESIGN_REFERENCES) -> str:
    """A code-lane skill keeping every reference rule; references replaces the body of its Design references
    section and heading its heading line."""
    body = references if references is not None else (
        "- `docs/ARCHITECTURE.md` section 10 (where to find what)\n"
        "- `docs/design/08_testing.md` 7.4 (definition of done)\n")
    return (f"---\nname: {name}\ndescription: \"Does {name}.\"\n---\n\n# {name}\n\n## Steps\n\n"
            f"1. Configure with `CMakePresets.json` and the preset `linux-gcc-debug`.\n\n{heading}\n\n"
            + body)


FAKE_AGENTS = """# Agent guide

## 1. Where things are

| Need | Read |
|---|---|
| Build and test | `.claude/skills/build-and-test/SKILL.md` |
| Add a module | `.claude/skills/add-engine-module/SKILL.md` |
| Add a component | `.claude/skills/add-component/SKILL.md` |
| Review | `.claude/skills/code-review-checklist/SKILL.md` |
| Drive the editor | `.claude/skills/editor-ai-control/SKILL.md` |
| Write docs | `.claude/skills/write-docs/SKILL.md` |
| Which design note covers a topic | `docs/ARCHITECTURE.md` section 10 |

## 2. Rules

Presets: `linux-gcc-debug`, `macos-debug`; the folders `docs/design/` and `docs`; console rules in
`docs/CONVENTIONS.md` section 9.

```text
`docs/in_a_fence.md` and `08_testing.md` 9.9 are code
```
"""

FAKE_ARCHITECTURE = """# Architecture

## 9. Build and configuration matrix

## 10. Where to find what

| Topic | Document and section |
|---|---|
| Tests, definition of done | `design/08_testing.md` 7.4 |
| Command catalogue | `design/04_editor.md` 4.4 |
| Coding rules | `CONVENTIONS.md` |

## 11. Implementation wave plan

`design/16_documentation.md` is named after section 10.
"""

FAKE_TESTING = """# Testing

## 5. Doctest conventions

### 5.2 Required coverage

## 7. Benchmarks and CI

### 7.1 Benchmark scenarios

### 7.4 Definition of done

| Id | Decision |
|---|---|
| D8 | the feature_test sample |
| D9 | its replay |

```text
## 9.9 is in a fence
| D99 | in a fence |
```
"""

FAKE_EDITOR_NOTE = "# Editor\n\n## 4. Commands\n\n### 4.4 Catalogue\n\n| D15 | the editor-ai-control skill |\n"

FAKE_PRESETS = {
    "version": 6,
    "configurePresets": [{"name": "base", "hidden": True}, {"name": "linux-gcc-debug"}, {"name": "macos-debug"}],
    "buildPresets": [{"name": "linux-gcc-debug", "configurePreset": "linux-gcc-debug"}],
    "testPresets": [{"name": "linux-gcc-debug-nightly", "configurePreset": "linux-gcc-debug"}],
}

FAKE_CI = """name: CI
on:
  push:
jobs:
  build-test:
    name: ${{ matrix.name }}
    strategy:
      matrix:
        include:
          - name: windows-msvc-dev
            preset: windows-msvc-dev
            test-preset: windows-msvc-dev-nightly
    steps:
      - name: Build
        run: cmake --build --preset ${{ matrix.preset }}
"""

FAKE_NIGHTLY = """name: Nightly
jobs:
  linux-clang-tsan:
    steps:
      - run: cmake --preset linux-clang-sanitize
  golden-d3d12-warp:
    name: golden-d3d12-warp
"""

# Every file of the fake tree the reference rules read, keeping every rule.
REFERENCE_FILES = {
    tool.AGENTS: FAKE_AGENTS,
    tool.ARCHITECTURE: FAKE_ARCHITECTURE,
    f"{tool.DESIGN_DIRECTORY}/08_testing.md": FAKE_TESTING,
    f"{tool.DESIGN_DIRECTORY}/04_editor.md": FAKE_EDITOR_NOTE,
    f"{tool.DESIGN_DIRECTORY}/16_documentation.md": "# Documentation\n\n## 2. Two sets\n",
    "docs/CONVENTIONS.md": "# Conventions\n\n## 6. Tests\n\n## 9. Console portability\n",
    tool.PRESETS: json.dumps(FAKE_PRESETS, indent=4),
    f"{tool.WORKFLOWS}/ci.yml": FAKE_CI,
    f"{tool.WORKFLOWS}/nightly.yml": FAKE_NIGHTLY,
    skill_path("write-docs"): "---\nname: write-docs\ndescription: Write a page.\n---\n\n# Write docs\n",
    **{skill_path(name): lane_skill(name) for name in tool.DESIGN_REFERENCE_SKILLS},
}


def write(path: pathlib.Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode("utf-8"))


def run(arguments: list[str]) -> tuple[int, str]:
    """The tool's command line with its output captured: (exit code, stdout + stderr)."""
    output = io.StringIO()
    with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
        code = tool.main(arguments)
    return code, output.getvalue()


class FakeTree:
    """A temporary repository root holding the tool's inputs."""

    def __init__(self, root: pathlib.Path, protocol: dict | None = None, skill: str | None = None,
                 help_source: str = HELP_SOURCE) -> None:
        self.root = root
        self.write_protocol(protocol if protocol is not None else BASE_PROTOCOL)
        write(root / tool.OPTIONS_SOURCE, help_source)
        write(root / tool.SKILL, skill if skill is not None else skill_text())
        for path, text in REFERENCE_FILES.items():
            write(root / path, text)

    def write_protocol(self, protocol: dict) -> None:
        write(self.root / tool.PROTOCOL, json.dumps(protocol, indent=4))

    def write(self, relative: str, text: str) -> None:
        write(self.root / relative, text)

    def replace(self, relative: str, old: str, new: str) -> None:
        """Replaces the first old in a file of the tree; old must be there."""
        text = (self.root / relative).read_bytes().decode("utf-8")
        assert old in text, f"{old!r} is not in {relative}"
        write(self.root / relative, text.replace(old, new, 1))

    def skill(self) -> str:
        return (self.root / tool.SKILL).read_bytes().decode("utf-8")

    def commands(self) -> bytes | None:
        path = self.root / tool.COMMANDS
        return path.read_bytes() if path.is_file() else None

    def region_body(self, identifier: str) -> list[str]:
        lines = self.skill().split("\n")
        return lines[lines.index(begin(identifier)) + 1:lines.index(end(identifier))]

    def generate(self) -> tuple[int, str]:
        return run(["--root", str(self.root)])

    def check(self) -> tuple[int, str]:
        return run(["--check", "--root", str(self.root)])


class SkillsTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = pathlib.Path(self.temporary.name)

    def tree(self, **arguments) -> FakeTree:
        return FakeTree(self.root, **arguments)

    def assert_problem(self, problems: list[str], *fragments: str) -> None:
        self.assertTrue(any(all(fragment in problem for fragment in fragments) for problem in problems),
                        f"no problem names {fragments}: {problems}")


class GenerateAndCheckTests(SkillsTestCase):
    def test_generate_then_check_passes_and_output_is_idempotent_with_lf(self) -> None:
        fake = self.tree()
        self.assertEqual(fake.check()[0], 1, "check fails before anything is generated")
        code, output = fake.generate()
        self.assertEqual(code, 0, output)
        self.assertEqual(tool.check(self.root), [])
        self.assertEqual(fake.check(), (0, ""))
        skill = (self.root / tool.SKILL).read_bytes()
        commands = fake.commands()
        self.assertEqual(fake.generate()[0], 0)
        self.assertEqual((self.root / tool.SKILL).read_bytes(), skill, "a second run changes nothing")
        self.assertEqual(fake.commands(), commands, "a second run changes nothing")
        for name, data in (("SKILL.md", skill), ("commands.md", commands)):
            with self.subTest(file=name):
                self.assertNotIn(b"\r", data)
                self.assertTrue(data.endswith(b"\n"))
                for line in data.decode("utf-8").split("\n"):
                    if not line.startswith("|") and not line.startswith("<!--"):
                        self.assertLessEqual(len(line), tool.WRAP_COLUMNS, line)

    def test_commands_md_lists_every_command_with_flags_arguments_and_result(self) -> None:
        fake = self.tree()
        fake.generate()
        text = fake.commands().decode("utf-8")
        self.assertIn("- protocolVersion: `1`", text)
        self.assertIn("- schemaHash: `0123456789abcdef`", text)
        self.assertIn("- commands: 7", text)
        headings = [line for line in text.split("\n") if line.startswith("## ")]
        self.assertEqual(headings, [f"## `{entry['name']}`" for entry in BASE_PROTOCOL["commands"]])
        self.assertIn("## `entity.get`\n\nFlags: `read_only`, `requires_scene`\n\nDoes one thing.\n\nArguments:\n\n"
                      "| Argument | Type | Required | Notes |\n|---|---|---|---|\n"
                      "| `entity` | `string` | yes | guid or path |\n\nResult:\n\n- `guid`: `string`\n", text)
        self.assertIn("## `editor.layout.reset`\n\nFlags: `requires_project`\n\nDoes one thing.\n\nArguments:\n\n"
                      "(none)\n\nResult:\n\n(none)\n", text)

    def test_an_added_command_fails_naming_the_catalogue_region_and_commands_md(self) -> None:
        fake = self.tree()
        fake.generate()
        skill = fake.skill()
        commands = fake.commands()
        protocol = copy.deepcopy(BASE_PROTOCOL)
        protocol["commands"].append(command("physics.raycast", ["read_only"]))
        fake.write_protocol(protocol)
        problems = tool.check(self.root)
        self.assert_problem(problems, str(tool.SKILL), "'catalogue'")
        self.assert_problem(problems, str(tool.SKILL), "'read-only'")
        self.assert_problem(problems, str(tool.COMMANDS), "differs")
        code, output = fake.check()
        self.assertEqual(code, 1)
        for problem in problems:
            self.assertIn(problem, output)
        self.assertEqual(fake.skill(), skill, "--check writes nothing")
        self.assertEqual(fake.commands(), commands, "--check writes nothing")
        self.assertEqual(fake.generate()[0], 0)
        self.assertIn("| physics | `raycast` |", fake.skill())
        self.assertIn("## `physics.raycast`", fake.commands().decode("utf-8"))
        self.assertEqual(tool.check(self.root), [])

    def test_a_missing_or_hand_edited_commands_md_fails_the_check(self) -> None:
        fake = self.tree()
        fake.generate()
        path = self.root / tool.COMMANDS
        path.write_bytes(path.read_bytes().replace(b"Does one thing.", b"Does two things.", 1))
        self.assert_problem(tool.check(self.root), str(tool.COMMANDS), "edited by hand")
        path.unlink()
        self.assertIn(f"{tool.COMMANDS}: missing", tool.check(self.root))

    def test_crlf_line_ends_in_skill_md_fail_the_check_and_generate_writes_lf(self) -> None:
        fake = self.tree()
        fake.generate()
        path = self.root / tool.SKILL
        path.write_bytes(path.read_bytes().replace(b"\n", b"\r\n"))
        self.assert_problem(tool.check(self.root), str(tool.SKILL), "CRLF")
        self.assertEqual(fake.generate()[0], 0)
        self.assertNotIn(b"\r", path.read_bytes())
        self.assertEqual(tool.check(self.root), [])

    def test_a_missing_or_malformed_protocol_is_an_input_error(self) -> None:
        def document(**changes: object) -> bytes:
            return json.dumps({**BASE_PROTOCOL, **changes}).encode("utf-8")

        def one_command(**changes: object) -> bytes:
            entry = {**command("entity.get", []), **changes}
            return document(commands=[{key: value for key, value in entry.items() if value is not None}])

        def args(schema: object) -> bytes:
            return one_command(args=schema)

        cases = {
            "missing": (None, "missing"),
            "not UTF-8": (b"\xff{}", "not UTF-8"),
            "not JSON": (b"{", "not JSON"),
            "not an object": (b"[]", "the document is not an object"),
            "protocolVersion a boolean": (document(protocolVersion=True), "protocolVersion is not an integer"),
            "protocolVersion a string": (document(protocolVersion="1"), "protocolVersion is not an integer"),
            "no schemaHash": (json.dumps({key: value for key, value in BASE_PROTOCOL.items()
                                          if key != "schemaHash"}).encode("utf-8"), "schemaHash is not a string"),
            "events not strings": (document(events=["log", 1]), "events is not a list of strings"),
            "errorCodes not a list": (document(errorCodes="BUSY"), "errorCodes is not a list of strings"),
            "no commands": (document(commands=[]), "commands is not a non-empty list"),
            "a command not an object": (document(commands=["entity.get"]), "/commands/0 is not an object"),
            "duplicate command": (document(commands=BASE_PROTOCOL["commands"] + BASE_PROTOCOL["commands"][:1]),
                                  "command asset.delete is listed twice"),
            "undotted name": (document(commands=[command("schema", [])]), "/commands/0/name is not a dotted command"),
            "summary not a string": (one_command(summary=3), "command entity.get: summary is not a string"),
            "flags not strings": (one_command(flags=["read_only", 2]), "command entity.get: flags is not a list"),
            "args missing": (one_command(args=None), "command entity.get: args is missing"),
            "result missing": (one_command(result=None), "command entity.get: result is missing"),
            "a schema not an object": (args({"type": "object", "properties": {"a": "string"}}),
                                       "/commands/0/args/properties/a is not a schema object"),
            "items not an object": (args({"type": "array", "items": "string"}),
                                    "/commands/0/args/items is not a schema object"),
            "type a number": (args({"type": 3}), "/commands/0/args/type is neither a type name nor a non-empty list"),
            "type an empty list": (args({"type": []}), "/commands/0/args/type is neither a type name"),
            "unknown type": (args({"type": "date"}), "/commands/0/args/type names the unknown type 'date'"),
            "properties not an object": (args({"type": "object", "properties": []}),
                                         "/commands/0/args/properties is not an object"),
            "required not a list": (args({"type": "object", "properties": {"a": {}}, "required": "a"}),
                                    "/commands/0/args/required is not a list of names"),
            "required names no property": (args({"type": "object", "required": ["entity"]}),
                                           "/commands/0/args/required names 'entity', which is not a property"),
            "additionalProperties a string": (
                args({"type": "object", "additionalProperties": "yes"}),
                "/commands/0/args/additionalProperties is neither a boolean nor a schema"),
            "empty enum": (args({"type": "string", "enum": []}), "/commands/0/args/enum is not a non-empty list"),
            "description not a string": (args({"description": 5}), "/commands/0/args/description is not a string"),
            "minimum a boolean": (args({"type": "number", "minimum": True}),
                                  "/commands/0/args/minimum is not a number"),
            "maxItems a string": (args({"type": "array", "maxItems": "3"}),
                                  "/commands/0/args/maxItems is not a number"),
        }
        for label, (data, fragment) in cases.items():
            with self.subTest(case=label):
                fake = self.tree()
                path = self.root / tool.PROTOCOL
                if data is None:
                    path.unlink()
                else:
                    path.write_bytes(data)
                skill = fake.skill()
                for arguments in (["--root", str(self.root)], ["--check", "--root", str(self.root)]):
                    code, output = run(arguments)
                    self.assertEqual(code, 2, output)
                    self.assertIn(f"{tool.PROTOCOL}:", output)
                    self.assertIn(fragment, output)
                self.assertEqual(fake.skill(), skill)
                self.assertIsNone(fake.commands())


class RegionTests(SkillsTestCase):
    def test_catalogue_groups_and_count_follow_the_json(self) -> None:
        catalogue = tool.render_regions(BASE_PROTOCOL)["catalogue"]
        self.assertEqual(catalogue, [
            "## 5. Catalogue (7 commands)",
            "",
            "| Group | Commands |",
            "|---|---|",
            "| asset | `delete` |",
            "| editor | `schema`, `layout.reset` |",
            "| entity | `get` |",
            "| prefab | `apply` |",
            "| project | `info` |",
            "| view | `screenshot` |",
        ])

    def test_flag_regions_events_and_error_codes_follow_the_json(self) -> None:
        regions = tool.render_regions(BASE_PROTOCOL)
        self.assertEqual(regions["read-only"], ["`editor.schema`, `entity.get`, `project.info`"])
        self.assertEqual(regions["async"], ["- `async`: `prefab.apply`, `view.screenshot`",
                                            "- `sync_in_batch`: `prefab.apply`"])
        self.assertEqual(regions["on-disk"], ["`asset.delete`, `prefab.apply`"])
        self.assertEqual(regions["events"], ["`selection.changed`, `log`, `play.state`"])
        self.assertEqual(regions["error-codes"], ["`INVALID_ARGS`, `ENTITY_NOT_FOUND`, `BUSY`"])

    def test_a_flag_nobody_carries_renders_none(self) -> None:
        protocol = copy.deepcopy(BASE_PROTOCOL)
        for entry in protocol["commands"]:
            entry["flags"] = [flag for flag in entry["flags"] if flag not in ("sync_in_batch", "on_disk")]
        regions = tool.render_regions(protocol)
        self.assertEqual(regions["on-disk"], ["(none)"])
        self.assertEqual(regions["async"][-1], "- `sync_in_batch`: (none)")

    def test_long_lists_wrap_at_116_columns_in_schema_order(self) -> None:
        protocol = copy.deepcopy(BASE_PROTOCOL)
        names = [f"entity.long_command_name_{index:02d}" for index in range(40)]
        protocol["commands"] = [command(name, ["read_only", "async"]) for name in names]
        regions = tool.render_regions(protocol)
        self.assertEqual(regions["async"][-1], "- `sync_in_batch`: (none)")
        lists = {"read-only": regions["read-only"], "async": regions["async"][:-1]}
        for identifier, lines in lists.items():
            with self.subTest(region=identifier):
                self.assertGreater(len(lines), 1)
                for line in lines:
                    self.assertLessEqual(len(line), tool.WRAP_COLUMNS, line)
                listed = " ".join(lines).replace("- `async`:", "").replace(",", " ").split()
                self.assertEqual(listed, [f"`{name}`" for name in names])
        for line in lists["async"][1:]:
            self.assertTrue(line.startswith("  `"), f"continuation lines are indented under the bullet: {line}")

    def test_wrapping_never_starts_a_line_with_markdown_markup(self) -> None:
        for marker in ("-", "+", "*", ">", "|", "#", "##", "1.", "2)", "10."):
            words = ["word"] * 10 + [marker] + ["tail"] * 3
            for width in range(12, 70):
                with self.subTest(marker=marker, width=width):
                    lines = tool.wrap_words(words, width)
                    self.assertEqual(" ".join(lines).split(), words, "no word is lost or reordered")
                    for line in lines[1:]:
                        self.assertNotEqual(line.split()[0], marker, line)

    def test_a_marker_after_a_word_alone_on_its_line_starts_the_next_line(self) -> None:
        # The word before the marker is not carried along when it would leave its line empty.
        for marker in ("-", "#", "1."):
            with self.subTest(marker=marker):
                self.assertEqual(tool.wrap_words(["a" * 20, marker, "tail"], 20), ["a" * 20, f"{marker} tail"])

    def test_text_outside_the_markers_is_preserved(self) -> None:
        hand = "# Title  \n\nUnicode: éè and trailing spaces   \n" + HAND_TEXT.split("\n", 1)[1]
        stale = {"catalogue": "## 5. Catalogue (1 commands)\nold row", "events": "`log`"}
        fake = self.tree(skill=skill_text(hand, stale) + "Tail text.\n")
        self.assertEqual(fake.generate()[0], 0)
        expected = skill_text(hand, {identifier: "\n".join(lines) for identifier, lines
                                     in tool.render_regions(BASE_PROTOCOL).items()}) + "Tail text.\n"
        self.assertEqual(fake.skill(), expected)
        self.assertEqual(fake.region_body("catalogue")[0], "## 5. Catalogue (7 commands)")


class MarkerTests(SkillsTestCase):
    def test_marker_errors_write_nothing(self) -> None:
        good = skill_text()
        cases = {
            "missing": (good.replace(region("events"), ""), "'events' is missing"),
            "duplicate": (good + region("events"), "'events' appears twice"),
            "unknown": (good + region("extras"), "unknown generated region 'extras'"),
            "BEGIN without END": (good.replace(end("events") + "\n", ""), "'events' has no END marker"),
            "END without BEGIN": (good + end("async") + "\n", "END of 'async' without its BEGIN"),
            "nested BEGIN": (good.replace(begin("events"), begin("events") + "\n" + begin("async")),
                             "BEGIN of 'async' inside the open region 'events'"),
            "malformed": (good.replace(begin("events"), "<!-- BEGIN GENERATED events -->"),
                          "malformed marker line"),
            "indented": (good.replace(end("events"), "  " + end("events")), "malformed marker line"),
        }
        for label, (text, fragment) in cases.items():
            with self.subTest(case=label):
                fake = self.tree(skill=text)
                code, output = fake.generate()
                self.assertEqual(code, 2, output)
                self.assertIn(fragment, output)
                self.assertIn(str(tool.SKILL), output)
                self.assertEqual(fake.skill(), text, "a marker error writes nothing")
                self.assertIsNone(fake.commands(), "a marker error writes nothing")
                problems = tool.check(self.root)
                self.assert_problem(problems, fragment)
                self.assertEqual(fake.check()[0], 1)
                (self.root / tool.SKILL).unlink()


class SchemaTests(SkillsTestCase):
    def test_an_unknown_keyword_fails_with_its_pointer(self) -> None:
        cases = {
            "property": ({"type": "object", "properties": {"entity": {"type": "string", "pattern": "^a"}}},
                         "'pattern' at /commands/1/args/properties/entity/pattern"),
            "array items": ({"type": "object", "properties": {"guids": {"type": "array", "items": {
                "type": "string", "format": "uuid"}}}}, "'format' at /commands/1/args/properties/guids/items/format"),
            "escaped name": ({"type": "object", "properties": {"a/b~c": {"oneOf": []}}},
                             "'oneOf' at /commands/1/args/properties/a~1b~0c/oneOf"),
            "top level": ({"type": "object", "$schema": "x"}, "'$schema' at /commands/1/args/$schema"),
        }
        for label, (args, fragment) in cases.items():
            with self.subTest(case=label):
                protocol = copy.deepcopy(BASE_PROTOCOL)
                protocol["commands"][1]["args"] = args
                fake = self.tree(protocol=protocol)
                skill = fake.skill()
                code, output = fake.generate()
                self.assertEqual(code, 2, output)
                self.assertIn("command editor.schema", output)
                self.assertIn(fragment, output)
                self.assertEqual(fake.skill(), skill)
                self.assertIsNone(fake.commands())
                self.assertEqual(fake.check()[0], 2)

    def test_type_rendering(self) -> None:
        cases = {
            "plain": ({"type": "string"}, "string"),
            "type list": ({"type": ["string", "null"]}, "string | null"),
            "enum": ({"type": "string", "enum": ["lit", "ambient_occlusion"]}, '"lit" | "ambient_occlusion"'),
            "numeric enum": ({"type": "integer", "enum": [1, 2]}, "1 | 2"),
            "missing type": ({}, "any"),
            "array": ({"type": "array", "items": {"type": "number"}}, "array<number>"),
            "array without items": ({"type": "array"}, "array<any>"),
            "nested array": ({"type": "array", "items": {"type": "array", "items": {"type": "integer"}}},
                             "array<array<integer>>"),
            "map of any": ({"type": "object", "additionalProperties": True}, "map<string,any>"),
            "map of a type": ({"type": "object", "additionalProperties": {"type": "integer"}}, "map<string,integer>"),
            "nullable map": ({"type": ["object", "null"], "additionalProperties": True}, "map<string,any> | null"),
            "closed object": ({"type": "object", "additionalProperties": False}, "object"),
            "object with properties": ({"type": "object", "properties": {"a": {}}, "additionalProperties": True},
                                       "object"),
        }
        for label, (node, expected) in cases.items():
            with self.subTest(case=label):
                self.assertEqual(tool.render_type(node), expected)

    def test_bounds_and_descriptions_become_notes(self) -> None:
        cases = {
            "range": ({"type": "number", "minimum": 0, "maximum": 1}, ["minimum 0", "maximum 1"]),
            "fraction": ({"type": "number", "minimum": 0.5}, ["minimum 0.5"]),
            "item range": ({"type": "array", "minItems": 3, "maxItems": 4}, ["3 to 4 items"]),
            "exact items": ({"type": "array", "minItems": 3, "maxItems": 3}, ["exactly 3 items"]),
            "at least": ({"type": "array", "minItems": 1}, ["at least 1 items"]),
            "at most": ({"type": "array", "maxItems": 2}, ["at most 2 items"]),
            "description first": ({"type": "integer", "description": "a  count\nof frames", "minimum": 1},
                                  ["a count of frames", "minimum 1"]),
            "default true": ({"type": "boolean", "description": "with the UI", "default": True},
                             ["with the UI", "default `true`"]),
            "default false": ({"type": "boolean", "default": False}, ["default `false`"]),
            "default before bounds": ({"type": "integer", "default": 0, "minimum": 0}, ["default `0`", "minimum 0"]),
            "other keys": ({"type": "object", "properties": {"a": {}}, "additionalProperties": {"type": "string"}},
                           ["other keys: `string`"]),
            "none": ({"type": "string"}, []),
        }
        for label, (node, expected) in cases.items():
            with self.subTest(case=label):
                self.assertEqual(tool.notes_of(node), expected)

    def test_arguments_flatten_nested_properties_and_escape_pipes(self) -> None:
        args = {
            "type": "object",
            "properties": {
                "textures": {"type": "object", "properties": {"albedo": {"type": "string"}},
                             "required": ["albedo"]},
                "commands": {"type": "array", "items": {"type": "object", "properties": {
                    "cmd": {"type": "string"}, "args": {"type": "object", "additionalProperties": True}},
                    "required": ["cmd"]}},
                "grid": {"type": "array", "items": {"type": "array", "items": {
                    "type": "object", "properties": {"cell": {"type": "integer"}}}}},
                "mode": {"type": ["string", "null"], "description": "a | b"},
            },
            "required": ["commands"],
        }
        self.assertEqual(tool.render_arguments(args), [
            "| Argument | Type | Required | Notes |",
            "|---|---|---|---|",
            "| `textures` | `object` | no | |",
            "| `textures.albedo` | `string` | yes | |",
            "| `commands` | `array<object>` | yes | |",
            "| `commands[].cmd` | `string` | yes | |",
            "| `commands[].args` | `map<string,any>` | no | |",
            "| `grid` | `array<array<object>>` | no | |",
            "| `grid[][].cell` | `integer` | no | |",
            "| `mode` | `string \\| null` | no | a \\| b |",
        ])

    def test_nested_schemas_add_their_notes_and_rows(self) -> None:
        # The notes of array elements and map values, which a row's own notes_of does not hold.
        args = {
            "type": "object",
            "properties": {
                "entities": {"type": "array", "description": "the targets", "minItems": 1,
                             "items": {"type": "string", "description": "guid or hierarchy path"}},
                "weights": {"type": "array", "items": {"type": "number", "minimum": 0}},
                "grid": {"type": "array", "items": {"type": "array", "minItems": 2, "maxItems": 2,
                                                    "items": {"type": "integer", "description": "a cell"}}},
                "layers": {"type": "object", "additionalProperties": {
                    "type": "object", "description": "one layer", "properties": {"x": {"type": "number"}},
                    "required": ["x"]}},
                "tags": {"type": "object", "properties": {"name": {"type": "string"}},
                         "additionalProperties": {"type": "string", "description": "a tag"}},
                "commands": {"type": "array", "items": {"type": "object", "description": "a request",
                                                        "properties": {"cmd": {"type": "string"}},
                                                        "additionalProperties": True}},
            },
        }
        self.assertEqual(tool.render_arguments(args), [
            "| Argument | Type | Required | Notes |",
            "|---|---|---|---|",
            "| `entities` | `array<string>` | no | the targets; at least 1 items; "
            "`entities[]`: guid or hierarchy path |",
            "| `weights` | `array<number>` | no | `weights[]`: minimum 0 |",
            "| `grid` | `array<array<integer>>` | no | `grid[]`: exactly 2 items; `grid[][]`: a cell |",
            "| `layers` | `map<string,object>` | no | `layers.<key>`: one layer |",
            "| `layers.<key>.x` | `number` | yes | |",
            "| `tags` | `object` | no | other keys: `string`; `tags.<key>`: a tag |",
            "| `tags.name` | `string` | no | |",
            "| `commands` | `array<object>` | no | `commands[]`: a request; `commands[]`: other keys: `any` |",
            "| `commands[].cmd` | `string` | no | |",
        ])

    def test_the_top_level_notes_come_before_the_table_or_list(self) -> None:
        cases = {
            "described result": (
                {"type": "object", "description": "the session clocks",
                 "properties": {"state": {"type": "string"}}},
                ["Notes: the session clocks", "", "- `state`: `string`"]),
            "open result": (
                {"type": "object", "properties": {"path": {"type": "string"}}, "additionalProperties": True},
                ["Notes: other keys: `any`", "", "- `path`: `string`"]),
            "map of records": (
                {"type": "object",
                 "additionalProperties": {"type": "object", "properties": {"ms": {"type": "number"}}}},
                ["Notes: type `map<string,object>`", "", "- `<key>.ms`: `number`"]),
            "array of records": (
                {"type": "array", "items": {"type": "object", "description": "a hit",
                                            "properties": {"guid": {"type": "string"}}}},
                ["Notes: type `array<object>`; `[]`: a hit", "", "- `[].guid`: `string`"]),
        }
        for label, (node, expected) in cases.items():
            with self.subTest(case=label):
                self.assertEqual(tool.render_result(node), expected)
                arguments = tool.render_arguments(node)
                self.assertEqual(arguments[:2], expected[:2])
                self.assertEqual(arguments[2], "| Argument | Type | Required | Notes |")

    def test_schema_text_is_escaped_for_markdown(self) -> None:
        protocol = copy.deepcopy(BASE_PROTOCOL)
        protocol["commands"][1]["summary"] = "Creates <project>/scripts/<Name>.cs; `<kept>` in code; a*b*c \\ end."
        protocol["commands"][1]["args"] = {"type": "object", "properties": {
            "dir": {"type": "string", "description": "every <directory>/*/module.json"}}}
        fake = self.tree(protocol=protocol)
        fake.generate()
        text = fake.commands().decode("utf-8")
        self.assertIn("Creates \\<project>/scripts/\\<Name>.cs; `<kept>` in code; a\\*b\\*c \\\\ end.", text)
        self.assertIn("| `dir` | `string` | no | every \\<directory>/\\*/module.json |", text)
        self.assertEqual(tool.escape_prose("0 < fov, `a<b`"), "0 \\< fov, `a<b`")

    def test_a_schema_without_properties_renders_none(self) -> None:
        cases = {
            "plain object": ({"type": "object"}, "(none)"),
            "closed object": ({"type": "object", "additionalProperties": False}, "(none)"),
            "open object": ({"type": "object", "additionalProperties": True}, "(none listed: type `map<string,any>`)"),
            "described": ({"type": "object", "description": "what is left"}, "(none listed: what is left)"),
            "list of names": ({"type": "array", "items": {"type": "string", "description": "a name"}},
                              "(none listed: type `array<string>`; `[]`: a name)"),
        }
        for label, (node, expected) in cases.items():
            with self.subTest(case=label):
                self.assertEqual(tool.render_arguments(node), [expected])
                self.assertEqual(tool.render_result(node), [expected])

    def test_result_list_wraps_long_notes_under_the_bullet(self) -> None:
        result = {"type": "object", "properties": {
            "renderer": {"type": "object", "description": "counter " * 40},
            "gpuMs": {"type": ["number", "null"]}}}
        lines = tool.render_result(result)
        self.assertTrue(lines[0].startswith("- `renderer`: `object`; counter"))
        self.assertGreater(len(lines), 2)
        for line in lines[1:-1]:
            self.assertTrue(line.startswith("  counter"), line)
        self.assertEqual(lines[-1], "- `gpuMs`: `number | null`")
        for line in lines:
            self.assertLessEqual(len(line), tool.WRAP_COLUMNS)


class HandWrittenTextTests(SkillsTestCase):
    def generated_tree(self, hand: str = HAND_TEXT, help_source: str = HELP_SOURCE) -> FakeTree:
        fake = self.tree(skill=skill_text(hand), help_source=help_source)
        fake.generate()
        return fake

    def test_the_fake_tree_keeps_every_rule(self) -> None:
        self.generated_tree()
        self.assertEqual(tool.check(self.root), [])

    def test_a_span_naming_no_command_fails_and_the_exempt_spans_pass(self) -> None:
        cases = {
            "unknown command": ("`entity.nope`", ["`entity.nope` names no command or event"]),
            "unknown with arguments": ('`entity.nope {"x":1}`', ["`entity.nope` names no command or event"]),
            "unknown subgroup": ("`editor.theme.nope`", ["`editor.theme.nope` names no command or event"]),
            "event": ("`play.state` and `selection.changed`", []),
            "command with arguments": ('`entity.get {"entity":"a"}`', []),
            "group wildcard": ("`entity.*` and `editor.*`", []),
            "file names": ("`project.json`, `entity.ndjson`, `view.md`, `view.png`, `view.jxl`, `entity.cs`, "
                           "`entity.csproj`, `editor.log`", []),
            "not a group": ("`transform.position.x` and `renderer.viewsSkipped`", []),
            "not lower-case dotted": ("`script.scripts[0].fields.mine` and `INVALID_ARGS`", []),
        }
        for label, (span, expected) in cases.items():
            with self.subTest(case=label):
                fake = self.generated_tree(HAND_TEXT + "Prose: " + span + ".\n\n")
                problems = tool.check(self.root)
                self.assertEqual(len(problems), len(expected), problems)
                for fragment in expected:
                    line = SKILL_FRONT_MATTER.count("\n") + HAND_TEXT.count("\n") + 1
                    self.assert_problem(problems, f"{tool.SKILL}:{line}:", fragment)
                self.assertEqual(fake.check()[0], 1 if expected else 0)
                (self.root / tool.SKILL).unlink()

    def test_spans_in_fences_and_generated_regions_are_not_checked(self) -> None:
        fake = self.generated_tree()
        self.assertIn("`entity.inside_a_fence`", fake.skill())
        path = self.root / tool.SKILL
        text = fake.skill().replace(end("events"), "`entity.stale_region`\n" + end("events"))
        path.write_bytes(text.encode("utf-8"))
        problems = tool.check(self.root)
        self.assertEqual(problems, [f"{tool.SKILL}: the generated region 'events' differs from {tool.PROTOCOL}"])

    def test_a_span_spanning_two_lines_is_read_whole(self) -> None:
        self.generated_tree(HAND_TEXT + "A `entity.nope\n  {source}` span.\n\n")
        self.assert_problem(tool.check(self.root), "`entity.nope`")

    def test_an_unbackticked_flag_fails(self) -> None:
        for flag in ("sync_in_batch", "read_only"):
            with self.subTest(flag=flag):
                self.generated_tree(HAND_TEXT.replace(f"`{flag}`", flag))
                problems = tool.check(self.root)
                self.assertEqual(problems, [f"{tool.SKILL}: the command flag `{flag}` of editor.schema is not "
                                            f"explained (no backticked `{flag}`)"])
                (self.root / tool.SKILL).unlink()

    def test_a_flag_named_only_inside_a_generated_region_fails(self) -> None:
        self.generated_tree(HAND_TEXT.replace("`async`", "async"))
        self.assertIn("- `async`: `prefab.apply`, `view.screenshot`", (self.root / tool.SKILL).read_text("utf-8"))
        self.assert_problem(tool.check(self.root), "the command flag `async`")

    def test_help_text_and_start_table_mismatches_fail_both_ways(self) -> None:
        later_table = ("\nEngine options:\n\n| Option | Meaning |\n|---|---|\n"
                       "| `--software-adapter` | a software device |\n| `--headless` | named again |\n\n")
        cases = {
            "row missing": (HAND_TEXT.replace("| `--headless` | no window |\n", ""), HELP_SOURCE,
                            ["`--headless` is in the HELP_TEXT"]),
            "flag missing from HELP_TEXT": (HAND_TEXT, HELP_SOURCE_WITH_EXPORT, ["`--export` is in the HELP_TEXT"]),
            "a later table is not the start table": (HAND_TEXT + later_table, HELP_SOURCE, []),
            "a later table does not stand in for a missing row": (
                HAND_TEXT.replace("| `--headless` | no window |\n", "") + later_table, HELP_SOURCE,
                ["`--headless` is in the HELP_TEXT"]),
            "row for an unknown flag": (HAND_TEXT.replace("| `--headless` | no window |",
                                                          "| `--headless` | no window |\n| `--bogus` | ? |"),
                                        HELP_SOURCE, ["row for `--bogus`"]),
            "a --help row is not wanted": (HAND_TEXT.replace("| `--headless` | no window |",
                                                             "| `--headless` | no window |\n| `--help` | ? |"),
                                           HELP_SOURCE, ["row for `--help`"]),
            "a second row": (HAND_TEXT.replace("| `--headless` | no window |",
                                               "| `--headless` | no window |\n| `--headless` | again |"),
                             HELP_SOURCE, ["a second row for `--headless`"]),
            "no rows": (HAND_TEXT.replace("| `--project <dir>` | the project |\n", "").replace(
                "| `--headless` | no window |\n", ""), HELP_SOURCE, ["the start table has no flag row"]),
            "no HELP_TEXT flags": (HAND_TEXT, HELP_SOURCE.replace('"  --', '"--'), ["HELP_TEXT lists no flag"]),
        }
        for label, (hand, help_source, fragments) in cases.items():
            with self.subTest(case=label):
                self.generated_tree(hand, help_source)
                problems = tool.check(self.root)
                self.assertEqual(len(problems), len(fragments), problems)
                for fragment in fragments:
                    self.assert_problem(problems, fragment)
                (self.root / tool.SKILL).unlink()

    def test_help_text_parsing_reads_flag_lines_only_and_drops_help(self) -> None:
        self.tree()
        self.assertEqual(tool.help_flags(self.root), ["--project", "--headless"])

    def test_a_source_without_help_text_is_an_input_error(self) -> None:
        cases = {
            "no HELP_TEXT": "namespace {}\n",
            "unknown escape": HELP_SOURCE.replace("no window;", "no \\x41 window;"),
        }
        for label, source in cases.items():
            with self.subTest(case=label):
                fake = self.tree(help_source=source)
                code, output = fake.check()
                self.assertEqual(code, 2, output)
                self.assertIn(str(tool.OPTIONS_SOURCE), output)
                (self.root / tool.SKILL).unlink()

    def test_regression_code_sweep_W5_SKILLS_AGENTS_A_a_hand_kept_catalogue_and_flag_table_fail(self) -> None:
        # The defect: SKILL.md kept its catalogue (120 commands, no render.resolved_settings or view.debug_view) and
        # its flag table (no --export) by hand, and nothing noticed when the editor grew.
        old = HAND_TEXT + "## 5. Catalogue (6 commands)\n\n| Group | Commands |\n|---|---|\n| view | `screenshot` |\n"
        fake = self.tree(skill=old, help_source=HELP_SOURCE_WITH_EXPORT)
        problems = tool.check(self.root)
        self.assert_problem(problems, str(tool.SKILL), "'catalogue' is missing")
        self.assert_problem(problems, str(tool.COMMANDS), "missing")
        self.assert_problem(problems, "`--export` is in the HELP_TEXT")
        self.assertEqual(fake.check()[0], 1)

    def test_generate_writes_and_still_reports_a_broken_rule(self) -> None:
        fake = self.tree(skill=skill_text(HAND_TEXT + "`entity.nope`\n"))
        code, output = fake.generate()
        self.assertEqual(code, 1)
        self.assertIn("`entity.nope` names no command or event", output)
        self.assertIsNotNone(fake.commands())
        self.assertEqual(fake.region_body("read-only"), ["`editor.schema`, `entity.get`, `project.info`"])


class ReferenceRuleTests(SkillsTestCase):
    """The reference rules over AGENTS.md and the code-lane skills (code sweep W5-SKILLS-AGENTS-E)."""

    def setUp(self) -> None:
        super().setUp()
        self.fake = self.tree()
        self.assertEqual(self.fake.generate()[0], 0)

    def findings(self, relative: str, text: str) -> list[str]:
        """The reference findings once text is appended to a file of the fake tree, which is put back after."""
        path = self.root / relative
        original = path.read_bytes()
        path.write_bytes(original + text.encode("utf-8"))
        try:
            return tool.check_references(self.root)
        finally:
            path.write_bytes(original)

    def assert_cases(self, relative: str, cases: dict[str, tuple[str, list[str]]]) -> None:
        """Appends each case's text as a new line of relative and expects exactly its findings, each named by
        fragments; every finding points at the appended line with 'reference rule <n>:'."""
        line = (self.root / relative).read_bytes().decode("utf-8").count("\n") + 1
        for label, (text, fragments) in cases.items():
            with self.subTest(case=label):
                problems = self.findings(relative, text + "\n")
                self.assertEqual(len(problems), len(fragments), problems)
                for fragment in fragments:
                    self.assert_problem(problems, f"{relative}:{line}: reference rule ", fragment)

    def test_the_fake_tree_keeps_every_reference_rule(self) -> None:
        self.assertEqual(tool.check_references(self.root), [])
        self.assertEqual(self.fake.check(), (0, ""))

    def test_rule_1_a_missing_path_fails_and_placeholders_and_build_are_skipped(self) -> None:
        self.assert_cases(tool.AGENTS, {
            "missing file": ("`docs/nope.md`", ["rule 1: `docs/nope.md` does not exist"]),
            "missing folder": ("`docs/nope/`", ["rule 1: `docs/nope/` does not exist"]),
            "top-level files pass, a missing note fails": (
                "`AGENTS.md` and `CMakePresets.json` but `docs/design/99_none.md`",
                ["rule 1: `docs/design/99_none.md` does not exist"]),
            "existing file and folder": ("`docs/design/08_testing.md`, `docs/design/`, `docs/design` and `.github`",
                                         []),
            "placeholders": ("`docs/<module>/x.md`, `docs/design/*.md`, `docs/{a,b}`, `docs/$NAME`", []),
            "a space": ("`docs/nope.md --flag` and `python docs/nope.py`", []),
            "build output": ("`build/lane_1/bin/x.exe` and `build/`", []),
            "no top-level entry": ("`samples/nope/x.json`, `nope.md` and `--preset`", []),
            "dot segments": ("`docs/./design`, `docs/../AGENTS.md`, `docs//design/` and `docs/design/../design/`",
                             []),
            "dot segments to a missing path": ("`docs/../nope.md`", ["rule 1: `docs/../nope.md` does not exist"]),
            "out of the repository or into build": ("`docs/../../x.md`, `docs/..` and `docs/../build/x.exe`", []),
        })

    def test_rule_1_a_path_in_another_case_fails_on_every_platform(self) -> None:
        # Segments are compared with the directory listing, so a case-insensitive volume (Windows, macOS) reports
        # what a case-sensitive one (Linux) would. The first segment of a span holding a '/' or a '.' is matched
        # with the top-level entries in any case, so it is checked and fails; a bare word (a CMake keyword such as
        # ENGINE) is checked only when spelled exactly.
        self.assert_cases(tool.AGENTS, {
            "segment in another case": ("`docs/DESIGN/08_testing.md`", ["`docs/DESIGN/08_testing.md` does not exist"]),
            "file in another case": ("`docs/design/08_Testing.md`", ["`docs/design/08_Testing.md` does not exist"]),
            "first segment in another case": ("`Docs/design/08_testing.md`",
                                              ["`Docs/design/08_testing.md` does not exist"]),
            "top-level file in another case": ("`agents.md` and `Docs/`", ["`agents.md` does not exist",
                                                                         "`Docs/` does not exist"]),
            "a bare word in another case is no path": ("`DOCS`, `Docs` and `Tools`", []),
        })

    def test_rule_1_a_trailing_slash_needs_a_directory(self) -> None:
        self.assert_cases(tool.AGENTS, {
            "file with a slash": ("`docs/ARCHITECTURE.md/`",
                                  ["rule 1: `docs/ARCHITECTURE.md/` is a file; the trailing / names a directory"]),
            "directory with a slash": ("`docs/design/`", []),
        })

    def test_rule_2_a_redirect_stub_fails_naming_its_target(self) -> None:
        self.fake.write("docs/handbook/ci.md", "---\nredirect_to: development/continuous-integration.md\n"
                                               "search: {exclude: true}\n---\n\n# CI\n")
        self.fake.write(f"{tool.DESIGN_DIRECTORY}/03_old.md", "---\nredirect_to: \"../design/04_editor.md\"\n---\n"
                                                              "\n## 2. Old\n")
        self.fake.write("docs/handbook/page.md", "# A page\n\nredirect_to: in the text is not front matter\n")
        self.assert_cases(skill_path("build-and-test"), {
            "path span": ("`docs/handbook/ci.md`", ["rule 2: `docs/handbook/ci.md` moved: use "
                                                    "docs/handbook/development/continuous-integration.md"]),
            "section reference": ("design/03_old.md 2", ["rule 2: `03_old.md` moved: use docs/design/04_editor.md"]),
            "both": ("`docs/design/03_old.md` 2", ["rule 2: `docs/design/03_old.md` moved: use docs/design/",
                                                  "rule 2: `03_old.md` moved: use docs/design/04_editor.md"]),
            "a page that is no stub": ("`docs/handbook/page.md`", []),
        })

    def test_rule_3_a_section_needs_its_heading(self) -> None:
        self.assert_cases(skill_path("add-component"), {
            "section": ("`docs/design/08_testing.md` 7.4", []),
            "missing section": ("`docs/design/08_testing.md` 7.9", ["rule 3: 08_testing.md 7.9: docs/design/"
                                                                      "08_testing.md has no heading '## 7.9'"]),
            "short path": ("`design/08_testing.md` 7.9 and 08_testing.md 7.9", ["7.9", "7.9"]),
            "the word section": ("`docs/ARCHITECTURE.md` section 9 and `docs/CONVENTIONS.md` section 9", []),
            "a missing section by word": ("`docs/CONVENTIONS.md` section 99", ["CONVENTIONS.md 99"]),
            "range": ("`docs/design/08_testing.md` 7.1-7.4", []),
            "range end missing": ("`docs/design/08_testing.md` 7.1-7.9", ["08_testing.md 7.9"]),
            "range start missing": ("`docs/design/08_testing.md` 6.9-7.4", ["08_testing.md 6.9"]),
            "en dash range": ("`docs/design/08_testing.md` 7.1\u20137.9", ["08_testing.md 7.9"]),
            "list": ("`docs/design/08_testing.md` 5.2 (coverage, 9.8 in an aside), 7.1 and 7.9, section 7 and 9/7.4",
                     ["08_testing.md 7.9:", "08_testing.md 9:"]),
            "a subsection does not stand for its section": ("`docs/design/04_editor.md` 4.4, 4 and 3",
                                                             ["04_editor.md 3"]),
            "the list ends at prose": ("`docs/design/08_testing.md` 7.4 and the gates of section 99", []),
            "a fenced heading does not count": ("`docs/design/08_testing.md` 9.9", ["08_testing.md 9.9"]),
            "missing note": ("`docs/design/99_none.md` 2",
                             ["rule 1: `docs/design/99_none.md` does not exist",
                              "rule 3: `99_none.md` is cited by section, but docs/design/99_none.md does not exist"]),
            "a note name in another case": (
                "design/08_Testing.md 7.4 and 08_TESTING.md 7.4",
                ["rule 3: `08_Testing.md` is cited by section, but docs/design/08_Testing.md does not exist",
                 "rule 3: `08_TESTING.md` is cited by section, but docs/design/08_TESTING.md does not exist"]),
            "another folder's file": ("`tests/fixtures/08_testing.md` 9.9 and `handbook/ARCHITECTURE.md` 99", []),
            "not a design note": ("`AGENTS.md` section 99 and README.md 9.9", []),
        })

    def test_rule_3_a_list_over_two_lines_names_the_line_of_each_item(self) -> None:
        relative = skill_path("add-component")
        line = (self.root / relative).read_bytes().decode("utf-8").count("\n") + 1
        problems = self.findings(relative, "`docs/ARCHITECTURE.md` section 99 (where to find what) and\n"
                                           "  section 12, and `docs/CONVENTIONS.md`\n  section 98\n")
        self.assertEqual(problems, [
            f"{relative}:{line}: reference rule 3: ARCHITECTURE.md 99: docs/ARCHITECTURE.md has no heading '## 99' "
            "(levels 2 to 4)",
            f"{relative}:{line + 1}: reference rule 3: ARCHITECTURE.md 12: docs/ARCHITECTURE.md has no heading "
            "'## 12' (levels 2 to 4)",
            f"{relative}:{line + 2}: reference rule 3: CONVENTIONS.md 98: docs/CONVENTIONS.md has no heading '## 98' "
            "(levels 2 to 4)",
        ])

    def test_rule_4_a_decision_needs_its_row(self) -> None:
        self.assert_cases(skill_path("code-review-checklist"), {
            "decision": ("`docs/design/04_editor.md` D15", []),
            "missing decision": ("`docs/design/04_editor.md` D99",
                                 ["rule 4: 04_editor.md D99: docs/design/04_editor.md has no '| D99 |' row"]),
            "range": ("`docs/design/08_testing.md` D8-D9", []),
            "range end missing": ("`docs/design/08_testing.md` D8-D10", ["08_testing.md D10"]),
            "mixed list": ("`docs/design/08_testing.md` 7.2, D8 and D99", ["08_testing.md 7.2", "08_testing.md D99"]),
            "a fenced row does not count": ("`docs/design/08_testing.md` D99", ["08_testing.md D99"]),
        })

    def test_rule_5_a_preset_span_names_a_preset_or_a_ci_job(self) -> None:
        self.assert_cases(skill_path("build-and-test"), {
            "presets": ("`linux-gcc-debug`, `macos-debug` and `linux-gcc-debug-nightly`", []),
            "workflow names and presets": ("`windows-msvc-dev`, `windows-msvc-dev-nightly`, `linux-clang-sanitize`",
                                           []),
            "job keys": ("`linux-clang-tsan` and `golden-d3d12-warp`", []),
            "unknown": ("`linux-gcc-nope`", ["rule 5: `linux-gcc-nope` is neither a preset of CMakePresets.json"]),
            "other unknown names": ("`windows-nope` and `macos-x`", ["`windows-nope`", "`macos-x`"]),
            "not preset-shaped": ("`linux` and `windows-MSVC` and `linux-gcc-debug --fresh`", []),
        })

    def test_rule_5_an_unreadable_presets_file_is_a_finding(self) -> None:
        self.fake.write(tool.PRESETS, "{")
        problems = self.findings(tool.AGENTS, "`windows-msvc-dev` is a workflow's preset value\n")
        self.assert_problem(problems, f"{tool.PRESETS}:1: reference rule 5: cannot be read")
        self.assert_problem(problems, "`macos-debug` is neither a preset")
        self.assertFalse(any("`windows-msvc-dev`" in problem for problem in problems),
                         f"the workflows are still read: {problems}")

    def test_rule_5_an_unreadable_workflow_is_a_finding(self) -> None:
        (self.root / tool.WORKFLOWS / "nightly.yml").write_bytes(b"jobs:\n  \xff\n")
        problems = self.findings(tool.AGENTS, "`windows-msvc-dev` is a preset value of ci.yml\n")
        self.assertEqual(len(problems), 1, problems)
        self.assert_problem(problems, f"{tool.WORKFLOWS}/nightly.yml:1: reference rule 5: cannot be read")

    def test_rule_5_unreadable_inputs_are_reported_when_no_preset_is_named(self) -> None:
        self.fake.replace(tool.AGENTS, "Presets: `linux-gcc-debug`, `macos-debug`;", "Presets: none;")
        for name in tool.DESIGN_REFERENCE_SKILLS:
            self.fake.replace(skill_path(name), " and the preset `linux-gcc-debug`", "")
        self.assertEqual(tool.check_references(self.root), [])
        cases = {
            "presets": (tool.PRESETS, b"{", f"{tool.PRESETS}:1: reference rule 5: cannot be read"),
            "workflow": (f"{tool.WORKFLOWS}/ci.yml", b"\xff",
                         f"{tool.WORKFLOWS}/ci.yml:1: reference rule 5: cannot be read"),
        }
        for label, (relative, data, fragment) in cases.items():
            with self.subTest(case=label):
                path = self.root / relative
                original = path.read_bytes()
                path.write_bytes(data)
                try:
                    problems = tool.check_references(self.root)
                finally:
                    path.write_bytes(original)
                self.assertEqual(len(problems), 1, problems)
                self.assert_problem(problems, fragment)

    def test_rule_6_every_skill_has_front_matter_and_a_row(self) -> None:
        build = skill_path("build-and-test")
        write_docs_row = "| Write docs | `.claude/skills/write-docs/SKILL.md` |\n"
        # label: (file, [(old, new), ...] replaced in order, fragments naming each expected finding)
        cases = {
            "no front matter": (build, [("---\nname: build-and-test\n", "# Build\n")],
                                [f"{build}:1: reference rule 6: no '---' front matter"]),
            "unclosed front matter": (build, [("Does build-and-test.\"\n---\n", "Does build-and-test.\"\n")],
                                      [f"{build}:1: reference rule 6: no '---' front matter"]),
            "another name": (build, [("name: build-and-test", "name: build")],
                             [f"{build}:2: reference rule 6: the front matter name is 'build', not the directory name "
                              "'build-and-test'"]),
            "no name": (build, [("name: build-and-test\n", "")],
                        [f"{build}:1: reference rule 6: the front matter name is ''"]),
            "empty description": (build, [('description: "Does build-and-test."', 'description: ""')],
                                  [f"{build}:3: reference rule 6: the front matter has no description"]),
            "folded description": (build, [('description: "Does build-and-test."',
                                            "description: >\n  Builds and tests.")], []),
            "write-docs front matter is read": (
                skill_path("write-docs"), [("name: write-docs", "name: docs")],
                ["the front matter name is 'docs', not the directory name 'write-docs'"]),
            "an unlisted skill": (tool.AGENTS, [(write_docs_row, "")],
                                  [f"{tool.AGENTS}:3: reference rule 6: the skill 'write-docs' is not listed"]),
            "listed only after section 1": (
                tool.AGENTS, [(write_docs_row, ""), ("## 2. Rules\n", "## 2. Rules\n\n" + write_docs_row)],
                [f"{tool.AGENTS}:3: reference rule 6: the skill 'write-docs' is not listed"]),
            "a row naming no skill": (
                tool.AGENTS,
                [("| Write docs |", "| Old skill | `.claude/skills/old-skill/SKILL.md` |\n| Write docs |")],
                [f"{tool.AGENTS}:12: reference rule 6: section 1 names the skill 'old-skill', which has no",
                 f"{tool.AGENTS}:12: reference rule 1: `.claude/skills/old-skill/SKILL.md` does not exist"]),
            "no section 1": (tool.AGENTS, [("## 1. Where things are", "## Where things are")],
                             [f"{tool.AGENTS}:1: reference rule 6: no section 1"]),
        }
        for label, (relative, replacements, fragments) in cases.items():
            with self.subTest(case=label):
                original = (self.root / relative).read_bytes()
                for old, new in replacements:
                    self.fake.replace(relative, old, new)
                try:
                    problems = tool.check_references(self.root)
                finally:
                    (self.root / relative).write_bytes(original)
                self.assertEqual(len(problems), len(fragments), problems)
                for fragment in fragments:
                    self.assert_problem(problems, fragment)

    def test_rule_6_a_skill_directory_without_skill_md_fails(self) -> None:
        (self.root / tool.SKILLS_DIRECTORY / "empty-skill").mkdir()
        self.fake.write(f"{tool.SKILLS_DIRECTORY}/README.md", "a file beside the skill folders is no skill\n")
        problems = tool.check_references(self.root)
        self.assertEqual(problems, [
            f"{skill_path('empty-skill')}:1: reference rule 6: missing or not UTF-8; every skill directory holds a "
            "SKILL.md",
            f"{tool.AGENTS}:3: reference rule 6: the skill 'empty-skill' is not listed in section 1 (no "
            "`.claude/skills/empty-skill/...` there)",
        ])

    def test_rule_7_each_code_lane_skill_cites_section_10_and_a_listed_note(self) -> None:
        cases = {
            "cites both": (None, []),
            "the real skills' form": (
                "- `docs/ARCHITECTURE.md` section 10 (where to find what) and section 9 (build matrix)\n"
                "- `docs/design/04_editor.md` 4.4 (`component.set`) and `docs/design/16_documentation.md` 2\n", []),
            "a numbered heading is not the heading": (None, ["no '## Design references' heading"]),
            "a second heading": ("- `docs/ARCHITECTURE.md` section 10\n- `docs/design/08_testing.md` 7.4\n\n"
                                 "## Design references\n", ["a second '## Design references' heading"]),
            "no section-10 note": ("- `docs/ARCHITECTURE.md` section 10\n- `docs/design/16_documentation.md` 2\n",
                                   ["cites no design note that docs/ARCHITECTURE.md section 10 lists"]),
            "no section 10": ("- `docs/ARCHITECTURE.md` section 9\n- `docs/design/08_testing.md` 7.4\n",
                              ["does not cite `docs/ARCHITECTURE.md` section 10"]),
            "names no section-10 document": ("- `docs/CONVENTIONS.md` section 9\n",
                                             ["does not cite `docs/ARCHITECTURE.md` section 10",
                                              "cites no design note"]),
            "not backticked": ("- docs/ARCHITECTURE.md section 10\n- `docs/design/08_testing.md` 7.4\n",
                               ["does not cite `docs/ARCHITECTURE.md` section 10"]),
            "a short path": ("- `ARCHITECTURE.md` section 10\n- `design/08_testing.md` 7.4\n",
                             ["does not cite `docs/ARCHITECTURE.md` section 10", "cites no design note"]),
            "a failing note reference": ("- `docs/ARCHITECTURE.md` section 10\n- `docs/design/08_testing.md` 7.9\n",
                                         ["rule 3: 08_testing.md 7.9", "cites no design note"]),
            "a later section does not count": (
                "- `docs/ARCHITECTURE.md` section 9\n\n## Later\n\n- `docs/ARCHITECTURE.md` section 10\n"
                "- `docs/design/08_testing.md` 7.4\n",
                ["does not cite `docs/ARCHITECTURE.md` section 10", "cites no design note"]),
        }
        headings = {"a numbered heading is not the heading": "## 8. Design references"}
        for name in tool.DESIGN_REFERENCE_SKILLS:
            for label, (body, fragments) in cases.items():
                with self.subTest(skill=name, case=label):
                    heading = headings.get(label, tool.DESIGN_REFERENCES)
                    self.fake.write(skill_path(name), lane_skill(name, body, heading))
                    try:
                        problems = tool.check_references(self.root)
                    finally:
                        self.fake.write(skill_path(name), lane_skill(name))
                    self.assertEqual(len(problems), len(fragments), problems)
                    for fragment in fragments:
                        self.assert_problem(problems, skill_path(name), fragment)

    def test_rule_7_reads_section_10_of_architecture(self) -> None:
        section_ten_line = FAKE_ARCHITECTURE.split("\n").index("## 10. Where to find what") + 1
        # label: ((old, new) replacements in ARCHITECTURE.md, or None to delete it; fragments of every finding)
        cases = {
            "a note outside section 10 does not count": ([("`design/08_testing.md` 7.4 |", "`design/02_none.md` |")],
                                                         ["cites no design note"] * 4),
            "no section 10": ([("## 10. Where to find what", "## Where to find what")],
                              [f"{tool.ARCHITECTURE}:1: reference rule 7: no section 10"]
                              + ["does not cite `docs/ARCHITECTURE.md` section 10"] * 4
                              + ["cites no design note"] * 4 + ["ARCHITECTURE.md 10"] * 5),
            "section 10 lists no design note": (
                [("`design/08_testing.md` 7.4 |", "the testing note |"),
                 ("`design/04_editor.md` 4.4 |", "the editor note |")],
                [f"{tool.ARCHITECTURE}:{section_ten_line}: reference rule 7: section 10 lists no design note"]
                + ["cites no design note that"] * 4),
            "no ARCHITECTURE.md": (
                None,
                [f"{tool.ARCHITECTURE}:1: reference rule 7: missing or not UTF-8"]
                + ["rule 1: `docs/ARCHITECTURE.md` does not exist"] * 5
                + ["rule 3: `ARCHITECTURE.md` is cited by section, but docs/ARCHITECTURE.md does not exist"] * 5
                + ["does not cite `docs/ARCHITECTURE.md` section 10"] * 4 + ["cites no design note that"] * 4),
        }
        for label, (replacements, fragments) in cases.items():
            with self.subTest(case=label):
                if replacements is None:
                    (self.root / tool.ARCHITECTURE).unlink()
                for old, new in replacements or []:
                    self.fake.replace(tool.ARCHITECTURE, old, new)
                try:
                    problems = tool.check_references(self.root)
                finally:
                    self.fake.write(tool.ARCHITECTURE, FAKE_ARCHITECTURE)
                self.assertEqual(len(problems), len(fragments), problems)
                for fragment in sorted(set(fragments)):
                    with self.subTest(fragment=fragment):
                        self.assertEqual(sum(fragment in problem for problem in problems), fragments.count(fragment),
                                         problems)

    def test_write_docs_text_is_not_checked(self) -> None:
        self.fake.write(skill_path("write-docs"), REFERENCE_FILES[skill_path("write-docs")]
                        + "`docs/nope.md`, `docs/design/08_testing.md` 7.9, `linux-gcc-nope`, no Design references\n")
        self.fake.write(f"{tool.SKILLS_DIRECTORY}/editor-ai-control/commands.md", "`docs/nope.md`\n")
        self.assertEqual(tool.check_references(self.root), [])

    def test_the_editor_skill_is_checked_too(self) -> None:
        self.fake.replace(tool.SKILL, "Start it:", "Start it with `linux-gcc-nope` from `docs/nope/`:")
        line = SKILL_FRONT_MATTER.count("\n") + HAND_TEXT.split("\n").index("Start it:") + 1
        self.assertEqual(tool.check_references(self.root), [
            f"{tool.SKILL}:{line}: reference rule 5: `linux-gcc-nope` is neither a preset of {tool.PRESETS} nor a job, "
            f"name or preset of {tool.WORKFLOWS}/*.yml",
            f"{tool.SKILL}:{line}: reference rule 1: `docs/nope/` does not exist",
        ])

    def test_findings_print_path_line_and_rule_and_fail_both_modes(self) -> None:
        self.fake.replace(tool.AGENTS, "## 2. Rules\n", "## 2. Rules\n\nSee `docs/nope.md`.\n")
        expected = f"{tool.AGENTS}:17: reference rule 1: `docs/nope.md` does not exist"
        self.assertEqual(tool.check_references(self.root), [expected])
        code, output = self.fake.check()
        self.assertEqual(code, 1)
        self.assertIn(expected + "\n", output)
        code, output = self.fake.generate()
        self.assertEqual(code, 1, "generating reports a broken reference rule too")
        self.assertIn(expected + "\n", output)

    def test_crlf_files_keep_their_line_numbers(self) -> None:
        self.fake.replace(tool.AGENTS, "## 2. Rules\n", "## 2. Rules\n\nSee `docs/nope.md`.\n")
        path = self.root / tool.AGENTS
        path.write_bytes(path.read_bytes().replace(b"\n", b"\r\n"))
        self.assertEqual(tool.check_references(self.root),
                         [f"{tool.AGENTS}:17: reference rule 1: `docs/nope.md` does not exist"])

    def test_a_missing_checked_file_is_a_finding(self) -> None:
        (self.root / tool.AGENTS).unlink()
        problems = tool.check_references(self.root)
        self.assertIn(f"{tool.AGENTS}:1: reference rule 6: missing or not UTF-8", problems)
        (self.root / skill_path("add-component")).write_bytes(b"\xff")
        problems = tool.check_references(self.root)
        self.assert_problem(problems, f"{skill_path('add-component')}:1: reference rule 6: missing or not UTF-8")
        self.assert_problem(problems, f"{skill_path('add-component')}:1: reference rule 7: missing or not UTF-8")

    def test_regression_code_sweep_W5_SKILLS_AGENTS_E_stale_references_fail_the_check(self) -> None:
        # The defect: nothing held AGENTS.md and the code-lane skills to the tree, so a dead path, a renumbered
        # design section, a renamed preset or a skill without its Design references section went unnoticed by
        # agents.skills_up_to_date.
        build = skill_path("build-and-test")
        self.fake.replace(build, "## Steps\n", "## Steps\n\nThe WARP job fails while `docs/golden` is empty "
                                               "(`docs/design/08_testing.md` 7.9), on `linux-gcc-nope`.\n")
        self.fake.replace(skill_path("add-component"), "## Design references", "## 8. Design references")
        code, output = self.fake.check()
        self.assertEqual(code, 1, output)
        for fragment in ("rule 1: `docs/golden` does not exist", "rule 3: 08_testing.md 7.9",
                         "rule 5: `linux-gcc-nope`", "rule 7: no '## Design references' heading"):
            with self.subTest(fragment=fragment):
                self.assertIn(fragment, output)


if __name__ == "__main__":
    unittest.main()
