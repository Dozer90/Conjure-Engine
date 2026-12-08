#!/usr/bin/env python3
"""Self-test for tools/generate_agent_skills.py (04_editor.md D15, code sweep W5-SKILLS-AGENTS-A).

Every case builds a fake repository in a temporary directory (a small protocol dump, an editor_options.cpp with a
HELP_TEXT and a SKILL.md with every generated region) and runs the tool on it: generate and --check end to end, the
regions and commands.md following the dump, the type notation, the notes of nested and top-level schemas, the
Markdown escaping, the malformed inputs, schema keywords and marker lines it refuses without writing anything, and
the three rules for the hand-written text. Files are written as bytes so that the
line ends are LF on every platform. Runs as the CTest entry `agents.skills_tool`; standard library only.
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


def skill_text(hand: str = HAND_TEXT, regions: dict[str, str] | None = None) -> str:
    bodies = regions or {}
    return hand + "".join(region(identifier, bodies.get(identifier, "")) + "\n" for identifier in tool.REGIONS)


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

    def write_protocol(self, protocol: dict) -> None:
        write(self.root / tool.PROTOCOL, json.dumps(protocol, indent=4))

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
                    self.assert_problem(problems, f"{tool.SKILL}:{HAND_TEXT.count(chr(10)) + 1}:", fragment)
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


if __name__ == "__main__":
    unittest.main()
