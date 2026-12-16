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
| `draw_data.h` | `draw_data`, `draw_command`, `draw_vertex`, `draw_vertex_params`, `draw_material`, `glyph_page_ref`, `text_effect`, `pack_display_colour` |
| `handles.h` | `instance_handle`, `element_handle`, `subscription_handle`, `renderer_target_ref`, `context_id`, `ui_error` |
| `instance.h` | `ui_instance`, `instance_desc` |
| `log_category.h` | `LOG_UI` |
| `store.h` | `presentation_store`, `member_layout`, `member_flags`, `published_change`, `write_conflict`, `change_sink` |
| `ui_registry.h` | `registry_document`, `registry_entry`, `registry_create`, `ui_diagnostic`, `parse_registry_document`, `write_registry_document` |
| `value.h` | `value_view`, `value_kind`, `member_direction`, `change_origin`, `change_method`, `change_cause`, `values_equal` |

Private files: `context.cpp`, `draw_data.cpp`, `handles.cpp` (the `ui` error category's names), `instance.cpp`,
`log_category.cpp`, `registry.cpp` (yyjson, in situ, for member lines), `store.cpp`, `value.cpp`.

## Threading model

A context belongs to the thread that created it, the main thread: creating, destroying, registering, staging and
reading from any other thread fail with `WRONG_THREAD` (19 4.3), and publication and `destroy_all_instances` assert
on it. Nothing is applied inline from a worker. A change sink runs inside publication and must not stage, create,
destroy, register or publish on that context: each asserts and is refused. The log category may be logged under from any thread; registry parsing and `draw_data` are
plain values any one thread may use.

## Dependencies

`conjure::core`, `conjure::assets`, `conjure::platform`, `conjure::text`; yyjson privately (the registry reader);
forbidden: `conjure_ecs`, `conjure_scene`, `conjure_scripting`, `conjure_physics`, `conjure_renderer`, `conjure_audio`.

## Testing

`tests/ui/` (`conjure_ui_tests`), one file per public header; the configure probes
`build.forbid_dependency_fails_configure` and `build.forbid_dependency_passes` prove the dependency rule.

```
python tools/build.py --target conjure_ui_tests
ctest --test-dir <build dir> -R "^ui\.|forbid_dependency"
```
