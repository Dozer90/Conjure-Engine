---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# start_screen.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/start_screen.h` |
| C++ guides | [The editor](../guides/index.md), [The workspace UI](../guides/workspace-ui.md) |

<p>The start screen: what the workspace shows instead of the dockspace, the panels and the status bar while no project is open (an editor started without --project, or a windowed one whose --project could not be opened: the first draw shows why, <code>editor_host::startup_problem</code>, as the Open problem). Under Conjure&#x27;s wordmark and the version are three tabs. Recent Projects lists the recent projects of the user configuration (<code>editor_user_settings::recentProjects</code>, most recent first), each with its icon (the picture its file names, or Conjure&#x27;s), its file and when it was last opened; one whose folder no longer holds a project file is dimmed and marked missing. A click or Enter opens a project; its context menu also shows it in the file manager or takes it off the list. Example Projects offers games to start from. New Project holds the form that File &gt; New Project shows too (<code>project.create</code>, then <code>project.open</code>). Open Project... beside the tabs asks the system&#x27;s file dialog for a .cnjr file. Opening restarts the engine at the end of the frame (<code><a href="../editor-application/editor-application.html">editor_application</a></code>), which brings a new UI layer, a new workspace and a new start screen. It is drawn with the widget kit, in a column centred in the work area. Main thread only.</p>

## Structs

| File | Description |
|---|---|
| [`ui::start_screen_entry`](start-screen/ui-start-screen-entry.md) | One recent project as the start screen lists it. |

## Classes

| File | Description |
|---|---|
| [`ui::start_screen`](start-screen/ui-start-screen.md) |  |

## Enumerations

### `ui::start_screen::tab` {#symbol-ui-start-screen-tab}

```cpp
enum class tab : u8 {
    RECENT = 0,
    EXAMPLES,
    NEW
};
```

## Forward Declarations

### `kit::wordmark` {#symbol-kit-wordmark}

```cpp
class wordmark;
```

### `ui::example_projects` {#symbol-ui-example-projects}

```cpp
class example_projects;
```

### `ui::new_project_form` {#symbol-ui-new-project-form}

```cpp
class new_project_form;
```

### `ui::project_flow::recent_files` {#symbol-ui-project-flow-recent-files}

```cpp
class recent_files;
```

### `ui::recent_icons` {#symbol-ui-recent-icons}

```cpp
class recent_icons;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
