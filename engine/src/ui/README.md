# ui

The game UI runtime (`docs/design/19_ui_system.md` 3.1): documents, the presentation store, layout, input routing
and focus, painting to `ui::draw_data`. Static library `conjure::ui`, namespace `conjure::ui`, depends on
`conjure::core`, `conjure::assets`, `conjure::platform` and `conjure::text`. Part of `conjure_shared`; ships in
every build.

It never links the ECS, the scene, scripting, physics, the renderer or audio: its CMakeLists calls
`conjure_forbid_dependency` (`cmake/ConjureDependencyRules.cmake`), which fails the configure when one of them reaches
its link interface, directly or through another library (acceptance 1's probe, 9.4). The engine reaches it through
`ui_subsystem` (U1).

U0 holds the skeleton: the log category. The runtime follows from U1 (27).

## Public headers (`conjure/ui/`)

| Header | Main types |
|---|---|
| `log_category.h` | `LOG_UI` |

Private files: `log_category.cpp`.

## Threading model

Nothing yet beyond the log category, which any thread may log under.

## Dependencies

`conjure::core`, `conjure::assets`, `conjure::platform`, `conjure::text`; forbidden: `conjure_ecs`, `conjure_scene`,
`conjure_scripting`, `conjure_physics`, `conjure_renderer`, `conjure_audio`.

## Testing

`tests/ui/` (`conjure_ui_tests`), one file per public header; the configure probes
`build.forbid_dependency_fails_configure` and `build.forbid_dependency_passes` prove the dependency rule.

```
python tools/build.py --target conjure_ui_tests
ctest --test-dir <build dir> -R "^ui\.|forbid_dependency"
```
