# ui

The game UI runtime (`docs/design/19_ui_system.md` 3.1): documents, the presentation store, layout, input routing
and focus, painting to `ui::draw_data`. Static library `conjure::ui`, namespace `conjure::ui`, depends on
`conjure::core`, `conjure::assets`, `conjure::platform` and `conjure::text`. Part of `conjure_shared`; ships in
every build.

It never links the ECS, the scene, scripting, physics, the renderer or audio: its CMakeLists calls
`conjure_forbid_dependency` (`cmake/ConjureDependencyRules.cmake`), which fails the configure when one of them reaches
its link interface, directly or through another library (acceptance 1's probe, 9.4). The engine reaches it through
`ui_subsystem`.

## Public headers (`conjure/ui/`)

| Header | Main types |
|---|---|
| `context.h` | `ui_context`, `context_desc`, `context_kind`, `scale_policy`, `insets`, `PLAYER_ANY` |
| `contract.h` | `contract`, `contract_property`, `contract_event` |
| `draw_data.h` | `draw_data`, `draw_command`, `draw_vertex`, `draw_vertex_params`, `draw_material`, `glyph_page_ref`, `text_effect`, `pack_display_colour` |
| `handles.h` | `instance_handle`, `element_handle`, `subscription_handle`, `renderer_target_ref`, `context_id`, `ui_error` |
| `instance.h` | `ui_instance`, `instance_desc` |
| `layout_axis.h` | `arrange_axis`, `axis_rule`, `axis_span`, `axis_mode`, `axis_size` |
| `log_category.h` | `LOG_UI` |
| `providers.h` | `image_metrics_provider`, `image_metrics`, `image_colour_space`, `font_provider` |
| `register.h` | `register_asset_types`, `registry_asset`, `registry_instance`, the type and importer ids |
| `store.h` | `presentation_store`, `member_layout`, `member_flags`, `published_change`, `write_conflict`, `change_sink` |
| `ui_document.h` | `ui_document`, `text_node`, `text_family_source`, `parse_ui_contract`, `read_text_nodes` |
| `ui_runtime.h` | `ui_runtime`, `runtime_desc`, `subscription_desc`, `event_delivery`, `runtime_counters`, `MAX_MANAGER_OPERATIONS`, `MAX_QUEUED_OCCURRENCES` |
| `ui_registry.h` | `registry_document`, `registry_entry`, `registry_create`, `ui_diagnostic`, `parse_registry_document`, `write_registry_document` |
| `value.h` | `value_view`, `value_kind`, `member_direction`, `change_origin`, `change_method`, `change_cause`, `values_equal` |

Private files: `context.cpp`, `draw_data.cpp`, `handles.cpp` (the `ui` error category's names), `importer.cpp` and
`loader.cpp` (the `.ui.json` and `.uiregistry.json` importers and loaders, declared in `ui_assets.h`), `instance.cpp`,
`log_category.cpp`, `providers.cpp`, `register.cpp`, `registry.cpp` (the registry document), `store.cpp`,
`ui_document.cpp`, `value.cpp`.

`ui_runtime.cpp` is the runtime the engine holds: the GAME context, its glyph pool and layout cache, and frame steps
1 to 4 (input routing, the event queue step 2 takes, publication with the ShowScreen queue applied, then bind, layout
and paint). Its parts are declared in `runtime_parts.h`: `manager.cpp` (the base screen and the ShowScreen queue,
16.4) and `interpreter.cpp` (a button's routes and the event queue with its subscriptions, 8.5, 8.6, 9.2).
`capability_table.h` is the interpreter's closed capability table (9.4): each capability's code checks its row at
compile time, and `tests/ui/test_capabilities.cpp` diffs the table against `tests/ui/data/capabilities.approved.json`.

`elements/` holds an instance's elements: `element_tree` (one element per program node, the writes routes and
bindings apply, the handle of each element and what needs layout or paint) and one file per element type (`panel`,
`image`, `label`, `button`) with its measure and paint. `layout.cpp` is step 4.7 (`arrange_axis` per axis, FIT content
measured only when it, the scale or a label's family changed), `paint.cpp` is step 4.8 (every label's glyphs looked
up, rasterised once, then the draw list and the hit list built in tree order), and `input_router.cpp` is step 1's
pointer routing against that hit list (a press arms a button, the release over it clicks).

`model/` is the document model: `json_reader` (strict JSON on yyjson, in situ, so every diagnostic names its file,
JSON pointer and line), `document` (the `.ui.json` reader), `binding_compiler` (bindings, converters and the reverse
index), `contract.cpp` (the contract hash) and `program` (the compiled form and its cooked bytes). It includes only
core, yyjson and UI headers that include only core (`tests/ui/test_model_includes.cpp`). Outside the folder it links
only to core, yyjson and `ui_error_name` (handles.cpp, the definition behind `handles.h`), so it can become a library
of its own that takes `handles.cpp` along.

## Threading model

A context, and `ui_runtime` with it, belongs to the thread that created it, the main thread: creating, destroying,
registering, staging, reading, subscribing and ShowScreen from any other thread fail with `WRONG_THREAD` (19 4.3), and
publication, the frame steps and `destroy_all_instances` assert on it.
Nothing is applied inline from a worker. A change sink runs inside publication and must not stage, create, destroy,
register or publish on that context: each asserts and is refused. The log category may be logged under from any thread;
registry and document parsing and `draw_data` are plain values any one thread may use; the importers and loaders hold no
state and run on the asset workers.

## Dependencies

`conjure::core`, `conjure::assets`, `conjure::platform`, `conjure::text`; yyjson privately (the document readers);
forbidden: `conjure_ecs`, `conjure_scene`, `conjure_scripting`, `conjure_physics`, `conjure_renderer`, `conjure_audio`.

## Testing

`tests/ui/` (`conjure_ui_tests`), one file per public header, the model's tests in `tests/ui/model/` and the fixtures
in `tests/ui/data/` (the forbidden-forms corpus in `data/forbidden/`, the approved capability list in
`data/capabilities.approved.json`); the configure probes
`build.forbid_dependency_fails_configure` and `build.forbid_dependency_passes` prove the dependency rule.

```
python tools/build.py --target conjure_ui_tests
ctest --test-dir <build dir> -R "^ui\.|forbid_dependency"
```

The CPU goldens of each element kind are `tests/ui/visual/test_ui_visual.cpp` (`conjure_ui_visual_tests`, label
`ui_visual`): the screens of `tests/ui/data/ui_golden/<kind>.ui.json` drawn by `soft_raster` with the engine font
through `conjure_freetype` at 1280x720, 1920x1080 and 3440x1440, against the lossless JPEG XL references beside them
under the widget kit's limits. The test presets leave the label out, so run it by name; `--conjure-update-golden`
rewrites a reference whose pixels differ.

```
python tools/build.py --target conjure_ui_visual_tests
ctest --test-dir <build dir> -L ui_visual
```
