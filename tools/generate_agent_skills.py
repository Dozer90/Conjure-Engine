#!/usr/bin/env python3
"""Generates the editor-ai-control agent skill's catalogue from the editor's command schema (04_editor.md D15).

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

Standard library only; run it with python -I. The files are read and written as UTF-8 with LF line ends.

Usage:
    python tools/generate_agent_skills.py            # rewrite the generated regions and commands.md
    python tools/generate_agent_skills.py --check    # exit 1 with one 'path: message' line per difference
    python tools/generate_agent_skills.py --root <dir>   # another repository root (the self-test's fake trees)

Generating applies the three rules to the file it wrote too and reports what they find.

Exit codes: 0 up to date (or written) with every rule kept, 1 a difference (--check) or a broken rule (both modes;
a generate run has still written its files), 2 an input that cannot be used (a missing or malformed protocol dump,
an unknown schema keyword, no HELP_TEXT, a broken marker when generating); with 2 nothing is written.
"""

from __future__ import annotations

import argparse
import json
import pathlib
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
    "maximum", "minItems", "maxItems",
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
    """The notes of a schema node itself: its description, its bounds, then what its other keys hold when it also
    names properties (a node without properties shows that in its type, map<string,T>)."""
    notes = []
    if node.get("description"):
        notes.append(escape_prose(one_line(node["description"])))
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


def hand_written(lines: list[str]) -> list[str]:
    """The lines of SKILL.md with fenced code blocks and generated regions blanked (line numbers are kept)."""
    regions, errors = find_regions(lines)
    blanked = list(lines)
    if not errors:
        for begin, end in regions.values():
            for index in range(begin + 1, end):
                blanked[index] = ""
    inside_fence = False
    for index, line in enumerate(blanked):
        if FENCE_PATTERN.match(line):
            inside_fence = not inside_fence
            blanked[index] = ""
        elif inside_fence:
            blanked[index] = ""
    return blanked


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
# Generate and check


def expected_outputs(root: pathlib.Path) -> tuple[dict, list[str], str, str | None, list[str], list[str]]:
    """(protocol, HELP_TEXT flags, current SKILL.md, regenerated SKILL.md or None, marker errors, stale regions)."""
    protocol = load_protocol(root)
    flags = help_flags(root)
    skill = read_text(root, SKILL)
    regenerated, errors, stale = apply_regions(skill, render_regions(protocol))
    return protocol, flags, skill, regenerated, errors, stale


def check(root: pathlib.Path) -> list[str]:
    """Every difference and broken rule, one 'path: message' each; empty when everything is up to date."""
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
    return problems


def write_if_changed(path: pathlib.Path, text: str) -> bool:
    data = text.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return True


def generate(root: pathlib.Path) -> tuple[list[str], list[str]]:
    """Writes both outputs; (paths written, problems of the hand-written text). InputError writes nothing."""
    protocol, flags, _, regenerated, errors, _ = expected_outputs(root)
    if regenerated is None:
        raise InputError("\n".join(errors))
    commands = render_commands(protocol)
    written = []
    if write_if_changed(root / SKILL, regenerated):
        written.append(str(SKILL))
    if write_if_changed(root / COMMANDS, commands):
        written.append(str(COMMANDS))
    return written, check_hand_written(regenerated, protocol, flags)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate the editor-ai-control skill's catalogue from "
                                                 "editor.schema.")
    parser.add_argument("--check", action="store_true", help="write nothing; exit 1 when an output is not up to date")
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
