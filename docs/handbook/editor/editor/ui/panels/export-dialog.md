---
kind: header
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md)

# export_dialog.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/panels/export_dialog.h` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

<p>The export dialog: the output directory, the <code>project.export</code> command and the progress events it emits. An export is always a Distribution export, so there is no configuration to choose. Each dialog owns its export&#x27;s state; the event client and the sinks it registers are released when the export completes or the dialog is destroyed, whichever comes first. It is drawn with the widget kit alone. The form becomes the running export&#x27;s steps in place, each with what it logged. The window keeps one height from the export&#x27;s first frame to its last. An export that a client of the AI protocol started is shown the same way. A folder that holds an exported game is replaced only after a question: the command refuses it first and names it, and Replace sends the command again with &quot;overwrite&quot;.</p>

## Structs

| File | Description |
|---|---|
| [`ui::export_dialog::step_row`](export-dialog/ui-export-dialog-step-row.md) |  |

## Classes

| File | Description |
|---|---|
| [`ui::export_dialog`](export-dialog/ui-export-dialog.md) |  |

## Type Aliases

### `ui::export_dialog::backend` {#symbol-ui-export-dialog-backend}

```cpp
using backend = engine::rhi_backend_choice;
```

## Forward Declarations

### `ui::export_dialog::export_state` {#symbol-ui-export-dialog-export-state}

```cpp
struct export_state;
```

### `ui::include_files` {#symbol-ui-include-files}

```cpp
class include_files;
```

## Implementation Notes

<!-- doc-content:notes:start -->
The dialog sends `project.export` with its output directory alone, so the editor decides where the runtime comes from:
an editor installed from a package copies its own `player/` folder, and an editor built from source copies none
([The AI control protocol](../../guides/ai-protocol.md#deleting-scenes-and-exporting) describes both). While the
export runs, the dialog shows the last `progress` event: the step in words, or, in the warning colour, what the export
waits for. **Cancel** sends `project.cancel_export`. An answer of `CANCELLED` is no failure: the steps stay with how far
the export came, and **Back** leads to the form. Closing the panel stops nothing.

An export that a client of the AI protocol started is shown the same way, from the frame in which `update` finds
`editor_context::export_cancel_flag()` set. The dialog begins at `editor_context::last_export_status()`, because the
export may have run its first step, or told what it waits for, before the dialog listened. Its answer goes to that
client, so the dialog tells from the last step whether it worked, and names neither its folder nor its warnings. A
**Replace** pressed after such an export has begun starts nothing, and a line in the error colour says that another
export is running, until that one has ended.

When the dialog's own export finishes, the dialog lists each of its warnings under the status line, in the warning colour: a runtime that was
not copied, for example, or a game folder that cannot start as it is. The next export clears them.
<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->

<!-- doc-legacy-anchors:start -->
<a id="constructors"></a>
<a id="constructors-and-destructors"></a>
<a id="declaration-summaries"></a>
<a id="dependencies"></a>
<a id="direct-header-dependencies"></a>
<a id="export_dialog"></a>
<a id="export_dialogdraw_contents"></a>
<a id="export_dialogexport_dialog"></a>
<a id="export_dialogexport_dialog_1"></a>
<a id="export_dialogexport_state"></a>
<a id="export_dialogis_running"></a>
<a id="export_dialogmcontext"></a>
<a id="export_dialogmdirectory"></a>
<a id="export_dialogmprogress"></a>
<a id="export_dialogmrunning"></a>
<a id="export_dialogmstate"></a>
<a id="export_dialogmstatus"></a>
<a id="export_dialogrelease_callbacks"></a>
<a id="export_dialogset_directory"></a>
<a id="export_dialogstart_export"></a>
<a id="export_dialogstatus"></a>
<a id="export_dialogupdate"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="structs-and-types"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uiexport_dialog"></a>
<a id="uiexport_dialogdraw_contents"></a>
<a id="uiexport_dialogexport_dialog"></a>
<a id="uiexport_dialogexport_dialog_1"></a>
<a id="uiexport_dialogexport_state"></a>
<a id="uiexport_dialogis_running"></a>
<a id="uiexport_dialogmcontext"></a>
<a id="uiexport_dialogmdirectory"></a>
<a id="uiexport_dialogmprogress"></a>
<a id="uiexport_dialogmrunning"></a>
<a id="uiexport_dialogmstate"></a>
<a id="uiexport_dialogmstatus"></a>
<a id="uiexport_dialogrelease_callbacks"></a>
<a id="uiexport_dialogset_directory"></a>
<a id="uiexport_dialogstart_export"></a>
<a id="uiexport_dialogstatus"></a>
<a id="uiexport_dialogupdate"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
