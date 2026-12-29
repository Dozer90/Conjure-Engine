#!/usr/bin/env python3
"""Planning citations must not leak into published prose or regenerated source summaries."""

from __future__ import annotations

import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import docs_policy


class PublicationPolicyTests(unittest.TestCase):
    def test_grid_sweeper_accepts_each_square_in_its_own_span(self):
        squares = ", ".join(f"`{column}{row}`" for column in "ABCDEF" for row in range(1, 7))
        self.assertEqual(docs_policy.findings(squares, page="docs/api/grid-sweeper-flight.md"), [])

    def test_grid_sweeper_keeps_checking_other_spans_and_citations(self):
        for other in ("`A7`", "`D12`", "`R1`", "`A1.2`", "`A1 B1`", "`at C5`", "` A1 `", "`AGENTS.md`",
                      "``use `A1` here``", "wave 4", "3.16.12"):
            with self.subTest(other=other):
                line = f"Read `A1` and {other}."
                self.assertEqual(docs_policy.findings(line, page="docs/api/grid-sweeper-flight.md"), [(1, line)])

    def test_grid_sweeper_still_reports_plain_square_ids(self):
        for line in ("A1", "From `C5` to B1.", r"\`A1\`", "&#96;A1&#96;"):
            with self.subTest(line=line):
                self.assertTrue(docs_policy.findings(line, page="docs/api/grid-sweeper-flight.md"))

    def test_grid_sweeper_fences_are_not_inline_spans(self):
        text = "`A1`\n```text\n`A1`\n```\n`B1`"
        self.assertEqual(docs_policy.findings(text, page="docs/api/grid-sweeper-flight.md"), [(3, "`A1`")])

    def test_grid_sweeper_square_names_stay_strict_on_other_pages(self):
        for page in ("", "docs/api/flight.md", "docs/api/grid-sweeper.md", "docs/handbook/grid-sweeper-flight.md",
                     "docs/api/grid-sweeper-flight/one.md", "docs/api/grid-sweeper-flight.mdown"):
            with self.subTest(page=page):
                self.assertEqual(docs_policy.findings("`A1`", page=page), [(1, "`A1`")])

    def test_fenced_examples_inside_callouts_remain_literal(self):
        for prefix in ("> ", "> > "):
            for fence in ("```", "~~~~"):
                with self.subTest(prefix=prefix, fence=fence):
                    example = (prefix + fence + "bash\n"
                               + prefix + 'printf "two  spaces; (R7)"\n'
                               + prefix + "python tools/build.py --test\n"
                               + prefix + fence + "\n")
                    source = "> [!TIP]\n> Useful commands:\n>\n" + example + "\nUse the owner thread (R7)."
                    expected = source.replace("Use the owner thread (R7).", "Use the owner thread.")
                    cleaned = docs_policy.sanitize(source)
                    self.assertEqual(cleaned, expected)
                    self.assertEqual(docs_policy.sanitize(cleaned), expected)

    def test_public_architecture_and_design_paths_are_not_planning_citations(self):
        text = "[Architecture](architecture-and-design/architecture.md)"
        self.assertEqual(docs_policy.findings(text), [])
        self.assertEqual(docs_policy.sanitize(text), text)
        route = "redirect_to: architecture-and-design/data-oriented-design.md"
        self.assertEqual(docs_policy.sanitize(route), route)
        self.assertTrue(docs_policy.findings("[Internal](../design/12_audio.md)"))

    def test_backend_description_retains_the_contract(self):
        text = ("The backend interface (docs/design/12_audio.md 4.3): the piece that owns a device "
                "(or a virtual clock) and drives the mix callback. Implementations: miniaudio "
                "(real devices, device thread) and null (headless, main thread). "
                "Every method is main-thread only except state().")
        cleaned = docs_policy.sanitize(text)
        self.assertIn("The backend interface: the piece that owns a device", cleaned)
        self.assertIn("(or a virtual clock)", cleaned)
        self.assertIn("Every method is main-thread only except state().", cleaned)
        self.assertEqual(docs_policy.findings(cleaned), [])

    def test_wave_and_cross_area_references_are_removed(self):
        text = ("The module never includes ecs: the engine's audio_subsystem (wave 4) registers "
                "the components and owns the engine.audio_sync and engine.audio_finish_one_shots "
                "systems (09_cross_area_resolutions.md R7).")
        cleaned = docs_policy.sanitize(text)
        self.assertIn("audio_subsystem registers the components", cleaned)
        self.assertIn("engine.audio_finish_one_shots systems.", cleaned)
        self.assertEqual(docs_policy.findings(cleaned), [])

    def test_mixed_parenthesis_keeps_technical_qualification(self):
        text = "The callback is stable (R31; only the owner thread can replace it)."
        cleaned = docs_policy.sanitize(text)
        self.assertIn("only the owner thread can replace it", cleaned)
        self.assertEqual(docs_policy.findings(cleaned), [])

    def test_multiline_citation_does_not_leave_empty_parentheses(self):
        text = "Registers components into the ECS (wave 4,\ndocs/design/06_engine_loop.md 3.4)."
        self.assertEqual(docs_policy.sanitize(text), "Registers components into the ECS.")

    def test_wave_units_and_numbered_items_leave_the_contract_intact(self):
        for text, expected in (
            ("Uses a software adapter (W5-GOLDEN-NIGHTLY-B).", "Uses a software adapter."),
            ("The callback (code sweep W3-CS-L4, after loading) runs once.", "The callback (after loading) runs once."),
            ("The two menus (code sweep W5-EDITOR-MENUS-B and -C) open.", "The two menus open."),
            ("The build (W5-LINUX-DEV-BUILD-2) passes.", "The build passes."),
            ("The module registers the type (09 item 15a).", "The module registers the type."),
            ("The limit (09 item 15(j)) holds.", "The limit holds."),
            ("The limit (09 Item 15a) holds.", "The limit holds."),
            ("The limit (09 item\n15a) holds.", "The limit holds."),
            ("The rule (doc 09 item 15a: only one device) applies.", "The rule (only one device) applies."),
            ("The rule (Doc 09 item 15a: only once) applies.", "The rule (only once) applies."),
            ("The widget (`W5-EDITOR-MENUS-B`) is ready.", "The widget is ready."),
            ("Drives the failure rules of 06 section 6 in headless tests.",
             "Drives the failure rules in headless tests."),
            ("A panel (04b section 3.16.2,\nW5-EDITOR-MENUS-C) opens.", "A panel opens."),
        ):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))
                self.assertEqual(docs_policy.sanitize(text), expected)
                self.assertEqual(docs_policy.findings(expected), [])
                self.assertEqual(docs_policy.sanitize(expected), expected)

    def test_wave_and_item_lookalikes_are_preserved(self):
        for text in ("Use W5 or W5-12 for the key.", "The list shows 10 items and 12 rows.",
                     "The log shows 10 items 2 seconds after loading.", "Evaluate `n = W5-X;` first.",
                     "Compute `v = W5-AB-CD;`.", "Use <code>return W5-AB-CD;</code> here.",
                     "Read section 6 and item 15a.", "Version 1.09 item 15a is available."):
            with self.subTest(text=text):
                self.assertEqual(docs_policy.findings(text), [])
                self.assertEqual(docs_policy.sanitize(text), text)

    def test_a_decision_id_in_a_code_subtraction_is_still_reported(self):
        # The subtraction mask keeps "v = W5-AB-CD" from reading as a wave label, but a decision id or a finding in
        # its last segment is still a citation, as it is anywhere else in code.
        for text in ("Compute `v = W5-AB-D12;`.", "Use <code>return W5-AB-D12;</code> here.",
                     "Compute `v = W5-AB-F123;`."):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))

    def test_a_wrapped_worded_locator_does_not_hide_a_locator_on_the_next_line(self):
        # "06 section\n12" is one locator, and "12 4.5" on the next line is another that starts inside it. Both lines
        # are reported: a search of each line alone finds only line 2's, and line 1's comes from the whole-text
        # search, which must not skip the second locator for overlapping the first.
        text = "Drives the failure rules of 06 section\n12 4.5 here."
        self.assertEqual([number for number, _ in docs_policy.findings(text)], [1, 2])

    def test_a_three_digit_decision_id_is_reported(self):
        # The UI design's ids run past D99 (D156, D170). Each is a citation, alone or after a document number.
        for text in ("Settled by D156.", "As 19 D170 says."):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))

    def test_normal_runtime_and_section_names_are_preserved(self):
        text = "Use a .NET 8 host and read section 4.2 for the state() contract."
        self.assertEqual(docs_policy.sanitize(text), text)

    def test_public_architecture_link_is_preserved(self):
        text = "See [Architecture](../architecture.md) for the module map."
        self.assertEqual(docs_policy.sanitize(text), text)
        self.assertEqual(docs_policy.findings(text), [])

    def test_source_comparisons_become_current_contracts(self):
        for text, expected in (
            ("The only glm include (design rule C6); use explicit constructors.",
             "The only glm include; use explicit constructors."),
            ("Bake sizes; the defaults are the design's (R13). Tests use small sizes.",
             "Bake sizes and their defaults. Tests use small sizes."),
            ("Uses the viewport's width over height (the design's signature omitted it, but a\n"
             "non-square viewport cannot be unprojected without it).",
             "Uses the viewport's width over height (a non-square viewport requires the aspect ratio for unprojection)."),
            ("Startup order (06 3.4): built-ins, then plugins.",
             "Startup order: built-ins, then plugins."),
        ):
            cleaned = docs_policy.sanitize(text)
            self.assertEqual(cleaned, expected)
            self.assertEqual(docs_policy.findings(cleaned), [])
            self.assertEqual(docs_policy.sanitize(cleaned), cleaned)

    def test_technical_code_and_ai_control_features_are_preserved(self):
        text = ('The editor AI control protocol supports `format::R8` and `D3D12`.\n\n'
                '```cpp\nconst char *value = "two  spaces";\nif (true) {\n    run();\n}\n```')
        self.assertEqual(docs_policy.sanitize(text), text)
        self.assertEqual(docs_policy.findings(text), [])

    def test_citations_in_code_spans_and_links_are_rejected(self):
        for text in ("`docs/design/12_audio.md`", "(R7)", "(wave-4)",
                     "[Notes](../design/12_audio.md)", "`AGENTS.md`", "`CLAUDE.md`",
                     "`.claude/skills/write-docs/SKILL.md`", "(08_testing)"):
            self.assertTrue(docs_policy.findings(text), text)
            self.assertFalse(docs_policy.findings(docs_policy.sanitize(text)), text)

    def test_lettered_design_files_bare_sections_and_rollout_labels_are_removed(self):
        for text, expected in (
            ("The kit's colour editors (docs/design/04b_editor_widget_kit.md 3.16.4, phase 4): the picker.",
             "The kit's colour editors: the picker."),
            ("The pure layout core (04b_editor_widget_kit.md 3.16.1, graft 3): the rectangle.",
             "The pure layout core: the rectangle."),
            ("The inspector (04b_editor_widget_kit.md 3.16.3, 3.16.5, 3.16.11): one grid.", "The inspector: one grid."),
            ("Preferences (3.14, 3.15, 04b 3.16.2): the theme.", "Preferences: the theme."),
            ("At the mockup's sizes (3.16.3) and in its tokens.", "At the mockup's sizes and in its tokens."),
            ("The areas a theme may fill (3.15).", "The areas a theme may fill."),
            ("The popups' tokens (3.16.12: a popup stands apart).", "The popups' tokens (a popup stands apart)."),
            ("A bar (3.16.4, the Export dialog's): sunken.", "A bar (the Export dialog's): sunken."),
            ("The gallery (phase 1 owner checkpoint): a panel.", "The gallery: a panel."),
            ("Accent at 25 % (phase 0 memo, correction 3).", "Accent at 25 %."),
            ("Two steps (phase 1 as built: every state is derived, 3.16.2).", "Two steps (every state is derived)."),
            ("A tag (the owner's render, 3.16.12).", "A tag."),
            ("Leaves the values 3.16.3's 198 px.", "Leaves the values 198 px."),
            ("Where it exists (owner decision OWN-INSTALL). A build tree.", "Where it exists. A build tree."),
            ("In the theme, so the owner can approve the states the mockup does not draw (3.16.12).",
             "In the theme, so the states the mockup does not draw can be reviewed."),
        ):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))
                cleaned = docs_policy.sanitize(text)
                self.assertEqual(cleaned, expected)
                self.assertEqual(docs_policy.findings(cleaned), [])
                self.assertEqual(docs_policy.sanitize(cleaned), cleaned)

    def test_values_versions_and_ratios_are_not_sections(self):
        for text in ("A contrast of 4.5 (`MIN_TEXT_CONTRAST`), a factor (4.5) and a depth (2.5).",
                     "An orange ((2.4, 1.2, 0.36) is #ff8026) reads at (8.3:1 on black) and (2.4:1 in Synthwave).",
                     "ImGui 1.92 or the font atlas (1.91); CMake 3.28+, Python 3.12, doctest 2.4.11, Brotli 1.2.1.",
                     "Read section 4.2 and the frame (0.5, 1.0f)."):
            with self.subTest(text=text):
                self.assertEqual(docs_policy.sanitize(text), text)

    def test_every_design_record_id_is_a_decision_id_and_lookalikes_are_not(self):
        ids = docs_policy.design_ids()
        self.assertTrue(ids)
        for value in ids:
            with self.subTest(value=value):
                self.assertTrue(docs_policy.DECISION_ID.fullmatch(value))
        for value in ("B9", "S11", "R62", "F243", "FT10"):
            with self.subTest(value=value):
                self.assertTrue(docs_policy.findings(f"The rule ({value})."))
        for text in ("CIELAB uses the D65 white.", "Fix MSVC warning C4251 when exporting templates.",
                     "Supports C17 and C++20.", "Use P99 latency."):
            with self.subTest(text=text):
                self.assertEqual(docs_policy.findings(text), [])
                self.assertEqual(docs_policy.sanitize(text), text)

    def test_a_bare_decision_id_in_prose_is_reported_not_removed(self):
        text = "Distances are clamped per A15 before the next update."
        self.assertTrue(docs_policy.findings(text))
        self.assertEqual(docs_policy.sanitize(text), text)

    def test_sweep_items_and_section_steps_are_removed_from_parentheses(self):
        for text, expected in (
            ("A load the editor discards (the editor removing a prefab, code sweep FT10) is cancelled.",
             "A load the editor discards (the editor removing a prefab) is cancelled."),
            ("Fills every bindings-owned slot (3.1 step 3): the real implementation.",
             "Fills every bindings-owned slot: the real implementation."),
        ):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))
                cleaned = docs_policy.sanitize(text)
                self.assertEqual(cleaned, expected)
                self.assertEqual(docs_policy.findings(cleaned), [])

    def test_values_in_code_are_not_section_citations(self):
        text = ("Prints `(1.00, 2.00, 3.00)` for a vector:\n\n```cpp\n"
                "json value = {{\"position\", json::array({1.0, 2.5, -4.0})}};\n```\n")
        self.assertEqual(docs_policy.findings(text), [])
        self.assertTrue(docs_policy.findings("The frame is split in two (3.4)."))

    def test_a_parenthesis_left_with_the_word_decision_alone_is_removed(self):
        for text, expected in (
            ("The answers about which projects it opens (decision D22/D27). Valid before initialise().",
             "The answers about which projects it opens. Valid before initialise()."),
            ("What a client must have been granted (decision D25 of docs/design/04_editor.md): INSPECT.",
             "What a client must have been granted: INSPECT."),
        ):
            with self.subTest(text=text):
                cleaned = docs_policy.sanitize(text)
                self.assertEqual(cleaned, expected)
                self.assertEqual(docs_policy.broken_prose(cleaned), [])
        text = "The user's choice (the user's decision) wins."
        self.assertEqual(docs_policy.sanitize(text), text)

    def test_doc_shorthand_with_deep_or_two_digit_sections_is_removed_whole(self):
        for text, expected in (
            ("How a family's glyph images are made (doc 19 12.1.3). This build renders DYNAMIC only.",
             "How a family's glyph images are made. This build renders DYNAMIC only."),
            ("Failures of a font document and of the importer (doc 19 12.1.2, 12.1.14, 12.1.15).",
             "Failures of a font document and of the importer."),
            ("The FreeType component (doc 19 D64) loads at startup.",
             "The FreeType component loads at startup."),
            ("One fixed order (doc 19 18.2): objects first.", "One fixed order: objects first."),
        ):
            with self.subTest(text=text):
                cleaned = docs_policy.sanitize(text)
                self.assertEqual(cleaned, expected)
                self.assertEqual(docs_policy.broken_prose(cleaned), [])
        for text in ("A value (12.5) and a ratio (10.5) stay.", "The font document (doc comment) stays."):
            with self.subTest(text=text):
                self.assertEqual(docs_policy.sanitize(text), text)

    def test_what_a_removed_citation_leaves_behind_is_reported(self):
        for text in ("a ticket for the module owner ().", "a command its body cannot take ( and the table).",
                     "the CPU IBL bake of ).", "no copy-control base class (decision of).",
                     "a machine without.NET installed", "with the finer behavioural notes, and."):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.broken_prose(text))
        clean = ("Call `update()` once, then update() again; the simulate_*() controls queue events.\n"
                 "Paint.NET and ASP.NET are products; a .NET runtime is needed.\n"
                 "```cpp\nif (ready ) { run(); }\n```\n"
                 "The values (`a`, `b`) and (x, y) are fine.")
        self.assertEqual(docs_policy.broken_prose(clean), [])

    def test_design_records_named_by_topic_and_lane_labels_are_removed(self):
        for text, expected in (
            ("Makes it the anti-aliasing of the run (anti-aliasing design 3.5): the renderer renders it.",
             "Makes it the anti-aliasing of the run: the renderer renders it."),
            ("Starts with (project.json \"rendering.anti_aliasing\"; anti-aliasing design 3.5): the mirror.",
             "Starts with (project.json \"rendering.anti_aliasing\"): the mirror."),
            ("The values the anti-aliasing work adds (lane L5), so one struct holds them.",
             "The values the anti-aliasing work adds, so one struct holds them."),
        ):
            with self.subTest(text=text):
                self.assertTrue(docs_policy.findings(text))
                cleaned = docs_policy.sanitize(text)
                self.assertEqual(cleaned, expected)
                self.assertEqual(docs_policy.findings(cleaned), [])
        self.assertEqual(docs_policy.findings("A good design choice, and 3.5 times faster."), [])

    def test_markdown_hard_breaks_survive(self):
        text = "Line one  \nline two (R7)."
        self.assertEqual(docs_policy.sanitize(text), "Line one  \nline two.")


if __name__ == "__main__":
    unittest.main()
