---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# project_settings_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/project_settings_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The Project settings panel (registry name &quot;<code>project_settings</code>&quot;), drawn with the widget kit alone: the open project&#x27;s <code>project.json</code>, as <code>project.info</code> and the file describe it, in a <code><a href="../../kit/containers/kit-property-grid.html">kit::property_grid</a></code>. The first section, Project, is the project itself (its folder, name, version, engine version, startup scene, asset and cooked roots, under a note, wrapped to the panel&#x27;s width, that says when a change applies), then one section per settings object of the file (window, time, physics, rendering, audio, assets, scripting, modules, extensions) and one for the scene&#x27;s layer names. Sections and rows read as people read them, in sentence words (<code>display_text.h</code>: &quot;Window&quot;, &quot;Max fixed steps per frame&quot;). A row&#x27;s tooltip says what the setting does (editor/core/property_help.h); a right click on the row offers &quot;Copy name in <code>project.json</code>&quot;, its member&#x27;s name in the file (&quot;<code>time.max_fixed_steps_per_frame</code>&quot;). A section without a member (no layer named, no module&#x27;s extension) says &quot;None&quot;, as an empty list does. The body runs from edge to edge (<code>kit::panel_shell::set_flush</code>), as the Inspector&#x27;s in the same dock node.</p>

## Structs

| File | Description |
|---|---|
| [`ui::project_settings_panel::defaults_problem`](project-settings-panel/ui-project-settings-panel-defaults-problem.md) | A problem of the file&#x27;s <code>rendering.defaults</code> the lenient load found: the row, group or Defaults header it shows under (a <code>field_pointer</code>, &quot;/rendering/defaults/ssao/radius&quot;) and its note (&quot;&lt;pointer&gt;: &lt;reason&gt;&quot;). |

## Classes

| File | Description |
|---|---|
| [`ui::project_settings_panel`](project-settings-panel/ui-project-settings-panel.md) |  |

## Forward Declarations

### `ui::project_list_sections` {#symbol-ui-project-list-sections}

```cpp
class project_list_sections;
```

### `ui::project_settings_panel::default_row` {#symbol-ui-project-settings-panel-default-row}

```cpp
struct default_row;
```

What one Defaults row draws (the renderer&#x27;s types, defined in the .cpp where the renderer is in the build).

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
