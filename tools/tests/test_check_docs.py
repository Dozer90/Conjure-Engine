#!/usr/bin/env python3
"""Regression tests for the write-docs checker; uses only the standard library."""

from __future__ import annotations

import importlib.util
import pathlib
import tempfile
import unittest

CHECKER = pathlib.Path(__file__).resolve().parent.parent / "check_docs.py"


class CheckerTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = pathlib.Path(self.temporary.name)
        spec = importlib.util.spec_from_file_location("audit_checker", CHECKER)
        self.checker = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(self.checker)
        self.checker.ROOT = self.root
        self.checker.DOCS = self.root / "docs"
        self.checker.API_DOCS = self.root / "docs/api"
        self.checker.HANDBOOK_DOCS = self.root / "docs/handbook"
        self.checker.MODULE_SRC_ROOT = self.root / "engine/src"
        self.write("docs/api/index.md", "# API\n")
        self.write("docs/handbook/index.md", "# Handbook\n")
        self.write("docs/api/widgets/index.md", "# Widgets\n\nMake widgets for your game.\n")
        self.write("engine/include/conjure/widgets/widget.h", "#pragma once\n")
        self.write("engine/src/widgets/CMakeLists.txt", "")
        self.write("docs/handbook/engine/widgets.md", "# Widget module\n")

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def page_problems(self, text, name="docs/api/widgets/probe.md"):
        page = self.write(name, text)
        problems = []
        self.checker.check_page(page, problems)
        return "\n".join(problems)

    def test_removed_badge_and_length_requirements(self):
        self.write("docs/api/widgets/long.md", "# Long\n\n" + "line\n" * 700)
        self.assertEqual(self.checker.collect_problems(), [])

    def test_landing_page_obeys_the_publication_rule(self):
        self.write("docs/index.md", "# Docs\n\nSee AGENTS.md and docs/design/12_audio.md.\n")
        problems = "\n".join(self.checker.collect_problems())
        self.assertIn("docs/index.md:3: internal planning metadata", problems)

    def test_grid_sweeper_page_passes_its_path_to_the_policy(self):
        text = "# Flight\n\nStart at `A1`.\n"
        self.assertEqual(self.page_problems(text, "docs/api/grid-sweeper-flight.md"), "")
        self.assertIn("internal planning metadata", self.page_problems(text, "docs/api/flight.md"))

    def test_generated_reference_pages_reject_surviving_unit_and_item_citations(self):
        header = "docs/handbook/engine/widgets/widget.md"
        reference = "docs/api/csharp/widget.md"
        self.write(header, "# Widget\n\n<p>Runs once (W5&#45;GOLDEN-NIGHTLY-B).</p>\n")
        self.write(reference, "# Widget\n\nA widget (09 item 15a).\nAnother (09 item\n15a).\n")
        problems = "\n".join(self.checker.collect_problems())
        for path in (header, reference):
            self.assertIn(f"{path}:3: internal planning metadata", problems)
        self.assertIn(f"{reference}:4: internal planning metadata", problems)

    def test_markers_are_words_in_any_context(self):
        for marker in ("TODO", "FIXME", "XXX"):
            self.assertIn("contains " + marker, self.page_problems(f"# Page\n\n```\n{marker}\n```\n"))
        self.assertEqual(self.page_problems("# Page\n\ntodo TODOS XXXs\n"), "")

    def test_missing_links_include_reference_html_and_images(self):
        text = ('# Page\n\n[x](gone.md)\n![x](gone.png)\n[ref]: gone-ref.md\n'
                '<a href="gone-html.md">x</a>\n<img src="gone-src.png">\n')
        problems = self.page_problems(text)
        for target in ("gone.md", "gone.png", "gone-ref.md", "gone-html.md", "gone-src.png"):
            self.assertIn("link target does not exist: " + target, problems)

    def test_code_examples_are_literal_but_table_signatures_are_links(self):
        text = ("# Page\n\n`[x](inline.md)`\n\n```markdown\n[x](fenced.md)\n```\n\n"
                "~~~~\n[x](tilde.md)\n~~~~\n\n"
                "| Function | Purpose |\n|---|---|\n| `[f()](signature.md)` | x |\n")
        problems = self.page_problems(text)
        self.assertIn("signature.md", problems)
        for target in ("inline.md", "fenced.md", "tilde.md"):
            self.assertNotIn(target, problems)

    def test_queries_encoded_paths_directories_and_anchors(self):
        self.write("docs/api/widgets/a file.md", "# First heading\n\n## Second heading\n\n## Second heading\n")
        self.write("docs/api/widgets/math.md", "# Math\n\n## matrix_id\n")
        good = ("# Page\n\n[encoded](a%20file.md?q=yes#first-heading)\n"
                "[duplicate](a%20file.md#second-heading_1)\n[index](.)\n[self](#page)\n"
                "[type](math#matrix_id)\n")
        self.assertEqual(self.page_problems(good), "")
        self.assertIn("link anchor does not exist", self.page_problems("# Page\n\n[x](a%20file.md#missing)\n"))
        self.assertIn("link anchor does not exist", self.page_problems("# Page\n\n[x](#missing)\n"))

    def test_absolute_paths_and_other_protocols_are_rejected(self):
        for target in ("/index.md", "//example.com/page", "file:///tmp/page", "C:/page.md", "%2Findex.md"):
            self.assertIn("relative", self.page_problems(f"# Page\n\n[x]({target})\n"))
        self.assertEqual(self.page_problems("# Page\n\n[x](https://example.com)\n[x](mailto:a@example.com)\n"), "")

    def test_heading_code_generics_and_literal_html_anchors(self):
        text = ('# `result<T>`\n\n[x](#resultt)\n\n'
                '`<a id="not-an-anchor">`\n\n[x](#not-an-anchor)\n')
        problems = self.page_problems(text)
        self.assertNotIn("#resultt", problems)
        self.assertIn("#not-an-anchor", problems)

    def test_wiki_boundaries_apply_to_resolved_targets(self):
        self.write("docs/design/design.md", "# Design\n")
        self.write("AGENTS.md", "# Guide\n")
        for target in ("../../design/design.md", "../../../AGENTS.md",
                       "../../../engine/include/conjure/widgets/widget.h"):
            self.assertIn("wiki link must use the handbook", self.page_problems(f"# Page\n\n[x]({target})\n"))
        text = "# Page\n\n[x](../../design/design.md)\n"
        self.assertIn("internal planning metadata", self.page_problems(text, "docs/handbook/engine/widgets.md"))

    def test_a_sentence_broken_by_a_removed_citation_is_a_problem(self):
        text = "# Page\n\nThe CPU IBL bake of ). A module owner ().\n"
        self.assertIn("broken sentence", self.page_problems(text, "docs/handbook/engine/widgets.md"))
        self.assertNotIn("broken sentence", self.page_problems("# Page\n\nCall `update()` on .NET 10.\n"))

    def test_callout_types_and_syntax(self):
        for kind in ("NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION"):
            self.assertEqual(self.page_problems(f"# Page\n\n> [!{kind}]\n> Context.\n"), "")
        self.assertIn("unsupported callout", self.page_problems("# Page\n\n> [!DANGER]\n> x\n"))
        self.assertIn("GitHub alert syntax", self.page_problems("# Page\n\n!!! note\n    Context\n"))
        self.assertEqual(self.page_problems("# Page\n\n`> [!DANGER]`\n\n```\n!!! note\n```\n"), "")

    def test_create_findings_name_each_kind_of_engine_internal(self):
        cases = {
            "a C++ code block": ("```cpp", "```c++", "```C", "```h", "```hpp", "~~~cxx", "``` {.cpp}",
                                 "  ```cc title=\"widget\""),
            "the C++ namespace conjure::": ("Call `conjure::widgets::make()`.", "using namespace conjure::core;"),
            # A generated page may wrap the name after the scope in a tag: renderer::<code>light_type</code>.
            "a C++ scope name (name::member)": ("Mirror of renderer::camera.", "See `core::uuid`.",
                                                "The renderer::<code>projection_type</code> enum.",
                                                "physics::~body() frees it."),
            "an #include": ("#include <vector>", "Add `#  include <vector>` at the top."),
            "a C++ header or source file name": ("Open foo.h first.", "See widget.hpp, then", "detail.inl",
                                                 "a-b.hh", "the widget.cpp file", "x.cc", "y.cxx"),
            "an engine source path": tuple(root + "/src/widget" for root in (
                "engine", "editor", "runtime", "managed", "tests", "tools", "cmake", "third_party")),
        }
        for what, lines in cases.items():
            for line in lines:
                with self.subTest(line=line):
                    self.assertEqual(self.checker.create_findings("Intro.\n" + line + "\n"), [(2, what)])
        text = "# Page\n\n```cpp\n#include <vector>\n```\n\nRead foo.h in engine/src/widgets.\n"
        self.assertEqual(self.checker.create_findings(text), [
            (3, "a C++ code block"), (4, "an #include"), (7, "a C++ header or source file name"),
            (7, "an engine source path")])

    def test_create_findings_allow_learn_the_source_links_and_csharp(self):
        for text in ("[Math](../handbook/engine/core/guides/math.md)",
                     "See [the editor guides](../handbook/editor/editor/guides/index.md#commands).",
                     "[Widget internals](../../handbook/engine/widgets/widget.md)",
                     "```csharp\nusing Conjure;\nvar player = world.Spawn<Player>();\n```",
                     "```cs\nnamespace Conjure.Game { public class Player : Script { } }\n```",
                     "Attach Player.cs to the entity; Scripts/Enemy.cs works the same way.",
                     "Conjure.Core.Log writes to the console.",
                     "```csharp\nvar size = global::System.Math.Abs(value);\n```",
                     "Open http://127.0.0.1:8000 or [::1]:8000."):
            with self.subTest(text=text):
                self.assertEqual(self.checker.create_findings(text), [])

    def test_create_findings_allow_a_csharp_fence_spelled_c_sharp(self):
        # Known tool bug: CREATE_FORBIDDEN's fence pattern ends the language name at a word boundary, so "c#",
        # the Pygments alias of C#, reads as the C++ language "c". Remove this decorator once the tool is fixed.
        self.assertEqual(self.checker.create_findings("```c#\nvar player = world.Spawn<Player>();\n```\n"), [])

    def test_create_pages_hold_no_cpp_or_engine_internals(self):
        text = ("# Page\n\n```cpp\nwidget value;\n```\n\nUse `conjure::widgets`, #include it from\n"
                "widget.h, or read engine/src/widgets/.\n")
        suffix = " on a Create with Conjure page; C++ and engine internals belong in Learn the Source"
        for name in ("docs/api/widgets/probe.md", "docs/api/probe.md"):
            with self.subTest(name=name):
                problems = self.page_problems(text, name).splitlines()
                self.assertEqual(problems, [name + line + suffix for line in (
                    ":3: a C++ code block", ":7: the C++ namespace conjure::", ":7: an #include",
                    ":8: a C++ header or source file name", ":8: an engine source path")])
        # Learn the Source is the home of C++: its pages, guides included, are not held to the rule.
        for name in ("docs/handbook/engine/widgets.md", "docs/handbook/engine/widgets/guides/probe.md",
                     "docs/index.md"):
            with self.subTest(name=name):
                self.assertNotIn("Create with Conjure", self.page_problems(text, name))

    def test_a_redirect_stub_under_create_is_not_held_to_the_create_rule(self):
        self.write("docs/handbook/engine/widgets/guides/widget.md", "# Widget\n")
        body = ("# `conjure/widgets/widget.h`\n\n"
                "[conjure::widgets::widget](../../handbook/engine/widgets/guides/widget.md)\n")
        stub = ("---\nredirect_to: ../../handbook/engine/widgets/guides/widget.md\nsearch: {exclude: true}\n---\n\n"
                + body)
        self.assertEqual(self.page_problems(stub, "docs/api/widgets/widget.md"), "")
        # The same page without its redirect is a Create page, and the rule applies.
        self.assertIn("on a Create with Conjure page", self.page_problems(body, "docs/api/widgets/widget.md"))

    def test_editor_headers_require_their_component_overview(self):
        self.write("engine/include/conjure/editor/protocol/access_token.h", "enum class access_level {};\n")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertTrue(any("handbook/editor/protocol.md" in item for item in problems))
        self.write("docs/handbook/editor/protocol.md", "# Protocol\n")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertEqual(problems, [])

    def test_scope_module_paths_replace_legacy_paths(self):
        (self.root / "docs/handbook/engine/widgets.md").unlink()
        self.write("docs/handbook/modules/widgets.md", "# Old layout\n")
        self.write("editor/src/tools/CMakeLists.txt", "")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertEqual(len(problems), 2)
        self.assertTrue(any("docs/handbook/engine/widgets.md" in problem for problem in problems))
        self.assertTrue(any("docs/handbook/editor/tools.md" in problem for problem in problems))
        self.write("docs/handbook/engine/widgets.md", "# Widgets\n")
        self.write("docs/handbook/editor/tools.md", "# Tools\n")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertEqual(problems, [])

    def test_every_published_page_is_checked_and_excluded_pages_are_not(self):
        self.write("mkdocs.yml", "site_name: Probe\nexclude_docs: |\n  design/\n  # internal notes\n\n  NOTES.md\n"
                                 "draft_docs: |\n  drafts/\nnav:\n  - Home: index.md\n")
        planning = "# Page\n\nSee docs/design/12_audio.md.\n"
        for name in ("docs/assets/mockup/README.md", "docs/assets/notes.markdown", "docs/design/plan.md",
                     "docs/api/design/inner.md", "docs/NOTES.md", "docs/guide/NOTES.md", "docs/.drafts/draft.md",
                     "docs/templates/page.md", "docs/assets/upper.MD", "docs/drafts/next.md"):
            self.write(name, planning)
        problems = "\n".join(self.checker.collect_problems())
        # Pages outside Create with Conjure and Learn the Source are published too, so they are checked.
        self.assertIn("docs/assets/mockup/README.md:3: internal planning metadata", problems)
        self.assertIn("docs/assets/notes.markdown:3: internal planning metadata", problems)
        # exclude_docs patterns match at any depth unless anchored; drafts are not built; dot folders and
        # templates/ are never published, and MkDocs reads only lower-case page suffixes.
        for name in ("docs/design/plan.md", "docs/api/design/inner.md", "docs/NOTES.md", "docs/guide/NOTES.md",
                     "docs/.drafts/draft.md", "docs/templates/page.md", "docs/assets/upper.MD",
                     "docs/drafts/next.md"):
            self.assertNotIn(name, problems)

    def test_exclude_docs_is_read_from_its_literal_block(self):
        text = ("\ufeffsite_name: Probe\nexclude_docs: |-\n    design/\n\n    # a comment\n    /templates/  \n"
                "    a b.md\nnav:\n  - x.md\n")
        self.assertEqual(self.checker.config_patterns(text, "exclude_docs"), ["design/", "/templates/", "a b.md"])
        self.assertEqual(self.checker.config_patterns(text, "draft_docs"), [])
        # A tab after the indentation stays in the pattern, as YAML keeps it, and the pattern is refused.
        self.assertEqual(self.checker.config_patterns("exclude_docs: |\n  \tdesign/\n", "exclude_docs"),
                         ["\tdesign/"])
        with self.assertRaises(ValueError):
            self.checker.exclude_regex("\tdesign/")
        for form in ("exclude_docs: design/\n", "exclude_docs: >\n  design/\n", "exclude_docs:\n  - design/\n",
                     "exclude_docs: |2\n  design/\n", "exclude_docs: |  # note\n  design/\n",
                     "exclude_docs: |\n  a/\nexclude_docs: |\n  b/\n", "\"exclude_docs\": |\n  design/\n",
                     "INHERIT: base.yml\n", "<<: *base\n", "exclude_docs: |\n    a/\n  b/\n",
                     "exclude_docs: |\n\tdesign/\n"):
            with self.subTest(form=form), self.assertRaises(ValueError):
                self.checker.config_patterns(form, "exclude_docs")

    def test_exclude_patterns_follow_gitignore_rules(self):
        cases = {
            "design/": (["design/a.md", "api/design/a.md", "design/x/y.md"], ["design.md", "designs/a.md", "a/design"]),
            "ARCHITECTURE.md": (["ARCHITECTURE.md", "x/ARCHITECTURE.md"], ["ARCHITECTURE.mdx", "xARCHITECTURE.md"]),
            "/templates/": (["templates/a.md"], ["x/templates/a.md", "templates.md"]),
            ".*": ([".hidden.md", "a/.b.md", ".git/x.md"], ["a.md", "a/b.c.md"]),
            "api/*.md": (["api/a.md"], ["api/x/a.md", "x/api/a.md"]),
            "a/**/b.md": (["a/b.md", "a/x/b.md", "a/x/y/b.md"], ["b.md", "x/a/b.md"]),
            "**/b.md": (["b.md", "x/b.md"], ["xb.md"]),
            "notes/**": (["notes/a.md", "notes/x/y.md"], ["notes.md"]),
            "draft-?.md": (["draft-1.md", "x/draft-a.md"], ["draft-10.md", "draft-.md"]),
            "[ab].md": (["a.md", "x/b.md"], ["c.md", "ab.md"]),
            "[!ab].md": (["c.md"], ["a.md"]),
            "a?b": (["axb", "x/a-b"], ["a/b"]),
            "**/": (["a/b.md", "x/y/z.md"], ["a.md"]),
            "/**/": (["a/b.md"], ["a.md"]),
            "**/**": (["a.md", "a/b.md"], []),
            "**/**/a": (["a", "x/a", "x/y/a"], ["xa"]),
            "a/**/**/b.md": (["a/b.md", "a/x/b.md"], ["b.md", "x/a/b.md"]),
            "trailing.md  ": (["trailing.md", "x/trailing.md"], ["trailing.md  "]),
        }
        for pattern, (matching, other) in cases.items():
            regex = self.checker.exclude_regex(pattern)
            for path in matching:
                self.assertTrue(regex.match(path), f"{pattern} should match {path}")
            for path in other:
                self.assertFalse(regex.match(path), f"{pattern} should not match {path}")
        # Refused rather than guessed at: negation, escapes, comments, other whitespace, leading spaces, empty
        # segments, an unclosed '[' (git and MkDocs drop that pattern), an invalid range and '--' in a class.
        for pattern in ("!keep.md", "a\\b.md", "#note", "a\tb.md", "a b.md", " lead.md", "/", "a//b.md",
                        "notes[1.md", "[", "[]", "[!]", "[z-a].md", "[+--].md"):
            with self.subTest(pattern=pattern), self.assertRaises(ValueError):
                self.checker.exclude_regex(pattern)

    def test_an_unreadable_exclude_pattern_is_a_problem(self):
        self.write("mkdocs.yml", "site_name: Probe\nexclude_docs: |\n  !keep.md\n")
        problems = self.checker.collect_problems()
        self.assertTrue(any("exclude_docs pattern not supported" in problem for problem in problems))

    def test_editor_libraries_belong_to_editor_scope(self):
        self.write("engine/src/editor/CMakeLists.txt", "")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertTrue(any("docs/handbook/editor/editor.md" in problem for problem in problems))
        self.write("docs/handbook/editor/editor.md", "# Editor\n")
        problems = []
        self.checker.check_module_handbook_pages(problems)
        self.assertEqual(problems, [])


if __name__ == "__main__":
    unittest.main()
