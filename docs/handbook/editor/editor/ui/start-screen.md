---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# start_screen.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/start_screen.h` |
| C++ guides | [The editor](../guides/index.md), [The workspace UI](../guides/workspace-ui.md) |

<p>The start screen: what the workspace shows instead of the dockspace and the panels while no project is open (an editor started without --project, or a windowed one whose --project could not be opened: the first draw shows why, <code>editor_host::startup_problem</code>, as the Open problem). It lists the recent projects of the user configuration (<code>editor_user_settings::recentProjects</code>, most recent first; a project whose folder no longer holds a project file is marked missing and can be removed from it) and offers Open (a folder path, <code>project.open</code>) and New (a name and the folder to create it in, <code>project.create</code> then <code>project.open</code>). Opening restarts the engine at the end of the frame (<code><a href="../editor-application/editor-application.html">editor_application</a></code>), which brings a new UI layer, a new workspace and a new start screen. It is drawn with the widget kit, in a column centred in the work area: the version, Open, New, then the recent projects, each with Open and Remove under its index (the keys below) and its folder shown in the column&#x27;s width with its end, which tells projects apart, kept (the start gives way to an ellipsis). Main thread only.</p>

## Structs

| File | Description |
|---|---|
| [`ui::start_screen_entry`](start-screen/ui-start-screen-entry.md) | One recent project as the start screen lists it. |

## Classes

| File | Description |
|---|---|
| [`ui::start_screen`](start-screen/ui-start-screen.md) |  |

## Forward Declarations

### `ui::project_flow::recent_files` {#symbol-ui-project-flow-recent-files}

```cpp
class recent_files;
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
