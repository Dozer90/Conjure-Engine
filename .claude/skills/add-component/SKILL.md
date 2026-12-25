---
name: add-component
description: "Add an ECS component type to Conjure (a built-in module, an engine-adapted module such as renderer or audio, or a plugin): reflection, naming, registration, editor aliases, C# mirror and the required tests. Use when adding or changing a component struct."
---

# Add a component

A component is plain data that an entity carries. One struct needs five things: a reflection description
(fields, defaults, attributes), an ECS name, a registration call in the right place for its module, an entity in
the `feature_test` sample that carries it (engine and sample-plugin types), and tests.
Scripts and the editor pick the type up from those; a C# mirror is extra work only when scripts need the type.

## Steps

1. **Where it lives.** A plain struct in `namespace conjure::<module>`, declared in
   `engine/include/conjure/<module>/components.h` (physics keeps `character_controller` in its own header).
   Fields are camelCase without a prefix (R31), every field has an initialiser, and the struct stays
   trivially copyable where it can: such a type is TRIVIAL (memcpy relocation, hashed field by field), a
   non-trivial one gets lifecycle hooks and is hashed through its JSON text. No virtual functions; at most
   `MAX_COMPONENT_SIZE` (4096) bytes and 64-byte alignment (`conjure/ecs/component.h`). Add `CONJURE_API`
   only when the struct declares a member out of line (`scene::local_transform::from_transform`). The
   registered name is `conjure.<module>.<name>`; a plugin uses its own prefix (`com.studio.spinner`).

2. **Describe it** at global namespace scope, after the namespace closes, with the macros of
   `conjure/core/reflect/reflect.h` (the attribute struct is `field_attributes` in `field_info.h`):

   ```cpp
   CONJURE_REFLECT_STRUCT(conjure::<module>::<type>, "conjure.<module>.<name>",
       CONJURE_FIELD(speed, .min = 0.0, .max = 100.0, .tooltip = "Units per second"),
       CONJURE_FIELD(angle, .unit = conjure::core::reflect::field_unit::RADIANS),
       CONJURE_FIELD_READ_ONLY(contactCount),
       CONJURE_FIELD_HIDDEN(runtimeHandle));
   ```

   Attributes are designated initialisers in declaration order: `.min`, `.max`, `.step`, `.tooltip`,
   `.hidden`, `.readOnly`, `.category`, `.unit` (the unit an F32 or F64 field is stored in; `.min`, `.max`
   and `.step` are in it too). `CONJURE_FIELD_HIDDEN` and `CONJURE_FIELD_READ_ONLY` are
   shorthands for `.hidden = true` and `.readOnly = true`; both only change how the inspector draws the
   field (`reflection.components` reports them), which is still serialised, hashed and settable through
   `component.set`. An enum field needs `CONJURE_REFLECT_ENUM(type, "name", A, B)`
   (at most 64 enumerators per macro); a `_flags` type uses `CONJURE_REFLECT_FLAGS` and gets its operators
   from `CONJURE_ENUM_FLAGS`. A nested struct needs its own `CONJURE_REFLECT_STRUCT` first. Model the block
   on the end of `engine/include/conjure/scene/components.h`. Each `CONJURE_REFLECT_*` line takes the
   caller's semicolon.

3. **Name it for the ECS** with `CONJURE_COMPONENT(conjure::<module>::<type>, "conjure.<module>.<name>");`
   at global scope (`conjure/ecs/component.h`), using the same string as the reflection name. Nothing checks
   that the two agree, so copy it.

4. **Register it.** Ids are dense and handed out in registration order across the whole registry, and
   component masks (and with them the order `ecs::world_hash` visits archetypes and components in) are
   built from ids. Append the new call after the last existing one so no id earlier in that list moves.
   Types registered later still move up by one: `application::start_subsystems`
   (`engine/src/engine/application.cpp`) starts scene, audio, physics, renderer, scripting (C# types) and
   then modules (plugin types), so a new scene, audio, physics or renderer component shifts the ids of
   every type registered after it. Re-record, in the same change, any recorded `world_hash` value it
   alters, and say so in the commit body.
   - **scene and physics** (they depend on `ecs`): add `CONJURE_TRY(registry.register_component<type>(flags));`
     at the end of `register_components` in `engine/src/scene/register.cpp` or
     `engine/src/physics/physics_systems.cpp`. Scene also resolves the ids its systems use in
     `scene_component_ids` (`conjure/scene/components.h`); add a member there only when a system needs it.
   - **renderer and audio** (no `ecs` dependency, R7): the `CONJURE_COMPONENT` line goes in
     `engine/src/engine/subsystems/renderer_components.h` or `audio_components.h`, inside the existing
     `CONJURE_WITH_*` guard, and the `register_component<type>()` call at the end of the list in
     `renderer_subsystem.cpp` or `audio_subsystem.cpp` (same folder). The renderer also adds
     `register_struct<type>` (nested types and `register_enum` first) to `renderer::register_components`
     in `engine/src/renderer/components.cpp`.
   - **plugins**: in the module entry, `registrar.register_extension(ecs::describe_component<type>(flags));`
     (`conjure/ecs/component_type_desc.h`); the engine's `ecs_module_consumer` registers the record on
     attach and deep-copies the reflection, so the module may unload. The working example is
     `tests/integration/fixtures/sample_plugin/sample_plugin.cpp`; `module_surface`'s `counter_component`
     (`tests/modules/fixtures/module_surface/module_surface.cpp`) shows the macro pair in a plugin
     registered straight into a private registry. A type without reflection must fill the record by hand
     and supply `writeJson` and `readJson` unless it is TRANSIENT or a tag.

   Flags: `TRANSIENT` is never serialised or copied into an archive (scene file, prefab, duplicate,
   snapshot) and needs no reflection; `EDITOR_HIDDEN` hides the type from the editor only. The editor shows
   neither kind; `registry.types()` and `world_hash` include both. `TAG` (empty struct) and `TRIVIAL` are
   derived from the type, so only TRANSIENT and EDITOR_HIDDEN are passed. `DYNAMIC` marks runtime-described
   (C#) types.

5. **Editor.** `reflection.components` lists every editable type with its fields without an editor change,
   and `component.set` accepts the full name or a unique suffix of it. An alias is an `ALIASES` entry in
   `engine/src/editor/core/component_access.cpp` (raise the `std::array` size with it); add one only for a
   built-in type agents address often whose suffix is ambiguous or long.

6. **Scripts** (only when scripts need the type). A mirror goes in
   `managed/Conjure.Managed/Api/Components/<Module>/<Module>Mirrors.cs`:

   ```csharp
   [NativeComponent("conjure.<module>.<name>")]
   [StructLayout(LayoutKind.Sequential)]
   public struct <Name>Data : IComponent
   ```

   Fields in native order, PascalCase (`linearVelocity` becomes `LinearVelocity`), `NativeBool` for `bool`,
   explicit `byte Pad0..N` fields where C++ pads, and the same total size (kinds per `15_bindings.md` 2.6).
   `ComponentType<T>` compares the C# layout hash with `core::reflect::type_info::layout_hash()` (B10) on
   first use and resolves to id 0 on a mismatch. Add a `Check<<Name>Data>()` line to `BindingMirrorProbe` in
   `managed/Conjure.TestScripts/BindingProbes.cs`, so the `[dotnet]` case `bindings_managed - every mirror
   resolves to a non-zero id` in `tests/bindings/test_bindings_managed.cpp` covers it. The mirror lands in
   the same change as the native struct, and every later change to either one changes both.

7. **feature_test** (`docs/design/08_testing.md` 7.4 item 6, D8a). For a type the engine or the in-repo sample
   plugin (`tests/integration/fixtures/sample_plugin`) registers, which the feature_test run sees (a third-party
   plugin's type has no feature_test entity), add an entity carrying the type to
   `samples/feature_test` through `samples/feature_test/commands/build_feature_test.json`, never by editing a scene
   file: an `entity.create` request whose `components` map names the type with the values the scene should hold,
   or the type added to an existing entity's map. A new entity's guid is the version-5 uuid the rules in
   `samples/feature_test/README.md` ("Extending the command file") give, so the replay writes the same bytes each
   time. A TRANSIENT type is never saved into a scene, so it is carried instead by an entity the running sample
   gives it (a system or a script) and alive at frame 600; an EDITOR_HIDDEN type is exempt. Then regenerate the
   committed scene by replaying the command file: fetch the downloaded assets once (`python
   tools/download_test_assets.py`) and run the downloaded tests (`ctest --test-dir <build> -L downloaded
   --no-tests=error`, which the test presets leave out). `tests/downloaded/test_feature_test_replay.cpp` writes
   each `compare` file (`samples/feature_test/commands/generated.json`) that differs from the committed one below
   `<build>/test_output/conjure_downloaded_tests/feature_test_replay/` for review; review each one, copy it over
   `samples/feature_test/<path>` and run the case again. A changed `pinned` file (a scene `.meta`) is an engine
   finding: never copy it from a replay. Keep `test_feature_test_scene` and
   `test_feature_test_replay` green (`tests/downloaded/test_feature_test_scene.cpp` fails while a registered type
   that is not EDITOR_HIDDEN is carried by no alive entity after 600 frames). A native binding entry the change
   adds that no feature_test script can reach goes in `tests/binding_exclusions.json` with a one-line reason
   (D8b); every other one gets a call in a script under `samples/feature_test/assets/scripts`.

8. **Tests**, in `tests/<module>/test_components.cpp` (audio and renderer registration:
   `tests/engine/test_audio_subsystem.cpp`, `test_renderer_subsystem.cpp`), cases named
   `"<type> - <behaviour>"`:
   - registration: the type gets a valid id and the registered name; registering again returns the same
     ids and adds no type; a name already registered with another layout is `NAME_CONFLICT`
     (`tests/physics/test_components.cpp` has all three);
   - reflection: every field at its `offsetof` offset, the field count, `sizeof` (a `static_assert` too
     when a mirror depends on it), the defaults of `type{}` and the attributes you set;
   - a JSON round trip through `ecs::component_to_json` / `ecs::component_from_json`;
   - a TRANSIENT type writes no fields and is left out of a captured archive;
   - `world_hash` changes when a reflected field changes (fields outside the reflection of a trivial type
     do not take part);
   - an editor case in `tests/editor/` only for a new alias.

   Run `python tools/build.py --test -R <module>` (`-R bindings` with the .NET runtime for a mirror) and,
   after a change under `managed/`, `dotnet format --verify-no-changes` on the project you changed.

9. **Finish.** The docs lane writes the C++ guides, the other Learn the Source pages and the Create with Conjure
   pages. When the public header changed, run `python tools/docs.py regenerate` so `docs.check` and
   `docs.generated_up_to_date` stay green, then list the pages the type owes (the module's C++ guides under
   `docs/handbook/engine/<module>/guides/`, a Create with Conjure page when a C# mirror lets scripts use the type,
   the mirror row of `15_bindings.md` 2.6) as DOCS OWED in the report and the commit body. Run the review checklist.

## Design references

- `docs/ARCHITECTURE.md` section 10 (where to find what) and the cross-wave gates at the end of section 11
- `docs/design/01_ecs.md` 2-3 (data model, components, serialisation), 4.2 (`component_registry.h`) and 4.7
  (module extension records)
- `docs/design/10_core.md` 2.11 (reflect, `layout_hash`)
- `docs/design/13_scene.md` 2 and `docs/design/14_physics.md` 2 (their components)
- `docs/design/12_audio.md` 2.6 and `docs/design/09_cross_area_resolutions.md` R7 (renderer and audio
  components registered by the engine)
- `docs/design/15_bindings.md` 2.6 (`[NativeComponent]` mirrors) and 10 (binding tests)
- `docs/design/04_editor.md` 4.4 (`component.set` and aliases)
- `docs/design/08_testing.md` 7.2 (the `feature_test` sample) and 7.4 (definition of done for a module)
