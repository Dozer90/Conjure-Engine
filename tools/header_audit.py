#!/usr/bin/env python3
"""Header audit: which headers make Conjure's C++ build slow (issue #221).

Reads the #include lines of every C++ file under the scanned directories (by default engine/include, engine/src,
editor and runtime), follows them through the project's include roots and reports, for the translation units (the
.cpp files) found there:

  reach     how many translation units include a header, directly or through other headers: the number of objects
            that recompile when it changes (the 'one-header change' of the build timings);
  weight    reach times the lines the header brings in (its own and those of the project headers it includes),
            summed over every translation unit: the project source the compiler reads because of it;
  external  the standard and third-party headers by reach: a header most translation units include is a
            candidate for the precompiled header that CONJURE_PRECOMPILED_HEADERS builds (cmake/ConjureModule.cmake).

    python tools/header_audit.py                      # the three tables, top 25 rows each
    python tools/header_audit.py --top 50 --scan engine/src/renderer
    python tools/header_audit.py --pch-candidates --threshold 0.4
    python tools/header_audit.py --json               # every header, for other tools

An include is resolved against the including file's directory, then each include root (engine/include,
engine/src); one that resolves to no file under the repository (a standard, third-party or generated header) is
counted by the name it was written with. Every #include line counts, also one inside #if: the audit measures what
the sources can pull in, not one configuration. The tool reads files only and changes nothing.

Exit code 0 on success, 2 on usage errors (a scanned directory that does not exist). --self-test runs the audit
over a generated fixture tree and exits 0 when every check holds, 1 otherwise.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys
import tempfile

EXIT_OK = 0
EXIT_SELF_TEST_FAILED = 1
EXIT_USAGE = 2

REPOSITORY = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_SCAN = ("engine/include", "engine/src", "editor", "runtime")
DEFAULT_INCLUDE_ROOTS = ("engine/include", "engine/src")
TRANSLATION_UNIT_SUFFIXES = frozenset({".cpp", ".cc", ".cxx"})
HEADER_SUFFIXES = frozenset({".h", ".hpp", ".hh", ".inl"})
INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)
STANDARD_HEADER = re.compile(r"<[a-z_]+>")


class source_file:
    def __init__(self, path: pathlib.Path, lines: int, includes: list[tuple[str, str]]) -> None:
        self.path = path
        self.lines = lines
        self.includes = includes  # (delimiter, written name) in source order


class audit:
    """The include graph of the scanned files and the per-header totals over their translation units."""

    def __init__(self, repository: pathlib.Path, scan: list[pathlib.Path], includeRoots: list[pathlib.Path]) -> None:
        self.repository = repository
        self.includeRoots = includeRoots
        self.files: dict[pathlib.Path, source_file] = {}
        for directory in scan:
            for path in sorted(directory.rglob("*")):
                if path.is_file() and path.suffix in TRANSLATION_UNIT_SUFFIXES | HEADER_SUFFIXES:
                    self.read(path.resolve())
        self.edges: dict[pathlib.Path, list[pathlib.Path | str]] = {}
        for path in list(self.files):
            self.resolve_edges(path)
        self.closures: dict[pathlib.Path, frozenset[pathlib.Path | str]] = {}
        self.units = sorted(path for path in self.files if path.suffix in TRANSLATION_UNIT_SUFFIXES)
        self.reach: dict[pathlib.Path | str, int] = {}
        self.weight: dict[pathlib.Path | str, int] = {}
        self.unitLines: dict[pathlib.Path, int] = {}
        for unit in self.units:
            closure = self.closure(unit)
            self.unitLines[unit] = self.files[unit].lines + sum(
              self.files[node].lines for node in closure if isinstance(node, pathlib.Path)
            )
            for node in closure:
                self.reach[node] = self.reach.get(node, 0) + 1
        for node, count in self.reach.items():
            if isinstance(node, pathlib.Path):
                self.weight[node] = count * self.brought_lines(node)

    def read(self, path: pathlib.Path) -> source_file:
        known = self.files.get(path)
        if known is not None:
            return known
        text = path.read_text(encoding="utf-8", errors="replace")
        entry = source_file(path, text.count("\n") + (0 if text.endswith("\n") or not text else 1),
                            [(match.group(1), match.group(2).strip()) for match in INCLUDE.finditer(text)])
        self.files[path] = entry
        return entry

    def locate(self, including: pathlib.Path, delimiter: str, name: str) -> pathlib.Path | None:
        candidates = [including.parent / name] if delimiter == '"' else []
        candidates += [root / name for root in self.includeRoots]
        for candidate in candidates:
            if candidate.is_file():
                resolved = candidate.resolve()
                if resolved.is_relative_to(self.repository):
                    return resolved
        return None

    def resolve_edges(self, start: pathlib.Path) -> None:
        """Resolves the includes of start and of every file they reach that is not resolved yet, iteratively."""
        pending = [start]
        while pending:
            path = pending.pop()
            if path in self.edges:
                continue
            targets: list[pathlib.Path | str] = []
            for delimiter, name in self.files[path].includes:
                located = self.locate(path, delimiter, name)
                if located is None:
                    targets.append(f"<{name}>" if delimiter == "<" else f'"{name}"')
                    continue
                targets.append(located)
                self.read(located)
                if located not in self.edges:
                    pending.append(located)
            self.edges[path] = targets

    def closure(self, path: pathlib.Path) -> frozenset[pathlib.Path | str]:
        """Every header path reaches, iteratively so a deep or cyclic include chain cannot overflow the stack."""
        known = self.closures.get(path)
        if known is not None:
            return known
        seen: set[pathlib.Path | str] = set()
        pending: list[pathlib.Path | str] = list(self.edges.get(path, []))
        while pending:
            node = pending.pop()
            if node in seen or node == path:
                continue
            seen.add(node)
            if isinstance(node, pathlib.Path):
                cached = self.closures.get(node)
                if cached is not None:
                    seen.update(cached)
                    continue
                pending.extend(self.edges.get(node, []))
        seen.discard(path)  # a cached closure of a header in a cycle with this one names this one
        result = frozenset(seen)
        self.closures[path] = result
        return result

    def brought_lines(self, header: pathlib.Path) -> int:
        """The header's own lines plus those of every project header it includes."""
        return self.files[header].lines + sum(
          self.files[node].lines for node in self.closure(header) if isinstance(node, pathlib.Path)
        )

    def name(self, node: pathlib.Path | str) -> str:
        if isinstance(node, str):
            return node
        return node.relative_to(self.repository).as_posix()

    def headers(self) -> list[pathlib.Path]:
        return [node for node in self.reach if isinstance(node, pathlib.Path)]

    def externals(self) -> list[str]:
        return [node for node in self.reach if isinstance(node, str)]

    def share(self, node: pathlib.Path | str) -> float:
        return self.reach.get(node, 0) / len(self.units) if self.units else 0.0

    def is_candidate(self, node: pathlib.Path | str, threshold: float) -> bool:
        """A standard library header (<name>: no directory, no extension) reached by `threshold` of the units."""
        return isinstance(node, str) and STANDARD_HEADER.fullmatch(node) is not None and self.share(node) >= threshold

    def pch_candidates(self, threshold: float) -> list[str]:
        """The precompiled-header candidates, widest first. A third-party header (<glm/glm.hpp>) or a platform one
        (<windows.h>) never is: the precompiled header would hand it to libraries that do not use it."""
        chosen = [node for node in self.externals() if self.is_candidate(node, threshold)]
        return sorted(chosen, key=lambda node: (-self.reach[node], node))

    def as_json(self) -> dict:
        return {
          "translationUnits": len(self.units),
          "files": len(self.files),
          "averageProjectLinesPerUnit": (sum(self.unitLines.values()) / len(self.units)) if self.units else 0.0,
          "headers": [
            {"path": self.name(node), "reach": self.reach[node], "lines": self.files[node].lines,
             "broughtLines": self.brought_lines(node), "weight": self.weight[node]}
            for node in sorted(self.headers(), key=lambda node: (-self.reach[node], self.name(node)))
          ],
          "externals": [
            {"name": node, "reach": self.reach[node]}
            for node in sorted(self.externals(), key=lambda node: (-self.reach[node], node))
          ],
        }


def report(result: audit, top: int, threshold: float) -> str:
    units = len(result.units)
    average = (sum(result.unitLines.values()) / units) if units else 0.0
    lines = [
      f"header_audit: {units} translation units, {len(result.files)} files read; "
      f"{average:.0f} project lines per translation unit on average",
      "",
      f"Reach: translation units that recompile when the header changes (top {top})",
      "   units  share   lines  header",
    ]
    for node in sorted(result.headers(), key=lambda node: (-result.reach[node], result.name(node)))[:top]:
        lines.append(f"  {result.reach[node]:6d}  {result.share(node):5.0%}  {result.files[node].lines:6d}  "
                     f"{result.name(node)}")
    lines += [
      "",
      f"Weight: reach x lines the header brings in, own and included project headers (top {top})",
      "     weight   units  brought  header",
    ]
    for node in sorted(result.headers(), key=lambda node: (-result.weight[node], result.name(node)))[:top]:
        lines.append(f"  {result.weight[node]:9d}  {result.reach[node]:6d}  {result.brought_lines(node):7d}  "
                     f"{result.name(node)}")
    lines += [
      "",
      f"External headers by reach (top {top}; '*' marks a precompiled-header candidate at >= {threshold:.0%})",
      "   units  share  header",
    ]
    for node in sorted(result.externals(), key=lambda node: (-result.reach[node], node))[:top]:
        mark = "*" if result.is_candidate(node, threshold) else " "
        lines.append(f"  {result.reach[node]:6d}  {result.share(node):5.0%} {mark}{node}")
    return "\n".join(lines) + "\n"


def run_audit(repository: pathlib.Path, scan: list[str], includeRoots: list[str]) -> audit | str:
    scanned = [(repository / entry).resolve() for entry in scan]
    missing = [entry for entry, path in zip(scan, scanned) if not path.is_dir()]
    if missing:
        return f"header_audit: no such directory: {', '.join(missing)}"
    return audit(repository, scanned, [(repository / entry).resolve() for entry in includeRoots])


def self_test() -> int:
    failures: list[str] = []

    def check(condition: bool, message: str) -> None:
        if not condition:
            failures.append(message)

    with tempfile.TemporaryDirectory(prefix="header_audit_") as temporary:
        root = pathlib.Path(temporary).resolve()
        files = {
          "engine/include/conjure/core/base.h":
            "#pragma once\n#include <cstdint>\n#include <vector>\n#include <glm/glm.hpp>\n",
          "engine/include/conjure/core/cycle_a.h": '#pragma once\n#include "cycle_b.h"\n#include <string>\n',
          "engine/include/conjure/core/cycle_b.h": '#pragma once\n#include "conjure/core/cycle_a.h"\n',
          "engine/include/conjure/core/mid.h": "#pragma once\n#include \"conjure/core/base.h\"\n\nint mid();\n",
          "engine/src/core/private.h": "#pragma once\n#   include <conjure/core/mid.h>\n#include \"generated.h\"\n",
          "engine/src/core/one.cpp": '#include "conjure/core/mid.h"\n#include <vector>\n',
          "engine/src/core/two.cpp": '#include "private.h"\n#include "conjure/core/cycle_a.h"\n',
          "engine/src/core/three.cpp": "#include <cstdint>\n#if 0\n#include <map>\n#endif\n",
          "engine/src/core/four.cpp": '#include <vendor.h>\n#include <cstdint>\n#include "conjure/core/base.h"\n',
          "engine/src/vendor.h": "#pragma once\n#include <glm/glm.hpp>\n#include <windows.h>\n",
          "engine/src/core/notes.txt": '#include "conjure/core/base.h"\n',
        }
        for relative, text in files.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text, encoding="utf-8", newline="\n")
        result = run_audit(root, ["engine/include", "engine/src"], list(DEFAULT_INCLUDE_ROOTS))
        if isinstance(result, str):
            print(result, file=sys.stderr)
            return EXIT_SELF_TEST_FAILED
        base = (root / "engine/include/conjure/core/base.h").resolve()
        mid = (root / "engine/include/conjure/core/mid.h").resolve()
        cycleA = (root / "engine/include/conjure/core/cycle_a.h").resolve()
        cycleB = (root / "engine/include/conjure/core/cycle_b.h").resolve()
        check(len(result.units) == 4, f"four translation units, found {len(result.units)}")
        check(result.reach.get(base) == 3, f"base.h reaches one, two and four, got {result.reach.get(base)}")
        check(result.reach.get(mid) == 2, "an angle-bracket project include resolves through the include roots")
        check(result.reach.get(cycleA) == 1 and result.reach.get(cycleB) == 1, "an include cycle ends")
        check(result.reach.get("<cstdint>") == 4, "an external header counts every translation unit reaching it")
        check(result.reach.get("<map>") == 1, "an include inside #if counts")
        check(result.reach.get('"generated.h"') == 1, "an unresolved quoted include is counted by its name")
        check(result.brought_lines(mid) == 4 + 4,
              f"mid.h brings its lines and base.h's, got {result.brought_lines(mid)}")
        check(result.weight.get(mid) == 2 * 8, "weight is reach times the lines brought in")
        check(result.reach.get("<glm/glm.hpp>") == 3 and result.reach.get("<windows.h>") == 1,
              "a third-party or platform header is counted")
        check(result.pch_candidates(0.7) == ["<cstdint>", "<vector>"],
              f"candidates at 70%, standard headers only: {result.pch_candidates(0.7)}")
        check(all(not path.name.endswith(".txt") for path in result.files), "only C++ files are read")
        text = report(result, 10, 0.7)
        check("*<cstdint>" in text and " <map>" in text and " <glm/glm.hpp>" in text,
              "the report marks the candidates")
        document = json.loads(json.dumps(result.as_json()))
        check(document["translationUnits"] == 4, "the JSON names the translation units")
        check(document["headers"][0]["reach"] == 3, "the JSON lists the widest header first")
        missing = run_audit(root, ["no/such/dir"], list(DEFAULT_INCLUDE_ROOTS))
        check(isinstance(missing, str) and "no/such/dir" in missing, "a missing directory is a usage error")

    for failure in failures:
        print(f"header_audit self-test: FAILED: {failure}", file=sys.stderr)
    if not failures:
        print("header_audit self-test: all checks passed")
    return EXIT_SELF_TEST_FAILED if failures else EXIT_OK


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--scan", action="append", metavar="DIR",
                        help="directory to read, relative to the repository (repeatable; default: "
                             + ", ".join(DEFAULT_SCAN) + ")")
    parser.add_argument("--include-root", action="append", metavar="DIR",
                        help="include root, relative to the repository (repeatable; default: "
                             + ", ".join(DEFAULT_INCLUDE_ROOTS) + ")")
    parser.add_argument("--top", type=int, default=25, help="rows per table (default 25)")
    parser.add_argument("--threshold", type=float, default=0.4,
                        help="share of translation units that makes an external header a precompiled-header "
                             "candidate (default 0.4)")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--json", action="store_true", help="print every header as JSON instead of the tables")
    output.add_argument("--pch-candidates", action="store_true",
                        help="print only the precompiled-header candidates, one per line, widest first")
    output.add_argument("--self-test", action="store_true", help="run the audit over a generated fixture tree")
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()
    if args.top < 1 or not 0.0 < args.threshold <= 1.0:
        print("header_audit: --top must be at least 1 and --threshold in (0, 1]", file=sys.stderr)
        return EXIT_USAGE
    result = run_audit(REPOSITORY, args.scan or list(DEFAULT_SCAN), args.include_root or list(DEFAULT_INCLUDE_ROOTS))
    if isinstance(result, str):
        print(result, file=sys.stderr)
        return EXIT_USAGE
    if args.json:
        print(json.dumps(result.as_json(), indent=2))
    elif args.pch_candidates:
        print("\n".join(result.pch_candidates(args.threshold)))
    else:
        sys.stdout.write(report(result, args.top, args.threshold))
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
