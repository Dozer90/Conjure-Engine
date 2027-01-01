---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# editor_workspace.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/editor_workspace.h` |
| C++ guides | [The editor](../guides/index.md), [The workspace UI](../guides/workspace-ui.md) |

<p>The workspace: what the editor window shows.</p>

## Structs

| File | Description |
|---|---|
| [`ui::editor_workspace::attach_target`](editor-workspace/ui-editor-workspace-attach-target.md) |  |
| [`ui::editor_workspace::panel_instance`](editor-workspace/ui-editor-workspace-panel-instance.md) |  |
| [`ui::editor_workspace::pending_action`](editor-workspace/ui-editor-workspace-pending-action.md) |  |
| [`ui::editor_workspace::play_front`](editor-workspace/ui-editor-workspace-play-front.md) |  |
| [`ui::editor_workspace::play_return`](editor-workspace/ui-editor-workspace-play-return.md) |  |
| [`ui::editor_workspace::script_diagnostic`](editor-workspace/ui-editor-workspace-script-diagnostic.md) | One diagnostic of the build Compile scripts ran and that failed (<code>script.compile</code>&#x27;s <code>COMPILE_FAILED</code>), as the Script errors dialog lists it. |
| [`ui::editor_workspace::script_location`](editor-workspace/ui-editor-workspace-script-location.md) |  |
| [`ui::menu_request`](editor-workspace/ui-menu-request.md) | A command the menu bar fires with a fixed argument set. |

## Classes

| File | Description |
|---|---|
| [`ui::editor_workspace`](editor-workspace/ui-editor-workspace.md) |  |

## Enumerations

### `ui::editor_workspace::dialog_kind` {#symbol-ui-editor-workspace-dialog-kind}

```cpp
enum class dialog_kind : u8 {
    NONE = 0,
    OPEN_PROJECT,
    NEW_PROJECT,
    OPEN_SCENE,
    IMPORT_ASSET,
    CREATE_FOLDER,
    CREATE_MATERIAL,
    CREATE_UI,
    IMPORT_MUSIC,
    IMPORT_SOUND,
    NEW_SCRIPT,
    SCRIPT_ERRORS,
    ATTACH_SCRIPT,
    WHICH_SCRIPT,
    COPY_SCRIPT,
    CREATE_PREFAB,
    UNSAVED_CHANGES,
    STOP_EXPORT,
    IMPORT_SETTINGS,
    ABOUT,
    MESSAGE
};
```

The workspace&#x27;s modal dialogs; one is up at a time (Save scene as has its own).

### `ui::editor_workspace::import_step` {#symbol-ui-editor-workspace-import-step}

```cpp
enum class import_step : u8 {
    ASK = 0,
    SHOW_PROGRESS,  // one frame naming the file before the synchronous import
    APPLY,
    DISCARD         // only once the action succeeds, in case the next question is cancelled
};
```

### `ui::editor_workspace::pending_kind` {#symbol-ui-editor-workspace-pending-kind}

```cpp
enum class pending_kind : u8 {
    OPEN_PROJECT = 0,   // File > Open project, File > Recent projects, the trust question's Trust and open
    CREATE_PROJECT,     // File > New project
    OPEN_SCENE,         // File > Open scene, a scene opened from the Assets panel
    NEW_SCENE,          // File > New scene
    CLOSE_PROJECT,      // File > Show Start Screen
    QUIT                // File > Quit, closing the window (request_close)
};
```

What raises the unsaved-changes prompt: an action that replaces the open scene or ends the session, held while the prompt asks, and before that while questions about an export or imports do (<code>ends_engine</code>).

### `ui::unsaved_choice` {#symbol-ui-unsaved-choice}

```cpp
enum class unsaved_choice : u8 {
    SAVE = 0,       // save the scene (Save scene as first when it has no file yet), then go on
    DISCARD,        // go on and lose the changes
    CANCEL          // do nothing
};
```

An answer to the unsaved-changes prompt.

## Forward Declarations

### `ui::editor_workspace::import_replacement` {#symbol-ui-editor-workspace-import-replacement}

```cpp
struct import_replacement;
```

### `ui::layout_menu_state` {#symbol-ui-layout-menu-state}

```cpp
struct layout_menu_state;
```

### `ui::layout_snapshot` {#symbol-ui-layout-snapshot}

```cpp
struct layout_snapshot;
```

### `ui::new_project_form` {#symbol-ui-new-project-form}

```cpp
class new_project_form;
```

### `ui::prefab_screen` {#symbol-ui-prefab-screen}

```cpp
class prefab_screen;
```

### `ui::support::folder_picker` {#symbol-ui-support-folder-picker}

```cpp
class folder_picker;
```

### `ui::support::prompt_tree` {#symbol-ui-support-prompt-tree}

```cpp
struct prompt_tree;
```

### `ui::support::tracked_command` {#symbol-ui-support-tracked-command}

```cpp
class tracked_command;
```

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-ui::DEFAULT_BOTTOM_HEIGHT"></a><code>ui::DEFAULT_BOTTOM_HEIGHT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">236.0</span>f</code> |  |
| <a id="variable-ui::DEFAULT_BOTTOM_LEFT_SHARE"></a><code>ui::DEFAULT_BOTTOM_LEFT_SHARE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1.45</span>f / <span class="mi">2.45</span>f</code> |  |
| <a id="variable-ui::DEFAULT_LEFT_WIDTH"></a><code>ui::DEFAULT_LEFT_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">262.0</span>f</code> | The default layout&#x27;s sizes at 100 % UI scale: the left column (Hierarchy), the right column (Inspector, Properties), the bottom row and the share of its width the left half takes (Assets, Persist, Profiler, History; Console and AI session take the rest), the mockup&#x27;s &quot;1.45fr 1fr&quot; either side of the 1 px splitter (946 of the 1599 px a 1600 px row leaves). They scale with the UI (the font size over 13 px). |
| <a id="variable-ui::DEFAULT_RIGHT_WIDTH"></a><code>ui::DEFAULT_RIGHT_WIDTH</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">340.0</span>f</code> |  |
| <a id="variable-ui::LAYOUT_FILE"></a><code>ui::LAYOUT_FILE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"project://.conjure/editor_<wbr>layout.ini"</span></code> | The project&#x27;s layout file, through the project:// mount. |

<!-- doc-content:notes:start -->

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
<a id="editor_workspace"></a>
<a id="editor_workspaceanswer_trust_prompt"></a>
<a id="editor_workspaceclose_panel"></a>
<a id="editor_workspacecreate_default_panels"></a>
<a id="editor_workspacedraw"></a>
<a id="editor_workspacedraw_menu_bar"></a>
<a id="editor_workspacedraw_save_as_modal"></a>
<a id="editor_workspacedraw_trust_prompt"></a>
<a id="editor_workspacedrawers"></a>
<a id="editor_workspaceeditor_workspace"></a>
<a id="editor_workspaceeditor_workspace_1"></a>
<a id="editor_workspacefind_panel"></a>
<a id="editor_workspaceframes_drawn"></a>
<a id="editor_workspacehandle_global_shortcuts"></a>
<a id="editor_workspacelayout_file"></a>
<a id="editor_workspaceload_layout_once"></a>
<a id="editor_workspacemdrawers"></a>
<a id="editor_workspacemenu_requests"></a>
<a id="editor_workspacemframesdrawn"></a>
<a id="editor_workspaceminstances"></a>
<a id="editor_workspacemlayoutfile"></a>
<a id="editor_workspacemlayoutloaded"></a>
<a id="editor_workspacempanels"></a>
<a id="editor_workspacemsaveaserror"></a>
<a id="editor_workspacemsaveasopenrequested"></a>
<a id="editor_workspacemsaveaspath"></a>
<a id="editor_workspacemsaveaspending"></a>
<a id="editor_workspacemshowdemo"></a>
<a id="editor_workspacemtrustprompterror"></a>
<a id="editor_workspaceopen_panel"></a>
<a id="editor_workspaceopen_panel_count"></a>
<a id="editor_workspaceoperator"></a>
<a id="editor_workspacepanel_instance"></a>
<a id="editor_workspacepanel_instancename"></a>
<a id="editor_workspacepanel_instancepanel"></a>
<a id="editor_workspacepanels"></a>
<a id="editor_workspacerequest_save_scene"></a>
<a id="editor_workspacerequest_save_scene_as"></a>
<a id="editor_workspacesave_as_error"></a>
<a id="editor_workspacesave_as_path"></a>
<a id="editor_workspacesave_as_pending"></a>
<a id="editor_workspacesave_layout"></a>
<a id="editor_workspacesave_scene_as"></a>
<a id="editor_workspaceset_layout_file"></a>
<a id="editor_workspacesync_module_panels"></a>
<a id="editor_workspacetrust_prompt_error"></a>
<a id="editor_workspaceupdate"></a>
<a id="extension-points"></a>
<a id="functions"></a>
<a id="internals-and-algorithms"></a>
<a id="menu_request"></a>
<a id="menu_requestargs"></a>
<a id="menu_requestcommand"></a>
<a id="structs-and-types"></a>
<a id="symbol-kit-modal-dialog"></a>
<a id="symbol-ui-project-flow-project-template"></a>
<a id="tests"></a>
<a id="threading-model"></a>
<a id="uieditor_workspace"></a>
<a id="uieditor_workspaceanswer_trust_prompt"></a>
<a id="uieditor_workspaceclose_panel"></a>
<a id="uieditor_workspacecreate_default_panels"></a>
<a id="uieditor_workspacedraw"></a>
<a id="uieditor_workspacedraw_menu_bar"></a>
<a id="uieditor_workspacedraw_save_as_modal"></a>
<a id="uieditor_workspacedraw_trust_prompt"></a>
<a id="uieditor_workspacedrawers"></a>
<a id="uieditor_workspaceeditor_workspace"></a>
<a id="uieditor_workspaceeditor_workspace_1"></a>
<a id="uieditor_workspacefind_panel"></a>
<a id="uieditor_workspaceframes_drawn"></a>
<a id="uieditor_workspacehandle_global_shortcuts"></a>
<a id="uieditor_workspacelayout_file"></a>
<a id="uieditor_workspaceload_layout_once"></a>
<a id="uieditor_workspacemdrawers"></a>
<a id="uieditor_workspacemenu_requests"></a>
<a id="uieditor_workspacemframesdrawn"></a>
<a id="uieditor_workspaceminstances"></a>
<a id="uieditor_workspacemlayoutfile"></a>
<a id="uieditor_workspacemlayoutloaded"></a>
<a id="uieditor_workspacempanels"></a>
<a id="uieditor_workspacemsaveaserror"></a>
<a id="uieditor_workspacemsaveasopenrequested"></a>
<a id="uieditor_workspacemsaveaspath"></a>
<a id="uieditor_workspacemsaveaspending"></a>
<a id="uieditor_workspacemshowdemo"></a>
<a id="uieditor_workspacemtrustprompterror"></a>
<a id="uieditor_workspaceopen_panel"></a>
<a id="uieditor_workspaceopen_panel_count"></a>
<a id="uieditor_workspaceoperator"></a>
<a id="uieditor_workspacepanel_instance"></a>
<a id="uieditor_workspacepanel_instancename"></a>
<a id="uieditor_workspacepanel_instancepanel"></a>
<a id="uieditor_workspacepanels"></a>
<a id="uieditor_workspacerequest_save_scene"></a>
<a id="uieditor_workspacerequest_save_scene_as"></a>
<a id="uieditor_workspacesave_as_error"></a>
<a id="uieditor_workspacesave_as_path"></a>
<a id="uieditor_workspacesave_as_pending"></a>
<a id="uieditor_workspacesave_layout"></a>
<a id="uieditor_workspacesave_scene_as"></a>
<a id="uieditor_workspaceset_layout_file"></a>
<a id="uieditor_workspacesync_module_panels"></a>
<a id="uieditor_workspacetrust_prompt_error"></a>
<a id="uieditor_workspaceupdate"></a>
<a id="uimenu_request"></a>
<a id="uimenu_requestargs"></a>
<a id="uimenu_requestcommand"></a>
<a id="variables-and-properties"></a>
<!-- doc-legacy-anchors:end -->
