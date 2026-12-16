"""The C# API reference: pages rendered from a model, its navigation, the undocumented list and the comment
scans."""

import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import docs_csharp
import regenerate_docs


def ref(reference, text):
    return {"ref": reference, "text": text}


def member(identifier, kind, name, declaration, summary=None, access="public", **extra):
    entry = {"id": identifier, "kind": kind, "name": name, "access": access, "declaration": declaration}
    if summary is not None:
        entry["doc"] = {"summary": summary}
    entry.update(extra)
    return entry


VEC3 = ref("T:Conjure.Vec3", "Vec3")
CAMERA_MEMBERS = [
    member("M:Conjure.Camera.#ctor", "constructor", "Camera", ["public Camera()"], "A camera at the origin."),
    member("M:Conjure.Camera.#ctor(Conjure.Camera)", "constructor", "Camera", ["protected Camera(Camera other)"],
           "A copy of another camera.", access="protected"),
    member("P:Conjure.Camera.FieldOfView", "property", "FieldOfView", ["public float FieldOfView { get; set; }"],
           "Vertical field of view in degrees."),
    member("M:Conjure.Camera.Look(Conjure.Vec3)", "method", "Look", ["public void Look(", VEC3, " target)"],
           'Turns toward <paramref name="target"/>; <see langword="null"/> is not allowed.'
           "\n\n<code>camera.Look(target);</code>"),
    member("M:Conjure.Camera.Look(System.Single,System.Single)", "method", "Look",
           ["public void Look(float yaw, float pitch)"], "Turns to a yaw and a pitch."),
    member("M:Conjure.Camera.op_Equality(Conjure.Camera,Conjure.Camera)", "operator", "operator ==",
           ["public static bool operator ==(Camera left, Camera right)"], "True when both are the same camera.",
           static=True),
    member("M:Conjure.Camera.ToString", "method", "ToString", ["public override string ToString()"],
           overrides="M:System.Object.ToString"),
    member("M:Conjure.Camera.Secret", "method", "Secret", ["public void Secret()"]),
]

MODEL = {
    "schema_version": 1,
    "assembly": "Conjure.Managed",
    "namespaces": ["Conjure", "Conjure.Dod"],
    "types": [
        {"id": "T:Conjure.Camera", "namespace": "Conjure", "name": "Camera", "kind": "class",
         "declaration": ["public sealed class Camera"],
         "doc": {"summary": 'Renders the scene. Set <see cref="P:Conjure.Camera.FieldOfView"/> first; a Vec3 aims '
                            "it.\n\nSecond paragraph names the_snake_case value."},
         "nested_types": ["T:Conjure.Camera.Settings"], "members": CAMERA_MEMBERS},
        {"id": "T:Conjure.Camera.Settings", "namespace": "Conjure", "name": "Camera.Settings", "kind": "struct",
         "declaring_type": "T:Conjure.Camera", "declaration": ["public struct Settings"],
         "doc": {"summary": "What a camera starts with."}, "members": []},
        {"id": "T:Conjure.IShape", "namespace": "Conjure", "name": "IShape", "kind": "interface",
         "declaration": ["public interface IShape"], "doc": {"summary": "Anything with a shape."}, "members": []},
        {"id": "T:Conjure.Vec3", "namespace": "Conjure", "name": "Vec3", "kind": "struct",
         "declaration": ["public readonly struct Vec3 : ", ref("T:Conjure.IShape", "IShape"), ", ",
                         ref("T:System.IEquatable{Conjure.Vec3}", "IEquatable<Vec3>")],
         "interfaces": ["T:Conjure.IShape", "T:System.IEquatable`1"],
         "doc": {"summary": "Three floats."}, "members": []},
        {"id": "T:Conjure.Mode", "namespace": "Conjure", "name": "Mode", "kind": "enum",
         "declaration": ["public enum Mode : byte"], "doc": {"summary": "How a camera projects."},
         "members": [member("F:Conjure.Mode.Perspective", "enum_member", "Perspective", ["Perspective = 0"],
                            "Things shrink with distance.", value="0"),
                     member("F:Conjure.Mode.Orthographic", "enum_member", "Orthographic", ["Orthographic = 1"],
                            "Things keep their size.", value="1")]},
        {"id": "T:Conjure.TooltipAttribute", "namespace": "Conjure", "name": "TooltipAttribute", "kind": "class",
         "declaration": ["public sealed class TooltipAttribute : ", ref("T:System.Attribute", "Attribute")],
         "base": "T:System.Attribute", "doc": {"summary": "Text the Inspector shows over a field."}, "members": []},
        {"id": "T:Conjure.Dod.Query", "namespace": "Conjure.Dod", "name": "Query", "kind": "class",
         "declaration": ["public static class Query"], "doc": {"summary": "Walks entities chunk by chunk."},
         "members": []},
    ],
}

MKDOCS = ("site_name: Test\nnav:\n  - Home: index.md\n  - Create with Conjure:\n      - api/index.md\n"
          "      - Editor: api/editor.md\n  - Learn the Source:\n      - handbook/index.md\n")


class Fixture(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = pathlib.Path(temporary.name)
        self.write_model(MODEL)

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
        return path

    def write_model(self, data):
        self.write(docs_csharp.MODEL.as_posix(), json.dumps(data))

    def page(self, name):
        return self.root / docs_csharp.FOLDER / name


class RenderTests(Fixture):
    def test_plan_writes_the_home_namespace_and_type_pages(self):
        planned = docs_csharp.plan(self.root, {})
        pages = sorted(path.relative_to(self.root / docs_csharp.FOLDER).as_posix() for path in planned)
        self.assertEqual(pages, ["Conjure.Dod/Query.md", "Conjure.Dod/index.md", "Conjure/Camera.Settings.md",
                                 "Conjure/Camera.md", "Conjure/IShape.md", "Conjure/Mode.md",
                                 "Conjure/TooltipAttribute.md", "Conjure/Vec3.md", "Conjure/index.md", "index.md"])
        home = planned[self.page("index.md")]
        self.assertTrue(home.startswith("---\nkind: csharp-reference\n---\n"))
        self.assertIn("| [`Conjure`](Conjure/index.md) | 6 |", home)
        self.assertIn("| [`Conjure.Dod`](Conjure.Dod/index.md) | 1 |", home)
        namespace = planned[self.page("Conjure/index.md")]
        self.assertIn("## Classes", namespace)
        self.assertIn("## Enumerations", namespace)
        # The namespace tables show each summary's first sentence only.
        self.assertIn("| [`Camera`](Camera.md) | Renders the scene. |", namespace)

    def test_type_page_layout_anchors_and_links(self):
        camera = docs_csharp.plan(self.root, {})[self.page("Conjure/Camera.md")]
        self.assertTrue(camera.startswith("---\nkind: csharp-type\n---\n"))
        self.assertIn("[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → "
                      "[Conjure](index.md)", camera)
        self.assertIn("# Camera\n<!-- doc-template:csharp-type -->", camera)
        self.assertIn("| Type | Sealed class |", camera)
        self.assertIn("```csharp\npublic sealed class Camera\n```", camera)
        # A cref to a member links its row; the next paragraph is a paragraph of its own.
        self.assertIn('<a href="Camera.html#property-fieldofview">Camera.FieldOfView</a>', camera)
        self.assertIn("</p><p>Second paragraph names <code>the_snake_case</code> value.</p>", camera)
        # Tables leave "public" out of each signature and keep any other access.
        self.assertIn("<thead><tr><th>Signature</th><th>Description</th></tr></thead>", camera)
        self.assertIn('<tr id="property-fieldofview"><td><code class="signature"><span class="k">float</span> '
                      "FieldOfView", camera)
        self.assertIn('<tr id="constructor-camera-1"><td><code class="signature">Camera()</code>', camera)
        self.assertIn('<tr id="constructor-camera-2"><td><code class="signature"><span class="k">protected</span> '
                      "Camera(Camera other)", camera)
        # Overloads share one heading; each declaration has an anchor of its own.
        self.assertEqual(camera.count("#### `Look` {#function-look}"), 1)
        self.assertIn('<div class="function-declaration" id="function-look-1">', camera)
        self.assertIn('<div class="function-declaration" id="function-look-2">', camera)
        self.assertIn("#### `operator ==` {#operator-3d-3d}", camera)
        self.assertIn('<a href="Vec3.html">Vec3</a>', camera)
        self.assertIn("<code>target</code>", camera)
        self.assertIn('<pre><code class="language-csharp">camera.Look(target);</code></pre>', camera)
        # An override without a comment of its own points at what it overrides, on Microsoft Learn.
        self.assertIn('Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">'
                      "Object.ToString()</a></code>", camera)
        self.assertIn("## Nested Types", camera)
        self.assertIn("| [`Camera.Settings`](Camera.Settings.md) | What a camera starts with. |", camera)

    def test_a_type_from_another_assembly_names_it(self):
        data = json.loads(json.dumps(MODEL))
        data["types"][2]["assembly"] = "Conjure.Ui"
        self.write_model(data)
        planned = docs_csharp.plan(self.root, {})
        self.assertIn("| Assembly | `Conjure.Ui` |", planned[self.page("Conjure/IShape.md")])
        self.assertIn("| Assembly | `Conjure.Managed` |", planned[self.page("Conjure/Camera.md")])
        # A namespace names every assembly its types come from; one held by a single assembly names that one.
        self.assertIn("| Assembly | `Conjure.Managed`, `Conjure.Ui` |", planned[self.page("Conjure/index.md")])
        self.assertIn("| Assembly | `Conjure.Managed` |", planned[self.page("Conjure.Dod/index.md")])

    def test_nested_enum_and_interface_pages(self):
        planned = docs_csharp.plan(self.root, {})
        settings = planned[self.page("Conjure/Camera.Settings.md")]
        self.assertIn("→ [Conjure](index.md) → [Camera](Camera.md)", settings)
        # Markdown links name the .md page (MkDocs checks them); raw HTML links name the .html page.
        self.assertIn("| Declared in | [`Camera`](Camera.md) |", settings)
        mode = planned[self.page("Conjure/Mode.md")]
        self.assertIn("| Type | Enumeration |", mode)
        self.assertIn('<tr id="member-orthographic"><td><code>Orthographic</code></td><td><code>1</code>', mode)
        shape = planned[self.page("Conjure/IShape.md")]
        self.assertIn("## Implemented By", shape)
        self.assertIn('<code><a href="Vec3.html">Vec3</a></code>', shape)
        vec3 = planned[self.page("Conjure/Vec3.md")]
        self.assertIn("| Type | Readonly struct |", vec3)
        self.assertIn("| Implements | [`IShape`](IShape.md), ", vec3)
        self.assertIn("[`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1)", vec3)

    def test_authored_regions_survive_regeneration(self):
        camera = self.page("Conjure/Camera.md")
        namespace = self.page("Conjure/index.md")
        originals = {camera: docs_csharp.content_region("notes", "Cameras render in the order you add them."),
                     namespace: docs_csharp.content_region("purpose", "Everything a script starts from.")}
        planned = docs_csharp.plan(self.root, originals)
        self.assertIn("Cameras render in the order you add them.", planned[camera])
        self.assertIn("Everything a script starts from.", planned[namespace])
        # The home page's table takes the namespace's authored purpose.
        self.assertIn("| 6 | Everything a script starts from. |", planned[self.page("index.md")])

    def test_prose_links_names_the_model_knows(self):
        model = docs_csharp.load(self.root)
        context = docs_csharp.Context(model, self.page("Conjure/Mode.md"), model.types["T:Conjure.Mode"])
        linked = docs_csharp.prose("Aim with a Vec3 and read Camera.FieldOfView; Orthographic keeps size.", context)
        self.assertIn('<code><a href="Vec3.html">Vec3</a></code>', linked)
        self.assertIn('<code><a href="Camera.html#property-fieldofview">Camera.FieldOfView</a></code>', linked)
        # A member of the page's own type links its row.
        self.assertIn('<code><a href="Mode.html#member-orthographic">Orthographic</a></code>', linked)
        # A capitalised word that starts a sentence stays prose; the same word later in a sentence links.
        self.assertEqual(docs_csharp.prose("Camera angles vary.", context), "Camera angles vary.")
        self.assertIn('<a href="Camera.html">Camera</a>', docs_csharp.prose("Each Camera renders.", context))
        self.assertEqual(docs_csharp.prose("Returns null or a <b>", context),
                         "Returns <code>null</code> or a &lt;b&gt;")
        self.assertIn("https://learn.microsoft.com/dotnet/api/system.invalidoperationexception",
                      docs_csharp.prose("It throws InvalidOperationException.", context))
        # An attribute is named as C# writes it, without its suffix.
        self.assertEqual(docs_csharp.prose("Mark it [Tooltip].", context),
                         'Mark it [<code><a href="TooltipAttribute.html">Tooltip</a></code>].')

    def test_prose_leaves_an_acronym_type_as_a_word(self):
        data = json.loads(json.dumps(MODEL))
        data["types"].append({"id": "T:Conjure.UI", "namespace": "Conjure", "name": "UI", "kind": "class",
                              "declaration": ["public static class UI"], "doc": {"summary": "The game's UI."},
                              "members": []})
        self.write_model(data)
        model = docs_csharp.load(self.root)
        context = docs_csharp.Context(model, self.page("Conjure/Mode.md"), model.types["T:Conjure.Mode"])
        # "UI" in a sentence is the abbreviation, not the type; quoted or backticked, it is the type.
        self.assertEqual(docs_csharp.prose("A screen of the game UI.", context), "A screen of the game UI.")
        self.assertIn('<code><a href="UI.html">UI</a></code>', docs_csharp.prose("Read `UI` first.", context))
        # Other capitalised type names still link mid-sentence.
        self.assertIn('<a href="Camera.html">Camera</a>', docs_csharp.prose("The game UI and Camera.", context))

    def test_a_malformed_comment_names_itself(self):
        model = docs_csharp.load(self.root)
        context = docs_csharp.Context(model, self.page("index.md"))
        with self.assertRaisesRegex(ValueError, "not well-formed XML"):
            docs_csharp.comment_html("<see cref='T:Conjure.Vec3'>", context)


class NavigationTests(Fixture):
    def test_the_reference_is_the_last_group_of_create_and_regenerates_in_place(self):
        once = docs_csharp.navigation(MKDOCS, self.root)
        create = once.index("  - Create with Conjure:")
        block = once.index("      # BEGIN GENERATED CSHARP NAV")
        self.assertLess(once.index("      - Editor: api/editor.md"), block)
        self.assertLess(block, once.index("  - Learn the Source:"))
        self.assertLess(create, block)
        self.assertIn('      - "C# API Reference":\n          - api/csharp/index.md\n'
                      '          - "Conjure":\n              - api/csharp/Conjure/index.md\n'
                      '              - "Camera": api/csharp/Conjure/Camera.md\n'
                      '              - "Camera.Settings": api/csharp/Conjure/Camera.Settings.md\n', once)
        self.assertEqual(docs_csharp.navigation(once, self.root), once)
        (self.root / docs_csharp.MODEL).unlink()
        self.assertEqual(docs_csharp.navigation(once, self.root), MKDOCS)

    def test_a_missing_create_tab_is_an_error(self):
        with self.assertRaisesRegex(ValueError, "Create with Conjure tab"):
            docs_csharp.navigation("nav:\n  - Home: index.md\n", self.root)


class UndocumentedTests(Fixture):
    def test_the_list_only_shrinks_and_names_new_gaps(self):
        baseline = self.write(docs_csharp.UNDOCUMENTED.as_posix(), "# header\nM:Conjure.Camera.Gone\n"
                              "M:Conjure.Camera.Secret\nT:Conjure.Vec3\n")
        planned = docs_csharp.plan(self.root, {})
        self.assertEqual(planned[baseline], docs_csharp.UNDOCUMENTED_HEADER + "M:Conjure.Camera.Secret\n")
        self.assertEqual(docs_csharp.problems(self.root), [])
        baseline.write_text("", encoding="utf-8")
        reported = docs_csharp.problems(self.root)
        self.assertEqual(len(reported), 1)
        self.assertIn("M:Conjure.Camera.Secret has no /// <summary>", reported[0])

    def test_no_list_file_is_written_unless_one_exists(self):
        planned = docs_csharp.plan(self.root, {})
        self.assertNotIn(self.root / docs_csharp.UNDOCUMENTED, planned)

    def test_a_missing_or_foreign_model_is_reported(self):
        self.write_model(dict(MODEL, schema_version=99))
        self.assertIn("schema_version 99", docs_csharp.problems(self.root)[0])
        (self.root / docs_csharp.MODEL).unlink()
        self.assertEqual(docs_csharp.problems(self.root), [])
        self.write("managed/Conjure.Managed/Api/Empty.cs", "namespace Conjure;\n")
        self.assertEqual(docs_csharp.problems(self.root),
                         ["docs/generated/csharp_api.json: missing; run python tools/docs.py csharp"])


class CommentScanTests(Fixture):
    def test_each_rule_flags_its_case_and_leaves_clean_comments_alone(self):
        self.write("managed/Conjure.Managed/Api/Camera.cs", "\n".join((
            "/// <summary>Renders the scene; see #42 for the history.</summary>",
            "/// Changed in 1a2b3c4d after review.",
            "/// The owner asked for this.",
            "/// Output lands in build/managed.",
            "/// Moved here by the docs lane.",
            "/// Found by code sweep F778.",
            "/// Returns 0xdeadbeef, a colour #ff00aa, a value of 1234567 and the C# keyword `default`.",
            "// A plain comment may say #42.",
            "/// &#42; is an asterisk; the scene builds the frame; rebuild/ is a folder.",
        )) + "\n")
        self.write("managed/Conjure.Managed/obj/Generated.cs", "/// see #7\n")
        found = docs_csharp.comment_findings(self.root)
        self.assertEqual(found, [("managed/Conjure.Managed/Api/Camera.cs", 1, "a ticket number"),
                                 ("managed/Conjure.Managed/Api/Camera.cs", 2, "a commit hash"),
                                 ("managed/Conjure.Managed/Api/Camera.cs", 3, "the owner"),
                                 ("managed/Conjure.Managed/Api/Camera.cs", 4, "a build/ path"),
                                 ("managed/Conjure.Managed/Api/Camera.cs", 5, "a work-lane label"),
                                 ("managed/Conjure.Managed/Api/Camera.cs", 6, "internal planning metadata")])
        self.assertTrue(all("C# SDK" in line for line in docs_csharp.problems(self.root)))


class LayoutScanTests(Fixture):
    def layout_model(self, *summaries):
        members = [member(f"F:Conjure.Probe.Field{index}", "field", f"Field{index}", [f"public int Field{index}"],
                          summary) for index, summary in enumerate(summaries)]
        self.write_model(dict(MODEL, types=MODEL["types"] + [
            {"id": "T:Conjure.Probe", "namespace": "Conjure", "name": "Probe", "kind": "struct",
             "declaration": ["public struct Probe"], "doc": {"summary": "A probe."}, "members": members}]))
        return docs_csharp.load(self.root)

    def test_each_layout_note_is_named_once_per_entry(self):
        (self.root / docs_csharp.ENGINE_MODULES / "scene").mkdir(parents=True)
        model = self.layout_model(
            "Mirror of physics.box_collider (44 bytes). Mirror of it again (8 bytes).",
            "A light's settings (the conjure.renderer.light_data struct, 68 bytes).",
            "The editor identity (<c>scene.guid</c>).",
            "The poses of two steps; mirror OF the native one.")
        self.assertEqual(docs_csharp.layout_findings(model, self.root), [
            ("F:Conjure.Probe.Field0", 'a "Mirror of" note'),
            ("F:Conjure.Probe.Field0", "a byte size in parentheses"),
            ("F:Conjure.Probe.Field1", "a byte size in parentheses"),
            ("F:Conjure.Probe.Field1", "a dotted engine name"),
            ("F:Conjure.Probe.Field2", "a dotted engine name"),
            ("F:Conjure.Probe.Field3", 'a "Mirror of" note')])

    def test_the_modules_come_from_the_engine_headers(self):
        model = self.layout_model("The editor identity (scene.guid).")
        self.assertEqual(docs_csharp.layout_findings(model, self.root), [])
        (self.root / docs_csharp.ENGINE_MODULES / "scene").mkdir(parents=True)
        self.assertEqual(docs_csharp.layout_findings(model, self.root),
                         [("F:Conjure.Probe.Field0", "a dotted engine name")])

    def test_api_values_limits_and_csharp_names_are_allowed(self):
        (self.root / docs_csharp.ENGINE_MODULES / "scene").mkdir(parents=True)
        model = self.layout_model(
            'Marks a struct as an engine component, by its registered name (for example "conjure.scene.guid").',
            "The asset type name, &quot;conjure.physics.collision_mesh&quot;.",
            "Text over 1024 UTF-8 bytes is cut; two uints, 4-byte aligned.",
            "Reads scene.Id from the scene; mirrored by a negative scale; see Conjure.Components.Name.",
            "Saved in project.json (the rendering.defaults key).")
        self.assertEqual(docs_csharp.layout_findings(model, self.root), [])

    def test_problems_name_the_entry_and_the_fix(self):
        self.layout_model("Mirror of the camera.")
        self.assertIn('docs/generated/csharp_api.json: F:Conjure.Probe.Field0: a "Mirror of" note in its /// comment; '
                      "game makers cannot use the engine's layout, so keep it in a // comment above the /// block",
                      docs_csharp.problems(self.root))


class RegenerationTests(Fixture):
    def setUp(self):
        super().setUp()
        for page, title in (("index", "Home"), ("api/index", "Create with Conjure"), ("api/editor", "Editor"),
                            ("handbook/index", "Learn the Source")):
            self.write("docs/" + page + ".md", "# " + title + "\n\nPurpose.\n")
        self.write("mkdocs.yml", MKDOCS)

    def test_regenerate_plans_the_reference_and_its_navigation(self):
        planned, _ = regenerate_docs.plan(self.root)
        self.assertIn(self.page("Conjure/Camera.md"), planned)
        self.assertIn("# BEGIN GENERATED CSHARP NAV", planned[self.root / "mkdocs.yml"])

    def test_a_page_whose_type_left_the_sdk_is_an_orphan(self):
        self.write("docs/api/csharp/Conjure/Gone.md", "---\nkind: csharp-type\n---\n\n# Gone\n")
        with self.assertRaisesRegex(ValueError, "docs/api/csharp/Conjure/Gone.md"):
            regenerate_docs.plan(self.root)


if __name__ == "__main__":
    unittest.main()
