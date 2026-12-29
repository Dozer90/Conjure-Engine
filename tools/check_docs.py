#!/usr/bin/env python3
"""Check the documentation contract in .claude/skills/write-docs/SKILL.md.

Checks every page the site publishes (each Markdown file under docs/ that MkDocs's own exclusions and the
exclude_docs patterns of mkdocs.yml leave in): relative documentation links and anchors, wiki boundaries, alert
syntax, unfinished markers and planning metadata. Also checks include-path code spans for every public header and
scope/module handbook coverage. Badges and page-length limits are not required.
Exit 0 when clean, or 1 with one line per problem. No documentation packages are needed.
"""

from __future__ import annotations

import html
import os
import pathlib
import re
import sys
import unicodedata
from urllib.parse import unquote, urlsplit

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import docs_csharp
import docs_policy
import docs_components
import docs_redirects

ROOT = pathlib.Path(__file__).resolve().parent.parent
DOCS = ROOT / "docs"
API_DOCS = DOCS / "api"
HANDBOOK_DOCS = DOCS / "handbook"
MODULE_SRC_ROOT = ROOT / "engine" / "src"

LINK_PATTERN = re.compile(r"\]\((<?[^)\s]+>?)(?:\s+\"[^\"]*\")?\)")
REFERENCE_DEFINITION = re.compile(r"^ {0,3}\[(?!\^)[^\]\n]+\]:[ \t]*<?([^\s>]+)>?", re.MULTILINE)
HTML_LINK = re.compile(r"\b(?:href|src)\s*=\s*(?:\"([^\"]*)\"|'([^']*)')", re.IGNORECASE)
FENCE_OPENING = re.compile(r"^[ \t]*(`{3,}(?!.*`)|~{3,})")
CODE_SPAN = re.compile(r"(?<!`)(`+)(?!`)((?:[^\n]|\n(?![ \t]*\n))+?)(?<!`)\1(?!`)")
CODE_LINK = re.compile(r"\[([^\]\n]+)\]\(([^\s)]+)\)")
ALERT_KINDS = {"NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"}
# What a Create with Conjure page must not hold (create_findings). A path counts only where it starts, so a link
# into Learn the Source (../handbook/engine/...) is not an engine path.
CREATE_FORBIDDEN = (
    (re.compile(r"^[ \t]*(?:`{3,}|~{3,})[ \t]*\{?\.?(?:c|cc|cpp|cxx|c\+\+|h|hh|hpp)(?=[\s}]|$)", re.IGNORECASE),
     "a C++ code block"),
    (re.compile(r"\bconjure::"), "the C++ namespace conjure::"),
    # A C++ scope such as renderer::camera (C#'s own global:: alias qualifier aside).
    (re.compile(r"(?<![\w:])(?!conjure::|global::)[A-Za-z_]\w*::(?:<[^>]*>)*[A-Za-z_~]"),
     "a C++ scope name (name::member)"),
    (re.compile(r"#\s*include\b"), "an #include"),
    (re.compile(r"\bCONJURE_[A-Z0-9_]+"), "a C++ macro (CONJURE_...)"),
    (re.compile(r"\b[\w-]+\.(?:h|hh|hpp|inl|cc|cpp|cxx)\b(?![\w-])"), "a C++ header or source file name"),
    (re.compile(r"(?<![\w./-])(?:engine|editor|runtime|managed|tests|tools|cmake|third_party)/[\w.-]+/"),
     "an engine source path"),
)
# The file endings MkDocs treats as pages (mkdocs.utils.markdown_extensions; matched case-sensitively, as it does).
MARKDOWN_SUFFIXES = (".markdown", ".mdown", ".mkdn", ".mkd", ".md")
# What MkDocs leaves out of every site before the exclude_docs patterns: dot files and folders, and templates/.
DEFAULT_EXCLUDES = (".*", "/templates/")
# The mkdocs.yml keys whose pages `mkdocs build` leaves out: excluded pages, and drafts (only `mkdocs serve`
# shows them).
SKIPPED_PAGE_KEYS = ("exclude_docs", "draft_docs")


def blank(text: str) -> str:
    return "".join("\n" if character == "\n" else " " for character in text)


def strip_fences(text: str) -> str:
    """Blank fenced examples without losing source positions or line numbers."""
    lines = text.split("\n")
    fence = ""
    for index, line in enumerate(lines):
        opening = FENCE_OPENING.match(line)
        if not fence and opening:
            fence = opening.group(1)
            lines[index] = blank(line)
        elif fence:
            closing = line.strip()
            if closing.startswith(fence) and set(closing) == {fence[0]}:
                fence = ""
            lines[index] = blank(line)
    return "\n".join(lines)


def strip_code(text: str) -> str:
    """Keep linked code signatures in tables; ordinary code examples are not links."""
    code_free = strip_fences(text)

    def replace_span(match: re.Match) -> str:
        line_start = code_free.rfind("\n", 0, match.start()) + 1
        in_table = code_free[line_start:match.start()].lstrip().startswith("|")
        if in_table and CODE_LINK.search(match.group(2)):
            return " " * len(match.group(1)) + match.group(2) + " " * len(match.group(1))
        return blank(match.group(0))

    return CODE_SPAN.sub(replace_span, code_free)


def link_targets(text: str) -> list[str]:
    code_free = strip_code(text)
    targets = [match.group(1).strip("<>") for match in LINK_PATTERN.finditer(code_free)]
    targets += [match.group(1) for match in REFERENCE_DEFINITION.finditer(code_free)]
    targets += [match.group(1) if match.group(1) is not None else match.group(2)
                for match in HTML_LINK.finditer(code_free)]
    return [html.unescape(target) for target in targets]


def iter_pages(directory: pathlib.Path):
    yield from sorted(directory.rglob("*.md"))


def is_within(path: pathlib.Path, directory: pathlib.Path) -> bool:
    return path == directory or directory in path.parents


def config_patterns(config_text: str, key: str) -> list[str]:
    """The gitignore patterns of one mkdocs.yml key that takes them (exclude_docs, draft_docs): one a line of its
    top-level literal block ('key: |'), without blank and comment lines; none when the key is absent. It reads the
    text, not YAML, so every form it can tell it does not follow (an inline, folded or indicated value, uneven
    indentation, a repeated or quoted key, a merge key, INHERIT) raises ValueError instead of yielding another list
    than MkDocs reads."""
    lines = config_text.removeprefix("\ufeff").splitlines()
    if any(re.match(r"(?:INHERIT|<<)[ \t]*:", line) for line in lines):
        raise ValueError("mkdocs.yml: INHERIT and merge keys are not supported by tools/check_docs.py")
    if any(re.match(rf"[\"']{key}[\"'][ \t]*:", line) for line in lines):
        raise ValueError(f"mkdocs.yml: write {key} as a plain key; tools/check_docs.py does not read quoted keys")
    starts = [index for index, line in enumerate(lines) if re.match(rf"{key}[ \t]*:", line)]
    if not starts:
        return []
    if len(starts) > 1:
        raise ValueError(f"mkdocs.yml: {key} appears more than once")
    if not re.fullmatch(rf"{key}:[ \t]*\|[-+]?[ \t]*", lines[starts[0]]):
        raise ValueError(f"mkdocs.yml: {key} must be a literal block ('{key}: |'), one pattern a line")
    entries = []
    for entry in lines[starts[0] + 1:]:
        if entry.strip() and not entry[:1].isspace():
            break
        if entry.strip():
            entries.append(entry)
    if not entries:
        return []
    # YAML indents with spaces only, and the block's first line sets the indentation of all of them.
    indent = len(entries[0]) - len(entries[0].lstrip(" "))
    patterns = []
    for entry in entries:
        if indent == 0 or len(entry) - len(entry.lstrip(" ")) < indent:
            raise ValueError(f"mkdocs.yml: the lines of {key} must be indented alike, with spaces")
        pattern = entry[indent:].rstrip(" ")
        if not pattern.startswith("#"):
            patterns.append(pattern)
    return patterns


def glob_regex(segment: str) -> str:
    """One path segment of a gitignore pattern as a regular expression: '*' is any run of characters but '/', '?'
    one such character, '[...]' a character class ('[!...]' or '[^...]' negated); everything else is literal.
    Raises ValueError for an unclosed '[' (git and MkDocs drop such a pattern) and for '--' in a class."""
    parts = []
    index = 0
    while index < len(segment):
        character = segment[index]
        if character == "*":
            parts.append("[^/]*")
        elif character == "?":
            parts.append("[^/]")
        elif character == "[":
            end = index + 1
            if end < len(segment) and segment[end] in "!^":
                end += 1
            if end < len(segment) and segment[end] == "]":
                end += 1
            end = segment.find("]", end)
            if end < 0:
                raise ValueError("an unclosed '['")
            content = segment[index + 1:end]
            negated = content[:1] in ("!", "^")
            content = content[1:] if negated else content
            if "--" in content:
                raise ValueError("'--' in a character class")
            # Characters Python's sets would read as nested sets or set operations stay literal.
            content = "".join("\\" + item if item in "[&~|" else item for item in content)
            parts.append("[" + ("^" if negated else "") + content + "]")
            index = end
        else:
            parts.append(re.escape(character))
        index += 1
    return "".join(parts)


def exclude_regex(pattern: str, key: str = "exclude_docs") -> re.Pattern:
    """A gitignore pattern as MkDocs matches it against a file's path under docs/ (git's wildmatch rules): a pattern
    with no slash but a trailing one matches a name at any depth, a leading or inner slash anchors it at docs/, a
    trailing slash takes a folder's whole content, and '**' spans folders (a run of them counts as one); trailing
    spaces are ignored. Negation ('!'), escapes, comments, whitespace other than inner spaces and invalid classes
    raise ValueError instead of being guessed at."""
    refused = f"mkdocs.yml: {key} pattern not supported by tools/check_docs.py: {pattern!r}"
    pattern = pattern.rstrip(" ")
    if (pattern[:1] in ("!", "#", " ", "") or "\\" in pattern
            or any(character.isspace() and character != " " for character in pattern)):
        raise ValueError(refused)
    segments = pattern.split("/")
    if not segments[0]:
        del segments[0]
    elif len(segments) == 1 or (len(segments) == 2 and not segments[1]):
        if segments[0] != "**":
            segments.insert(0, "**")
    folder = len(segments) > 1 and not segments[-1]
    if folder:
        segments[-1] = "**"
    if not segments or not all(segments):
        raise ValueError(refused)
    segments = [segment for index, segment in enumerate(segments)
                if not (segment == "**" and index > 0 and segments[index - 1] == "**")]
    if segments == ["**"] and folder:
        # '**/' alone: everything inside any folder.
        return re.compile(r"^[^/]+/.*$")
    parts = ["^"]
    needs_slash = False
    last = len(segments) - 1
    try:
        for index, segment in enumerate(segments):
            if segment == "**":
                if index == 0 and index == last:
                    parts.append("[^/]+(?:/.*)?")
                elif index == 0:
                    parts.append("(?:.+/)?")
                    needs_slash = False
                elif index == last:
                    parts.append("/.*")
                else:
                    parts.append("(?:/.+)?")
                    needs_slash = True
                continue
            if needs_slash:
                parts.append("/")
            parts.append("[^/]+" if segment == "*" else glob_regex(segment))
            if index == last:
                parts.append("(?:/.*)?")
            needs_slash = True
        parts.append("$")
        return re.compile("".join(parts))
    except (ValueError, re.error) as error:
        raise ValueError(f"{refused} ({error})") from error


def published_pages() -> list[pathlib.Path]:
    """Every Markdown page under docs/ that `mkdocs build` publishes: no default exclusion of MkDocs and no
    exclude_docs or draft_docs pattern of mkdocs.yml (when it exists) matches it. Folders are walked as MkDocs walks
    them, following links. Raises ValueError for a form or pattern it cannot read."""
    skipped = [exclude_regex(pattern) for pattern in DEFAULT_EXCLUDES]
    config = ROOT / "mkdocs.yml"
    if config.is_file():
        text = config.read_text(encoding="utf-8")
        for key in SKIPPED_PAGE_KEYS:
            skipped += [exclude_regex(pattern, key) for pattern in config_patterns(text, key)]
    pages = []
    for folder, folders, files in os.walk(DOCS, followlinks=True):
        folders.sort()
        for name in files:
            if not name.endswith(MARKDOWN_SUFFIXES):
                continue
            path = pathlib.Path(folder) / name
            if not any(regex.match(path.relative_to(DOCS).as_posix()) for regex in skipped):
                pages.append(path)
    return sorted(pages)


def resolve_target(page: pathlib.Path, target: str) -> tuple[pathlib.Path | None, str, str]:
    """Return a local file, fragment and error; external web/mail URLs have no local file."""
    try:
        parsed = urlsplit(target)
    except ValueError:
        return None, "", "invalid link target"
    if parsed.scheme in {"http", "https", "mailto"}:
        return None, "", ""
    if parsed.scheme or parsed.netloc or parsed.path.startswith(("/", "\\")):
        return None, "", "link must be relative"
    path_part = unquote(parsed.path)
    if "\\" in path_part or pathlib.PureWindowsPath(path_part).drive or path_part.startswith("/"):
        return None, "", "link must use a relative URL path"
    destination = (page.parent / path_part).resolve() if path_part else page.resolve()
    if destination.suffix == ".html" and destination.with_suffix(".md").is_file():
        destination = destination.with_suffix(".md")
    if destination.is_dir():
        destination = destination / "index.md"
    elif not destination.exists() and not destination.suffix and destination.with_suffix(".md").is_file():
        destination = destination.with_suffix(".md")
    if not destination.is_file():
        return destination, "", "link target does not exist"
    return destination, unquote(parsed.fragment), ""


def heading_anchors(text: str) -> set[str]:
    """Match Markdown's heading slugs, duplicate suffixes, and explicit/HTML anchors."""
    text = strip_fences(text)
    anchors = set(re.findall(r'\b(?:id|name)\s*=\s*[\"\x27]([^\"\x27]+)', strip_code(text)))
    used: set[str] = set()
    lines = text.splitlines()
    for index, line in enumerate(lines):
        heading = re.match(r"^ {0,3}#{1,6}\s+(.+?)(?:\s+#+)?\s*$", line)
        if heading:
            title = heading.group(1)
        elif index + 1 < len(lines) and line.strip() and re.match(r"^ {0,3}(?:=+|-+)\s*$", lines[index + 1]):
            title = line.strip()
        else:
            continue
        explicit = re.search(r"\{[^}]*#([^\s}]+)[^}]*\}\s*$", title)
        if explicit:
            slug = explicit.group(1)
        else:
            title = re.sub(r"!?\[([^\]]*)\]\([^)]*\)", r"\1", title)
            title = CODE_SPAN.sub(lambda match: html.escape(match.group(2)), title)
            title = re.sub(r"<[^>]*>", "", title)
            title = html.unescape(title)
            title = unicodedata.normalize("NFKD", title).encode("ascii", "ignore").decode()
            slug = re.sub(r"[^\w\s-]", "", title).strip().lower()
            slug = re.sub(r"[-\s]+", "-", slug)
        unique = slug
        suffix = 1
        while unique in used:
            unique = f"{slug}_{suffix}"
            suffix += 1
        used.add(unique)
        anchors.add(unique)
    return anchors


def check_page(page: pathlib.Path, problems: list[str]) -> None:
    text = page.read_text(encoding="utf-8")
    # Both sides resolved, as the checks below compare: a page from MkDocs keeps the docs folder's spelling, which
    # may use a short Windows name such as C:\Users\RUNNER~1, while ROOT is resolved.
    relative = page.resolve().relative_to(ROOT.resolve()).as_posix()
    try:
        redirect = docs_redirects.metadata(text)
    except ValueError as error:
        problems.append(f"{relative}: {error}")
        redirect = None
    if redirect:
        for target in (redirect[0], *redirect[1].values()):
            destination, fragment, error = resolve_target(page, target)
            if error or destination is None or not is_within(destination, DOCS.resolve()):
                problems.append(f"{relative}: redirect must name an existing local documentation page: {target}")
            elif destination.suffix != ".md":
                problems.append(f"{relative}: redirects must point directly to a Markdown page: {target}")
            else:
                try:
                    chained = docs_redirects.metadata(destination.read_text(encoding="utf-8"))
                except ValueError:
                    problems.append(f"{relative}: redirect target contains invalid redirect metadata: {target}")
                    continue
                if chained:
                    problems.append(f"{relative}: redirects must point directly to a Markdown page: {target}")
                elif fragment and fragment not in heading_anchors(destination.read_text(encoding="utf-8")):
                    problems.append(f"{relative}: redirect anchor does not exist: {target}")
    if is_within(page.resolve(), API_DOCS.resolve()) and not redirect:
        for line, what in create_findings(text):
            problems.append(f"{relative}:{line}: {what} on a Create with Conjure page; C++ and engine internals "
                            "belong in Learn the Source")
    for line, _ in docs_policy.findings(text, page=relative):
        problems.append(f"{relative}:{line}: internal planning metadata is not allowed in published documentation")
    for line, _ in docs_policy.broken_prose(text):
        problems.append(f"{relative}:{line}: broken sentence, as a removed citation leaves it (\"()\", \"( and\", "
                        "\"of )\", \"(decision)\", \"word.NET\")")
    for marker in ("TODO", "FIXME", "XXX"):
        if re.search(rf"\b{marker}\b", text):
            problems.append(f"{relative}: contains {marker}")
    code_free = strip_code(text)
    for kind in re.findall(r"^\s*>\s*\[!([^]\n]+)\]", code_free, re.MULTILINE):
        if kind not in ALERT_KINDS:
            problems.append(f"{relative}: unsupported callout [!{kind}]")
    if re.search(r"^\s*(?:!!!|\?\?\?)\s+\w", code_free, re.MULTILINE):
        problems.append(f"{relative}: use GitHub alert syntax for callouts")
    for target in link_targets(text):
        destination, fragment, error = resolve_target(page, target)
        if error:
            problems.append(f"{relative}: {error}: {target}")
        if destination is None:
            continue
        if is_within(page.resolve(), API_DOCS.resolve()):
            forbidden = (DOCS / "design", ROOT / "engine", ROOT / "AGENTS.md")
            if any(is_within(destination, path.resolve()) for path in forbidden):
                problems.append(f"{relative}: wiki link must use the handbook: {target}")
        if not error and fragment and destination.suffix == ".md":
            if fragment not in heading_anchors(destination.read_text(encoding="utf-8")):
                problems.append(f"{relative}: link anchor does not exist: {target}")


def create_findings(text: str) -> list[tuple[int, str]]:
    """The engine internals a Create with Conjure page must not hold, as (line, what): C++ code blocks, the C++
    namespace and other C++ scope names, includes, header and source file names, and engine source paths
    (docs/design/16_documentation.md D1). Learn the Source is the only home for C++; a Create page may still link
    to it."""
    found = []
    for number, line in enumerate(text.splitlines(), start=1):
        for pattern, what in CREATE_FORBIDDEN:
            if pattern.search(line):
                found.append((number, what))
    return found


def check_module_handbook_pages(problems: list[str]) -> None:
    for scope, source in (("engine", MODULE_SRC_ROOT), ("editor", ROOT / "editor" / "src")):
        if not source.exists():
            continue
        for module_dir in sorted(source.iterdir()):
            if not module_dir.is_dir() or module_dir.name.startswith("."):
                continue
            # The editor libraries live in engine/src/editor but belong to the Editor scope.
            page_scope = "editor" if module_dir.name == "editor" else scope
            page = HANDBOOK_DOCS / page_scope / f"{module_dir.name}.md"
            if not page.is_file():
                path = page.relative_to(ROOT).as_posix()
                owner = ("Editor application architecture" if module_dir.name == "editor"
                         else f"{page_scope} module '{module_dir.name}'")
                problems.append(f"{path}: missing handbook page for {owner}")
    try:
        for relative in sorted(docs_components.component_pages(ROOT)):
            if not (DOCS / relative).is_file():
                problems.append("docs/" + relative.as_posix() + ": missing Editor component overview")
    except ValueError as error:
        problems.append(str(error))


def collect_problems() -> list[str]:
    problems: list[str] = []
    try:
        pages = published_pages()
    except ValueError as error:
        problems.append(str(error))
        pages = []
    for page in pages:
        check_page(page, problems)
    check_module_handbook_pages(problems)
    # The C# SDK's /// comments (the reference's text and the IDE's tooltips) and its undocumented members.
    problems.extend(docs_csharp.problems(ROOT))
    return problems


def main() -> int:
    problems = collect_problems()
    if problems:
        print("\n".join(problems))
        print(f"\n{len(problems)} documentation problem(s)")
        return 1
    print("docs.check: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
