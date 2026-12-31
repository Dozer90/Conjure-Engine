---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# project_settings_panel.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/project_settings_panel.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The Project Settings window (registry name &quot;<code>project_settings</code>&quot;), drawn with the widget kit alone: the open project&#x27;s <code>project.json</code> in a window of its own (<code>kit::panel_shell::set_window</code>) with a search and a list of pages at its left. Project is the project itself (its name, version, and startup scene; its icon in the sizes and shapes the systems show; then its folder, the engine it was made with, and its two roots); Window, Time, Layers, and Extensions follow; and the Modules group has a page per settings object of a module, Sound Groups being on Audio&#x27;s. A row&#x27;s tooltip says what the setting does (editor/core/property_help.h); a right click on the row offers &quot;Copy name in <code>project.json</code>&quot;, its member&#x27;s name in the file (&quot;<code>time.max_fixed_steps_per_frame</code>&quot;). A page without a member says &quot;None&quot;, as an empty list does.</p>

## Structs

| File | Description |
|---|---|
| [`ui::project_settings_panel::defaults_problem`](project-settings-panel/ui-project-settings-panel-defaults-problem.md) | A problem of the file&#x27;s <code>rendering.defaults</code> the lenient load found: the row, group or Defaults header it shows under (a <code>field_pointer</code>, &quot;/rendering/defaults/ssao/radius&quot;) and its note (&quot;&lt;pointer&gt;: &lt;reason&gt;&quot;). |

## Classes

| File | Description |
|---|---|
| [`ui::project_settings_panel`](project-settings-panel/ui-project-settings-panel.md) |  |

## Enumerations

### `ui::settings_match` {#symbol-ui-settings-match}

```cpp
enum class settings_match : u8;
```

## Forward Declarations

### `ui::include_files` {#symbol-ui-include-files}

```cpp
class include_files;
```

### `ui::project_icon` {#symbol-ui-project-icon}

```cpp
class project_icon;
```

### `ui::project_list_sections` {#symbol-ui-project-list-sections}

```cpp
class project_list_sections;
```

### `ui::project_settings_panel::default_row` {#symbol-ui-project-settings-panel-default-row}

```cpp
struct default_row;
```

What one Defaults row draws (the renderer&#x27;s types, defined in the .cpp where the renderer is in the build).

### `ui::project_settings_panel::ui_settings` {#symbol-ui-project-settings-panel-ui-settings}

```cpp
struct ui_settings;
```

### `ui::settings_window` {#symbol-ui-settings-window}

```cpp
class settings_window;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
