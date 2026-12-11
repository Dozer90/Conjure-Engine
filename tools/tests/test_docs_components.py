"""Editor components and sibling handbook sections must survive regeneration and draft creation."""

import argparse
import pathlib
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
sys.path.append(str(pathlib.Path(__file__).resolve().parent))
import create_doc
import docs_components
import docs_engineering
import docs_model
import regenerate_docs
from nav_outline import nav_tree


class EditorComponentTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        for header, name in (("editor_application.h", "editor_application"),
                             ("command_registry.h", "command_registry"),
                             ("protocol/access_token.h", "token"),
                             ("ui/editor_workspace.h", "workspace"),
                             ("kit/widget.h", "widget"),
                             ("ui/panels/console_panel.h", "console_panel")):
            self.write("engine/include/conjure/editor/" + header,
                       "namespace conjure::editor { struct " + name + " {}; }\n")
        self.write("engine/src/editor/CMakeLists.txt", "conjure_add_module(editor_core\n)\n")
        self.write("docs/api/editor/index.md", "# Editor API\n")
        for page, title in (("index", "Home"), ("api/index", "API"), ("handbook/index", "Handbook"),
                            ("handbook/editor", "Editor"), ("handbook/editor/editor", "Editor"),
                            ("handbook/getting-started", "Getting started"), ("handbook/engine", "Engine")):
            self.write("docs/" + page + ".md", "# " + title + "\n\nPurpose.\n")
        self.write("mkdocs.yml", "site_name: Test\nnav:\n  - Home: index.md\n  - Create with Conjure:\n"
                   "      - api/index.md\n      - Editor:\n          - api/editor/index.md\n"
                   "  - Learn the Source:\n      - handbook/index.md\n"
                   "      - Getting started: handbook/getting-started.md\n      - Engine:\n"
                   "          - handbook/engine.md\n      - Editor:\n          - handbook/editor.md\n"
                   "          - Internals: handbook/editor/editor.md\n")

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def test_editor_components_breadcrumbs_urls_and_regeneration(self):
        planned, _ = regenerate_docs.plan(self.root)
        scope = planned[self.root / "docs/handbook/editor.md"]
        self.assertIn("## Components", scope)
        self.assertNotIn("## Modules", scope)
        architecture = planned[self.root / "docs/handbook/editor/editor.md"]
        self.assertIn("# Editor Architecture", architecture)
        self.assertIn("| Type | Application |", architecture)
        self.assertNotIn("## Headers", architecture)
        page = self.root / "docs/handbook/editor/editor/protocol/access-token.md"
        self.assertIn("[Protocol](../../protocol.md)", planned[page])
        self.assertNotIn("[Editor](../../editor.md)", planned[page])
        detail = planned[page.with_suffix("") / "token.md"]
        self.assertIn("[Protocol](../../../protocol.md)", detail)
        kit_header = planned[self.root / "docs/handbook/editor/editor/kit/widget.md"]
        self.assertIn("[Widget Kit](../../widget-kit.md)", kit_header)
        self.assertNotIn("[User Interface](../../user-interface.md)", kit_header)
        kit = planned[self.root / "docs/handbook/editor/widget-kit.md"]
        self.assertIn("| Namespace | `conjure::editor::kit` |", kit)
        self.assertIn("| Include Folder Path | `engine/include/conjure/editor/kit` |", kit)
        self.assertIn("| Source Folder Path | `engine/src/editor/kit` |", kit)
        interface = planned[self.root / "docs/handbook/editor/user-interface.md"]
        self.assertIn("| Namespace | `conjure::editor` |", interface)
        self.assertIn("| Include Folder Path | `engine/include/conjure/editor` |", interface)
        for component in docs_components.EDITOR_COMPONENTS:
            overview = planned[self.root / "docs" / component.page]
            self.assertIn("kind: component", overview)
            self.assertIn("| Type | Component |", overview)
            self.assertNotIn("## Dependency Graph", overview)
        tree = nav_tree(planned[self.root / "mkdocs.yml"])
        self.assertEqual(tree[1]["Create with Conjure"], ["api/index.md", {"Editor": ["api/editor/index.md"]}])
        handbook = tree[2]["Learn the Source"]
        self.assertEqual([next(iter(item)) for item in handbook], ["Learn the Source", "Engine", "Editor"])
        editor = handbook[2]["Editor"]
        protocol = next(item["Protocol"] for item in editor if isinstance(item, dict) and "Protocol" in item)
        self.assertEqual(protocol[0], "handbook/editor/protocol.md")
        self.assertEqual(list(protocol[1]), ["access_token.h"])
        self.assertNotIn("Internals", str(editor))
        self.assertNotIn("Headers", str(editor))
        for path, text in planned.items():
            self.write(path.relative_to(self.root).as_posix(), text)
        self.assertEqual(planned, regenerate_docs.plan(self.root)[0])

    def test_editor_guides_link_the_component_that_owns_their_headers(self):
        guides = "docs/handbook/editor/editor/guides/"
        self.write(guides + "shell-topic.md", "# Shell topic\n\nUses `conjure/editor/ui/editor_workspace.h`.\n")
        self.write(guides + "kit-topic.md", "# Kit topic\n\nUses `conjure/editor/kit/widget.h` and "
                   "`conjure/editor/ui/editor_workspace.h`.\n")
        planned, _ = regenerate_docs.plan(self.root)
        shell = planned[self.root / (guides + "shell-topic.md")]
        self.assertIn("| Overview | [User Interface](../../user-interface.md) |", shell)
        # One header each: the tie goes to the component listed first, User Interface before Widget Kit.
        kit = planned[self.root / (guides + "kit-topic.md")]
        self.assertIn("| Overview | [User Interface](../../user-interface.md) |", kit)
        self.write("engine/include/conjure/editor/kit/layout.h", "namespace conjure::editor::kit { struct rect {}; }\n")
        self.write(guides + "kit-topic.md", "# Kit topic\n\nUses `conjure/editor/kit/widget.h`, "
                   "`conjure/editor/kit/layout.h`, and `conjure/editor/ui/editor_workspace.h`.\n")
        planned, _ = regenerate_docs.plan(self.root)
        kit = planned[self.root / (guides + "kit-topic.md")]
        self.assertIn("| Overview | [Widget Kit](../../widget-kit.md) |", kit)

    def test_editor_guides_have_their_group_in_the_editor_section(self):
        guides = "docs/handbook/editor/editor/guides/"
        self.write(guides + "index.md", "# Editor guides\n\nPurpose.\n")
        self.write(guides + "shell-topic.md", "# Shell topic\n\nUses `conjure/editor/ui/editor_workspace.h`.\n")
        self.write(guides + "moved.md", "---\nredirect_to: shell-topic.md\n---\n\n# Moved\n")
        group = {"C++ guides": ["handbook/editor/editor/guides/index.md",
                                {"Shell topic": "handbook/editor/editor/guides/shell-topic.md"}]}
        # The editor's section gets the group right after its Architecture page, not inside a component.
        section = docs_engineering.editor_navigation((self.root / "mkdocs.yml").read_text(encoding="utf-8"),
                                                     docs_model.SourceIndex(self.root))
        editor = nav_tree(section)[2]["Learn the Source"][3]["Editor"]
        self.assertEqual(editor[:3], ["handbook/editor.md", {"Architecture": "handbook/editor/editor.md"}, group])
        planned, _ = regenerate_docs.plan(self.root)
        editor = nav_tree(planned[self.root / "mkdocs.yml"])[2]["Learn the Source"][2]["Editor"]
        self.assertEqual(editor[0], "handbook/editor.md")
        self.assertEqual([item for item in editor if isinstance(item, dict) and "C++ guides" in item], [group])
        self.assertEqual(str(editor).count("C++ guides"), 1)
        shell = planned[self.root / (guides + "shell-topic.md")]
        self.assertTrue(shell.startswith("[Editor](../../../editor.md) → [Editor Architecture](../../editor.md) → "
                                         "[Editor guides](index.md)\n\n# Shell topic\n<!-- doc-template:guide -->\n"),
                        shell[:200])
        index = planned[self.root / (guides + "index.md")]
        self.assertTrue(index.startswith("[Editor](../../../editor.md) → [Editor Architecture](../../editor.md)\n\n"
                                         "# Editor guides\n<!-- doc-template:guide-index -->\n"), index[:200])
        for path, text in planned.items():
            self.write(path.relative_to(self.root).as_posix(), text)
        self.assertEqual(planned, regenerate_docs.plan(self.root)[0])

    def test_new_editor_headers_require_deliberate_component_ownership(self):
        path = self.write("engine/include/conjure/editor/new_service.h", "struct service {};\n")
        with self.assertRaisesRegex(ValueError, "Assign the editor header"):
            docs_model.SourceIndex(self.root).model(path)

    def test_component_and_header_drafts_use_the_component_hierarchy(self):
        args = argparse.Namespace(kind="component", path="docs/handbook/editor/protocol.md", scope="editor",
                                  component="protocol", module="", header="", title="", symbol="")
        with patch.object(create_doc, "ROOT", self.root):
            path = create_doc.create_page(args)
            self.assertIn("kind: component", path.read_text(encoding="utf-8"))
            with self.assertRaises(FileExistsError):
                create_doc.create_page(args)
            args.kind = "header"
            args.path = "docs/handbook/editor/editor/protocol/access-token.md"
            args.module = "editor"
            args.header = "protocol/access_token.h"
            path = create_doc.create_page(args)
            self.assertIn("[Protocol](../../protocol.md)", path.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
