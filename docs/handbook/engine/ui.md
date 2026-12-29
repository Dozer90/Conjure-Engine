---
kind: module
---

[Engine](../engine.md)

# UI
<!-- doc-template:module -->

|---|---|
| Type | Module |
| Namespace | `conjure::ui` |
| Include Folder Path | `engine/include/conjure/ui` |
| Source Folder Path | `engine/src/ui` |

<!-- doc-content:purpose:start -->
`conjure::ui` (target `conjure_ui`, alias `conjure::ui`) is the engine's game UI module, the library the game's
menus and HUDs are built with, apart from the editor's ImGui interface. It holds the presentation store and its
values, the UI document and registry formats with their importers, layout, paint and the hit list, and the runtime
that runs a game's UI each frame and hands its draw data to the renderer. It depends on `conjure::text` for fonts and
stays apart from the ECS, the scene, scripting, physics, the renderer and audio: the engine's `ui` subsystem wires it
in, and the scripting bindings reach it from C#. It is part of `conjure_shared` and ships in every build,
Distribution included.

This chapter is for people changing the UI module or building on it. The [C++ guides](ui/guides/index.md) cover each
part in depth. See
`engine/src/ui/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![UI module dependencies](../../assets/diagrams/engine-ui-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [context.h](ui/context.md) | A UI context: a surface, the instances shown on it and the names they are registered under. | [`context_desc`](ui/context/context-desc.md)<br>[`insets`](ui/context/insets.md)<br>[`ui_context`](ui/context/ui-context.md)<br>[`ui_context::registration`](ui/context/ui-context-registration.md) |
| [contract.h](ui/contract.md) | A document&#x27;s <code><a href="ui/contract/contract.html">contract</a></code>: its name (the generated C# class), its members by member index, and its hash. | [`contract`](ui/contract/contract.md)<br>[`contract_ancestor`](ui/contract/contract-ancestor.md)<br>[`contract_element`](ui/contract/contract-element.md)<br>[`contract_event`](ui/contract/contract-event.md)<br>[`contract_property`](ui/contract/contract-property.md) |
| [draw_data.h](ui/draw-data.md) | A context&#x27;s paint for one frame. | [`draw_command`](ui/draw-data/draw-command.md)<br>[`draw_data`](ui/draw-data/draw-data.md)<br>[`draw_vertex`](ui/draw-data/draw-vertex.md)<br>[`glyph_page_ref`](ui/draw-data/glyph-page-ref.md)<br>[`text_effect`](ui/draw-data/text-effect.md) |
| [handles.h](ui/handles.md) | The game UI&#x27;s identities and its error category. | [`element_handle`](ui/handles/element-handle.md)<br>[`instance_handle`](ui/handles/instance-handle.md)<br>[`renderer_target_ref`](ui/handles/renderer-target-ref.md)<br>[`subscription_handle`](ui/handles/subscription-handle.md) |
| [instance.h](ui/instance.md) | One instance of a UI document: its document, its contract hash and its presentation store. | [`instance_desc`](ui/instance/instance-desc.md)<br>[`ui_instance`](ui/instance/ui-instance.md) |
| [layout_axis.h](ui/layout-axis.md) | One axis of an anchored element&#x27;s placement: layout solves each axis on its own, so the arithmetic is a pure function of the axis&#x27;s rule, the parent&#x27;s content span, the pivot, the context&#x27;s scale and the element&#x27;s measured content. | [`axis_item`](ui/layout-axis/axis-item.md)<br>[`axis_row`](ui/layout-axis/axis-row.md)<br>[`axis_rule`](ui/layout-axis/axis-rule.md)<br>[`axis_span`](ui/layout-axis/axis-span.md) |
| [log_category.h](ui/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [providers.h](ui/providers.md) | The interfaces through which the game UI reads what other modules own: <code>conjure_ui</code> never links the renderer or reads project settings, so the engine installs a provider and layout and paint ask it. | [`font_provider`](ui/providers/font-provider.md)<br>[`image_metrics`](ui/providers/image-metrics.md)<br>[`image_metrics_provider`](ui/providers/image-metrics-provider.md) |
| [register.h](ui/register.md) | What the UI module registers with the asset system. | [`registry_asset`](ui/register/registry-asset.md)<br>[`registry_instance`](ui/register/registry-instance.md) |
| [store.h](ui/store.md) | The presentation store: every member of one instance, with the value the frontend sees (published), the value a writer staged this frame (pending) and the value published before the last change (previous). | [`change_sink`](ui/store/change-sink.md)<br>[`member_layout`](ui/store/member-layout.md)<br>[`presentation_store`](ui/store/presentation-store.md)<br>[`presentation_store::byte_buffers`](ui/store/presentation-store-byte-buffers.md)<br>[`presentation_store::member_slot`](ui/store/presentation-store-member-slot.md)<br>[`published_change`](ui/store/published-change.md)<br>[`write_conflict`](ui/store/write-conflict.md) |
| [ui_document.h](ui/ui-document.md) | A compiled UI document: its contract, the store layout of its members and its text nodes. | [`text_node`](ui/ui-document/text-node.md)<br>[`ui_document`](ui/ui-document/ui-document.md) |
| [ui_registry.h](ui/ui-registry.md) | The project&#x27;s UI registry document, <code>.uiregistry.json</code>: the named instances the runtime creates and registers, the cook root for documents only code names (18.5) and the source of the generated <code>UI.Instances</code>.&lt;Name&gt;. | [`registry_document`](ui/ui-registry/registry-document.md)<br>[`registry_entry`](ui/ui-registry/registry-entry.md)<br>[`ui_diagnostic`](ui/ui-registry/ui-diagnostic.md) |
| [ui_runtime.h](ui/ui-runtime.md) | The runtime. | [`element_lookup`](ui/ui-runtime/element-lookup.md)<br>[`event_delivery`](ui/ui-runtime/event-delivery.md)<br>[`param_lookup`](ui/ui-runtime/param-lookup.md)<br>[`runtime_counters`](ui/ui-runtime/runtime-counters.md)<br>[`runtime_desc`](ui/ui-runtime/runtime-desc.md)<br>[`subscription_desc`](ui/ui-runtime/subscription-desc.md)<br>[`surface_paint`](ui/ui-runtime/surface-paint.md)<br>[`ui_runtime`](ui/ui-runtime/ui-runtime.md) |
| [value.h](ui/value.md) | The values a UI document&#x27;s members hold and the record of how each change came about. | [`anchor_value`](ui/value/anchor-value.md)<br>[`change_cause`](ui/value/change-cause.md)<br>[`value_view`](ui/value/value-view.md) |
| [value_data.h](ui/value-data.md) | The bytes a <code>LOCALISED_TEXT</code>, a <code>RECORD</code> and a <code>LIST</code> value view: how Game code and the documents write them, how the frontend reads them, and the check that one fits its member&#x27;s type. | [`field_reader`](ui/value-data/field-reader.md)<br>[`field_type`](ui/value-data/field-type.md)<br>[`list_view`](ui/value-data/list-view.md)<br>[`list_writer`](ui/value-data/list-writer.md)<br>[`record_type`](ui/value-data/record-type.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/ui/CMakeLists.txt` declares `conjure_add_module(ui ...)`. Its public dependencies are `conjure::core`,
`conjure::assets`, `conjure::platform` and [`conjure::text`](text.md); yyjson is linked privately, for the document
readers, because every diagnostic names the line of its member. There is no `CONJURE_WITH_*` option:
`engine/CMakeLists.txt` lists `ui` in `CONJURE_ENGINE_MODULES` straight after `text`. The engine reaches the module
through its UI subsystem, which holds the one `ui_runtime`, installs the providers and runs the frame steps.

The module works in layers, each with a C++ guide:

| Layer | Public headers (`conjure/ui/`) | Private files (`engine/src/ui/`) | C++ guide |
|---|---|---|---|
| Values, the store, instances and contexts | `value.h`, `store.h`, `handles.h`, `instance.h`, `context.h` | `value.cpp`, `store.cpp`, `handles.cpp` (the `ui` error category's names), `instance.cpp`, `context.cpp` | [Store and values](ui/guides/store-and-values.md) |
| The registry document | `ui_registry.h` | `registry.cpp` | [Store and values](ui/guides/store-and-values.md#the-registry-document) |
| Documents, contracts and their assets | `ui_document.h`, `contract.h`, `register.h` | `ui_document.cpp`, `register.cpp`, `importer.cpp` and `loader.cpp` (declared in `ui_assets.h`), `model/` | [Documents and registries](ui/guides/documents-and-registries.md) |
| Elements, layout, paint, input, and navigation | `layout_axis.h` | `elements/` (`element_tree` and one file per element type), `layout.cpp`, `paint.cpp`, `input_router.cpp`, `navigation.cpp` | [Layout and paint](ui/guides/layout-and-paint.md) |
| Draw data | `draw_data.h` | `draw_data.cpp` | [Store and values](ui/guides/store-and-values.md#draw-data) |
| The runtime and its providers | `ui_runtime.h`, `providers.h` | `ui_runtime.cpp`, `providers.cpp`, and the parts declared in `runtime_parts.h`: `manager.cpp` (the base, modal stack, and projected requests), `interpreter.cpp` (routes and the shared event queue), `capability_table.h` | [Running the game UI](ui/guides/running-game-ui.md) |
| Logging | `log_category.h` (`LOG_UI`, the category `"ui"`) | `log_category.cpp` | [UI](ui/guides/index.md) |

`model/` holds the document model, reader and compiler. It includes only the standard library, core, yyjson, its own
headers and UI headers that include only those, and links outside the folder only to core, yyjson and
`ui_error_name()`, so it can become a library of its own; see
[Documents and registries](ui/guides/documents-and-registries.md#the-model-folder-and-its-include-rule).

### The dependency rule

The module must never link `conjure_ecs`, `conjure_scene`, `conjure_scripting`, `conjure_physics`,
`conjure_renderer` or `conjure_audio`, directly or through another library, so that the UI runtime stays usable
without a world, a renderer or a script host. `engine/src/ui/CMakeLists.txt` states the rule with
`conjure_forbid_dependency(conjure_ui ...)` from `cmake/ConjureDependencyRules.cmake`:

- The call records the rule and defers the check to the end of the configure (`cmake_language(DEFER)` on the
  top-level directory), when every target of the build exists, so a rule may name libraries defined later.
- The check walks `conjure_ui`'s link graph breadth-first through `LINK_LIBRARIES` and `INTERFACE_LINK_LIBRARIES`,
  following every target they name. ALIAS names count as the targets they alias. Generator expressions are read, not
  evaluated: `$<LINK_ONLY:x>`, `$<BUILD_INTERFACE:x>`, `$<LINK_LIBRARY:feature,x,y>` (how `conjure_shared` links
  every engine library whole-archive), conditions other than the literal 0 and `$<IF:...>` all name their libraries,
  in every configuration at once.
- The first forbidden library found fails the configure with the path that reached it:
  `conjure_forbid_dependency: conjure_ui must not depend on <library>, but it reaches it through conjure_ui -> ... ->
  <library>`.

A forbidden name that is no target in the build (a module its `CONJURE_WITH_*` option turned off) is ignored, and so
would be a misspelt one. `tests/ui/CMakeLists.txt` therefore calls `conjure_require_dependency_rule(conjure_ui ...)`
with the same six names, which fails the configure unless the recorded rule forbids exactly those, in any order. A
change to the rule changes both lists.

> [!IMPORTANT]
> Adding a library to `conjure_ui`'s dependencies that links any of the six, however indirectly, fails the
> configure on every platform. Move the shared code below the forbidden library instead of relaxing the rule.

### Related

- README: `engine/src/ui/README.md`
- C++ guide: [UI](ui/guides/index.md), [Running the game UI](ui/guides/running-game-ui.md),
  [Store and values](ui/guides/store-and-values.md), [Documents and registries](ui/guides/documents-and-registries.md),
  [Layout and paint](ui/guides/layout-and-paint.md)
- 🛠 Handbook: [Text module](text.md), [Building and Configuration](../development/building-and-configuration.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
A `ui_context`, and the `ui_runtime` with its GAME context, belongs to the thread that created it, the main thread.
Creating, destroying, registering, staging, reading, subscribing and ShowScreen from any other thread fail with
`WRONG_THREAD`, and publication, the frame steps and `destroy_all_instances()` assert on it, so nothing is ever
applied inline from a worker. The providers are called on the main thread during step 4.

| Shared with | Rule |
|---|---|
| a change sink | it runs inside publication and must not stage, create, destroy, register or publish on that context, nor stage into or publish the store: each asserts and is refused with `INVALID_STATE` |
| the glyph pool's workers | step 4 rasterises glyphs across `runtime_desc::jobs`; the pool packs them on the main thread before paint draws |
| asset workers | the importers and loaders hold no state and run there |
| any thread | `LOG_UI`; registry and document parsing (`parse_registry_document()`, `parse_ui_contract()`) and `draw_data` are plain values one thread at a time may use |

See C++ guide: [Running the game UI](ui/guides/running-game-ui.md#threads).
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
| Point | How to extend it |
|---|---|
| Image sizes | implement `image_metrics_provider::find_image()` and install it with `ui_runtime::set_image_metrics_provider()`; the engine's UI subsystem answers from the renderer's texture assets, headless tests install fakes |
| Font families | implement `font_provider::find_family()` (the null id is the project's default font) and install it with `ui_runtime::set_font_provider()` |
| What a document can do | add a row to the capability table in `engine/src/ui/capability_table.h`, check it with `static_assert(detail::admits(...))` where its code runs, and add it to `tests/ui/data/capabilities.approved.json` in the same change; nothing in the table may name gameplay, an engine service or managed code |
| The document format | the readers in `engine/src/ui/model/` refuse every form they do not run with `UI_NOT_YET_SUPPORTED`; a new form moves from the reader's later list to its known list, with its compiler rule, its cooked bytes (raising `PROGRAM_VERSION`) and its decoder check |

A change to the contract hash's bytes changes the hash of every document generated against, so it is not an
extension point; see [Documents and registries](ui/guides/documents-and-registries.md#the-hash-encoding).

`conjure_forbid_dependency` and `conjure_require_dependency_rule` are general: another module can state a rule of its
own the same way, with its own `conjure_require_dependency_rule` in its test directory.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/ui/` builds `conjure_ui_tests`, one `test_<header>.cpp` per public header, and `conjure_header_check` compiles
every public header on its own. The model, layout and paint tests reach the module's private headers, and the paint
tests import fonts through the text tests' fixture with the fake glyph rasteriser (`conjure::text_test_fakes`).

| Tests | Prove |
|---|---|
| `test_value.cpp`, `test_handles.cpp` | value kinds, `values_equal()`, handle packing and the error names |
| `test_store.cpp`, `test_instance.cpp`, `test_context.cpp` | staging with read-your-writes, directions, conflicts, publication, `CHANGED`, re-entrant sinks, registrations, the dirty-instance list, the empty surface and the scale; a steady frame of staging and publishing allocates nothing |
| `test_ui_registry.cpp` | the registry reader's codes, pointers and lines, and that the canonical writer round-trips |
| `test_draw_data.cpp` | the vertex layout the renderer copies, the material order, `clear()` keeping capacity and `pack_display_colour()` |
| `test_ui_document.cpp`, `test_contract.cpp`, `test_register.cpp`, `model/test_importer.cpp`, `model/test_binding_compiler.cpp` | the document reader and importers, member indices, the pinned contract hash, the cooked program surviving encoding and failing at every truncation, every form of the `data/forbidden/` corpus refused as not yet supported, the converters |
| `test_model_includes.cpp` | `engine/src/ui/model/` includes only the standard library, core, yyjson and core-only UI headers |
| `test_layout_axis.cpp`, `test_layout.cpp`, `test_paint.cpp`, `test_input_router.cpp` | the axis arithmetic, when layout runs and measures, the three paint phases (tofu, budget fallbacks, subpixel keys, a 64 KiB label), the hit list and the press-release click |
| `test_label_text.cpp` | labels of RASTER and SDF fonts, effects and merging, fallback fonts in one run, missing glyphs and line ends |
| `test_providers.cpp`, `test_ui_runtime.cpp` | Providers, the frame steps, the menu stack, clipped focus stops, repeat, slider edits, capture, subscriptions, released deliveries, `CONTRACT_MISMATCH`, the empty surface, `WRONG_THREAD`, glyphs rasterised ahead, and the global fallback font. The `ui/push` suite checks the push rule with the runtime's counters. |
| `test_capabilities.cpp`, the suite `ui/boundary` | the capability table matches `data/capabilities.approved.json` and names nothing of gameplay; a click changes no value and only raises its declared event |
| `test_log_category.cpp` | `LOG_UI` is registered as `ui` and its messages reach the sinks under that name |

The fixtures are in `tests/ui/data/`: the HUD document `gameplay_hud.ui.json` and the registry
`project.uiregistry.json`. The module's entry in `tools/portability/memory_budgets.json` states its per-instance and
per-context memory, and `test_store.cpp` checks that a steady frame allocates nothing.

The dependency rule is proved by configure probes in `tests/CMakeLists.txt`, each configuring a small project of
libraries named `probe_*` and matching its output:

| Probe (`build.`) | Proves |
|---|---|
| `forbid_dependency_fails_configure` | a forbidden library reached through another library, by its ALIAS inside `$<LINK_ONLY:...>`, fails the configure, naming the path |
| `forbid_dependency_whole_archive_fails_configure` | the same inside `$<LINK_LIBRARY:WHOLE_ARCHIVE,...,$<BUILD_INTERFACE:...>>` |
| `forbid_dependency_condition_fails_configure` | the same inside a configuration condition (`$<$<CONFIG:Release>:...>`) |
| `forbid_dependency_passes` | a library that keeps to its rule configures: a forbidden name that is no target and a `$<0:...>` link are ignored |
| `dependency_rule_missing_fails_configure` | `conjure_require_dependency_rule` fails when no rule was stated |
| `dependency_rule_misspelt_fails_configure` | it fails when the rule names a misspelt library |
| `dependency_rule_matches` | it passes when the rule matches |

```
python tools/build.py --target conjure_ui_tests
ctest --test-dir <build dir> -R "^ui\.|forbid_dependency|dependency_rule"
```

`conjure_ui_visual_tests` (`tests/ui/visual/test_ui_visual.cpp`, label `ui_visual`) holds the CPU goldens of each
element kind. The screens of `tests/ui/data/ui_golden/<kind>.ui.json` (panel, image, label and button) run through the
runtime's frame steps at 1280x720, 1920x1080 and 3440x1440 with the engine font rasterised by the build's
`conjure_freetype`, are drawn by `soft_raster`, and are compared with the lossless JPEG XL references beside them
under the widget kit's limits, which are never retuned to make a run pass. A failing comparison leaves `actual.png`
and `diff.png` in the test's output folder; `--conjure-update-golden` rewrites a reference whose pixels differ. The
target exists only where `soft_raster`, the renderer and `conjure_freetype` do, and the test presets leave the label
out, so run it by label:

```
python tools/build.py --target conjure_ui_visual_tests
ctest --test-dir <build dir> -L ui_visual
```

The engine's side of the game UI (the UI subsystem, the acceptance tests on a headless engine, export and the
editor's parity) is tested with the engine and the editor; see
[Testing and Benchmarks](../development/testing-and-benchmarks.md).
<!-- doc-content:testing:end -->
