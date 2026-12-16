"""The C# API reference, the last section of Create with Conjure, rendered from the C# API model.

docs/generated/csharp_api.json (written from the built SDK by tools/csharp_api_model.py) becomes

    docs/api/csharp/index.md                   the reference's home page: its namespaces
    docs/api/csharp/<Namespace>/index.md       a namespace: its types by kind
    docs/api/csharp/<Namespace>/<Type>.md      a type: declaration, comment, members

and the "C# API Reference" group at the end of the Create with Conjure tab in mkdocs.yml. regenerate_docs.plan calls
plan() and navigation(), so `python tools/docs.py regenerate --check` reports a page that drifted from the model.
Authored text survives in the pages' doc-content regions (purpose, notes).

Two checks guard the comments the pages and the IDE tooltips show (check_docs calls problems()):
  - every /// comment of the shipped SDK (managed/Conjure.Managed) passes the publication policy (docs_policy) and
    names no ticket, commit hash, work lane, "the owner" or build/ path;
  - every documented type and member has a /// summary, except those on the undocumented list
    (docs/generated/csharp_api_undocumented.txt). The list only shrinks: regenerate drops each entry that gained a
    summary or went away, and nothing adds to it, so a new public member needs its summary.
"""

from __future__ import annotations

from collections import defaultdict
import html
import json
import os
import pathlib
import re
from urllib.parse import quote
import xml.etree.ElementTree as etree

import docs_policy

ROOT = pathlib.Path(__file__).resolve().parent.parent
MODEL = pathlib.Path("docs/generated/csharp_api.json")
UNDOCUMENTED = pathlib.Path("docs/generated/csharp_api_undocumented.txt")
SDK_SOURCES = pathlib.Path("managed/Conjure.Managed")
FOLDER = pathlib.Path("docs/api/csharp")
CREATE_HOME = pathlib.Path("docs/api/index.md")
CREATE_TITLE = "Create with Conjure"
TITLE = "C# API Reference"
SCHEMA_VERSION = 1
LEARN = "https://learn.microsoft.com/dotnet/api/"
# The front-matter kinds of the reference's pages: such a page that the model no longer plans is an orphan.
PAGE_KINDS = frozenset({"csharp-reference", "csharp-namespace", "csharp-type"})
NAV_BEGIN = "# BEGIN GENERATED CSHARP NAV"
NAV_END = "# END GENERATED CSHARP NAV"
CREATE_TAB = "  - " + CREATE_TITLE + ":"

# A namespace page's sections: the kind, the heading and the label of the table's first column.
KIND_SECTIONS = (("class", "Classes", "Class"), ("struct", "Structs", "Struct"),
                 ("interface", "Interfaces", "Interface"), ("enum", "Enumerations", "Enumeration"),
                 ("delegate", "Delegates", "Delegate"))
# The tables of a type page, in order, and the member kinds each lists; methods and operators get sections of
# their own (one heading per name, its overloads beneath).
MEMBER_TABLES = (("Constructors", ("constructor",)), ("Fields", ("constant", "field")),
                 ("Properties", ("property", "indexer")), ("Events", ("event",)))
ANCHOR_PREFIXES = {"method": "function", "operator": "operator", "property": "property", "indexer": "property",
                   "field": "field", "constant": "field", "event": "event", "enum_member": "member",
                   "constructor": "constructor"}
CSHARP_KEYWORDS = frozenset((
    "abstract allows as base bool byte char checked class const decimal default delegate double enum event "
    "explicit extern false fixed float get implicit in init int interface internal is long new nint notnull nuint "
    "null object operator out override params private protected public readonly record ref required sbyte scoped "
    "sealed set short static string struct this true uint ulong unmanaged unsafe ushort virtual void where").split())
CODE_TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|\b\d[\w.]*|[A-Za-z_]\w*|\s+|.')
# Base-library types the SDK's comments name in prose without a declaration using them.
BCL_PROSE = {name: "T:System." + name for name in (
    "ArgumentException", "ArgumentNullException", "ArgumentOutOfRangeException", "Exception", "FormatException",
    "IndexOutOfRangeException", "InvalidCastException", "InvalidOperationException", "NotSupportedException",
    "ObjectDisposedException", "OverflowException")}
BCL_PROSE["KeyNotFoundException"] = "T:System.Collections.Generic.KeyNotFoundException"
# What a namespace page says about its namespace until someone writes its purpose region.
NAMESPACE_PURPOSES = {
    "Conjure": "The core of scripting: entities and the scripts on them, the scene, input, time, physics, audio, "
               "cameras, rendering settings, assets, prefabs, modules and diagnostics.",
    "Conjure.Components": "The engine's components as C# structs with the engine's own layout, so a script reads "
                          "and writes them directly through an entity or a component query.",
    "Conjure.Dod": "Data-oriented access for scripts that work on many entities at once: queries that walk the "
                   "matching entities chunk by chunk, with spans over each component's values.",
    "Conjure.Interop": "The few types of the scripting host that the rest of the API hands to scripts: asset ids, "
                       "the script phases, the table of engine entries and the exceptions an engine call throws.",
}
REFERENCE_PURPOSE = (
    "Every type your C# scripts can use, with its members and what each one does. The pages are generated from the "
    "C# SDK itself: each declaration is the one your IDE shows, and each description is the documentation comment "
    "behind its tooltip.")

# Policy additions for the SDK's /// comments: the work around the code, which a game maker cannot look up.
COMMENT_RULES = (
    (re.compile(r"(?<![\w&#])#\d+\b"), "a ticket number"),
    (re.compile(r"(?<![\w-])(?=[0-9a-f]*[a-f])(?=[0-9a-f]*\d)[0-9a-f]{7,40}(?![\w-])"), "a commit hash"),
    (re.compile(r"(?i)\bthe owner(?:'s)?\b"), "the owner"),
    (re.compile(r"(?<![\w./-])build[/\\]"), "a build/ path"),
    (re.compile(r"(?i)\b(?:docs|code|fix|test|tools?|ux)[- ]lanes?\b|\b(?:work|side)[- ]lanes?\b|\blane[- ]?\d+\b"),
     "a work-lane label"),
)

# What the published comments (the model's: the reference's text and the IDE's tooltips) must not hold: the engine's
# layout, which a game maker cannot use. Engine developers keep it in a plain // comment above the /// block. A quoted
# registered name ("conjure.scene.guid") is a value the API takes, so quoted text is not scanned.
LAYOUT_RULES = (
    (re.compile(r"(?i)\bmirror of\b"), "a \"Mirror of\" note"),
    (re.compile(r"\([^()]*\b\d+[ -]bytes?\b[^()]*\)"), "a byte size in parentheses"),
)
# The folders of the engine's public headers name its modules, the first part of a dotted engine name (scene.guid).
ENGINE_MODULES = pathlib.Path("engine/include/conjure")
QUOTED = re.compile(r'"[^"\n]*"|&quot;.*?&quot;')


def casefold_key(text: str) -> tuple[str, str]:
    return text.casefold(), text


def slug(name: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")


def content_region(name: str, text: str) -> str:
    return f"<!-- doc-content:{name}:start -->\n{text.strip()}\n<!-- doc-content:{name}:end -->"


def existing_region(text: str, name: str) -> str | None:
    marker = re.escape(name)
    match = re.search(rf"<!-- doc-content:{marker}:start -->\n(.*?)\n?<!-- doc-content:{marker}:end -->", text,
                      re.DOTALL)
    return match.group(1).strip() if match else None


def href(page: pathlib.Path, target: pathlib.Path, rendered: bool = False, fragment: str = "") -> str:
    """A relative link from page to target: the .md file for Markdown, the .html file for raw HTML."""
    target = target.with_suffix(".html") if rendered else target
    path = quote(pathlib.Path(os.path.relpath(target, page.parent)).as_posix(), safe="/")
    return path + ("#" + fragment if fragment else "")


def learn_url(reference: str) -> str:
    """The Microsoft Learn page of a base-library type or member, from its documentation id."""
    name = reference[2:].split("(", 1)[0].split("~", 1)[0]
    name = re.sub(r"``\d+", "", name).replace("#ctor", "-ctor").replace("`", "-")
    return LEARN + name.lower()


def reference_label(reference: str) -> str:
    """A base-library member as prose names it: "Object.ToString", "IEquatable<T>.Equals"."""
    name = reference[2:].split("(", 1)[0].split("~", 1)[0]
    parts = name.split(".")
    owner = generic_label(parts[-2]) if len(parts) > 1 else ""
    return (owner + "." if owner else "") + parts[-1].replace("#ctor", "constructor")


class Model:
    """The C# API model: types by id, members by id, and the lookups prose linking needs."""

    def __init__(self, data: dict, root: pathlib.Path) -> None:
        if data.get("schema_version") != SCHEMA_VERSION:
            raise ValueError(f"{MODEL.as_posix()}: schema_version {data.get('schema_version')!r} is not "
                             f"{SCHEMA_VERSION}; rebuild it with python tools/docs.py csharp")
        self.root = root
        self.assembly = data["assembly"]
        self.types = {entry["id"]: entry for entry in data["types"]}
        self.members = {}
        self.by_name = defaultdict(list)
        self.derived = defaultdict(list)
        self.bcl = dict(BCL_PROSE)
        for entry in data["types"]:
            self.by_name[simple_name(entry)].append(entry)
            # C# writes an attribute without its suffix: [SerializeField] for SerializeFieldAttribute.
            if entry["kind"] == "class" and simple_name(entry).endswith("Attribute"):
                self.by_name[simple_name(entry).removesuffix("Attribute")].append(entry)
            for member in entry["members"]:
                self.members[member["id"]] = (entry, member)
            for base in [entry.get("base")] + entry.get("interfaces", []):
                if base:
                    self.derived[base].append(entry)
            for part in declarations(entry):
                if isinstance(part, dict) and part["ref"].startswith("T:System.") and part["ref"] not in self.types:
                    self.bcl.setdefault(part["text"], part["ref"])
        self.namespaces = sorted({entry["namespace"] for entry in data["types"]}, key=casefold_key)

    def page(self, entry: dict) -> pathlib.Path:
        """docs/api/csharp/<Namespace>/<Type>.md: the name after the namespace, "`" as "-" ("ComponentType-1")."""
        stem = entry["id"][2:].removeprefix(entry["namespace"] + ".").replace("`", "-")
        return self.root / FOLDER / entry["namespace"] / (stem + ".md")

    def namespace_page(self, namespace: str) -> pathlib.Path:
        return self.root / FOLDER / namespace / "index.md"

    def find_type(self, name: str, near: dict | None) -> dict | None:
        candidates = self.by_name.get(name, [])
        if not candidates:
            return None
        for namespace in ((near or {}).get("namespace"), "Conjure"):
            for candidate in candidates:
                if candidate["namespace"] == namespace:
                    return candidate
        return candidates[0]


def simple_name(entry: dict) -> str:
    """A type's name without its type parameters: "AssetRef", "Modules.Registry"."""
    return entry["name"].split("<", 1)[0]


def declarations(entry: dict):
    yield from entry["declaration"]
    for member in entry["members"]:
        yield from member["declaration"]


def load(root: pathlib.Path = ROOT) -> Model | None:
    """The model, or None when the repository has none (no reference is generated then)."""
    path = root / MODEL
    if not path.is_file():
        return None
    return Model(json.loads(path.read_text(encoding="utf-8")), root)


def member_anchor(member: dict) -> str:
    """The anchor of a member's group (methods, operators) or row (the tables)."""
    prefix = ANCHOR_PREFIXES[member["kind"]]
    name = member["name"]
    if member["kind"] == "operator":
        name = re.sub(r"[^\w\s]", lambda match: f" {ord(match.group()):x} ", name.removeprefix("operator").strip())
    elif member["kind"] == "indexer":
        name = "this"
    return prefix + "-" + slug(name)


def member_anchors(entry: dict) -> dict[str, str]:
    """Every member's own anchor by id: an overload numbered within its group ("function-begin-2"), a table row's
    anchor unique on the page."""
    counts = defaultdict(int)
    anchors = {}
    for member in entry["members"]:
        base = member_anchor(member)
        counts[base] += 1
        grouped = member["kind"] in ("method", "operator", "constructor")
        anchors[member["id"]] = (base + "-" + str(counts[base]) if grouped or counts[base] > 1 else base)
    return anchors


class Context:
    """What rendering text on one page needs: the model, the page, the type it documents (if any)."""

    def __init__(self, model: Model, page: pathlib.Path, entry: dict | None = None) -> None:
        self.model = model
        self.page = page
        self.entry = entry
        self.anchors = member_anchors(entry) if entry else {}
        self.member_names = {}
        for member in (entry or {}).get("members", []):
            self.member_names.setdefault(member["name"], member)

    def url(self, reference: str) -> str | None:
        """Where a documentation id leads from this page: a reference page (and anchor), Microsoft Learn for the
        base library, or None for anything else."""
        model = self.model
        if reference in model.types:
            return href(self.page, model.page(model.types[reference]), True)
        if reference in model.members:
            owner, member = model.members[reference]
            return href(self.page, model.page(owner), True, member_anchors(owner)[member["id"]]
                        if member["kind"] not in ("method", "operator") else member_anchor(member))
        if reference[2:].startswith(("System.", "Microsoft.")) and reference[:2] in ("T:", "M:", "P:", "F:", "E:"):
            return learn_url(reference)
        return None

    def member_url(self, owner: dict, name: str) -> str | None:
        for member in owner["members"]:
            if member["name"] == name:
                return self.url(member["id"])
        return None

    def resolve(self, name: str) -> str | None:
        """The link of a name prose mentions: a type ("CameraSettings"), a type's member ("Input.MousePosition"), a
        member of the page's type ("Main"), or a base-library type ("InvalidOperationException")."""
        parts = name.removesuffix("()").split(".")
        for length in range(len(parts), 0, -1):
            owner = self.model.find_type(".".join(parts[:length]), self.entry)
            if owner is None:
                continue
            rest = parts[length:]
            if not rest:
                return self.url(owner["id"])
            found = self.member_url(owner, rest[0])
            if found:
                return found
        if parts[0] in self.member_names:
            return self.url(self.member_names[parts[0]]["id"])
        reference = self.model.bcl.get(parts[0])
        return learn_url(reference) if reference and len(parts) == 1 else None


def code(text: str, url: str | None = None) -> str:
    inner = html.escape(text, quote=False)
    if url:
        inner = '<a href="' + html.escape(url, quote=True) + '">' + inner + "</a>"
    return "<code>" + inner + "</code>"


PROSE_TOKEN = re.compile(r"'([A-Za-z_]\w*(?:\.\w+)*)'|`([^`\n]+)`"
                         r"|([A-Za-z_][\w]*(?:\.[A-Za-z_]\w*)*\*?(?:\(\))?)")


def sentence_start(before: str) -> bool:
    before = before.rstrip()
    return not before or before[-1] in ".!?:"


def acronym_type(name: str, context: Context) -> bool:
    """True for a bare all-capitals word that names a type, such as UI: in prose it is the abbreviation far more often
    ("the game UI") than the type, so prose links it only dotted (UI.Instances), quoted or backticked; a cref still
    links it."""
    return name.isupper() and "." not in name and "(" not in name and \
        context.model.find_type(name, context.entry) is not None


def prose(text: str, context: Context, before: str = "") -> str:
    """Escape prose and turn the code it names into code: quoted and backticked names, null, true and false, names
    with an underscore, and the types and members the model knows. A capitalised word that starts a sentence stays
    prose ("Screen positions are..."), as does a name the model does not know and a bare all-capitals type name
    (acronym_type)."""
    output = []
    cursor = 0
    for match in PROSE_TOKEN.finditer(text):
        quoted, ticked, name = match.groups()
        value = quoted or ticked or name
        start = match.start()
        replacement = None
        if quoted or ticked:
            replacement = code(value, context.resolve(value) if re.fullmatch(r"[\w.]+(?:\(\))?", value) else None)
        elif name in ("null", "true", "false"):
            replacement = code(name)
        elif "_" in name.strip("_") and re.search(r"[a-z]", name):
            replacement = code(name)
        elif name[0].isupper():
            multi_hump = re.match(r"[A-Z][a-z0-9]+[A-Z]|I[A-Z][a-z]", name) or "." in name.rstrip("()")
            if (multi_hump or not sentence_start(before + text[:start])) and not acronym_type(name, context):
                url = context.resolve(name)
                if url:
                    replacement = code(name, url)
        if replacement is None:
            continue
        output.append(html.escape(text[cursor:start], quote=False))
        output.append(replacement)
        cursor = match.end()
    output.append(html.escape(text[cursor:], quote=False))
    return "".join(output)


class Blocks:
    """Collects rendered comment text into paragraphs and blocks (code, lists)."""

    def __init__(self) -> None:
        self.blocks = []
        self.inline = []

    def text(self, value: str) -> None:
        self.inline.append(value)

    def paragraph(self) -> None:
        value = "".join(self.inline).strip()
        self.inline = []
        if value:
            self.blocks.append("<p>" + value + "</p>")

    def block(self, value: str) -> None:
        self.paragraph()
        self.blocks.append(value)

    def html(self) -> str:
        self.paragraph()
        return "".join(self.blocks)


def comment_html(fragment: str | None, context: Context) -> str:
    """A comment fragment (the XML the compiler kept) as HTML on one line: paragraphs (blank lines, <para>), code
    (<c>, <code>), links (<see cref>, <see href>), parameter names and lists."""
    if not fragment:
        return ""
    try:
        root = etree.fromstring("<doc>" + fragment + "</doc>")
    except etree.ParseError as error:
        raise ValueError(f"A documentation comment is not well-formed XML ({error}): {fragment[:80]}") from error
    blocks = Blocks()
    plain = []

    def add_text(value: str | None) -> None:
        if not value:
            return
        pieces = re.split(r"\n[ \t]*\n", value)
        for index, piece in enumerate(pieces):
            if index:
                blocks.paragraph()
                plain.clear()
            collapsed = re.sub(r"\s+", " ", piece)
            blocks.text(prose(collapsed, context, "".join(plain)))
            plain.append(collapsed)

    def walk(element: etree.Element) -> None:
        add_text(element.text)
        for child in element:
            tag = child.tag
            if tag in ("see", "seealso") and child.get("cref"):
                label = "".join(child.itertext()).strip() or cref_label(child.get("cref"))
                blocks.text(code(label, context.url(child.get("cref"))))
            elif tag == "see" and child.get("langword"):
                blocks.text(code(child.get("langword")))
            elif tag == "see" and child.get("href"):
                label = "".join(child.itertext()).strip() or child.get("href")
                blocks.text('<a href="' + html.escape(child.get("href"), quote=True) + '">'
                            + html.escape(label, quote=False) + "</a>")
            elif tag in ("paramref", "typeparamref"):
                blocks.text(code(child.get("name", "")))
            elif tag == "c":
                value = "".join(child.itertext())
                blocks.text(code(value, context.resolve(value) if re.fullmatch(r"[\w.]+(?:\(\))?", value) else None))
            elif tag == "code":
                blocks.block('<pre><code class="language-csharp">' + html.escape("".join(child.itertext()).strip("\n"),
                                                                                quote=False) + "</code></pre>")
            elif tag == "para":
                blocks.paragraph()
                walk(child)
                blocks.paragraph()
            elif tag == "list":
                items = []
                for item in child.findall("item"):
                    term = item.find("term")
                    description = item.find("description")
                    body = comment_html(inner_xml(description if description is not None else item), context)
                    body = re.sub(r"^<p>(.*)</p>$", r"\1", body)
                    if term is not None:
                        label = html.escape("".join(term.itertext()).strip(), quote=False)
                        body = "<strong>" + label + "</strong>: " + body
                    items.append("<li>" + body + "</li>")
                tag_name = "ol" if child.get("type") == "number" else "ul"
                blocks.block(f"<{tag_name}>" + "".join(items) + f"</{tag_name}>")
            elif tag in ("b", "strong", "i", "em"):
                name = "strong" if tag in ("b", "strong") else "em"
                blocks.text(f"<{name}>" + html.escape("".join(child.itertext()), quote=False) + f"</{name}>")
            else:
                walk(child)
            add_text(child.tail)

    walk(root)
    return blocks.html()


def inner_xml(element: etree.Element) -> str:
    return (element.text or "") + "".join(etree.tostring(child, encoding="unicode") for child in element)


def cref_label(reference: str) -> str:
    name = reference[2:].split("(", 1)[0]
    parts = name.split(".")
    return re.sub(r"`+\d+", "", parts[-1] if reference.startswith("T:") else ".".join(parts[-2:]))


def declaration_html(parts: list, context: Context) -> str:
    """A declaration as highlighted HTML: keywords, strings and numbers marked, type references linked."""
    output = []
    for part in parts:
        if isinstance(part, dict):
            url = context.url(part["ref"])
            text = html.escape(part["text"], quote=False)
            output.append('<a href="' + html.escape(url, quote=True) + '">' + text + "</a>" if url else text)
            continue
        for token in CODE_TOKEN.finditer(part):
            value = token.group()
            escaped = html.escape(value, quote=False)
            if value in CSHARP_KEYWORDS:
                output.append('<span class="k">' + escaped + "</span>")
            elif value[:1] in "\"'":
                output.append('<span class="s">' + escaped + "</span>")
            elif value[:1].isdigit():
                output.append('<span class="mi">' + escaped + "</span>")
            else:
                output.append(escaped)
    return "".join(output)


def without_public(member: dict) -> list:
    """A member's declaration for a member table: "public" left out, as nearly every member has it; any other access
    ("protected") stays in front."""
    parts = list(member["declaration"])
    if parts and isinstance(parts[0], str) and parts[0].startswith("public "):
        parts[0] = parts[0][len("public "):]
    return parts


def plain(parts: list) -> str:
    return "".join(part if isinstance(part, str) else part["text"] for part in parts)


def documented(entry: dict) -> bool:
    """True when a type or member has a summary, or takes its documentation from what it overrides or
    implements."""
    doc = entry.get("doc") or {}
    return bool(doc.get("summary") or doc.get("inheritdoc") or entry.get("overrides") or entry.get("implements"))


def description(member: dict, context: Context) -> str:
    """A member's description: summary, value, remarks, parameters, return value, exceptions; for an override or
    an implementation without a comment of its own, what it overrides or implements."""
    doc = member.get("doc") or {}
    parts = []
    if member.get("obsolete") is not None:
        message = member["obsolete"]
        parts.append("<p><strong>Obsolete.</strong>" + (" " + prose(message, context) if message else "") + "</p>")
    parts.append(comment_html(doc.get("summary"), context))
    if not doc.get("summary"):
        for label, references in (("Overrides", [member.get("overrides")] if member.get("overrides") else []),
                                  ("Implements", member.get("implements", []))):
            if references:
                links = ", ".join(code(reference_label(reference) + "()" if reference.startswith("M:")
                                       else reference_label(reference), context.url(reference))
                                  for reference in references)
                parts.append(f"<p>{label} {links}.</p>")
    for name in ("value", "remarks"):
        parts.append(comment_html(doc.get(name), context))
    if doc.get("params"):
        items = "".join("<li>" + code(item["name"]) + ": "
                        + re.sub(r"^<p>(.*)</p>$", r"\1", comment_html(item["text"], context)) + "</li>"
                        for item in doc["params"])
        parts.append("<p><strong>Parameters</strong></p><ul>" + items + "</ul>")
    if doc.get("returns"):
        parts.append("<p><strong>Returns:</strong> " + re.sub(r"^<p>(.*)</p>$", r"\1",
                                                              comment_html(doc["returns"], context)) + "</p>")
    if doc.get("exceptions"):
        items = "".join("<li>" + code(cref_label(item["cref"]), context.url(item["cref"])) + ": "
                        + re.sub(r"^<p>(.*)</p>$", r"\1", comment_html(item["text"], context)) + "</li>"
                        for item in doc["exceptions"])
        parts.append("<p><strong>Exceptions</strong></p><ul>" + items + "</ul>")
    return "".join(part for part in parts if part)


def ordered(members: list) -> list:
    """Members by name, ignoring case; overloads of one name keep their declaration order."""
    first = {}
    for index, member in enumerate(members):
        first.setdefault(member["name"], index)
    return sorted(members, key=lambda member: (member["name"].casefold(), member["name"], first[member["name"]]))


def member_table(members: list, context: Context) -> str:
    rows = ['<table class="member-table">', "<thead><tr><th>Signature</th><th>Description</th></tr></thead>",
            "<tbody>"]
    for member in ordered(members):
        signature = declaration_html(without_public(member), context)
        rows.append('<tr id="' + context.anchors[member["id"]] + '"><td><code class="signature">' + signature
                    + "</code></td><td>" + description(member, context) + "</td></tr>")
    rows += ["</tbody>", "</table>"]
    return "\n".join(rows)


def enum_table(members: list, context: Context) -> str:
    rows = ['<table class="member-table">',
            "<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>", "<tbody>"]
    for member in members:
        rows.append('<tr id="' + context.anchors[member["id"]] + '"><td><code>' + html.escape(member["name"])
                    + "</code></td><td><code>" + html.escape(member.get("value", "")) + "</code></td><td>"
                    + description(member, context) + "</td></tr>")
    rows += ["</tbody>", "</table>"]
    return "\n".join(rows)


def callable_sections(members: list, context: Context) -> str:
    """Methods or operators: an access heading, then one linkable heading per name with its overloads beneath."""
    result = []
    for access in ("public", "protected internal", "protected"):
        group = [member for member in members if member["access"] == access]
        if not group:
            continue
        result.append("### " + access[:1].upper() + access[1:])
        previous = None
        for member in ordered(group):
            if member["name"] != previous:
                result.append("#### `" + member["name"] + "` {#" + member_anchor(member) + "}")
                previous = member["name"]
            result.append('<div class="function-declaration" id="' + context.anchors[member["id"]] + '"><pre><code>'
                          + declaration_html(member["declaration"], context) + "</code></pre></div>")
            text = description(member, context)
            if text:
                result.append(text)
    return "\n\n".join(result)


def type_label(entry: dict) -> str:
    """"Static class", "Readonly ref struct", "Enumeration": the declaration's modifiers and kind."""
    if entry["kind"] in ("enum", "delegate"):
        return {"enum": "Enumeration", "delegate": "Delegate"}[entry["kind"]]
    # The line after any attribute lines and before any constraint lines: "public static class Input".
    line = next(line for line in plain(entry["declaration"]).split("\n") if line.startswith(("public", "protected")))
    words = line.replace("<", " <").split()
    kind = "record" if "record" in words else entry["kind"]
    modifiers = [word for word in words[1:words.index(kind)] if word in ("static", "abstract", "sealed", "readonly",
                                                                         "ref")]
    label = " ".join(modifiers + (["record struct"] if kind == "record" and entry["kind"] == "struct" else [kind]))
    return label[:1].upper() + label[1:]


def generic_label(name: str) -> str:
    """"IEquatable`1" as prose names it: "IEquatable<T>" (two or more parameters: "<T1, T2>")."""
    arity = re.search(r"`(\d+)$", name)
    if not arity:
        return name
    count = int(arity.group(1))
    return name[:arity.start()] + "<" + ", ".join(["T"] if count == 1 else
                                                  [f"T{index + 1}" for index in range(count)]) + ">"


def type_link(model: Model, context: Context, reference: str) -> str:
    """A type as a Markdown link in code: its reference page (the .md file, which MkDocs checks and rewrites) or its
    Microsoft Learn page, or plain code."""
    entry = model.types.get(reference)
    label = entry["name"] if entry else generic_label(reference[2:].split(".")[-1])
    url = href(context.page, model.page(entry)) if entry else context.url(reference)
    return f"[`{label}`]({url})" if url else f"`{label}`"


def inheritance_chain(model: Model, entry: dict) -> list[str]:
    """The base types from the farthest known one down to the type's own base."""
    chain = []
    current = entry.get("base")
    while current:
        chain.insert(0, current)
        current = model.types[current].get("base") if current in model.types else None
    return chain


def trail(model: Model, page: pathlib.Path, entry: dict | None, namespace: str | None) -> str:
    links = [f"[{CREATE_TITLE}]({href(page, model.root / CREATE_HOME)})"]
    if page != model.root / FOLDER / "index.md":
        links.append(f"[{TITLE}]({href(page, model.root / FOLDER / 'index.md')})")
    if entry is not None:
        links.append(f"[{namespace}]({href(page, model.namespace_page(namespace))})")
        outer = []
        current = entry.get("declaring_type")
        while current:
            outer.insert(0, model.types[current])
            current = model.types[current].get("declaring_type")
        links += [f"[{escape_title(owner['name'])}]({href(page, model.page(owner))})" for owner in outer]
    return " → ".join(links)


def escape_title(name: str) -> str:
    return name.replace("<", "&lt;").replace(">", "&gt;")


def first_sentence(text: str) -> str:
    match = re.match(r"(.+?[.!?])(?=\s+[A-Z(]|\s*$)", text.strip(), re.DOTALL)
    return " ".join((match.group(1) if match else text).split())


def summary_line(entry: dict, context: Context) -> str:
    """The first sentence of a type's summary, for the namespace tables (HTML on one line)."""
    summary = (entry.get("doc") or {}).get("summary")
    if not summary:
        return ""
    rendered = comment_html(summary, context)
    first = re.match(r"<p>(.*?)</p>", rendered)
    paragraph = first.group(1) if first else rendered
    plain_text = re.sub(r"<[^>]+>", "", paragraph)
    sentence = first_sentence(html.unescape(plain_text))
    # Cut the rendered paragraph where the plain sentence ends.
    position = 0
    visible = 0
    target = len(sentence)
    while position < len(paragraph) and visible < target:
        if paragraph[position] == "<":
            position = paragraph.index(">", position) + 1
            continue
        if paragraph[position] == "&":
            position = paragraph.index(";", position) + 1
        else:
            position += 1
        visible += 1
    cut = paragraph[:position]
    for tag in ("a", "code", "strong", "em"):
        cut += f"</{tag}>" * (cut.count(f"<{tag}") - cut.count(f"</{tag}>"))
    return cut.replace("|", "&#124;")


def render_type(model: Model, entry: dict, existing: str) -> str:
    page = model.page(entry)
    context = Context(model, page, entry)
    namespace = entry["namespace"]
    rows = [("Type", type_label(entry)),
            ("Namespace", f"[`{namespace}`]({href(page, model.namespace_page(namespace))})"),
            ("Assembly", f"`{entry.get('assembly', model.assembly)}`")]
    if entry.get("declaring_type"):
        rows.append(("Declared in", type_link(model, context, entry["declaring_type"])))
    chain = inheritance_chain(model, entry)
    if chain:
        rows.append(("Inheritance", " → ".join(type_link(model, context, base) for base in chain)
                     + f" → `{entry['name']}`"))
    if entry.get("interfaces"):
        rows.append(("Implements", ", ".join(type_link(model, context, face) for face in entry["interfaces"])))
    lines = ["---", "kind: csharp-type", "---", "", trail(model, page, entry, namespace), "",
             "# " + escape_title(entry["name"]), "<!-- doc-template:csharp-type -->", "", "|---|---|"]
    lines += [f"| {label} | {value} |" for label, value in rows]
    lines.append("")
    if entry.get("obsolete") is not None:
        lines += ["> [!WARNING]", "> Obsolete." + (" " + entry["obsolete"] if entry["obsolete"] else ""), ""]
    summary = comment_html((entry.get("doc") or {}).get("summary"), context)
    if summary:
        lines += [summary, ""]
    lines += ["## Syntax", "", "```csharp", plain(entry["declaration"]), "```", ""]
    doc = entry.get("doc") or {}
    extra = "".join(comment_html(doc.get(name), context) for name in ("remarks", "example"))
    if doc.get("typeparams"):
        extra += "<p><strong>Type parameters</strong></p><ul>" + "".join(
            "<li>" + code(item["name"]) + ": " + re.sub(r"^<p>(.*)</p>$", r"\1", comment_html(item["text"], context))
            + "</li>" for item in doc["typeparams"]) + "</ul>"
    if entry["kind"] == "delegate":
        extra += description({"doc": {key: doc.get(key) for key in ("params", "returns")}}, context)
    if extra:
        lines += [extra, ""]
    notes = existing_region(existing, "notes")
    lines += [content_region("notes", notes or ""), ""]
    nested = [model.types[reference] for reference in entry.get("nested_types", []) if reference in model.types]
    if nested:
        lines += ["## Nested Types", "", "| Type | Description |", "|---|---|"]
        for child in sorted(nested, key=lambda child: casefold_key(child["name"])):
            lines.append(f"| [`{child['name']}`]({href(page, model.page(child))}) | {summary_line(child, context)} |")
        lines.append("")
    members = entry["members"]
    if entry["kind"] == "enum":
        if members:
            lines += ["## Members", "", enum_table(members, context), ""]
    else:
        for heading, kinds in MEMBER_TABLES:
            group = [member for member in members if member["kind"] in kinds]
            if group:
                lines += ["## " + heading, "", member_table(group, context), ""]
        for heading, kind in (("Methods", "method"), ("Operators", "operator")):
            group = [member for member in members if member["kind"] == kind]
            if group:
                lines += ["## " + heading, "", callable_sections(group, context), ""]
    derived = sorted(model.derived.get(entry["id"], []), key=lambda child: casefold_key(child["name"]))
    if derived:
        heading = "Implemented By" if entry["kind"] == "interface" else "Derived Types"
        items = "".join("<li>" + code(child["name"], href(page, model.page(child), True)) + "</li>"
                        for child in derived)
        summary_text = "Types that implement this interface" if entry["kind"] == "interface" else \
            "Types that use this as a base"
        lines += ["## " + heading, "", f"<details><summary>{summary_text}</summary><ul>{items}</ul></details>", ""]
    return "\n".join(lines).rstrip() + "\n"


def render_namespace(model: Model, namespace: str, existing: str) -> str:
    page = model.namespace_page(namespace)
    context = Context(model, page)
    purpose = existing_region(existing, "purpose") or NAMESPACE_PURPOSES.get(
        namespace, f"The types of the `{namespace}` namespace.")
    entries = [entry for entry in model.types.values() if entry["namespace"] == namespace]
    # A namespace can span assemblies (a type from another one carries its own "assembly"): the row names each.
    assemblies = sorted({entry.get("assembly", model.assembly) for entry in entries} or {model.assembly})
    lines = ["---", "kind: csharp-namespace", "---", "", trail(model, page, None, None), "", "# " + namespace,
             "<!-- doc-template:csharp-namespace -->", "", "|---|---|", f"| Namespace | `{namespace}` |",
             f"| Assembly | {', '.join(f'`{name}`' for name in assemblies)} |", "", content_region("purpose", purpose),
             ""]
    for kind, heading, label in KIND_SECTIONS:
        group = sorted((entry for entry in entries if entry["kind"] == kind), key=lambda e: casefold_key(e["name"]))
        if not group:
            continue
        lines += ["## " + heading, "", f"| {label} | Description |", "|---|---|"]
        for entry in group:
            lines.append(f"| [`{entry['name']}`]({href(page, model.page(entry))}) | {summary_line(entry, context)} |")
        lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def render_reference(model: Model, existing: str, purposes: dict[str, str]) -> str:
    page = model.root / FOLDER / "index.md"
    purpose = existing_region(existing, "purpose") or REFERENCE_PURPOSE
    lines = ["---", "kind: csharp-reference", "---", "", trail(model, page, None, None), "", "# " + TITLE,
             "<!-- doc-template:csharp-reference -->", "", content_region("purpose", purpose), "",
             "## Namespaces", "", "| Namespace | Types | Description |", "|---|---|---|"]
    for namespace in model.namespaces:
        count = sum(entry["namespace"] == namespace for entry in model.types.values())
        description_text = first_sentence(purposes[namespace]).replace("|", "\\|")
        lines.append(f"| [`{namespace}`]({href(page, model.namespace_page(namespace))}) | {count} | "
                     f"{description_text} |")
    return "\n".join(lines).rstrip() + "\n"


def undocumented(model: Model) -> list[str]:
    """The ids of every documented type and member without a summary of its own or inherited."""
    found = []
    for entry in model.types.values():
        if not documented(entry):
            found.append(entry["id"])
        found += [member["id"] for member in entry["members"] if not documented(member)]
    return sorted(set(found))


def read_list(path: pathlib.Path) -> list[str]:
    if not path.is_file():
        return []
    return [line.strip() for line in path.read_text(encoding="utf-8").splitlines()
            if line.strip() and not line.startswith("#")]


UNDOCUMENTED_HEADER = (
    "# Types and members of the C# API reference without a /// summary (docs/generated/csharp_api.json).\n"
    "# This list only shrinks: python tools/docs.py regenerate drops each entry that gained a summary or went away,\n"
    "# and nothing adds to it. A new public type or member needs its /// <summary>; check_docs reports one missing.\n")


def plan(root: pathlib.Path, originals: dict[pathlib.Path, str]) -> dict[pathlib.Path, str]:
    """Every page of the reference and the shrunk undocumented list, by path. Nothing when there is no model."""
    model = load(root)
    if model is None:
        return {}
    planned = {}
    purposes = {}
    for namespace in model.namespaces:
        page = model.namespace_page(namespace)
        existing = originals.get(page, "")
        purposes[namespace] = existing_region(existing, "purpose") or NAMESPACE_PURPOSES.get(
            namespace, f"The types of the `{namespace}` namespace.")
        planned[page] = render_namespace(model, namespace, existing)
    index = root / FOLDER / "index.md"
    planned[index] = render_reference(model, originals.get(index, ""), purposes)
    for entry in model.types.values():
        page = model.page(entry)
        planned[page] = render_type(model, entry, originals.get(page, ""))
    baseline = root / UNDOCUMENTED
    if baseline.is_file():
        missing = set(undocumented(model))
        kept = [entry for entry in read_list(baseline) if entry in missing]
        planned[baseline] = UNDOCUMENTED_HEADER + "".join(entry + "\n" for entry in kept)
    return planned


def navigation(text: str, root: pathlib.Path) -> str:
    """mkdocs.yml with the reference's group (between NAV_BEGIN and NAV_END) last in the Create with Conjure tab."""
    text = re.sub(r"(?m)^ *" + re.escape(NAV_BEGIN) + r"\n.*?^ *" + re.escape(NAV_END) + r"\n?", "", text,
                  flags=re.DOTALL)
    model = load(root)
    if model is None:
        return text
    tab = re.search(r"(?m)^" + re.escape(CREATE_TAB) + r"\n", text)
    if not tab:
        raise ValueError("Register the Create with Conjure tab in mkdocs.yml before regenerating")
    following = re.search(r"(?m)^  - ", text[tab.end():])
    end = tab.end() + following.start() if following else len(text)
    docs = root / "docs"
    block = ["      " + NAV_BEGIN, "      - " + json.dumps(TITLE) + ":",
             "          - " + (root / FOLDER / "index.md").relative_to(docs).as_posix()]
    for namespace in model.namespaces:
        block += ["          - " + json.dumps(namespace) + ":",
                  "              - " + model.namespace_page(namespace).relative_to(docs).as_posix()]
        entries = sorted((entry for entry in model.types.values() if entry["namespace"] == namespace),
                         key=lambda entry: casefold_key(entry["name"]))
        block += ["              - " + json.dumps(entry["name"]) + ": " + model.page(entry).relative_to(docs).as_posix()
                  for entry in entries]
    block.append("      " + NAV_END)
    body = text[tab.end():end].rstrip("\n") + "\n"
    return text[:tab.end()] + body + "\n".join(block) + "\n" + text[end:]


def comment_findings(root: pathlib.Path = ROOT) -> list[tuple[str, int, str]]:
    """Every /// line of the shipped SDK that breaks the publication policy, as (path, line, what)."""
    found = []
    sources = root / SDK_SOURCES
    for path in sorted(sources.rglob("*.cs")):
        relative = path.relative_to(root)
        if {"bin", "obj"} & set(relative.parts):
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            stripped = line.strip()
            if not stripped.startswith("///"):
                continue
            comment = stripped[3:]
            reasons = ["internal planning metadata"] if docs_policy.findings(comment) else []
            reasons += [what for pattern, what in COMMENT_RULES if pattern.search(comment)]
            for what in reasons:
                found.append((relative.as_posix(), number, what))
    return found


def engine_name(root: pathlib.Path = ROOT) -> re.Pattern:
    """A dotted engine name: conjure.<module>.<name> (conjure.renderer.light_data), or <module>.<name> for a module
    of the engine (scene.guid). A C# name such as scene.Id starts its member with a capital and is not one."""
    folder = root / ENGINE_MODULES
    modules = sorted(path.name for path in folder.iterdir() if path.is_dir()) if folder.is_dir() else []
    first = "|".join([r"conjure\.[a-z]\w*"] + [re.escape(module) for module in modules])
    return re.compile(r"(?<![\w.])(?:" + first + r")\.[a-z]\w*")


def texts(value) -> list[str]:
    """Every string in a model doc value: a fragment, or the fragments of a parameter or exception table."""
    if isinstance(value, str):
        return [value]
    if isinstance(value, dict):
        value = list(value.values())
    return [text for item in value for text in texts(item)] if isinstance(value, list) else []


def layout_findings(model: Model, root: pathlib.Path = ROOT) -> list[tuple[str, str]]:
    """Every published comment that names the engine's layout, as (id, what): a "Mirror of" note, a byte size in
    parentheses, or a dotted engine name outside quotes."""
    rules = LAYOUT_RULES + ((engine_name(root), "a dotted engine name"),)
    found = []
    for entry in model.types.values():
        for item in [entry] + entry["members"]:
            for text in texts(item.get("doc") or {}):
                prose = QUOTED.sub("", re.sub(r"<[^>]*>", "", text))
                found += [(item["id"], what) for pattern, what in rules
                          if pattern.search(prose) and (item["id"], what) not in found]
    return found


def problems(root: pathlib.Path = ROOT) -> list[str]:
    """What check_docs reports for the reference: comment-policy findings, published comments that name the engine's
    layout, and undocumented types or members the undocumented list does not hold."""
    result = [f"{path}:{line}: {what} in a /// comment of the C# SDK (game makers read these in the reference and "
              "their IDE)" for path, line, what in comment_findings(root)]
    try:
        model = load(root)
    except (ValueError, json.JSONDecodeError) as error:
        return result + [f"{MODEL.as_posix()}: {error}"]
    if model is None:
        if (root / SDK_SOURCES).is_dir():
            result.append(f"{MODEL.as_posix()}: missing; run python tools/docs.py csharp")
        return result
    result += [f"{MODEL.as_posix()}: {reference}: {what} in its /// comment; game makers cannot use the engine's "
               "layout, so keep it in a // comment above the /// block"
               for reference, what in layout_findings(model, root)]
    allowed = set(read_list(root / UNDOCUMENTED))
    for reference in undocumented(model):
        if reference not in allowed:
            result.append(f"{UNDOCUMENTED.as_posix()}: {reference} has no /// <summary>; document it in the C# SDK "
                          "(the list of undocumented members only shrinks)")
    return result
