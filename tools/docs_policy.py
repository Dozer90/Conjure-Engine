"""Keep published documentation about the engine, without internal planning provenance.

findings() reports every citation form; check_docs fails on them. sanitize() removes citations only from text
generated out of source comments: authored pages are never rewritten, their authors rephrase what findings() reports.
"""

from __future__ import annotations

import html
import pathlib
import re

DESIGN_RECORDS = pathlib.Path(__file__).resolve().parent.parent / "docs" / "design"

PLANNING_FILE = re.compile(
    r"(?i)(?:(?<![\w-])(?:docs[/\\])?(?:design|reviews)[/\\][^\s`<>),;]*"
    r"|\b(?:0\d|1\d)[a-z]?_[a-z][a-z0-9_-]*(?:\.md)?\b"
    r"|(?:docs[/\\])?(?-i:ARCHITECTURE|CONVENTIONS|DESIGN_DOC)\.md\b"
    r"|\b(?:AGENTS|CLAUDE|SKILL)\.md\b"
    r"|\.(?:claude|codex|agents)[/\\][^\s`<>),;]+"
    r"|\bdecision-records\.md\b)"
)
DECISION_PREFIXES = "ABCDGPRS"


def design_ids(records: pathlib.Path = DESIGN_RECORDS) -> list[str]:
    """Every decision id the design records define, the first cell of a "| D15 |" table row, longest first.

    Matching only the ids that exist keeps names of the same shape untouched: the D65 white point, C17, P99, and
    MSVC warning C4251. Without the records (a partial checkout) every prefix letter with one to three digits counts.
    Three digits cover the UI design's D100 onwards.
    """
    ids = set()
    for record in sorted(records.glob("*.md")):
        ids.update(re.findall(r"(?m)^\|[ \t]*([A-Z]\d{1,3})[ \t]*\|", record.read_text(encoding="utf-8")))
    return sorted(ids, key=lambda value: (-len(value), value))


# The design records' decision ids (A7, B9, D15, R62, S11), the code sweep's findings (F123) and its flaky-test
# items (FT7).
_IDS = design_ids()
DECISION_ID = re.compile(r"(?<![\w:])(?:(?:" + ("|".join(_IDS) if _IDS else "[" + DECISION_PREFIXES + r"]\d{1,3}")
                         + r")(?:\.\d+)*|F\d{3,}|FT\d+)(?![\w])")
# Unit names such as W3-CS-L4 have multiple suffixes. Keep subtractions like W5-X intact.
WAVE_UNIT = r"W\d+[A-Z]?-[A-Z]{2,}(?:-[A-Z0-9]+)+"
WAVE = re.compile(rf"(?i)\b(?:(?-i:{WAVE_UNIT})(?:[ \t]+and[ \t]+-(?-i:[A-Z]))?\b"
                  r"|(?:later|lower|higher|per)[- ]waves?\b|waves?"
                  r"[- ]+\d+[a-z]?(?:\s*(?:to|and|[-–])\s*\d+[a-z]?)?)")
PROVENANCE = re.compile(r"(?i)\b(?:code[- ]sweep(?:\s+F\d+)?|lead architect|area [A-H] judge"
                        r"|binding design|binding record|binding text|design[- ]records?|decision[- ]records?"
                        r"|wave (?:plan|gates)"
                        r"|cross-area (?:decisions?|resolutions?)"
                        r"|AI[- ](?:authored|design decisions?|planning))\b")
BARE_AUTHORITY = re.compile(r"(?i)\b(?:CONVENTIONS|ARCHITECTURE|DESIGN_DOC)\s+\d+(?:\.\d+)*")
# Keep singular locators distinct from counts ("10 items 2 seconds later"). Consume the connector in
# "the rules of 06 section 6" and both spellings of a lettered item, even across a line wrap.
WORD_GAP = r"(?:[ \t]+|[ \t]*\r?\n[ \t]*)"
SHORTHAND = re.compile(r"(?<![\w.])(?i:(?:of[ \t]+)?(?:doc[ \t]+)?)(?:0\d|1\d)[a-z]?"
                       rf"(?:{WORD_GAP}(?i:item|section|step){WORD_GAP}\d+(?:\.\d+)*(?:\([a-z]\)|[a-z]?\b)"
                       r"|[ \t]+(?:\d+(?:\.\d+)+|[" + DECISION_PREFIXES + r"]\d{1,3}\b)"
                       r"(?:[ \t]+steps?[ \t]+[\d, and-]+)?)")
SWEEP_ID = re.compile(r"(?i)\bcode[- ]sweep\s+(?-i:F\d{3,}|FT\d+)\b")
# Rollout labels and the owner's sign-offs: the plan's phases and grafts, its memos, and the owner's decisions.
ROLLOUT = re.compile(r"(?i)\b(?:phase[ \t]+\d+[a-z]?(?:[ \t]+(?:memo(?:,[ \t]*correction[ \t]+\d+)?"
                     r"|owner[ \t]+checkpoint|as[ \t]+built))?|graft[ \t]+\d+|owner[ \t]+checkpoint"
                     r"|owner[ \t]+decision(?:[ \t]+[A-Z]+(?:-[A-Z]+)+)?|the[ \t]+owner's[ \t]+render"
                     r"|lane[ \t]+L\d+)\b")
# A design record named by its topic with a section: "(anti-aliasing design 3.5)", "render-settings design 3.5".
DESIGN_SECTION = re.compile(r"(?i)(?:\b[\w-]+[ \t]+)?\bdesign[ \t]+\d+(?:\.\d+)+\b")
APPROVAL = re.compile(r"(?i)\bthe owner can approve\b")
# A design section is cited bare: "3.16.12" anywhere (three levels, a section of 3 or above), or "3.14" as an item of
# a parenthesis, "(3.14, 3.15)", "(3.16.12: why)". Two-level numbers count only in parentheses that hold no plain
# value (_section_items), so "(2.4, 1.2, 0.36)", "(4.5)", "(4.5:1)", and "section 4.2" stay. A parenthesis item may
# also start 10 to 19, as the sections of the longer design documents do ("(12.1.14, 12.1.15)").
SECTION_NUMBER = r"(?:[2-9]|1\d)\.[1-9]\d?(?:\.[1-9]\d?)?"
NESTED_SECTION = re.compile(r"(?<![\w.])[3-9]\.[1-9]\d?\.[1-9]\d?(?:'s\b)?(?![\w%]|\.\d)")
SECTION_ITEM = re.compile(r"^\s*(?:(?:0\d|1\d)[a-z]?\s+)?(?:sections?\s+)?" + SECTION_NUMBER
                          + r"(?:\s+(?:and|to)\s+" + SECTION_NUMBER + r")*"
                          + r"(?:\s+steps?\s+\d+(?:\s*(?:,|and|to|-)\s*\d+)*)?(?='s\b|\s*:(?!\d)|\s*$)")
PLAIN_VALUE = re.compile(r"^\s*[-+]?\d+(?:\.\d+)*[a-z%]*\s*$")
# In "(09 item 15(j))" the letter belongs to the locator inside the outer parentheses.
PARENTHESIS = re.compile(r"\(((?:[^()]|(?<=\d)\([a-z]\))*)\)")
# Code is never searched for bare section numbers: a version or a value in code is not a citation.
INLINE_CODE = re.compile(r"(`+)(?!`).+?(?<!`)\1(?!`)|<code\b[^>]*>.*?</code>", re.IGNORECASE)
FENCE = re.compile(r"^[ \t]*(?:>[ \t]?)*[ \t]*(`{3,}|~{3,})")
AUTHORING = re.compile(r"(?i)\b(?:the design(?:'s)?|design (?:documents?|notes?|rules?|decisions?|gates?)"
                       r"|(?:agent |authoring )?skills?|agent instructions)\b")
LOCATOR = r"(?:[ \t]+(?:sections?[ \t]+)?\d+(?:\.\d+)*(?:[ \t]+(?:and|to|item)[ \t]+\d+(?:\.\d+)*)?)*"
REFERENCE = re.compile(r"`?(?:" + PLANNING_FILE.pattern.replace("(?i)", "") + r")`?" + LOCATOR,
                       re.IGNORECASE)


def _section_items(content: str) -> bool:
    """True when a parenthesis cites design sections: items shaped as section numbers and no item a plain value.

    A lone two-level number counts only as a section of 3 ("(3.15)"), or ahead of words ("(4.2: why)"), since a
    number such as "(4.5)" alone may be a value.
    """
    items = re.split(r"[,;]", content)
    sections = [item for item in items if SECTION_ITEM.match(item)]
    if not sections or any(PLAIN_VALUE.match(item) and not SECTION_ITEM.match(item) for item in items):
        return False
    lone = sections[0].strip()
    return (len(sections) > 1 or not PLAIN_VALUE.match(lone) or lone.count(".") > 1
            or re.sub(r"^(?:(?:0\d|1\d)[a-z]?\s+)?(?:sections?\s+)?", "", lone).startswith("3."))


def _cites_sections(line: str) -> bool:
    prose = INLINE_CODE.sub("", line)
    return bool(NESTED_SECTION.search(prose)) or any(_section_items(match.group(1))
                                                     for match in PARENTHESIS.finditer(prose))


# Within a code expression the same spelling can be a subtraction. Preserve the expression while
# still checking a label quoted on its own and any citations in the surrounding text.
_SUBTRACTION = re.compile(rf"(?:=|\breturn\b)[ \t]*{WAVE_UNIT}\b")


def _mask_subtractions(span: str) -> str:
    """Read "v = W5-AB-CD" in a code span as an expression, keeping any decision id or finding it holds.

    The mask stops the expression reading as a wave label; "v = W5-AB-D12" still cites D12, and the id is checked.
    """
    return _SUBTRACTION.sub(lambda match: " ".join(["expression", *DECISION_ID.findall(match[0])]), span)


def _mask_grid_square(span: re.Match) -> str:
    """Only a whole Markdown code span can be a tile name. Leave escaped backticks and longer spans alone."""
    if span.start() and span.string[span.start() - 1] in "\\`":
        return span[0]
    return "`square`" if re.fullmatch(r"(`+)[A-F][1-6]\1", span[0]) else span[0]


def findings(text: str, *, page: str = "") -> list[tuple[int, str]]:
    """Return source lines containing forbidden provenance, including code-span citations.

    Planning files, decision ids and the other labels are searched everywhere, code included; bare section numbers
    only in prose, where a version or a value is not written in code.
    """
    # Grid Sweeper names its tiles like decision ids. Match literal Markdown before decoding HTML, and use the
    # masked copy only for decision ids outside fences. Keep the original lines for all other checks and messages.
    squares = None
    if re.fullmatch(r"docs/api/grid-sweeper-[^/\\]+\.md", page):
        squares = html.unescape(INLINE_CODE.sub(_mask_grid_square, text)).splitlines()
    text = html.unescape(text)
    # A locator can wrap across lines. Report it against the line where it starts. Search again from just after each
    # match's start, not its end: a wrapped worded locator ("06 section\n12") can hold the start of another ("12 4.5").
    shorthand_lines = set()
    offset = 0
    number = 1
    position = 0
    while (match := SHORTHAND.search(text, position)) is not None:
        number += text.count("\n", offset, match.start())
        offset = match.start()
        shorthand_lines.add(number)
        position = match.start() + 1
    result = []
    fence = ""
    for index, line in enumerate(text.splitlines(), 1):
        opening = FENCE.match(line)
        if opening and (not fence or opening.group(1).startswith(fence)):
            fence = "" if fence else opening.group(1)
            in_code = True
        else:
            in_code = bool(fence)
        checked = INLINE_CODE.sub(lambda span: _mask_subtractions(span[0]), line) if "W" in line else line
        ids = squares[index - 1] if squares is not None and not in_code else checked
        if index in shorthand_lines or DECISION_ID.search(ids) or any(pattern.search(checked) for pattern in (
            PLANNING_FILE, WAVE, PROVENANCE, BARE_AUTHORITY, AUTHORING, ROLLOUT, APPROVAL,
            DESIGN_SECTION
        )) or (not in_code and _cites_sections(line)):
            result.append((index, line.strip()))
    return result


# What a removed citation leaves behind: an empty parenthesis, one that opens on a conjunction or closes after a
# dangling word, a bare "(decision)", ".NET" glued to the word before it, a list that ends on "and.". Searched in
# prose only, with inline code read as a word; "update()" and other calls are not empty parentheses.
BROKEN_PROSE = re.compile(r"(?<![\w>\]*])\(\s*\)|\(\s+(?:and|or|of)\b|[\w,;:][ \t]+\)|\((?:decisions?|decision of)\)"
                          r"|\b(?!(?:Paint|ASP)\.NET)[A-Za-z]+\.NET\b|,[ \t]+and\.")


def broken_prose(text: str) -> list[tuple[int, str]]:
    """Return lines of prose that hold what a removed citation leaves behind (see BROKEN_PROSE)."""
    result = []
    fence = ""
    for index, line in enumerate(html.unescape(text).splitlines(), 1):
        opening = FENCE.match(line)
        if opening and (not fence or opening.group(1).startswith(fence)):
            fence = "" if fence else opening.group(1)
            continue
        if fence:
            continue
        if BROKEN_PROSE.search(INLINE_CODE.sub("code", line)):
            result.append((index, line.strip()))
    return result


def _reference_fragments(text: str, ids: bool = True) -> str:
    """Remove citation fragments; a bare decision id only when ids is set (inside a parenthesis)."""
    text = REFERENCE.sub("", text)
    text = BARE_AUTHORITY.sub("", text)
    text = SHORTHAND.sub("", text)
    text = SWEEP_ID.sub("", text)
    if ids:
        text = DECISION_ID.sub("", text)
    text = WAVE.sub("", text)
    text = ROLLOUT.sub("", text)
    text = DESIGN_SECTION.sub("", text)
    text = NESTED_SECTION.sub("", text)
    return text


def _without_section_items(content: str) -> str:
    """Drop the section-number items of a parenthesis, and a section that leads an item ("3.14: why" keeps "why")."""
    kept = []
    for item in re.split(r"([,;])", content):
        if item in (",", ";"):
            kept.append(item)
            continue
        match = SECTION_ITEM.match(item)
        kept.append(item[match.end():].lstrip(" :") if match else item)
    return re.sub(r"(?:\s*[,;])+(?=\s*[,;]|\s*$)|^\s*[,;]+", "", "".join(kept))


def _parenthesis(match: re.Match) -> str:
    content = match.group(1)
    sections = _section_items(content)
    if not sections and not any(pattern.search(content) for pattern in (
        PLANNING_FILE, DECISION_ID, WAVE, PROVENANCE, BARE_AUTHORITY, SHORTHAND, ROLLOUT, NESTED_SECTION,
        DESIGN_SECTION
    )):
        return match.group(0)
    cleaned = " ".join(content.split())
    if sections:
        cleaned = _without_section_items(cleaned)
    cleaned = _reference_fragments(cleaned)
    cleaned = re.sub(r"(?i)\b(?:code sweep|design record|cross-area decisions?|binding design)\b", "", cleaned)
    meaningful = re.sub(r"(?i)\b(?:and|or|of|the|see|doc|sections?|items?|decisions?|to|from|as|in|above|below|rule)\b",
                        "", cleaned)
    meaningful = re.sub(r"[\d\W_]+", "", meaningful)
    if not meaningful:
        return ""
    cleaned = re.sub(r"^[\s,;:–-]+|[\s,;:–-]+$", "", cleaned)
    return "(" + cleaned + ")"


def sanitize(text: str) -> str:
    """Remove citations/plan labels from text generated out of source comments, keeping the clauses around them.

    A decision id is removed inside a parenthesis or after a planning-file reference, never from running prose,
    where "C17" or "P99" may be meant: findings() reports such a line instead. Markdown hard breaks survive.
    """
    literals = []

    def protect(value: str) -> str:
        literals.append(value)
        return f"DOCS_LITERAL_{len(literals) - 1}_END"

    # Keep examples and their string/regex literals intact. Prose citations in inline
    # code are still cleaned, because they are precisely the unwanted references.
    lines = text.splitlines(keepends=True)
    outside = []
    fenced = []
    fence = ""
    for line in lines:
        # GitHub alerts and nested blockquotes keep their fences behind `>` prefixes.
        content = re.sub(r"^(?:[ \t]*>[ \t]?)+", "", line)
        opening = re.match(r"^[ \t]*(`{3,}(?!.*`)|~{3,})", content)
        if not fence and opening:
            fence = opening.group(1)
            fenced = [line]
        elif fence:
            fenced.append(line)
            if content.strip().startswith(fence) and set(content.strip()) == {fence[0]}:
                outside.append(protect("".join(fenced)) + "\n")
                fence = ""
        else:
            outside.append(line)
    if fenced and fence:
        outside.append(protect("".join(fenced)))
    text = "".join(outside)
    # These source-comment comparisons carry useful contracts; express those
    # contracts directly rather than publishing the history of their wording.
    replacements = {
        "; the design's \"forward declarations only\" is otherwise kept.":
            "; the remaining engine and module types use forward declarations only.",
        '(design rule)': '',
        'Every value marked "tunable" in the design has its default here.':
            'Default values for tunable settings are defined here.',
        "Bake sizes; the defaults are the design's.": "Bake sizes and their defaults.",
        "(the design's signature omitted it, but a non-square viewport cannot be unprojected without it)":
            "(a non-square viewport requires the aspect ratio for unprojection)",
        "asserts too (3.5)": "asserts too",
        "Checks the rules of 3.15 and returns every violation": "Checks the theme rules and returns every violation",
        "state is rebuilt as 3.14 draws it": "state is rebuilt as the default layout draws it",
        "so the owner can approve the states the mockup does not draw":
            "so the states the mockup does not draw can be reviewed",
    }
    def replace_link(match: re.Match) -> str:
        label, target = match.group(1), match.group(2)
        if not PLANNING_FILE.search(target):
            return match.group(0)
        return "" if PLANNING_FILE.search(label) or PROVENANCE.search(label) else label

    text = re.sub(r"\[([^\]\n]+)\]\(([^)\s]+)(?:\s+[^)]*)?\)", replace_link, text)
    text = INLINE_CODE.sub(lambda span: span[0] if findings(span[0]) else protect(span[0]), text)
    # Standalone references and directive tables are navigation to unpublished material.
    lines = []
    dropping_bullet = False
    for line in text.splitlines():
        if re.match(r"^\s*[-*]\s+(?:design records?:|`(?:AGENTS\.md|\.claude/skills))", line, re.I):
            dropping_bullet = True
            continue
        if dropping_bullet:
            if line.startswith(("  ", "\t")) or not line.strip():
                continue
            dropping_bullet = False
        if line.lstrip().startswith("|") and re.search(
            r"(?i)\|\s*(?:Wave|Decision records?|Agent guide|`AGENTS\.md`|`\.claude/skills[^|]*`)\s*\|", line
        ):
            continue
        lines.append(line)
    text = "\n".join(lines)
    previous = None
    while previous != text:
        previous = text
        text = PARENTHESIS.sub(_parenthesis, text)
    text = _reference_fragments(text, ids=False)
    text = re.sub(r"(?i)\b(?:and |or )?(?:code[- ]sweep|binding design|binding record|design records?)\b", "", text)
    text = re.sub(r"`\s*`", "", text)
    text = re.sub(r"(?<=\S)[ \t]{2,}(?=\S)", " ", text)
    text = re.sub(r"[ \t]+([,;:])", r"\1", text)
    text = re.sub(r"[ \t]+\.(?=\s|$)", ".", text)
    text = re.sub(r"\(\s*[,;:]\s*", "(", text)
    text = re.sub(r"[,;:]\s*\)", ")", text)
    text = re.sub(r"(?m)^[ \t]*[-*][ \t]*$\n?", "", text)
    text = re.sub(r"\n{3,}", "\n\n", text)
    for original, replacement in replacements.items():
        pattern = re.escape(original).replace(r"\ ", r"\s+")
        text = re.sub(pattern, lambda match: replacement, text)
    text = re.sub(r"[ \t]+([,;:])", r"\1", text)
    text = re.sub(r"(?<=\S)[ \t]{2,}(?=\S)", " ", text)
    for index, value in enumerate(literals):
        text = text.replace(f"DOCS_LITERAL_{index}_END", value.rstrip("\n"))
    return text.strip()
