#!/usr/bin/env python3
"""Generates the editor-ai-control agent skill's catalogue from the editor's command schema (04_editor.md D15), and
checks the references of AGENTS.md and the code-lane skills (the reference rules below; ARCHITECTURE.md wave 5).

Inputs, both committed:

  docs/generated/editor_protocol.json        the editor.schema dump; the CTest entry editor.editor.schema holds
                                             it equal to the live schema of the editor
  engine/src/editor/core/editor_options.cpp  the HELP_TEXT of conjure_editor --help: its flag lines

Outputs:

  .claude/skills/editor-ai-control/SKILL.md     only the text between the marker lines
                                                  <!-- BEGIN GENERATED <id> (python tools/generate_agent_skills.py) -->
                                                  <!-- END GENERATED <id> -->
                                                of the regions in REGIONS; every other line is hand-written and is
                                                left exactly as it is
  .claude/skills/editor-ai-control/commands.md  the whole file: every command with its flags, summary, arguments
                                                and result; every description, bound and 'other keys' schema
                                                becomes a note, those of array elements, map values and the top
                                                level too, and schema text is escaped for Markdown (escape_prose)

A missing, duplicate, unknown or unbalanced marker is an error, and then nothing is written. A schema keyword
outside SCHEMA_KEYWORDS is an error naming the command and its JSON pointer: the renderer would otherwise drop
what the keyword means.

--check writes nothing. Besides comparing the outputs with what would be generated, it holds the hand-written text
of SKILL.md (outside the generated regions and outside fenced code blocks) to three rules:

  1. a backticked span whose first token looks like a command (lower-case dotted segments) and whose first segment
     is a command group names a command or an event (spans ending in a file extension of SPAN_FILE_SUFFIXES are
     file names and are skipped; `<group>.*` never looks like a command);
  2. every flag a command carries in the schema appears backticked;
  3. the '| `--' rows of the start table (the first table that holds such a row; later tables are not read) name
     exactly the HELP_TEXT flags, --help left out.

Both modes also hold AGENTS.md and the SKILL.md of the code-lane skills in CHECKED_SKILLS to the reference rules
(the text of write-docs, the docs lane's skill, is not checked, only its front matter by rule 6; the generated
commands.md is not read), outside fenced code blocks; every finding prints 'path:line: reference rule <n>: message':

  1. a backticked span of only [A-Za-z0-9_./-], not under build/, whose first segment is a top-level entry of the
     repository (in any case when the span holds a '/' or a '.'; a bare word such as `ENGINE` only when spelled
     exactly) names an existing file or directory, every segment spelled exactly as on disk (a case-insensitive
     volume does not let `Docs/design` stand for `docs/design`); '.' and '..' segments are resolved first, and a
     trailing / needs a directory;
  2. a Markdown file named so (by rule 1 or 3) that is a redirect stub ('redirect_to:' front matter) is reported
     as 'moved: use <target>';
  3. '<file>.md <n>[.<m>]' or '<file>.md section <n>', backticked or not, for a design note (docs/design/
     <nn>_<name>.md), docs/ARCHITECTURE.md or docs/CONVENTIONS.md needs a level 2 to 4 heading of exactly that
     number ('### 7.4 ...' does not stand for '7'); the document is looked up by its exact spelling, as in rule 1
     (`08_Testing.md 7.4` cites no document on any volume); both ends of a range (2-3) and every item of a list
     ('5.2 and 7.4', '2.6/8', ', section 4'; an aside in parentheses between items is skipped) are checked;
  4. '<file>.md D<n>' (the same documents, in the same lists) needs a '| D<n> |' table row;
  5. a span such as `linux-gcc-debug` ((windows|linux|macos)-...) names a preset of CMakePresets.json or a job
     key, a name or a preset value of .github/workflows/*.yml, read with regular expressions, not as YAML; a
     presets file or workflow that cannot be read is a finding on every run;
  6. every .claude/skills directory (write-docs too: only its front matter is read) holds a SKILL.md whose front
     matter has a name equal to the directory and a non-empty description and is listed in AGENTS.md section 1
     (a `.claude/skills/<name>/...` there); every skill section 1 names exists;
  7. add-component, add-engine-module, build-and-test and code-review-checklist each have exactly one
     '## Design references' heading, and its section cites `docs/ARCHITECTURE.md` section 10 and a design note
     that ARCHITECTURE.md section 10 lists (`docs/design/<note>`), each without a rule 1 to 3 finding: the wave 5
     definition of done, 'skills reference the documents in section 10'.

Known limits. The rules read names, not prose: a path with a placeholder (<module>, *, {}, $) or a space, a path
whose first segment is no top-level entry (a bare word in another case included), a path that '..' takes out of
the repository or into build/, and a section number the list grammar does not reach are not checked, and nothing
checks that a cited section says what the sentence claims. Existence is that of the working tree, so
an untracked file passes. Rule 5 accepts every preset: `macos-debug` passes as a preset although no CI job builds
on macOS. The design notes' headings belong to the docs lane: renumbering a cited section turns the check red until
the citing text follows, so the docs lane runs --check before it pushes.

Standard library only; run it with python -I. The files are read and written as UTF-8 with LF line ends.

Usage:
    python tools/generate_agent_skills.py            # rewrite the generated regions and commands.md
    python tools/generate_agent_skills.py --check    # exit 1 with one line per difference or finding
    python tools/generate_agent_skills.py --root <dir>   # another repository root (the self-test's fake trees)

Generating applies the three rules to the file it wrote, and the reference rules too, and reports what they find.

Exit codes: 0 up to date (or written) with every rule kept, 1 a difference (--check) or a broken rule (both modes;
a generate run has still written its files), 2 an input that cannot be used (a missing or malformed protocol dump,
an unknown schema keyword, no HELP_TEXT, a broken marker when generating); with 2 nothing is written.
"""

from __future__ import annotations

import argparse
import json
import os
import pathlib
import posixpath
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOL_COMMAND = "python tools/generate_agent_skills.py"

PROTOCOL = pathlib.PurePosixPath("docs/generated/editor_protocol.json")
OPTIONS_SOURCE = pathlib.PurePosixPath("engine/src/editor/core/editor_options.cpp")
SKILL = pathlib.PurePosixPath(".claude/skills/editor-ai-control/SKILL.md")
COMMANDS = pathlib.PurePosixPath(".claude/skills/editor-ai-control/commands.md")

# The generated regions of SKILL.md, in no particular order: each must appear exactly once.
REGIONS = ("read-only", "async", "error-codes", "on-disk", "catalogue", "events")
WRAP_COLUMNS = 116

SCHEMA_KEYWORDS = frozenset({
    "type", "properties", "required", "description", "additionalProperties", "items", "enum", "minimum",
    "maximum", "minItems", "maxItems", "default",
})
JSON_TYPES = frozenset({"object", "array", "string", "integer", "number", "boolean", "null"})
SPAN_FILE_SUFFIXES = (".json", ".ndjson", ".md", ".png", ".jxl", ".cs", ".csproj", ".log")

COMMAND_NAME_PATTERN = re.compile(r"[a-z_]+(?:\.[a-z_]+)+")
BEGIN_PATTERN = re.compile(r"<!-- BEGIN GENERATED (\S+) \(python tools/generate_agent_skills\.py\) -->")
END_PATTERN = re.compile(r"<!-- END GENERATED (\S+) -->")
MARKER_HINT_PATTERN = re.compile(r"<!--\s*(?:BEGIN|END)\s+GENERATED\b")
FENCE_PATTERN = re.compile(r"^\s*(```|~~~)")
SPAN_PATTERN = re.compile(r"`([^`]+)`")
FLAG_ROW_PATTERN = re.compile(r"^\| `(--[A-Za-z0-9][A-Za-z0-9-]*)")
HELP_TEXT_PATTERN = re.compile(r"\bHELP_TEXT\s*=\s*((?:\s*\"(?:[^\"\\\n]|\\.)*\")+)\s*;")
CPP_STRING_PATTERN = re.compile(r"\"((?:[^\"\\\n]|\\.)*)\"")
HELP_FLAG_PATTERN = re.compile(r"^  (--[A-Za-z0-9][A-Za-z0-9-]*)")
CPP_ESCAPES = {"n": "\n", "t": "\t", "\"": "\"", "'": "'", "\\": "\\", "?": "?"}
# Tokens Markdown reads as a list item, a heading, a quote or a table row at the start of a line (wrap_words).
LINE_START_MARKUP = re.compile(r"(?:[-+*>|]|#+|\d+[.)])")
HELP_FLAG_EXCLUDED = frozenset({"--help"})

# The reference rules (check_references).
AGENTS = "AGENTS.md"
ARCHITECTURE = "docs/ARCHITECTURE.md"
DESIGN_DIRECTORY = "docs/design"
SKILLS_DIRECTORY = ".claude/skills"
PRESETS = "CMakePresets.json"
WORKFLOWS = ".github/workflows"
# The code-lane skills that need a Design references section (rule 7), and every code-lane skill whose text is
# checked; write-docs (the docs lane's) and commands.md (generated) are not.
DESIGN_REFERENCE_SKILLS = ("add-component", "add-engine-module", "build-and-test", "code-review-checklist")
CHECKED_SKILLS = DESIGN_REFERENCE_SKILLS + ("editor-ai-control",)
REFERENCE_FILES = (AGENTS,) + tuple(f"{SKILLS_DIRECTORY}/{name}/SKILL.md" for name in CHECKED_SKILLS)
DESIGN_REFERENCES = "## Design references"

PATH_SPAN_PATTERN = re.compile(r"[A-Za-z0-9_./-]+")
PRESET_SPAN_PATTERN = re.compile(r"(?:windows|linux|macos)-[a-z0-9-]+")
DESIGN_NOTE_PATTERN = re.compile(r"\d\d[a-z]?_[A-Za-z0-9_-]+\.md")
SECTION_TEN_NOTE_PATTERN = re.compile(r"(?:docs/)?design/(\d\d[a-z]?_[A-Za-z0-9_-]+\.md)")
# One section ('7', '7.4') or decision ('D15', 'D8a') of a document, not followed by more of a word or number.
SECTION_ITEM = r"(?<![\w.])(?:D\d+[a-z]?|\d+(?:\.\d+)*)(?!\.?\w)"
SECTION_ITEM_PATTERN = re.compile(SECTION_ITEM)
SECTION_RANGE = rf"{SECTION_ITEM}(?:[-\u2013]{SECTION_ITEM})?"
# Between two items of a list: an optional (aside), then ',', ', and', 'and' or '/', then an optional 'section'.
SECTION_SEPARATOR = r"(?:[ \t]*\([^()]*\))?\s*(?:,\s*(?:and\s+)?|and\s+|/)\s*(?:sections?\s+)?"
# '<path>/<file>.md <items>' or '<file>.md section <items>' for a design note, ARCHITECTURE.md or CONVENTIONS.md,
# backticked or not; the items start on the line of the name unless 'section' starts the next line.
SECTION_REFERENCE_PATTERN = re.compile(
    r"(?<![\w.-])(?P<prefix>(?:[\w.-]+/)*)(?P<name>\d\d[a-z]?_[A-Za-z0-9_-]+\.md|ARCHITECTURE\.md|CONVENTIONS\.md)"
    r"(?P<tick>`)?(?:[ \t]+|[ \t]*\n[ \t]*(?=sections?\b))(?:sections?\s+)?"
    rf"(?P<items>{SECTION_RANGE}(?:{SECTION_SEPARATOR}{SECTION_RANGE})*)")
PARENTHESES_PATTERN = re.compile(r"\([^()]*\)")
HEADING_PATTERN = re.compile(r"(#{1,6})[ \t]")
FRONT_MATTER_KEY_PATTERN = re.compile(r"([A-Za-z_][A-Za-z0-9_-]*):[ \t]*(.*)$")
BLOCK_SCALAR_MARKERS = frozenset({"", ">", "|", ">-", "|-", ">+", "|+"})
SKILL_ROW_PATTERN = re.compile(r"\.claude/skills/([A-Za-z0-9_.-]+)/")
WORKFLOW_JOB_PATTERN = re.compile(r"  ([A-Za-z0-9_-]+):[ \t]*(?:#.*)?$")
WORKFLOW_VALUE_PATTERN = re.compile(r"[ \t]*(?:-[ \t]+)?(?:name|[A-Za-z0-9_-]*preset)[ \t]*:[ \t]*(.*)$")
WORKFLOW_TOKEN_PATTERN = re.compile(r"[A-Za-z0-9_-]+")
WORKFLOW_PRESET_ARGUMENT_PATTERN = re.compile(r"--preset[ \t=]+([A-Za-z0-9_-]+)")


class InputError(ValueError):
    """An input the tool cannot work from; the message starts with the path it is about."""


# ---------------------------------------------------------------------------------------------------------------
# Reading


def read_text(root: pathlib.Path, relative: pathlib.PurePosixPath) -> str:
    """The file as UTF-8 text with its line ends as they are; InputError when it is missing or not UTF-8."""
    path = root / relative
    if not path.is_file():
        raise InputError(f"{relative}: missing")
    try:
        return path.read_bytes().decode("utf-8")
    except UnicodeDecodeError as error:
        raise InputError(f"{relative}: not UTF-8 ({error})") from None


def escape_pointer(token: str) -> str:
    """One reference token of a JSON pointer (RFC 6901)."""
    return token.replace("~", "~0").replace("/", "~1")


def validate_schema(node: object, command: str, pointer: str) -> None:
    """Holds one schema node to the keywords and shapes the renderer understands."""
    where = f"{PROTOCOL}: command {command}: {pointer or '/'}"
    if not isinstance(node, dict):
        raise InputError(f"{where} is not a schema object")
    for keyword in node:
        if keyword not in SCHEMA_KEYWORDS:
            raise InputError(f"{PROTOCOL}: command {command}: unknown schema keyword '{keyword}' at "
                             f"{pointer}/{escape_pointer(keyword)}")
    types = node.get("type")
    if types is not None:
        names = [types] if isinstance(types, str) else types
        if not isinstance(names, list) or not names or not all(isinstance(name, str) for name in names):
            raise InputError(f"{where}/type is neither a type name nor a non-empty list of them")
        for name in names:
            if name not in JSON_TYPES:
                raise InputError(f"{where}/type names the unknown type '{name}'")
    properties = node.get("properties", {})
    if not isinstance(properties, dict):
        raise InputError(f"{where}/properties is not an object")
    for key, child in properties.items():
        validate_schema(child, command, f"{pointer}/properties/{escape_pointer(key)}")
    required = node.get("required", [])
    if not isinstance(required, list) or not all(isinstance(name, str) for name in required):
        raise InputError(f"{where}/required is not a list of names")
    for name in required:
        if name not in properties:
            raise InputError(f"{where}/required names '{name}', which is not a property")
    if "items" in node:
        validate_schema(node["items"], command, f"{pointer}/items")
    extra = node.get("additionalProperties", False)
    if isinstance(extra, dict):
        validate_schema(extra, command, f"{pointer}/additionalProperties")
    elif not isinstance(extra, bool):
        raise InputError(f"{where}/additionalProperties is neither a boolean nor a schema")
    if "enum" in node and (not isinstance(node["enum"], list) or not node["enum"]):
        raise InputError(f"{where}/enum is not a non-empty list")
    if "description" in node and not isinstance(node["description"], str):
        raise InputError(f"{where}/description is not a string")
    for keyword in ("minimum", "maximum", "minItems", "maxItems"):
        value = node.get(keyword)
        if value is not None and (isinstance(value, bool) or not isinstance(value, (int, float))):
            raise InputError(f"{where}/{keyword} is not a number")


def load_protocol(root: pathlib.Path) -> dict:
    """The protocol dump, checked to have every member the outputs are made from."""
    try:
        protocol = json.loads(read_text(root, PROTOCOL))
    except json.JSONDecodeError as error:
        raise InputError(f"{PROTOCOL}: not JSON ({error})") from None
    if not isinstance(protocol, dict):
        raise InputError(f"{PROTOCOL}: the document is not an object")
    if isinstance(protocol.get("protocolVersion"), bool) or not isinstance(protocol.get("protocolVersion"), int):
        raise InputError(f"{PROTOCOL}: protocolVersion is not an integer")
    if not isinstance(protocol.get("schemaHash"), str):
        raise InputError(f"{PROTOCOL}: schemaHash is not a string")
    for member in ("events", "errorCodes"):
        values = protocol.get(member)
        if not isinstance(values, list) or not all(isinstance(value, str) for value in values):
            raise InputError(f"{PROTOCOL}: {member} is not a list of strings")
    commands = protocol.get("commands")
    if not isinstance(commands, list) or not commands:
        raise InputError(f"{PROTOCOL}: commands is not a non-empty list")
    seen: set[str] = set()
    for index, command in enumerate(commands):
        if not isinstance(command, dict):
            raise InputError(f"{PROTOCOL}: /commands/{index} is not an object")
        name = command.get("name")
        if not isinstance(name, str) or COMMAND_NAME_PATTERN.fullmatch(name) is None:
            raise InputError(f"{PROTOCOL}: /commands/{index}/name is not a dotted command name: {name!r}")
        if name in seen:
            raise InputError(f"{PROTOCOL}: command {name} is listed twice")
        seen.add(name)
        if not isinstance(command.get("summary"), str):
            raise InputError(f"{PROTOCOL}: command {name}: summary is not a string")
        flags = command.get("flags")
        if not isinstance(flags, list) or not all(isinstance(flag, str) for flag in flags):
            raise InputError(f"{PROTOCOL}: command {name}: flags is not a list of strings")
        for member in ("args", "result"):
            if member not in command:
                raise InputError(f"{PROTOCOL}: command {name}: {member} is missing")
            validate_schema(command[member], name, f"/commands/{index}/{member}")
    return protocol


def decode_cpp_string(body: str) -> str:
    """The text of one C++ string literal's body; only the simple escapes HELP_TEXT can use are understood."""
    text = ""
    index = 0
    while index < len(body):
        character = body[index]
        if character != "\\":
            text += character
            index += 1
            continue
        escaped = body[index + 1] if index + 1 < len(body) else ""
        if escaped not in CPP_ESCAPES:
            raise InputError(f"{OPTIONS_SOURCE}: HELP_TEXT uses the escape \\{escaped}, which is not read")
        text += CPP_ESCAPES[escaped]
        index += 2
    return text


def help_flags(root: pathlib.Path) -> list[str]:
    """The flags HELP_TEXT documents, in its order: every line that starts with two spaces and '--'."""
    source = read_text(root, OPTIONS_SOURCE)
    match = HELP_TEXT_PATTERN.search(source)
    if match is None:
        raise InputError(f"{OPTIONS_SOURCE}: no HELP_TEXT string literal found")
    text = "".join(decode_cpp_string(body) for body in CPP_STRING_PATTERN.findall(match.group(1)))
    flags: list[str] = []
    for line in text.split("\n"):
        flag_match = HELP_FLAG_PATTERN.match(line)
        if flag_match is not None and flag_match.group(1) not in HELP_FLAG_EXCLUDED:
            flags.append(flag_match.group(1))
    return flags


# ---------------------------------------------------------------------------------------------------------------
# Rendering


def wrap_words(words: list[str], width: int, first_prefix: str = "", next_prefix: str = "") -> list[str]:
    """Greedy wrapping to width columns (a single longer word gets a line of its own). A continuation line that
    would start with Markdown markup (a list, heading, quote or table marker) takes the word before the marker
    along, unless that word is alone on its line."""
    lines: list[list[str]] = [[]]
    for word in words:
        current = lines[-1]
        prefix = first_prefix if len(lines) == 1 else next_prefix
        length = len(prefix) + len(" ".join(current + [word]))
        if not current or length <= width:
            current.append(word)
            continue
        carried: list[str] = []
        if LINE_START_MARKUP.fullmatch(word) is not None and len(current) > 1:
            carried.append(current.pop())       # the marker then follows a plain word on the next line
        lines.append(carried + [word])
    rendered = []
    for index, line in enumerate(lines):
        if line:
            rendered.append((first_prefix if index == 0 else next_prefix) + " ".join(line))
    return rendered


def wrap_text(text: str, width: int = WRAP_COLUMNS, first_prefix: str = "", next_prefix: str = "") -> list[str]:
    return wrap_words(text.split(), width, first_prefix, next_prefix)


def code_list(names: list[str]) -> str:
    """Backticked names joined by commas, or '(none)'."""
    if not names:
        return "(none)"
    return ", ".join(f"`{name}`" for name in names)


def one_line(text: str) -> str:
    return " ".join(text.split())


def render_type(node: dict) -> str:
    """The type of a schema node in the catalogue's notation (array<T>, map<string,T>, "a" | "b", any)."""
    if "enum" in node:
        return " | ".join(json.dumps(value, ensure_ascii=False) for value in node["enum"])
    types = node.get("type")
    names = ["any"] if types is None else ([types] if isinstance(types, str) else list(types))
    rendered = []
    for name in names:
        if name == "array":
            items = node.get("items")
            rendered.append(f"array<{render_type(items) if items is not None else 'any'}>")
        elif name == "object" and node.get("additionalProperties", False) is not False and not node.get("properties"):
            rendered.append(f"map<string,{render_value_type(node['additionalProperties'])}>")
        else:
            rendered.append(name)
    return " | ".join(rendered)


def render_value_type(extra: bool | dict) -> str:
    """The value type of additionalProperties: any for true, the rendered schema otherwise."""
    return "any" if extra is True else render_type(extra)


def format_number(value: int | float) -> str:
    return json.dumps(value)


def escape_prose(text: str) -> str:
    """Schema text (a summary, a description) as Markdown that renders as written: outside backticked spans, '\\',
    '<' and '*' are escaped, so a placeholder such as <project> is not read as an HTML tag (which renderers drop)
    and a '*' never starts emphasis."""
    parts = re.split(r"(`[^`]*`)", text)
    for index in range(0, len(parts), 2):
        parts[index] = re.sub(r"([\\<*])", r"\\\1", parts[index])
    return "".join(parts)


def notes_of(node: dict) -> list[str]:
    """The notes of a schema node itself: its description, its default, its bounds, then what its other keys hold
    when it also names properties (a node without properties shows that in its type, map<string,T>)."""
    notes = []
    if node.get("description"):
        notes.append(escape_prose(one_line(node["description"])))
    if "default" in node:
        notes.append(f"default `{json.dumps(node['default'], ensure_ascii=False)}`")
    if "minimum" in node:
        notes.append(f"minimum {format_number(node['minimum'])}")
    if "maximum" in node:
        notes.append(f"maximum {format_number(node['maximum'])}")
    low = node.get("minItems")
    high = node.get("maxItems")
    if low is not None and high is not None:
        notes.append(f"exactly {format_number(low)} items" if low == high
                     else f"{format_number(low)} to {format_number(high)} items")
    elif low is not None:
        notes.append(f"at least {format_number(low)} items")
    elif high is not None:
        notes.append(f"at most {format_number(high)} items")
    extra = node.get("additionalProperties", False)
    if node.get("properties") and extra is not False:
        notes.append(f"other keys: `{render_value_type(extra)}`")
    return notes


Row = tuple[str, str, bool, list[str]]


def nested_schemas(node: dict, name: str) -> list[tuple[str, dict]]:
    """(path, schema) of the unnamed schemas inside a node: the element of an array as name[], the value of a map
    (additionalProperties given as a schema) as name.<key>."""
    nested = []
    if isinstance(node.get("items"), dict):
        nested.append((f"{name}[]", node["items"]))
    if isinstance(node.get("additionalProperties"), dict):
        nested.append((f"{name}.<key>" if name else "<key>", node["additionalProperties"]))
    return nested


def expand(node: dict, name: str = "") -> tuple[list[str], list[Row]]:
    """(notes, rows) of a schema node named name ("" for the top level of args or result). The rows are
    (name, type, required, notes) of every property below the node: nested ones as parent.child, those of array
    elements as parent[].child, those of map values as parent.<key>.child; required is relative to the parent.
    The notes are those the node's nested schemas add to it, each led by the nested schema's path (an element's
    description reads '`parent[]`: ...'); the node's own notes_of are not among them."""
    notes: list[str] = []
    rows: list[Row] = []
    prefix = f"{name}." if name else ""
    required = set(node.get("required", []))
    for key, child in node.get("properties", {}).items():
        child_name = prefix + key
        child_notes, child_rows = expand(child, child_name)
        rows.append((child_name, render_type(child), key in required, notes_of(child) + child_notes))
        rows += child_rows
    for path, inner in nested_schemas(node, name):
        inner_notes, inner_rows = expand(inner, path)
        notes += [f"`{path}`: {note}" for note in notes_of(inner)] + inner_notes
        rows += inner_rows
    return notes, rows


def top_notes(node: dict) -> tuple[list[str], list[Row]]:
    """(notes, rows) of the top level of args or result: its type when it is more than a plain object, its own
    notes and those its nested schemas add."""
    nested_notes, rows = expand(node)
    type_text = render_type(node)
    notes = ([f"type `{type_text}`"] if type_text != "object" else []) + notes_of(node) + nested_notes
    return notes, rows


def escape_cell(text: str) -> str:
    return one_line(text).replace("|", "\\|")


def render_arguments(args: dict) -> list[str]:
    notes, rows = top_notes(args)
    if not rows:
        return [no_properties(notes)]
    lines = wrap_text(f"Notes: {'; '.join(notes)}") + [""] if notes else []
    lines += ["| Argument | Type | Required | Notes |", "|---|---|---|---|"]
    for name, type_text, required, row_notes in rows:
        cells = [f"`{escape_cell(name)}`", f"`{escape_cell(type_text)}`", "yes" if required else "no",
                 escape_cell("; ".join(row_notes))]
        lines.append("|" + "|".join(f" {cell} " if cell else " " for cell in cells) + "|")
    return lines


def render_result(result: dict) -> list[str]:
    notes, rows = top_notes(result)
    if not rows:
        return [no_properties(notes)]
    lines = wrap_text(f"Notes: {'; '.join(notes)}") + [""] if notes else []
    for name, type_text, _, row_notes in rows:
        text = f"`{name}`: `{type_text}`" + (f"; {'; '.join(row_notes)}" if row_notes else "")
        lines += wrap_text(text, WRAP_COLUMNS, "- ", "  ")
    return lines


def no_properties(notes: list[str]) -> str:
    """The line for a top level without named properties (top_notes): (none) for a plain object, otherwise its
    type and notes."""
    if not notes:
        return "(none)"
    return f"(none listed: {'; '.join(notes)})"


def commands_with(protocol: dict, flag: str) -> list[str]:
    return [command["name"] for command in protocol["commands"] if flag in command["flags"]]


def render_regions(protocol: dict) -> dict[str, list[str]]:
    """The lines of every generated region of SKILL.md."""
    regions: dict[str, list[str]] = {}
    regions["read-only"] = wrap_text(code_list(commands_with(protocol, "read_only")))
    regions["async"] = (wrap_text(code_list(commands_with(protocol, "async")), WRAP_COLUMNS, "- `async`: ", "  ")
                        + wrap_text(code_list(commands_with(protocol, "sync_in_batch")), WRAP_COLUMNS,
                                    "- `sync_in_batch`: ", "  "))
    regions["error-codes"] = wrap_text(code_list(protocol["errorCodes"]))
    regions["on-disk"] = wrap_text(code_list(commands_with(protocol, "on_disk")))
    groups: dict[str, list[str]] = {}
    for command in protocol["commands"]:
        group, rest = command["name"].split(".", 1)
        groups.setdefault(group, []).append(rest)
    catalogue = [f"## 5. Catalogue ({len(protocol['commands'])} commands)", "", "| Group | Commands |", "|---|---|"]
    for group in sorted(groups):
        catalogue.append(f"| {group} | {code_list(groups[group])} |")
    regions["catalogue"] = catalogue
    regions["events"] = wrap_text(code_list(protocol["events"]))
    return regions


def render_commands(protocol: dict) -> str:
    """The whole of commands.md."""
    lines = [
        "# Editor command reference",
        "",
        f"<!-- GENERATED by {TOOL_COMMAND} from {PROTOCOL}; do not edit. -->",
        "",
    ]
    lines += wrap_text(
        f"Every command of `editor.schema` with its flags, summary, arguments and result, generated from `{PROTOCOL}` "
        f"by `{TOOL_COMMAND}`; the CTest entry `agents.skills_up_to_date` fails when the two differ. Do not edit "
        "this file: rerun the tool. How to drive the editor is in `SKILL.md` beside it; the running editor's "
        "`editor.schema` is the living truth.")
    lines.append("")
    lines += wrap_text(
        "Types: `array<T>` is a list of T, `map<string,T>` an object with any keys, `\"a\" | \"b\"` one of the "
        "values, `any` any JSON value. Nested properties read `parent.child`, the properties of array elements "
        "`parent[].child` and those of a map's values `parent.<key>.child`; Required is relative to the parent. A "
        "note led by `parent[]` or `parent.<key>` is about each element or value; `Notes:` before a table or list "
        "is about the arguments or the result as a whole.")
    lines += [
        "",
        f"- protocolVersion: `{protocol['protocolVersion']}`",
        f"- schemaHash: `{protocol['schemaHash']}`",
        f"- commands: {len(protocol['commands'])}",
    ]
    for command in protocol["commands"]:
        lines += ["", f"## `{command['name']}`", "", f"Flags: {code_list(command['flags'])}", ""]
        lines += wrap_text(escape_prose(command["summary"])) if command["summary"].strip() else ["(no summary)"]
        lines += ["", "Arguments:", ""]
        lines += render_arguments(command["args"])
        lines += ["", "Result:", ""]
        lines += render_result(command["result"])
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------------------------------------------
# SKILL.md regions


def find_regions(lines: list[str]) -> tuple[dict[str, tuple[int, int]], list[str]]:
    """{id: (begin line index, end line index)} and the marker errors ('SKILL.md:<line>: ...')."""
    regions: dict[str, tuple[int, int]] = {}
    errors: list[str] = []
    mentioned: set[str] = set()
    open_id: str | None = None
    open_index = -1
    open_is_duplicate = False
    for index, line in enumerate(lines):
        if MARKER_HINT_PATTERN.search(line) is None:
            continue
        where = f"{SKILL}:{index + 1}"
        begin = BEGIN_PATTERN.fullmatch(line)
        end = END_PATTERN.fullmatch(line)
        if begin is None and end is None:
            errors.append(f"{where}: malformed marker line; the form is '<!-- BEGIN GENERATED <id> ({TOOL_COMMAND}) "
                          f"-->' or '<!-- END GENERATED <id> -->' alone on its line")
            continue
        identifier = (begin if begin is not None else end).group(1)
        if identifier not in REGIONS:
            errors.append(f"{where}: unknown generated region '{identifier}' (known: {', '.join(REGIONS)})")
            continue
        mentioned.add(identifier)
        if begin is not None:
            if open_id is not None:
                errors.append(f"{where}: BEGIN of '{identifier}' inside the open region '{open_id}'")
                continue
            open_is_duplicate = identifier in regions
            if open_is_duplicate:
                errors.append(f"{where}: region '{identifier}' appears twice")
            open_id = identifier
            open_index = index
            continue
        if open_id != identifier:
            errors.append(f"{where}: END of '{identifier}' without its BEGIN"
                          + (f" (the open region is '{open_id}')" if open_id is not None else ""))
            continue
        if not open_is_duplicate:
            regions[identifier] = (open_index, index)
        open_id = None
    if open_id is not None:
        errors.append(f"{SKILL}:{open_index + 1}: region '{open_id}' has no END marker")
    for identifier in REGIONS:
        if identifier not in mentioned:
            errors.append(f"{SKILL}: the generated region '{identifier}' is missing")
    return regions, errors


def split_lines(text: str) -> list[str]:
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    return lines


def apply_regions(text: str, generated: dict[str, list[str]]) -> tuple[str | None, list[str], list[str]]:
    """(SKILL.md with every region regenerated or None, marker errors, ids of the regions whose text differs)."""
    lines = split_lines(text.replace("\r\n", "\n"))
    regions, errors = find_regions(lines)
    if errors:
        return None, errors, []
    stale = [identifier for identifier in REGIONS
             if lines[regions[identifier][0] + 1:regions[identifier][1]] != generated[identifier]]
    output: list[str] = []
    cursor = 0
    for begin, end, identifier in sorted((begin, end, identifier) for identifier, (begin, end) in regions.items()):
        output += lines[cursor:begin + 1] + generated[identifier]
        cursor = end
    output += lines[cursor:]
    return "\n".join(output) + "\n", [], stale


# ---------------------------------------------------------------------------------------------------------------
# Rules for the hand-written text


def outside_fences(lines: list[str]) -> list[str]:
    """The lines with fenced code blocks (their fence lines included) blanked; line numbers are kept."""
    blanked = list(lines)
    inside_fence = False
    for index, line in enumerate(blanked):
        if FENCE_PATTERN.match(line):
            inside_fence = not inside_fence
            blanked[index] = ""
        elif inside_fence:
            blanked[index] = ""
    return blanked


def hand_written(lines: list[str]) -> list[str]:
    """The lines of SKILL.md with fenced code blocks and generated regions blanked (line numbers are kept)."""
    regions, errors = find_regions(lines)
    blanked = list(lines)
    if not errors:
        for begin, end in regions.values():
            for index in range(begin + 1, end):
                blanked[index] = ""
    return outside_fences(blanked)


def check_spans(lines: list[str], protocol: dict) -> list[str]:
    """Rule 1: a span that looks like a command of a known group names a command or an event."""
    names = {command["name"] for command in protocol["commands"]}
    events = set(protocol["events"])
    groups = {name.split(".", 1)[0] for name in names}
    text = "\n".join(lines)
    problems = []
    for match in SPAN_PATTERN.finditer(text):
        span = match.group(1).strip()
        tokens = span.split()
        if not tokens or span.endswith(SPAN_FILE_SUFFIXES):
            continue
        first = tokens[0]
        if COMMAND_NAME_PATTERN.fullmatch(first) is None or first.split(".", 1)[0] not in groups:
            continue
        if first in names or first in events:
            continue
        line_number = text.count("\n", 0, match.start()) + 1
        problems.append(f"{SKILL}:{line_number}: `{first}` names no command or event of editor.schema")
    return problems


def check_flags(lines: list[str], protocol: dict) -> list[str]:
    """Rule 2: every flag of the schema appears backticked in the hand-written text."""
    spans = {match.group(1).strip() for match in SPAN_PATTERN.finditer("\n".join(lines))}
    flags: list[str] = []
    for command in protocol["commands"]:
        for flag in command["flags"]:
            if flag not in flags:
                flags.append(flag)
    return [f"{SKILL}: the command flag `{flag}` of editor.schema is not explained (no backticked `{flag}`)"
            for flag in flags if flag not in spans]


def start_table(lines: list[str]) -> range:
    """The line indices of the start table: the first table (a run of lines starting with '|') that holds a flag
    row ('| `--'); empty when no table does. Flag rows of later tables are not the start table's."""
    first = next((index for index, line in enumerate(lines) if FLAG_ROW_PATTERN.match(line)), None)
    if first is None:
        return range(0)
    begin = first
    while begin > 0 and lines[begin - 1].startswith("|"):
        begin -= 1
    end = first
    while end < len(lines) and lines[end].startswith("|"):
        end += 1
    return range(begin, end)


def check_start_table(lines: list[str], flags: list[str]) -> list[str]:
    """Rule 3: the flag rows of the start table (start_table) equal the HELP_TEXT flags."""
    rows: list[str] = []
    problems = []
    for index in start_table(lines):
        match = FLAG_ROW_PATTERN.match(lines[index])
        if match is None:
            continue
        if match.group(1) in rows:
            problems.append(f"{SKILL}:{index + 1}: a second row for `{match.group(1)}`")
            continue
        rows.append(match.group(1))
    if not flags:
        problems.append(f"{OPTIONS_SOURCE}: HELP_TEXT lists no flag (no line starting with '  --')")
    if not rows:
        problems.append(f"{SKILL}: the start table has no flag row ('| `--...')")
    if not flags or not rows:
        return problems
    for flag in flags:
        if flag not in rows:
            problems.append(f"{SKILL}: `{flag}` is in the HELP_TEXT of {OPTIONS_SOURCE} but has no row in the "
                            "start table")
    for row in rows:
        if row not in flags:
            problems.append(f"{SKILL}: the start table has a row for `{row}`, which the HELP_TEXT of "
                            f"{OPTIONS_SOURCE} does not list")
    return problems


def check_hand_written(text: str, protocol: dict, flags: list[str]) -> list[str]:
    lines = hand_written(split_lines(text.replace("\r\n", "\n")))
    return check_spans(lines, protocol) + check_flags(lines, protocol) + check_start_table(lines, flags)


# ---------------------------------------------------------------------------------------------------------------
# Reference rules for AGENTS.md and the code-lane skills


def line_of(text: str, offset: int) -> int:
    """The 1-based line of a character offset in text."""
    return text.count("\n", 0, offset) + 1


def front_matter(lines: list[str]) -> dict[str, tuple[int, str]] | None:
    """{key: (1-based line, value)} of the top-level keys of a '---' front matter block, None when the text has
    none. A value is stripped of one pair of surrounding quotes; a block scalar ('>', '|' or nothing after the
    colon) takes its indented continuation lines, joined by spaces. Only what the reference rules read is
    understood: no YAML library is used."""
    if not lines or lines[0].strip() != "---":
        return None
    closing = next((index for index in range(1, len(lines)) if lines[index].strip() == "---"), None)
    if closing is None:
        return None
    keys: dict[str, tuple[int, str]] = {}
    current: str | None = None
    for index in range(1, closing):
        line = lines[index]
        match = FRONT_MATTER_KEY_PATTERN.match(line)
        if match is not None:
            current = match.group(1)
            value = match.group(2).strip()
            keys[current] = (index + 1, "" if value in BLOCK_SCALAR_MARKERS else value)
            continue
        if current is not None and line[:1] in (" ", "\t") and line.strip():
            number, value = keys[current]
            keys[current] = (number, f"{value} {line.strip()}".strip())
    for key, (number, value) in keys.items():
        if len(value) >= 2 and value[0] == value[-1] and value[0] in ("\"", "'"):
            keys[key] = (number, value[1:-1].strip())
    return keys


def section_end(lines: list[str], begin: int) -> int:
    """The index after the section whose heading is lines[begin]: the next heading of the same or a higher
    level, or the end of the text."""
    level = len(HEADING_PATTERN.match(lines[begin]).group(1))
    end = begin + 1
    while end < len(lines):
        following = HEADING_PATTERN.match(lines[end])
        if following is not None and len(following.group(1)) <= level:
            break
        end += 1
    return end


def section_lines(lines: list[str], heading: re.Pattern[str]) -> tuple[int, int] | None:
    """(index of the heading line, section_end of it) for the first heading line matching heading; None when no
    heading line matches."""
    for index, line in enumerate(lines):
        if HEADING_PATTERN.match(line) is not None and heading.match(line) is not None:
            return index, section_end(lines, index)
    return None


class ReferenceIndex:
    """What the reference rules read from the repository, each file read once: exact directory listings,
    the headings, D rows and front matter of Markdown files, the preset and CI job names."""

    def __init__(self, root: pathlib.Path) -> None:
        self.root = root
        self.listings: dict[pathlib.Path, frozenset[str]] = {}
        self.documents: dict[str, list[str] | None] = {}
        self.known_presets: frozenset[str] | None = None
        self.preset_problems: list[str] = []

    def listing(self, directory: pathlib.Path) -> frozenset[str]:
        """The names in a directory, exactly as the file system spells them; empty when it cannot be listed."""
        if directory not in self.listings:
            try:
                self.listings[directory] = frozenset(entry.name for entry in os.scandir(directory))
            except OSError:
                self.listings[directory] = frozenset()
        return self.listings[directory]

    def kind(self, relative: str) -> str | None:
        """'file' or 'directory' for a repository-relative POSIX path (no '.' or '..' segments) whose every
        segment exists with exactly that spelling (a case-insensitive volume does not let `Docs` stand for `docs`),
        None otherwise."""
        current = self.root
        for segment in relative.split("/"):
            if segment not in self.listing(current):
                return None
            current = current / segment
        if current.is_dir():
            return "directory"
        return "file" if current.is_file() else None

    def lines(self, relative: str) -> list[str] | None:
        """The lines of a repository file outside fenced code blocks, None when it is missing (by kind: a name in
        another case is missing on every volume) or not UTF-8."""
        if relative not in self.documents:
            raw = self.raw_lines(relative)
            self.documents[relative] = outside_fences(raw) if raw is not None else None
        return self.documents[relative]

    def raw_lines(self, relative: str) -> list[str] | None:
        """The lines of a repository file as written, None when it is missing (by kind, as for lines) or not
        UTF-8."""
        if self.kind(relative) != "file":
            return None
        try:
            return split_lines((self.root / relative).read_bytes().decode("utf-8").replace("\r\n", "\n"))
        except (OSError, UnicodeDecodeError):
            return None

    def redirect(self, relative: str) -> str | None:
        """The repository path a Markdown stub's 'redirect_to:' front matter points at, None for any other file."""
        if not relative.endswith(".md"):
            return None
        lines = self.raw_lines(relative)
        keys = front_matter(lines) if lines is not None else None
        if keys is None or "redirect_to" not in keys:
            return None
        target = keys["redirect_to"][1]
        return posixpath.normpath(posixpath.join(posixpath.dirname(relative), target))

    def has_heading(self, relative: str, number: str) -> bool:
        """Whether the document has a level 2 to 4 heading numbered exactly number ('7.4' needs '### 7.4 ...'
        or '### 7.4. ...'; '### 7.4 ...' does not stand for '7')."""
        pattern = re.compile(rf"#{{2,4}} {re.escape(number)}\.?(?: |$)")
        return any(pattern.match(line) for line in self.lines(relative) or [])

    def has_decision_row(self, relative: str, decision: str) -> bool:
        """Whether the document has a table row whose first cell is the decision id ('| D15 |')."""
        pattern = re.compile(rf"\|\s*{re.escape(decision)}\s*\|")
        return any(pattern.match(line) for line in self.lines(relative) or [])

    def presets(self) -> frozenset[str]:
        """Every preset name of CMakePresets.json and every job key, job or step name and preset value of
        .github/workflows/*.yml (read with regular expressions, not as YAML)."""
        if self.known_presets is not None:
            return self.known_presets
        names: set[str] = set()
        try:
            presets = json.loads((self.root / PRESETS).read_bytes().decode("utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as error:
            self.preset_problems.append(f"{PRESETS}:1: reference rule 5: cannot be read ({error})")
            presets = {}
        for kind, entries in (presets.items() if isinstance(presets, dict) else []):
            if not kind.endswith("Presets") or not isinstance(entries, list):
                continue
            names.update(entry["name"] for entry in entries
                         if isinstance(entry, dict) and isinstance(entry.get("name"), str))
        workflows = self.root / WORKFLOWS
        paths = sorted(workflows.glob("*.yml")) + sorted(workflows.glob("*.yaml")) if workflows.is_dir() else []
        for path in paths:
            try:
                text = path.read_bytes().decode("utf-8")
            except (OSError, UnicodeDecodeError) as error:
                self.preset_problems.append(f"{WORKFLOWS}/{path.name}:1: reference rule 5: cannot be read ({error})")
                continue
            for line in text.replace("\r\n", "\n").split("\n"):
                job = WORKFLOW_JOB_PATTERN.match(line)
                if job is not None:
                    names.add(job.group(1))
                value = WORKFLOW_VALUE_PATTERN.match(line)
                if value is not None:
                    names.update(WORKFLOW_TOKEN_PATTERN.findall(value.group(1)))
                names.update(WORKFLOW_PRESET_ARGUMENT_PATTERN.findall(line))
        self.known_presets = frozenset(names)
        return self.known_presets


def note_path(prefix: str, name: str) -> str | None:
    """The repository path of a document rule 3 reads, from the path a reference wrote before its name; None
    when that path is not one of the document's (a file of the same name somewhere else is not checked)."""
    if DESIGN_NOTE_PATTERN.fullmatch(name) is not None:
        return f"{DESIGN_DIRECTORY}/{name}" if prefix in ("", "design/", f"{DESIGN_DIRECTORY}/") else None
    return f"docs/{name}" if prefix in ("", "docs/") else None


def blank_parentheses(text: str) -> str:
    """text with every innermost parenthesised aside replaced by spaces (newlines kept), offsets unchanged."""
    return PARENTHESES_PATTERN.sub(lambda match: re.sub(r"[^\n]", " ", match.group(0)), text)


def check_path_span(index: ReferenceIndex, path: str, line: int, span: str) -> list[str]:
    """Rules 1 and 2 for one backticked span. The first segment of a span holding a '/' or a '.' is matched with
    the top-level entries in any case (so `Docs/...` is checked, and fails); a bare word (`ENGINE`, a CMake keyword)
    only when spelled exactly. '.' and '..' segments are resolved before the path is looked up."""
    if PATH_SPAN_PATTERN.fullmatch(span) is None or span.startswith("build/"):
        return []
    first = span.split("/", 1)[0]
    top_level = index.listing(index.root)
    if "/" in span or "." in span:
        if first.casefold() not in {name.casefold() for name in top_level}:
            return []
    elif first not in top_level:
        return []
    wants_directory = span.endswith("/")
    relative = posixpath.normpath(span.rstrip("/"))
    if relative == "." or relative == ".." or relative.startswith("../") or relative.startswith("build/"):
        return []
    kind = index.kind(relative)
    if kind is None:
        return [f"{path}:{line}: reference rule 1: `{span}` does not exist"]
    if wants_directory and kind != "directory":
        return [f"{path}:{line}: reference rule 1: `{span}` is a file; the trailing / names a directory"]
    target = index.redirect(relative) if kind == "file" else None
    if target is not None:
        return [f"{path}:{line}: reference rule 2: `{span}` moved: use {target}"]
    return []


def check_section_reference(index: ReferenceIndex, path: str, text: str, match: re.Match[str]) -> list[str]:
    """Rules 2, 3 and 4 for one '<file>.md <items>' reference: every item, both ends of every range."""
    name = match.group("name")
    relative = note_path(match.group("prefix"), name)
    if relative is None:
        return []
    where = f"{path}:{line_of(text, match.start('name'))}"
    if index.lines(relative) is None:
        return [f"{where}: reference rule 3: `{name}` is cited by section, but {relative} does not exist"]
    target = index.redirect(relative)
    if target is not None:
        return [f"{where}: reference rule 2: `{name}` moved: use {target}"]
    problems = []
    items = blank_parentheses(match.group("items"))
    for item in SECTION_ITEM_PATTERN.finditer(items):
        item_line = line_of(text, match.start("items") + item.start())
        if item.group(0).startswith("D"):
            if not index.has_decision_row(relative, item.group(0)):
                problems.append(f"{path}:{item_line}: reference rule 4: {name} {item.group(0)}: {relative} has no "
                                f"'| {item.group(0)} |' row")
        elif not index.has_heading(relative, item.group(0)):
            problems.append(f"{path}:{item_line}: reference rule 3: {name} {item.group(0)}: {relative} has no "
                            f"heading '## {item.group(0)}' (levels 2 to 4)")
    return problems


def check_reference_file(index: ReferenceIndex, path: str) -> list[str]:
    """Rules 1 to 5 over one checked file: its backticked spans and section references outside fenced blocks."""
    lines = index.lines(path)
    if lines is None:
        return [f"{path}:1: reference rule 6: missing or not UTF-8"]
    text = "\n".join(lines)
    problems = []
    for match in SPAN_PATTERN.finditer(text):
        span = match.group(1).strip()
        line = line_of(text, match.start())
        problems += check_path_span(index, path, line, span)
        if PRESET_SPAN_PATTERN.fullmatch(span) is not None and span not in index.presets():
            problems.append(f"{path}:{line}: reference rule 5: `{span}` is neither a preset of {PRESETS} nor a job, "
                            f"name or preset of {WORKFLOWS}/*.yml")
    for match in SECTION_REFERENCE_PATTERN.finditer(text):
        problems += check_section_reference(index, path, text, match)
    return problems


def check_skill_listing(index: ReferenceIndex) -> list[str]:
    """Rule 6: every skill directory holds a SKILL.md whose front matter names it and describes it, and AGENTS.md
    section 1 lists exactly the skills that exist."""
    problems = []
    skills: list[str] = []
    for name in sorted(index.listing(index.root / SKILLS_DIRECTORY)):
        if not (index.root / SKILLS_DIRECTORY / name).is_dir():
            continue
        skills.append(name)
        skill_path = f"{SKILLS_DIRECTORY}/{name}/SKILL.md"
        lines = index.raw_lines(skill_path)
        if lines is None:
            problems.append(f"{skill_path}:1: reference rule 6: missing or not UTF-8; every skill directory holds a "
                            "SKILL.md")
            continue
        keys = front_matter(lines)
        if keys is None:
            problems.append(f"{skill_path}:1: reference rule 6: no '---' front matter with name and description")
            continue
        number, value = keys.get("name", (1, ""))
        if value != name:
            problems.append(f"{skill_path}:{number}: reference rule 6: the front matter name is '{value}', not the "
                            f"directory name '{name}'")
        number, value = keys.get("description", (1, ""))
        if not value:
            problems.append(f"{skill_path}:{number}: reference rule 6: the front matter has no description")
    lines = index.lines(AGENTS)
    if lines is None:
        return problems
    section = section_lines(lines, re.compile(r"## 1[. ]"))
    if section is None:
        problems.append(f"{AGENTS}:1: reference rule 6: no section 1 ('## 1. ...') to list the skills in")
        return problems
    begin, end = section
    listed: set[str] = set()
    for line_index in range(begin, end):
        for match in SKILL_ROW_PATTERN.finditer(lines[line_index]):
            name = match.group(1)
            listed.add(name)
            if name not in skills or index.kind(f"{SKILLS_DIRECTORY}/{name}/SKILL.md") != "file":
                problems.append(f"{AGENTS}:{line_index + 1}: reference rule 6: section 1 names the skill '{name}', "
                                f"which has no {SKILLS_DIRECTORY}/{name}/SKILL.md")
    for name in skills:
        if name not in listed:
            problems.append(f"{AGENTS}:{begin + 1}: reference rule 6: the skill '{name}' is not listed in section 1 "
                            f"(no `{SKILLS_DIRECTORY}/{name}/...` there)")
    return problems


def section_ten_notes(index: ReferenceIndex) -> tuple[frozenset[str], list[str]]:
    """(the design notes ARCHITECTURE.md section 10 lists, by file name; the problems reading it)."""
    lines = index.lines(ARCHITECTURE)
    if lines is None:
        return frozenset(), [f"{ARCHITECTURE}:1: reference rule 7: missing or not UTF-8"]
    section = section_lines(lines, re.compile(r"## 10[. ]"))
    if section is None:
        return frozenset(), [f"{ARCHITECTURE}:1: reference rule 7: no section 10 ('## 10. ...') listing the design "
                             "notes"]
    text = "\n".join(lines[section[0]:section[1]])
    names = frozenset(match.group(1) for span in SPAN_PATTERN.finditer(text)
                      for match in [SECTION_TEN_NOTE_PATTERN.fullmatch(span.group(1).strip())] if match is not None)
    if not names:
        return names, [f"{ARCHITECTURE}:{section[0] + 1}: reference rule 7: section 10 lists no design note "
                       "(`design/<nn>_<name>.md`)"]
    return names, []


def check_design_references(index: ReferenceIndex, notes: frozenset[str]) -> list[str]:
    """Rule 7: each code-lane skill has exactly one '## Design references' section, and it cites
    `docs/ARCHITECTURE.md` section 10 and a design note section 10 lists, each without a rule 1 to 3 finding."""
    problems = []
    for name in DESIGN_REFERENCE_SKILLS:
        path = f"{SKILLS_DIRECTORY}/{name}/SKILL.md"
        lines = index.lines(path)
        if lines is None:
            problems.append(f"{path}:1: reference rule 7: missing or not UTF-8")
            continue
        headings = [line_index for line_index, line in enumerate(lines) if line.rstrip() == DESIGN_REFERENCES]
        if not headings:
            problems.append(f"{path}:1: reference rule 7: no '{DESIGN_REFERENCES}' heading")
            continue
        if len(headings) > 1:
            problems.append(f"{path}:{headings[1] + 1}: reference rule 7: a second '{DESIGN_REFERENCES}' heading "
                            f"(the first is line {headings[0] + 1})")
            continue
        begin = headings[0]
        # The text up to the end of the section, earlier lines blanked: offsets keep their line numbers.
        text = "\n".join([""] * (begin + 1) + lines[begin + 1:section_end(lines, begin)])
        cites_architecture = False
        cites_note = False
        for match in SECTION_REFERENCE_PATTERN.finditer(text):
            if match.group("tick") is None or check_section_reference(index, path, text, match):
                continue
            items = [item.group(0) for item in SECTION_ITEM_PATTERN.finditer(blank_parentheses(match.group("items")))]
            if f"{match.group('prefix')}{match.group('name')}" == ARCHITECTURE and "10" in items:
                cites_architecture = True
        for span in SPAN_PATTERN.finditer(text):
            value = span.group(1).strip()
            note = SECTION_TEN_NOTE_PATTERN.fullmatch(value)
            if note is None or not value.startswith("docs/") or note.group(1) not in notes:
                continue
            # The sections the span is cited by, if any, must exist too (rule 3).
            reference = SECTION_REFERENCE_PATTERN.match(text, span.start(1))
            if check_path_span(index, path, 0, value) or (
                    reference is not None and check_section_reference(index, path, text, reference)):
                continue
            cites_note = True
        if not cites_architecture:
            problems.append(f"{path}:{begin + 1}: reference rule 7: the section does not cite `{ARCHITECTURE}` "
                            "section 10")
        if not cites_note:
            problems.append(f"{path}:{begin + 1}: reference rule 7: the section cites no design note that "
                            f"{ARCHITECTURE} section 10 lists")
    return problems


def check_references(root: pathlib.Path) -> list[str]:
    """Every finding of the reference rules 1 to 7, one 'path:line: reference rule <n>: message' each."""
    index = ReferenceIndex(root)
    problems: list[str] = []
    for path in REFERENCE_FILES:
        problems += check_reference_file(index, path)
    index.presets()     # read even when no checked file names a preset, so an unreadable input is always reported
    problems += index.preset_problems
    problems += check_skill_listing(index)
    notes, note_problems = section_ten_notes(index)
    problems += note_problems + check_design_references(index, notes)
    return problems


# ---------------------------------------------------------------------------------------------------------------
# Generate and check


def expected_outputs(root: pathlib.Path) -> tuple[dict, list[str], str, str | None, list[str], list[str]]:
    """(protocol, HELP_TEXT flags, current SKILL.md, regenerated SKILL.md or None, marker errors, stale regions)."""
    protocol = load_protocol(root)
    flags = help_flags(root)
    skill = read_text(root, SKILL)
    regenerated, errors, stale = apply_regions(skill, render_regions(protocol))
    return protocol, flags, skill, regenerated, errors, stale


def check(root: pathlib.Path) -> list[str]:
    """Every difference and broken rule, one 'path: message' each ('path:line: reference rule <n>: message' for a
    reference finding); empty when everything is up to date."""
    protocol, flags, skill, _, errors, stale = expected_outputs(root)
    problems = list(errors)
    if "\r" in skill:
        problems.append(f"{SKILL}: CRLF line ends; the file uses LF")
    for identifier in stale:
        problems.append(f"{SKILL}: the generated region '{identifier}' differs from {PROTOCOL}")
    commands_path = root / COMMANDS
    if not commands_path.is_file():
        problems.append(f"{COMMANDS}: missing")
    elif commands_path.read_bytes() != render_commands(protocol).encode("utf-8"):
        problems.append(f"{COMMANDS}: differs from what {PROTOCOL} gives (stale, or edited by hand)")
    problems += check_hand_written(skill, protocol, flags)
    problems += check_references(root)
    return problems


def write_if_changed(path: pathlib.Path, text: str) -> bool:
    data = text.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return True


def generate(root: pathlib.Path) -> tuple[list[str], list[str]]:
    """Writes both outputs; (paths written, problems of the hand-written text and the reference rules).
    InputError writes nothing."""
    protocol, flags, _, regenerated, errors, _ = expected_outputs(root)
    if regenerated is None:
        raise InputError("\n".join(errors))
    commands = render_commands(protocol)
    written = []
    if write_if_changed(root / SKILL, regenerated):
        written.append(str(SKILL))
    if write_if_changed(root / COMMANDS, commands):
        written.append(str(COMMANDS))
    return written, check_hand_written(regenerated, protocol, flags) + check_references(root)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate the editor-ai-control skill's catalogue from "
                                                 "editor.schema and check the references of AGENTS.md and the "
                                                 "code-lane skills.")
    parser.add_argument("--check", action="store_true",
                        help="write nothing; exit 1 when an output is not up to date or a rule (the editor skill's "
                             "or a reference rule) is broken")
    parser.add_argument("--root", type=pathlib.Path, default=ROOT, help="repository root (default: this checkout)")
    arguments = parser.parse_args(argv)
    try:
        if arguments.check:
            problems = check(arguments.root)
            for problem in problems:
                print(problem, file=sys.stderr)
            if problems:
                print(f"fix the hand-written text, or rerun {TOOL_COMMAND} for the generated parts", file=sys.stderr)
            return 1 if problems else 0
        written, problems = generate(arguments.root)
    except InputError as error:
        for line in str(error).split("\n"):
            print(line, file=sys.stderr)
        return 2
    print(f"wrote {', '.join(written)}" if written else "the skill files are up to date")
    for problem in problems:
        print(problem, file=sys.stderr)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
