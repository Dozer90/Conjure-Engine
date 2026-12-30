#!/usr/bin/env python3
"""Self-test for the table parser and the C# type mapping of tools/generate_native_api.py.

Feeds small native_api.inl texts to parse_entries() and C types to cs_type() and asserts that every entry is
read, commented entries are ignored (also when one comment kind holds the other's marker), an entry the generator
cannot read fails the run instead of vanishing from the table, 'const' is dropped only as a word, and an entry of a
core group appended after the bindings marker is a bindings entry (the real table holds entity_get_tag_text
after the marker).
Feeds small native_api.h texts to parse_records() and asserts that every conjure_* struct and enumeration is read as
normalised lines (padding members included, default member initialisers and comments left out), that a member,
enumerator, alignment or managed-callback change changes the layout hash while a cosmetic one does not (sweep F445),
and that a record the generator cannot read (a nested definition, a union, a missing ';') fails the run.
Builds the UI SDK's mirror (ui_mirrored_entries) from small tables and asserts the order and table indices, that a
ui group split by another entry or a table without a mirrored entry fails the run, and that the mirror's layout
hash changes with an entry's index or signature.
Runs as the CTest entry `native_api.generator_tool`; no third-party test framework is needed.
"""

from __future__ import annotations

import importlib.util
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
GENERATOR = HERE.parent / "generate_native_api.py"

PREAMBLE = (
    "// Generated table; the bindings marker below splits core and bindings entries.\n"
    "#ifndef CONJURE_NATIVE_FN\n"
    "#error define CONJURE_NATIVE_FN(group, name, return, (arguments)) before including this file\n"
    "#endif\n"
)
MARKER = "// --- bindings (R26) ---\n"


def load_generator():
    specification = importlib.util.spec_from_file_location("generate_native_api", GENERATOR)
    module = importlib.util.module_from_spec(specification)
    assert specification.loader is not None
    specification.loader.exec_module(module)
    return module


def table(core: str, bindings: str = "") -> str:
    return PREAMBLE + core + MARKER + bindings


def pointer_return_parsed(generator) -> None:
    entries, core_count = generator.parse_entries(table(
        "CONJURE_NATIVE_FN(core, log, void, (uint32_t level, const char *text))\n",
        "CONJURE_NATIVE_FN(asset, name_of, const char *, (uint64_t id))\n"))
    assert [item.c_name for item in entries] == ["core_log", "asset_name_of"], [item.c_name for item in entries]
    assert core_count == 1, core_count
    assert entries[1].returns == "const char *", entries[1].returns
    assert generator.cs_type(entries[1].returns) == "byte*", generator.cs_type(entries[1].returns)


def block_commented_entry_ignored(generator) -> None:
    entries, core_count = generator.parse_entries(table(
        "CONJURE_NATIVE_FN(core, log, void, (uint32_t level))\n"
        "/* CONJURE_NATIVE_FN(core, retired, void, (void))\n"
        "   CONJURE_NATIVE_FN(core, retired_too, int32_t, (void)) */\n"
        "// CONJURE_NATIVE_FN(core, commented, void, (void))\n",
        "CONJURE_NATIVE_FN(asset, count, uint32_t, (void))\n"))
    assert [item.c_name for item in entries] == ["core_log", "asset_count"], [item.c_name for item in entries]
    assert core_count == 1, core_count


def slashes_inside_block_comment(generator) -> None:
    # A '//' that ends the first block comment's line must not hide its '*/' and swallow the entry after it.
    entries, _ = generator.parse_entries(table(
        "/* see https://example.invalid */\n"
        "CONJURE_NATIVE_FN(core, kept, void, (void))\n"
        "/* other */\n"))
    assert [item.c_name for item in entries] == ["core_kept"], [item.c_name for item in entries]
    # A '//' on a block comment's closing line must not leave the commented-out entry live.
    entries, _ = generator.parse_entries(table(
        "/* see https://example.invalid */\n"
        "CONJURE_NATIVE_FN(core, kept, void, (void))\n"
        "/* retired:\n"
        "   CONJURE_NATIVE_FN(core, old, void, (void)) // gone */\n"))
    names = [item.c_name for item in entries]
    assert "core_kept" in names and "core_old" not in names, names
    # A '/*' inside a line comment must not open a block comment that swallows the entries after it.
    entries, _ = generator.parse_entries(table(
        "// see /* below\n"
        "CONJURE_NATIVE_FN(core, kept, void, (void))\n"
        "/* other */\n"))
    assert [item.c_name for item in entries] == ["core_kept"], [item.c_name for item in entries]


def unparseable_entry_fails(generator) -> None:
    try:
        generator.parse_entries(table(
            "CONJURE_NATIVE_FN(core, log, void, (uint32_t level))\n"
            "CONJURE_NATIVE_FN(core, frame_index, std::uint32_t, (void))\n"))
    except SystemExit as failure:
        assert "2 CONJURE_NATIVE_FN invocations but 1 parsed" in str(failure.code), failure.code
        return
    raise AssertionError("an entry with a std::uint32_t return was dropped without an error")


def core_group_entry_after_marker_is_bindings(generator) -> None:
    # entity has core entries before the marker and bindings entries after it; an entry appended at the end of
    # the table (entity_get_tag_text) is a bindings entry with the next index, whatever its group.
    entries, core_count = generator.parse_entries(table(
        "CONJURE_NATIVE_FN(entity, get_name, int32_t, (uint64_t entity, char *utf8, int32_t capacity))\n",
        "CONJURE_NATIVE_FN(entity, get_tag, uint64_t, (uint64_t entity))\n"
        "CONJURE_NATIVE_FN(modules, name, int32_t, (int32_t index, char *utf8, int32_t capacity))\n"
        "CONJURE_NATIVE_FN(entity, get_tag_text, int32_t, (uint64_t entity, char *utf8, int32_t capacity))\n"))
    names = [item.c_name for item in entries]
    assert names == ["entity_get_name", "entity_get_tag", "modules_name", "entity_get_tag_text"], names
    assert core_count == 1, core_count
    assert entries[3].index == 3, entries[3].index
    expected = "entity_get_tag_text int32_t (uint64_t entity, char *utf8, int32_t capacity)\n"
    assert entries[3].hashed_line == expected, entries[3].hashed_line


def real_table_holds_tag_text_after_marker(generator) -> None:
    inl_text = generator.DEFAULT_INL.read_text(encoding="utf-8")
    entries, core_count = generator.parse_entries(inl_text)
    # Version 2 appended entity_get_tag_text; version 3 appended entity_spawn, the four camera entries,
    # render_resolve_settings and the three rendering entries after it; version 5 appended time_set_scale and
    # version 6 the eighteen entries of the ui group; version 7 appended the save folder, quitting and the window.
    # Seven Mesh Renderer entries follow the window, then the menus, the asset fields of a script, physics, sound,
    # kept objects, Sprite Animation, the Particle Emitter, lines and trails, tracked
    # scene loads, the drawn camera ray, the shown sprite frame and the jump.
    names = [item.c_name for item in entries]
    window_end = names.index("window_set_fullscreen") + 1
    assert names[window_end:] == [
        "render_mesh_exists", "render_mesh_get_asset", "render_mesh_set_asset", "render_mesh_get_shadow",
        "render_mesh_set_shadow", "render_mesh_get_colour", "render_mesh_set_colour", "ui_present",
        "asset_update_script_refs", "physics_drop_through", "physics_ignore_collision", "physics_sleep",
        "physics_shape_cast_all", "audio_fade_to", "audio_set_group_paused", "scene_keep",
        "sprite_animation_play", "sprite_animation_stop", "sprite_animation_is_playing", "render_particles_emit",
        "render_line_set_points", "render_trail_clear", "scene_request_tracked", "scene_load_result",
        "camera_drawn_ray", "sprite_animation_read_frame", "physics_character_try_jump"
    ], names[window_end:]
    entries = entries[:window_end]
    tag_text = entries[-36]
    assert tag_text.c_name == "entity_get_tag_text", tag_text.c_name
    assert tag_text.index >= core_count, (tag_text.index, core_count)
    assert tag_text.signature == "int32_t (uint64_t entity, char *utf8, int32_t capacity)", tag_text.signature
    parameters = [generator.cs_type(kind) for kind, _ in tag_text.parameters()]
    assert parameters == ["ulong", "byte*", "int"], parameters
    assert entries[-30].c_name == "render_resolve_settings", entries[-30].c_name
    assert entries[-27].c_name == "rendering_supported_msaa_sample_counts", entries[-27].c_name
    assert entries[-26].c_name == "time_set_scale", entries[-26].c_name
    assert entries[-25].c_name == "ui_is_alive", entries[-25].c_name
    assert entries[-8].c_name == "ui_show_screen", entries[-8].c_name
    assert [item.group for item in entries[-25:-7]] == ["ui"] * 18, [item.group for item in entries[-25:-7]]
    assert [item.c_name for item in entries[-7:]] == [
        "save_get_directory", "application_quit", "window_get_state", "window_get_title", "window_set_title",
        "window_set_size", "window_set_fullscreen"
    ], [item.c_name for item in entries[-7:]]


def ui_mirror_hides_records_conjure_ui_cannot_see(generator) -> None:
    # Conjure.Ui sees System.Numerics but not Conjure.Managed's records: a vector stays, any other record pointer is
    # a void pointer of the same unmanaged signature.
    assert generator.ui_cs_type("const conjure_vec4 *") == "Vector4*", generator.ui_cs_type("const conjure_vec4 *")
    assert generator.ui_cs_type("conjure_uuid *") == "void*", generator.ui_cs_type("conjure_uuid *")
    assert generator.ui_cs_type("const char *") == "byte*", generator.ui_cs_type("const char *")
    assert generator.ui_cs_type("uint64_t") == "ulong", generator.ui_cs_type("uint64_t")
    # A record Conjure.Ui cannot see has no spelling there by value: the generator refuses it.
    try:
        generator.ui_cs_type("conjure_uuid")
    except SystemExit as failure:
        assert "by value" in str(failure.code), failure.code
    else:
        raise AssertionError("a record passed by value to the UI mirror was accepted")
    entries, _ = generator.parse_entries(generator.DEFAULT_INL.read_text(encoding="utf-8"))
    mirrored = generator.ui_mirrored_entries(entries)
    text = generator.generate_ui_cs(mirrored, generator.ui_layout_hash(mirrored))
    assert "using System.Numerics;" in text, text
    assert "delegate* unmanaged<ulong, ulong, int, void*, int> UiGetAsset;" in text, text
    assert "UuidData" not in text, text


def const_removed_as_word(generator) -> None:
    cases = {
        "conjure_constraint_desc *": "ConstraintDesc*",
        "const conjure_constant_buffer *": "ConstantBuffer*",
        "const char *": "byte*",
        "const conjure_vec3*": "Vector3*",
        "uint32_t": "uint",
    }
    for c_type, expected in cases.items():
        mapped = generator.cs_type(c_type)
        assert mapped == expected, f"cs_type({c_type!r}) == {mapped!r}, expected {expected!r}"


def anti_aliasing_record_is_the_settings_struct(generator) -> None:
    # Anti-aliasing design 2.5: one C# struct serves conjure_anti_aliasing and the render_settings component's group,
    # so the entries take Conjure.AntiAliasingSettings, not an interop record of their own.
    for c_type in ("conjure_anti_aliasing *", "const conjure_anti_aliasing *"):
        mapped = generator.cs_type(c_type)
        assert mapped == "Conjure.AntiAliasingSettings*", f"cs_type({c_type!r}) == {mapped!r}"


RECORD_HEADER = (
    "#pragma once\n"
    "// struct conjure_commented { int x; };\n"
    "#define CONJURE_NATIVE_API_VERSION 2\n"
    "struct conjure_vec3 {\n"
    "    float x;\n"
    "    float  y ;   // a comment\n"
    "    float z;\n"
    "};\n"
    "struct alignas(64) conjure_frame_block {\n"
    "    double time_seconds;\n"
    "    uint8_t padding[8];         /* explicit tail padding */\n"
    "};\n"
    "struct conjure_asset_info {\n"
    "    uint8_t state;\n"
    "    uint8_t pad[3];\n"
    "    const char*name;\n"
    "};\n"
    "enum class conjure_cast_shape : uint8_t {\n"
    "    SPHERE,\n"
    "    BOX = 4,\n"
    "    CAPSULE\n"
    "};\n"
    "struct conjure_native_api {\n"
    "    uint32_t size = 0;\n"
    "    const conjure_frame_block *frame = nullptr;\n"
    "#define CONJURE_NATIVE_FN(group, name, ret, args) ret (*group##_##name) args = nullptr;\n"
    "#include CONJURE_NATIVE_API_TABLE\n"
    "#undef CONJURE_NATIVE_FN\n"
    "};\n"
    "struct conjure_managed_api {\n"
    "    uint64_t layout_hash = 0;\n"
    "    int32_t (*run_phase)(uint8_t phase, float deltaTime) = nullptr;\n"
    "    int32_t ( * shutdown )( void ) = nullptr;\n"
    "};\n"
    "namespace conjure::scripting {\n"
    "    struct native_entry_descriptor {\n"
    "        int index = 0;\n"
    "    };\n"
    "    enum class script_phase : uint8_t {\n"
    "        UPDATE\n"
    "    };\n"
    "}\n"
)


def record_lines(records) -> list[str]:
    return [line for item in records for line in item.hashed_lines]


def records_parsed(generator) -> None:
    records = generator.parse_records(RECORD_HEADER)
    names = [item.name for item in records]
    expected_names = [
        "conjure_vec3", "conjure_frame_block", "conjure_asset_info", "conjure_cast_shape", "conjure_native_api",
        "conjure_managed_api",
    ]
    assert names == expected_names, names
    expected = [
        "struct conjure_vec3 {", "float x;", "float y;", "float z;", "};",
        "struct alignas(64) conjure_frame_block {", "double time_seconds;", "uint8_t padding[8];", "};",
        "struct conjure_asset_info {", "uint8_t state;", "uint8_t pad[3];", "const char *name;", "};",
        "enum class conjure_cast_shape : uint8_t {", "SPHERE,", "BOX = 4,", "CAPSULE,", "};",
        "struct conjure_native_api {", "uint32_t size;", "const conjure_frame_block *frame;", "};",
        "struct conjure_managed_api {", "uint64_t layout_hash;",
        "int32_t (*run_phase)(uint8_t phase, float deltaTime);",
        "int32_t (*shutdown)(void);", "};",
    ]
    lines = record_lines(records)
    assert lines == expected, lines


def regression_f445_hash_covers_records(generator) -> None:
    entries, _ = generator.parse_entries(table("CONJURE_NATIVE_FN(core, log, void, (uint32_t level))\n"))
    records = generator.parse_records(RECORD_HEADER)
    baseline = generator.layout_hash(entries, records)
    assert baseline != generator.layout_hash(entries, []), "the records are not part of the hash"
    changes = {
        "a managed callback signature": ("float deltaTime", "double deltaTime"),
        "two members of the same size swapped": ("    float x;\n    float  y ;", "    float  y ;\n    float x;"),
        "a padding member resized": ("uint8_t pad[3];", "uint8_t pad[7];"),
        "an enumerator value": ("BOX = 4,", "BOX = 5,"),
        "an alignment": ("alignas(64)", "alignas(32)"),
        "a managed callback added": (
            "    int32_t ( * shutdown )", "    int32_t (*reload)(void);\n    int32_t ( * shutdown )"
        ),
        "a native table header member": ("    uint32_t size = 0;", "    uint64_t size = 0;"),
    }
    for title, (before, after) in changes.items():
        assert before in RECORD_HEADER, title
        changed = generator.parse_records(RECORD_HEADER.replace(before, after, 1))
        assert generator.layout_hash(entries, changed) != baseline, f"{title} keeps the hash"
    unchanged = {
        "a default member initialiser": ("uint32_t size = 0;", "uint32_t size = {};"),
        "a comment": ("// a comment", "// another comment"),
        "whitespace": ("    float x;", "  float   x ;"),
        "a struct outside the ABI": ("int index = 0;", "long index = 0;"),
        "a trailing comma after the last enumerator": ("    CAPSULE\n", "    CAPSULE,\n"),
    }
    for title, (before, after) in unchanged.items():
        assert before in RECORD_HEADER, title
        changed = generator.parse_records(RECORD_HEADER.replace(before, after, 1))
        assert generator.layout_hash(entries, changed) == baseline, f"{title} changes the hash"


def unreadable_record_fails(generator) -> None:
    cases = {
        "a nested definition": ("struct conjure_vec3 {\n", "struct conjure_vec3 {\n    struct { int a; } inner;\n",
                                "nested definition"),
        "a union": ("struct conjure_vec3 {", "union conjure_vec3 {", "union conjure_vec3"),
        "a member without ';'": ("    float z;\n};\nstruct alignas", "    float z\n};\nstruct alignas", "no ';'"),
        "an anonymous struct": ("namespace conjure::scripting {\n",
                                "namespace conjure::scripting {\n    struct { int a; } anonymous;\n", "anonymous"),
        "no managed table": ("struct conjure_managed_api {", "struct conjure_managed_api_gone {",
                             "no definition of conjure_managed_api"),
        "a record defined twice": ("struct conjure_asset_info {", "struct conjure_vec3 {", "conjure_vec3 twice"),
        "an empty enumerator": ("    SPHERE,\n", "    SPHERE,,\n", "empty enumerator"),
    }
    for title, (before, after, message) in cases.items():
        assert before in RECORD_HEADER, title
        try:
            generator.parse_records(RECORD_HEADER.replace(before, after, 1))
        except SystemExit as failure:
            assert message in str(failure.code), f"{title}: {failure.code}"
            continue
        raise AssertionError(f"{title} was read without an error")


def real_header_records(generator) -> None:
    header_text = generator.DEFAULT_HEADER.read_text(encoding="utf-8")
    records = generator.parse_records(header_text)
    # Every conjure_* struct or enum definition line of the real header is a hashed record.
    definitions = generator.re.findall(
        r"^(?:struct|enum class)\s+(?:alignas\(\d+\)\s+)?(conjure_\w+)\b[^;\n]*\{", header_text, generator.re.MULTILINE)
    names = [item.name for item in records]
    assert names == definitions, (names, definitions)
    by_name = {item.name: item for item in records}
    managed = by_name["conjure_managed_api"].members
    assert managed[3] == "int32_t (*load_game_assembly)(const char *utf8Path, int32_t length);", managed
    assert managed[-5] == "int32_t (*shutdown)(void);", managed
    assert managed[-4] == "int32_t (*sample_memory)(conjure_managed_memory *out);", managed
    assert managed[-3] == "int32_t (*set_active)(const int32_t *slots, int32_t count, int32_t active);", managed
    # Version 6 appended the UI event delivery; a multi-line declaration is one normalised line.
    assert managed[-2] == (
        "int32_t (*dispatch_ui_events)(conjure_ui_event_record *records, int32_t count, const uint8_t *payload, "
        "int32_t payloadSize);"
    ), managed
    # Version 7 appended what the game tells its scripts, such as that its window closes.
    assert managed[-1] == "int32_t (*game_event)(uint8_t event);", managed
    assert by_name["conjure_query_flags"].members == [
        "NONE = 0,", "INCLUDE_TRIGGERS = 1 << 0,", "EXCLUDE_STATIC = 1 << 1,"
    ], by_name["conjure_query_flags"].members
    assert by_name["conjure_native_api"].members == [
        "uint32_t size;", "uint32_t version;", "uint64_t layout_hash;", "const conjure_frame_block *frame;"
    ], by_name["conjure_native_api"].members
    assert "uint8_t pad[3];" in by_name["conjure_shape_query"].members, by_name["conjure_shape_query"].members
    assert generator.parse_version(header_text) >= 2, generator.parse_version(header_text)


def ui_table(ui: str, after: str = "") -> str:
    return table(
        "CONJURE_NATIVE_FN(log, write, void, (uint8_t level, const char *text, int32_t length))\n",
        "CONJURE_NATIVE_FN(diagnostics, last_error, int32_t, (int32_t *code, char *buffer, int32_t size))\n"
        "CONJURE_NATIVE_FN(time, set_scale, void, (float scale))\n" + ui + after)


def ui_mirror_without_group(generator) -> None:
    entries, _ = generator.parse_entries(ui_table(""))
    mirrored = generator.ui_mirrored_entries(entries)
    assert [(item.c_name, item.index) for item in mirrored] == [("log_write", 0), ("diagnostics_last_error", 1)], \
        [(item.c_name, item.index) for item in mirrored]


def ui_mirror_appends_the_group(generator) -> None:
    entries, _ = generator.parse_entries(ui_table(
        "CONJURE_NATIVE_FN(ui, is_alive, int32_t, (uint64_t instance))\n"
        "CONJURE_NATIVE_FN(ui, show_screen, int32_t, (uint64_t instance))\n"))
    mirrored = generator.ui_mirrored_entries(entries)
    assert [(item.c_name, item.index) for item in mirrored] == [
        ("log_write", 0), ("diagnostics_last_error", 1), ("ui_is_alive", 3), ("ui_show_screen", 4)
    ], [(item.c_name, item.index) for item in mirrored]
    text = generator.generate_ui_cs(mirrored, generator.ui_layout_hash(mirrored))
    assert "TableIndices => new ushort[] { 0, 1, 3, 4 };" in text, text
    assert "delegate* unmanaged<ulong, int> UiShowScreen;" in text, text


def ui_mirror_takes_a_later_entry(generator) -> None:
    # Entries are only appended within a version, so a later ui entry stands behind those of other groups.
    entries, _ = generator.parse_entries(ui_table(
        "CONJURE_NATIVE_FN(ui, is_alive, int32_t, (uint64_t instance))\n"
        "CONJURE_NATIVE_FN(time, get_scale, float, (void))\n"
        "CONJURE_NATIVE_FN(ui, present, int32_t, (uint64_t instance, int32_t operation))\n"))
    mirrored = generator.ui_mirrored_entries(entries)
    assert [(item.c_name, item.index) for item in mirrored] == [
        ("log_write", 0), ("diagnostics_last_error", 1), ("ui_is_alive", 3), ("ui_present", 5)
    ], [(item.c_name, item.index) for item in mirrored]
    text = generator.generate_ui_cs(mirrored, generator.ui_layout_hash(mirrored))
    assert "TableIndices => new ushort[] { 0, 1, 3, 5 };" in text, text
    assert "GetScale" not in text, text


def ui_mirror_refuses_a_missing_entry(generator) -> None:
    no_log, _ = generator.parse_entries(table(
        "CONJURE_NATIVE_FN(core, ping, void, (void))\n",
        "CONJURE_NATIVE_FN(diagnostics, last_error, int32_t, (int32_t *code, char *buffer, int32_t size))\n"))
    try:
        generator.ui_mirrored_entries(no_log)
    except SystemExit as stop:
        assert "log_write" in str(stop), stop
    else:
        raise AssertionError("a table without log_write was accepted")


def ui_layout_hash_covers_index_and_signature(generator) -> None:
    def hash_of(text: str) -> int:
        entries, _ = generator.parse_entries(text)
        return generator.ui_layout_hash(generator.ui_mirrored_entries(entries))

    group = "CONJURE_NATIVE_FN(ui, is_alive, int32_t, (uint64_t instance))\n"
    base = hash_of(ui_table(group))
    moved = hash_of(ui_table("CONJURE_NATIVE_FN(time, get_scale, float, (void))\n" + group))
    retyped = hash_of(ui_table("CONJURE_NATIVE_FN(ui, is_alive, int32_t, (uint32_t instance))\n"))
    spaced = hash_of(ui_table("CONJURE_NATIVE_FN(ui, is_alive, int32_t, ( uint64_t  instance ))\n"))
    assert len({base, moved, retyped}) == 3, (base, moved, retyped)
    assert spaced == base, (spaced, base)


def status_comment_is_its_summary(generator) -> None:
    statuses = generator.parse_statuses(
        "CONJURE_BINDINGS_STATUS(NONE)  /* success */ \\\n"
        "// CONJURE_BINDINGS_STATUS(COMMENTED_OUT) /* never read */\n"
        "CONJURE_BINDINGS_STATUS(NOT_FOUND) /*  no path   or name matches */ \\\n"
        "CONJURE_BINDINGS_STATUS(INTERNAL)\n")
    assert statuses == [("NONE", "success"), ("NOT_FOUND", "no path or name matches"), ("INTERNAL", "")], statuses
    text = generator.generate_status_cs(statuses)
    assert "    /// <summary>\n    /// Success.\n    /// </summary>\n    None = 0,\n" in text, text
    expected = ("    None = 0,\n\n    /// <summary>\n    /// No path or name matches.\n    /// </summary>\n"
                "    NotFound = 1,\n")
    assert expected in text, text
    assert "    NotFound = 1,\n    Internal = 2,\n" in text, text


def main() -> int:
    generator = load_generator()
    cases = [
        ("generate_native_api - a pointer return entry is parsed", pointer_return_parsed),
        ("generate_native_api - a block-commented entry is ignored", block_commented_entry_ignored),
        (
            "generate_native_api - a comment marker inside the other comment kind neither ends nor extends it",
            slashes_inside_block_comment,
        ),
        ("generate_native_api - an unparseable entry fails instead of being dropped", unparseable_entry_fails),
        ("generate_native_api - const is removed only as a word", const_removed_as_word),
        (
            "regression - code sweep W3-AA-L8 generate_native_api - conjure_anti_aliasing maps to AntiAliasingSettings",
            anti_aliasing_record_is_the_settings_struct,
        ),
        (
            "generate_native_api - a core group's entry after the marker is a bindings entry",
            core_group_entry_after_marker_is_bindings,
        ),
        (
            "generate_native_api - the real table holds entity_get_tag_text after the marker",
            real_table_holds_tag_text_after_marker,
        ),
        ("generate_native_api - records, enumerations and table members are read as normalised lines", records_parsed),
        (
            "regression - code sweep F445 generate_native_api - a record or managed-table change changes the hash",
            regression_f445_hash_covers_records,
        ),
        ("generate_native_api - a record the generator cannot read fails the run", unreadable_record_fails),
        ("generate_native_api - every conjure_* definition of the real header is hashed", real_header_records),
        ("generate_native_api - the UI mirror holds log_write and diagnostics_last_error with no ui group",
         ui_mirror_without_group),
        ("generate_native_api - the UI mirror appends the ui group with its table indices",
         ui_mirror_appends_the_group),
        ("generate_native_api - a ui entry appended after other groups joins the UI mirror with its own index",
         ui_mirror_takes_a_later_entry),
        ("generate_native_api - a missing mirrored entry fails the run", ui_mirror_refuses_a_missing_entry),
        ("generate_native_api - the UI layout hash changes with an entry's index or signature, not its spacing",
         ui_layout_hash_covers_index_and_signature),
        ("generate_native_api - the UI mirror keeps vectors and passes other records as void pointers",
         ui_mirror_hides_records_conjure_ui_cannot_see),
        ("generate_native_api - a status's block comment becomes its summary, and a status without one has none",
         status_comment_is_its_summary),
    ]
    failures: list[str] = []
    for title, case in cases:
        try:
            case(generator)
        except (Exception, SystemExit) as failure:
            failures.append(f"{title}: {type(failure).__name__}: {failure}")
            continue
        print(f"ok: {title}")

    if failures:
        print("\n".join(f"FAIL: {failure}" for failure in failures))
        return 1
    print(f"native_api.generator_tool: {len(cases)} case(s) passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
