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
menus, HUDs and in-world panels will be built with, apart from the editor's ImGui interface. Today it holds only its
log category, `LOG_UI`, and the dependency rule that keeps it apart from the ECS, the scene, scripting, physics, the
renderer and audio. No engine or editor code uses it yet. It is part of `conjure_shared` and ships in every build,
Distribution included.

This chapter is for people building the UI module or changing what it may depend on. See
`engine/src/ui/README.md` for additional implementation notes.
<!-- doc-content:purpose:end -->

## Dependency Graph

![UI module dependencies](../../assets/diagrams/engine-ui-dependencies.svg)

## Headers

| File | Description | Provides |
|---|---|---|
| [context.h](ui/context.md) | A UI context: a surface, the instances shown on it and the names they are registered under. | [`context_desc`](ui/context/context-desc.md)<br>[`insets`](ui/context/insets.md)<br>[`ui_context`](ui/context/ui-context.md)<br>[`ui_context::registration`](ui/context/ui-context-registration.md) |
| [contract.h](ui/contract.md) | A document&#x27;s <code><a href="ui/contract/contract.html">contract</a></code>: its name (the generated C# class), its members by member index, and its hash. | [`contract`](ui/contract/contract.md)<br>[`contract_event`](ui/contract/contract-event.md)<br>[`contract_property`](ui/contract/contract-property.md) |
| [draw_data.h](ui/draw-data.md) | A context&#x27;s paint for one frame. | [`draw_command`](ui/draw-data/draw-command.md)<br>[`draw_data`](ui/draw-data/draw-data.md)<br>[`draw_vertex`](ui/draw-data/draw-vertex.md)<br>[`glyph_page_ref`](ui/draw-data/glyph-page-ref.md)<br>[`text_effect`](ui/draw-data/text-effect.md) |
| [handles.h](ui/handles.md) | The game UI&#x27;s identities and its error category. | [`element_handle`](ui/handles/element-handle.md)<br>[`instance_handle`](ui/handles/instance-handle.md)<br>[`renderer_target_ref`](ui/handles/renderer-target-ref.md)<br>[`subscription_handle`](ui/handles/subscription-handle.md) |
| [instance.h](ui/instance.md) | One instance of a UI document: its document, its contract hash and its presentation store. | [`instance_desc`](ui/instance/instance-desc.md)<br>[`ui_instance`](ui/instance/ui-instance.md) |
| [layout_axis.h](ui/layout-axis.md) | One axis of an anchored element&#x27;s placement: layout solves each axis on its own, so the arithmetic is a pure function of the axis&#x27;s rule, the parent&#x27;s content span, the pivot, the context&#x27;s scale and the element&#x27;s measured content. | [`axis_rule`](ui/layout-axis/axis-rule.md)<br>[`axis_span`](ui/layout-axis/axis-span.md) |
| [log_category.h](ui/log-category.md) | Declarations for <code><a href="core/log/log-category.html">log_category</a>.h</code>. |  |
| [providers.h](ui/providers.md) | The interfaces through which the game UI reads what other modules own: <code>conjure_ui</code> never links the renderer or reads project settings, so the engine installs a provider and layout and paint ask it. | [`font_provider`](ui/providers/font-provider.md)<br>[`image_metrics`](ui/providers/image-metrics.md)<br>[`image_metrics_provider`](ui/providers/image-metrics-provider.md) |
| [register.h](ui/register.md) | What the UI module registers with the asset system. | [`registry_asset`](ui/register/registry-asset.md)<br>[`registry_instance`](ui/register/registry-instance.md) |
| [store.h](ui/store.md) | The presentation store: every member of one instance, with the value the frontend sees (published), the value a writer staged this frame (pending) and the value published before the last change (previous). | [`change_sink`](ui/store/change-sink.md)<br>[`member_layout`](ui/store/member-layout.md)<br>[`presentation_store`](ui/store/presentation-store.md)<br>[`presentation_store::member_slot`](ui/store/presentation-store-member-slot.md)<br>[`presentation_store::text_buffers`](ui/store/presentation-store-text-buffers.md)<br>[`presentation_store::value_cell`](ui/store/presentation-store-value-cell.md)<br>[`published_change`](ui/store/published-change.md)<br>[`write_conflict`](ui/store/write-conflict.md) |
| [ui_document.h](ui/ui-document.md) | A compiled UI document: its contract, the store layout of its members and its text nodes. | [`text_node`](ui/ui-document/text-node.md)<br>[`ui_document`](ui/ui-document/ui-document.md) |
| [ui_registry.h](ui/ui-registry.md) | The project&#x27;s UI registry document, <code>.uiregistry.json</code>: the named instances the runtime creates and registers, the cook root for documents only code names (18.5) and the source of the generated <code>UI.Instances</code>.&lt;Name&gt;. | [`registry_document`](ui/ui-registry/registry-document.md)<br>[`registry_entry`](ui/ui-registry/registry-entry.md)<br>[`ui_diagnostic`](ui/ui-registry/ui-diagnostic.md) |
| [ui_runtime.h](ui/ui-runtime.md) | The runtime. | [`event_delivery`](ui/ui-runtime/event-delivery.md)<br>[`runtime_counters`](ui/ui-runtime/runtime-counters.md)<br>[`runtime_desc`](ui/ui-runtime/runtime-desc.md)<br>[`subscription_desc`](ui/ui-runtime/subscription-desc.md)<br>[`ui_runtime`](ui/ui-runtime/ui-runtime.md) |
| [value.h](ui/value.md) | The values a UI document&#x27;s members hold and the record of how each change came about. | [`change_cause`](ui/value/change-cause.md)<br>[`value_view`](ui/value/value-view.md) |

## Breakdown

<!-- doc-content:breakdown:start -->
### Shape of the module

`engine/src/ui/CMakeLists.txt` declares `conjure_add_module(ui ...)` with one public header, `log_category.h`, and
one source, `log_category.cpp`, which defines `LOG_UI` under the category name `"ui"`. Its public dependencies are
`conjure::core`, `conjure::assets`, `conjure::platform` and [`conjure::text`](text.md); no source uses more than core
yet. There is no `CONJURE_WITH_*` option: `engine/CMakeLists.txt` lists `ui` last in `CONJURE_ENGINE_MODULES`, after
`text`.

| Header (`conjure/ui/`) | Contents | Source |
|---|---|---|
| `log_category.h` | `LOG_UI`, the category `"ui"` | `log_category.cpp` |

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
- C++ guide: [UI](ui/guides/index.md)
- 🛠 Handbook: [Text module](text.md), [Building and Configuration](../development/building-and-configuration.md)
<!-- doc-content:breakdown:end -->

## Threading Model

<!-- doc-content:threading:start -->
Nothing is shared yet. `LOG_UI` may be logged under from any thread.
<!-- doc-content:threading:end -->

## Extension Points

<!-- doc-content:extensions:start -->
None yet. `conjure_forbid_dependency` and `conjure_require_dependency_rule` are general: another module can state a
rule of its own the same way, with its own `conjure_require_dependency_rule` in its test directory.
<!-- doc-content:extensions:end -->

## Testing

<!-- doc-content:testing:start -->
`tests/ui/` builds `conjure_ui_tests`: `test_log_category.cpp` checks that `LOG_UI` is registered as `ui` and that
its messages reach the sinks under that name, and `conjure_header_check` compiles the public header on its own. The
module's entry in `tools/portability/memory_budgets.json` allows it no allocations of its own.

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
<!-- doc-content:testing:end -->
