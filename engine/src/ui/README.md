# UI

The game UI runtime (`docs/design/19_ui_system.md` 3.1) loads documents, stages values, lays out controls,
routes input, manages focus, and paints to `ui::draw_data`. The static library `conjure::ui` uses namespace
`conjure::ui` and depends on `conjure::core`, `conjure::assets`, `conjure::platform`, and `conjure::text`.
It ships in every build as part of `conjure_shared`.

It never links the ECS, the scene, scripting, physics, the renderer or audio: its CMakeLists calls
`conjure_forbid_dependency` (`cmake/ConjureDependencyRules.cmake`), which fails the configure when one of them reaches
its link interface, directly or through another library (acceptance 1's probe, 9.4). The engine reaches it through
`ui_subsystem`.

## Public headers (`conjure/ui/`)

| Header | Main types |
|---|---|
| `context.h` | `ui_context`, `context_desc`, `context_kind`, `scale_policy`, `insets`, `PLAYER_ANY`, `MAX_PLAYERS` |
| `contract.h` | `contract`, `contract_property`, `contract_event`, `contract_element`, `contract_ancestor` |
| `draw_data.h` | `draw_data`, `draw_command`, `draw_vertex`, `draw_vertex_params`, `draw_material`, `glyph_page_ref`, `text_effect`, `pack_display_colour` |
| `handles.h` | `instance_handle`, `element_handle`, `subscription_handle`, `renderer_target_ref`, `context_id`, `ui_error` |
| `instance.h` | `ui_instance`, `instance_desc` |
| `layout_axis.h` | `arrange_axis`, `axis_rule`, `axis_span`, `axis_mode`, `axis_size` |
| `log_category.h` | `LOG_UI` |
| `providers.h` | `image_metrics_provider`, `image_metrics`, `image_colour_space`, `font_provider` |
| `register.h` | `register_asset_types`, `registry_asset`, `registry_instance`, the type and importer ids |
| `store.h` | `presentation_store`, `member_layout`, `member_flags`, `published_change`, `write_conflict`, `change_sink` |
| `ui_document.h` | `ui_document`, `text_node`, `text_family_source`, `ui_source_reader`, `parse_ui_contract`, `read_text_nodes` |
| `ui_runtime.h` | `ui_runtime`, `runtime_desc`, `subscription_desc`, `event_delivery`, `runtime_counters`, `element_property`, `element_type`, `lookup_status`, `param_lookup`, `element_lookup`, `MAX_CONTEXTS`, `MAX_MANAGER_OPERATIONS`, `MAX_QUEUED_OCCURRENCES`, `MAX_ELEMENT_WRITES` |
| `ui_registry.h` | `registry_document`, `registry_entry`, `registry_create`, `ui_diagnostic`, `parse_registry_document`, `write_registry_document` |
| `value.h` | `value_view`, `value_kind`, `anchor_value`, `member_direction`, `change_origin`, `change_method`, `change_cause`, `values_equal` |
| `value_data.h` | `append_field`, `field_reader`, `list_view`, `list_writer`, `record_type`, `check_value`: the bytes of texts, records and lists |

Private files: `context.cpp`, `draw_data.cpp`, `handles.cpp` (the `ui` error category's names), `importer.cpp` and
`loader.cpp` (the `.ui.json` and `.uiregistry.json` importers and loaders, declared in `ui_assets.h`), `instance.cpp`,
`log_category.cpp`, `providers.cpp`, `register.cpp`, `registry.cpp` (the registry document), `store.cpp`,
`ui_document.cpp`, `value.cpp`, `value_data.cpp`.

`ui_runtime.cpp` owns the contexts, shared glyph pool, and shared event queue. Route input against the
last published stack and hit list. Dispatch events, publish requests and staged values, then bind, lay out,
and paint. Each context has a base screen and up to 16 modals. `manager.cpp` projects accepted requests
immediately, so successive pops address successive levels. Input works from the live stack until publication.

`navigation.cpp` ranks clipped stops by forward edge gap plus twice the cross-axis gap. Overlapping cards
can be neighbours when their cross spans overlap and the target extends farther in the requested direction
than in reverse. Wrap scores the signed forward gap. Tab follows node order within a trap or the root.

`ui_runtime::paint_surface` lays out the current screens for a second display after update. It copies resolved
properties, reuses the control highlights, and keeps text layout and dynamic glyphs private to that picture.
The left and right safe insets scale with the width, and the top and bottom insets with the height.
It never routes input or changes the live surface.

`ui_runtime.cpp` searches player-specific contexts before shared ones for navigation. Keyboard and pad zero
share focus. Mouse presses search both kinds together in reverse order, for player zero only. A blocking layer
can take empty-space presses. A disconnected pad zero leaves keyboard focus available.

`input_router.cpp` handles pointer hits. The host reports its cursor mode. Disabling the cursor cancels a
press and invalidates its position. On return a blocking menu still protects gameplay until a fresh report
places the pointer. Back cancels a slider drag without reverting the edit. Player zero can cancel a passive
HUD drag anywhere. A second player can cancel a drag in a menu that also owns their navigation.

Sliders accept optional positive `knobWidth` and `trackHeight` in reference units. Either reserves five units
inside the control on each side for the track. Setting the width moves the knob inside that same area and
uses its full height. Setting only the track height keeps the old square knob and travel. Without sizes or
without room for the inset, both keep their original geometry. Paint and pointer input use `slider_track`
with the tree's layout scale. A slider's optional `trackColour` uses the same linear RGBA as `colour`.
It replaces the grey on the unfilled side and follows opacity independently of the state fill. The source
stays at version 1. Cooked UI version 4 carries the optional sizes and track colour.

`runtime_parts.h` declares the parts. `interpreter.cpp` runs routes and manages event subscriptions.
`exposed.cpp` handles element lookup and queued writes outside the store. The control path includes sliders.
For a converted value, merge player and method independently across changed inputs. A script can write
between steps, outside the range, or even NaN. Clamp the displayed result, leaving the stored float alone.

`capability_table.h` is the interpreter's closed capability table (9.4). Each capability's code checks its
row at compile time. `tests/ui/test_capabilities.cpp` compares the result with
`tests/ui/data/capabilities.approved.json`.

`elements/` holds an instance's elements: `element_tree` (one element per program node, the writes routes and bindings
apply, the handle of each element and what needs layout or paint) and one file per element type (`panel`, `image`,
`label`, `button`) with its measure and paint. `layout.cpp` is step 4.7 (measures from the leaves up, then places with
`arrange_axis` in the parent's content rectangle or, for a container's children, where the container puts them, one
axis after the other; text and images are measured only when they, the scale or a label's family changed), `paint.cpp`
is step 4.8 (every label's glyphs looked up, rasterised once, then the draw list and the hit list built in tree order,
both cut by the clips above each node and by the root's aspect frame, past which only a `fullBleed` node goes), and
`input_router.cpp` is step 1's pointer routing against that hit list (a press arms a button, the release over it
clicks). `affine_2d` holds a node's `renderTransform` composed with its ancestors': paint puts each quad's corners
through it, and the hit list keeps the way back for an element that is turned or slanted, so a click beside its slant
misses. Layout never reads it.

`model/` is the document model: `json_reader` (strict JSON on yyjson, in situ, so every diagnostic names its file, JSON
pointer and line), `document` (the `.ui.json` reader), `inheritance` (a widget's chain of bases put together as the one
tree the reader reads, each value still naming the file it is written in), `literal` (each value kind's JSON form),
`stored_forms` and `stored_behaviour` (the forms that later versions run, from popups and repeats to reactions and
profiles: checked, then set aside until the runtime runs them), `binding_compiler` (bindings, converters and the
reverse index), `date_pattern` (the patterns of date, time and timespan arguments), `contract.cpp` (a value against its
type, the contract hash and the public hash, which has the PUBLIC members too), `program` (the compiled form and its
cooked bytes) and `layout_solver` (one axis of layout: an anchored element, and a row of items, which the editor's
`row_layout` uses too). It includes only core, yyjson and UI headers that include only core
(`tests/ui/test_model_includes.cpp`). Outside the folder it links only to core, yyjson and `ui_error_name`
(handles.cpp, the definition behind `handles.h`), so it can become a library of its own that takes `handles.cpp` along.
`check_supported` (`ui_document.cpp`) refuses a document with a form the reader set aside for a later version.

## Limits And Entry Points

- Each context accepts 4,096 manager requests per frame. Each instance can queue 4,096 element property
  writes outside its contract. All contexts share the 1,024 waiting event occurrences. Overflow drops the
  oldest occurrences and reports the count.
- The [runtime guide](../../../docs/handbook/engine/ui/guides/running-game-ui.md) covers focus, scope entry,
  input ownership, and publication. The [document guide](../../../docs/handbook/engine/ui/guides/documents-and-registries.md)
  distinguishes stored forms from playable ones and describes the base reader and local asset sites.
- `tests/ui/data/menus` contains a five-document example. Its C# consumer is
  `managed/Conjure.TestScripts/GameFlow.cs`. See the
  [editor guide](../../../docs/handbook/editor/editor/guides/game-ui-authoring.md#regenerating-the-test-facades)
  for the generated files and `tests/bindings/test_ui_menus.cpp` for the playable round.

## Threading Model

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
in `tests/ui/data/`: the forms the reader refuses in `data/forbidden/`; those it came to read in `data/stored/`, which
the import takes, or refuses until the runtime runs them; the approved capability list in
`data/capabilities.approved.json`. The configure probes `build.forbid_dependency_fails_configure` and
`build.forbid_dependency_passes` prove the dependency rule.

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
