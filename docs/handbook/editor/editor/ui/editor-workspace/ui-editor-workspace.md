---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [editor_workspace.h](../editor-workspace.md)

# ui::editor_workspace
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/editor_workspace.h` |
| Source File Path | `engine/src/editor/ui/editor_workspace.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The workspace UI](../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API editor_workspace
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">editor_workspace();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~editor_workspace();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">DROP_<wbr>NOT_<wbr>TAKEN_<wbr>LINE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Drop files on the Assets panel to import them."</span></code></td><td>The Console line (<code>INFO</code>) of a drop the editor did not import: dropped elsewhere than on the Assets panel, with the panel closed or behind another tab, with a menu or dialog open, or held past <code>DROP_POSITION_WAIT_FRAMES</code> without a pointer position.</td></tr>
<tr><td>public</td><td><code class="signature">DROP_<wbr>POSITION_<wbr>WAIT_<wbr>FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">6</span></code></td><td>How many draws a drop waits for the pointer&#x27;s position while the platform has not told it (Wayland gives none with a drop, only with the next motion): past them the drop is let go.</td></tr>
<tr><td>private</td><td><code class="signature">mAfterPrefab</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="ui-editor-workspace-pending-action.html">pending_<wbr>action</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAssetPicker</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-panel.html">asset_<wbr>picker</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Attach<wbr>Editing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Attach<wbr>Listing</code></td><td><code class="signature"><a href="../../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAttachScene</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Attach<wbr>Targets</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-editor-workspace-attach-target.html">attach_<wbr>target</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Compile<wbr>Request</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>tracked_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Confirmed<wbr>Rename</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../../editor-context.html">project_<wbr>rename</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Default<wbr>Layout<wbr>Pending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Default<wbr>Layouts<wbr>Built</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Default<wbr>Tabs<wbr>Frames</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDialog</code></td><td><code class="signature"><a href="../editor-workspace.html#symbol-ui-editor-workspace-dialog-kind">dialog_kind</a></code></td><td><code class="signature">dialog_<wbr>kind::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dialog<wbr>Entity</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dialog<wbr>Entity<wbr>Name</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDialogField</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dialog<wbr>Open<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dialog<wbr>Problem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dialog<wbr>Second<wbr>Field</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDockChrome</code></td><td><code class="signature"><a href="../../kit/containers/kit-dock-chrome.html">kit::dock_chrome</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDrawers</code></td><td><code class="signature"><a href="../property-drawer/ui-property-drawer-registry.html">property_drawer_registry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drawn<wbr>Chromes</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><span class="k">const</span> <a href="../../kit/containers/kit-panel-chrome.html">kit::<wbr>panel_<wbr>chrome</a> *&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dropped<wbr>Files</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drop<wbr>Wait<wbr>Frames</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFramesDrawn</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrontFocus</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrontFrames</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGameOwnsF5</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInPlay</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInstances</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-editor-workspace-panel-instance.html">panel_<wbr>instance</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLayoutFile</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Layout<wbr>Loaded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Layout<wbr>Reset<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLayouts</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">layout_<wbr>menu_<wbr>state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Layout<wbr>Save<wbr>Failed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Lists<wbr>Focused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Lists<wbr>Question</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLocate</code></td><td><code class="signature"><a href="ui-editor-workspace-script-location.html">script_location</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLocateTree</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>prompt_<wbr>tree</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLocation</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>folder_<wbr>picker</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMessage</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Missing<wbr>Recent</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Consumer</code></td><td><code class="signature"><span class="k">const</span> <a href="../../editor-module-consumer/editor-module-consumer.html">editor_<wbr>module_<wbr>consumer</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Panels<wbr>Changed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Panels<wbr>Subscription</code></td><td><code class="signature"><a href="../../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNewProject</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">new_<wbr>project_<wbr>form</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Open<wbr>Diagnostic</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPanels</code></td><td><code class="signature"><a href="../editor-panel/ui-panel-registry.html">panel_registry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Panels<wbr>To<wbr>Hide</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Panel<wbr>To<wbr>Front</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPanelToShow</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPending</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="ui-editor-workspace-pending-action.html">pending_<wbr>action</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Import<wbr>Query</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../../editor-context.html#symbol-editor-context-pending-import-query">editor_<wbr>context::<wbr>pending_<wbr>import_<wbr>query</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>List<wbr>Query</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../../editor-context.html#symbol-editor-context-pending-list-query">editor_<wbr>context::<wbr>pending_<wbr>list_<wbr>query</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinsAdopted</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinsSeen</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlayReturn</code></td><td><code class="signature"><a href="ui-editor-workspace-play-return.html">play_return</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prefab<wbr>Message<wbr>Waiting</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prefab<wbr>Request</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>tracked_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prefab<wbr>Screen</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">prefab_<wbr>screen</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Start<wbr>Screen</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrompts</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../prompt/ui-prompt.html">prompt</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPromptShown</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Properties<wbr>Focus</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecentPaths</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRecovery</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../prompt/ui-prompts-recovery.html">prompts::<wbr>recovery</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Recovery<wbr>Error</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Recovery<wbr>Saving</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Recovery<wbr>Scene</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Replace<wbr>Import</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">import_<wbr>replacement</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Retiring<wbr>Pictures</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-panel/ui-editor-panel.html">editor_<wbr>panel</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevealGame</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSaveAsError</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Save<wbr>As<wbr>Open<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSaveAsPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Save<wbr>As<wbr>Pending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSavedLayout</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Saved<wbr>Open<wbr>States</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>pair&lt;<wbr>std::<wbr>string,<wbr> <span class="k">bool</span>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Save<wbr>Location</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>folder_<wbr>picker</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSaveName</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneChoice</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneList</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>To<wbr>Ask<wbr>Again</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">std::<wbr>make_<wbr>shared&lt;<wbr>std::<wbr>string&gt;()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Choice</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Classes</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Diagnostics</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-editor-workspace-script-diagnostic.html">script_<wbr>diagnostic</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Document</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Document<wbr>Revision</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Errors<wbr>Waiting</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Message<wbr>Waiting</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>List</code></td><td><code class="signature">std::shared_ptr&lt;<a href="../prompt/ui-prompt.html">prompt</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>Names</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>Pair</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>Problem</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Open<wbr>Refusal</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Template</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Settings<wbr>Context</code></td><td><code class="signature"><span class="k">void</span> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Settings<wbr>Hook</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mShownDialog</code></td><td><code class="signature"><a href="../editor-workspace.html#symbol-ui-editor-workspace-dialog-kind">dialog_kind</a></code></td><td><code class="signature">dialog_<wbr>kind::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Show<wbr>Ui<wbr>On<wbr>Start</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStartScreen</code></td><td><code class="signature"><a href="../start-screen/ui-start-screen.html">start_screen</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStatusBar</code></td><td><code class="signature"><a href="../status-bar/ui-status-bar.html">status_bar</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSwitching</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tab<wbr>Menu<wbr>Anchor</code></td><td><code class="signature"><a href="../../kit/layout/kit-rect.html">kit::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tab<wbr>Menu<wbr>Panel</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTextScene</code></td><td><code class="signature">std::optional&lt;<a href="../../../../engine/core/types.html#symbol-u64">u64</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTextSession</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mToolbar</code></td><td><code class="signature"><a href="../panels/toolbar-panel/ui-toolbar-panel.html">toolbar_panel</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Trust<wbr>Prompt<wbr>Error</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ui<wbr>Registry<wbr>Revision</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Duplicate</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Import</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../editor-workspace.html">import_<wbr>replacement</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Label</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Message<wbr>Waiting</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Request</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-workspace.html">support::<wbr>tracked_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Unasked</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mValueMoment</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../protocol/protocol-message/scene-moment.html">scene_<wbr>moment</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `answer_trust_prompt` {#function-answer-trust-prompt}

<div class="function-declaration" id="function-answer-trust-prompt-1"><pre><code><span class="k">bool</span> answer_trust_prompt(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> trust);</code></pre></div>

<p>Answers the question the context&#x27;s <code>trust_prompt()</code> asks; <code>false</code>, and nothing happens, when it asks none. With <code>trust</code> (the &quot;Trust and open&quot; button) the project is trusted through <code>project.trust</code> and then opened through <code>project.open</code>, the same two requests a protocol client sends: <code>true</code> when both were accepted. A <code>project.trust</code> that fails leaves the question open and its error in <code><a href="#function-trust-prompt-error-1">trust_prompt_error</a>()</code>; a <code>project.open</code> that fails afterwards (playing, say) is logged like any menu command, and the project stays trusted. While editing, the open goes through the same questions as File &gt; Open project. With <code>trust</code> while another question or Save scene as holds an action (a Quit, say), nothing is recorded, the question stays up and <code><a href="#function-trust-prompt-error-1">trust_prompt_error</a>()</code> asks for that answer first: <code>false</code>. Without <code>trust</code> (&quot;Cancel&quot;) the question is closed, nothing is recorded and the editor stays as it is: <code>true</code>.</p>

#### `answer_trust_prompt_in_safe_mode` {#function-answer-trust-prompt-in-safe-mode}

<div class="function-declaration" id="function-answer-trust-prompt-in-safe-mode-1"><pre><code><span class="k">bool</span> answer_trust_prompt_in_safe_mode(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Answers the same question with &quot;Open in Safe Mode&quot;: the project opens without running its scripts or loading its modules (<code>editor_context::safe_mode</code>), and no trust is recorded. The open goes through the same questions as File &gt; Open project, and waits for a held action as Trust and Open does: <code>false</code>, with <code><a href="#function-trust-prompt-error-1">trust_prompt_error</a>()</code> saying what to answer first. False too when nothing is asked, or when the open is refused, which a message shows.</p>

#### `assets_importing` {#function-assets-importing}

<div class="function-declaration" id="function-assets-importing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> assets_importing() <span class="k">noexcept</span>;</code></pre></div>

<p>True while the Assets panel imports a drop (its progress dialog is up): the global shortcuts wait.</p>

#### `bring_forward` {#function-bring-forward}

<div class="function-declaration" id="function-bring-forward-1"><pre><code><span class="k">bool</span> bring_forward(
    std::string_view name);</code></pre></div>

<p>Brings a registered panel forward without taking the focus: opens it as <code><a href="#function-open-panel-1">open_panel</a>()</code> does, then over the next few frames, once its window is in its dock node&#x27;s tab bar, selects its tab there. The focus moves with the tab only when the focused window is in that node (as a click on the tab would move it); a floating window is put in front of the others. What a new pin does with the Persist panel while playing or paused. False when unknown. A later request replaces one not carried out yet.</p>

#### `close_panel` {#function-close-panel}

<div class="function-declaration" id="function-close-panel-1"><pre><code><span class="k">bool</span> close_panel(
    std::string_view name);</code></pre></div>

<p>Destroys a panel instance (the Window menu and the tab&#x27;s context menu only hide one). False when there is none.</p>

#### `create_default_panels` {#function-create-default-panels}

<div class="function-declaration" id="function-create-default-panels-1"><pre><code><span class="k">void</span> create_default_panels(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Registers the built-in panels and instantiates the ones open by default.</p>

#### `default_layout_pending` {#function-default-layout-pending}

<div class="function-declaration" id="function-default-layout-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> default_layout_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the default layout is due but not built yet (no layout, or the display was degenerate).</p>

#### `default_layouts_built` {#function-default-layouts-built}

<div class="function-declaration" id="function-default-layouts-built-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> default_layouts_built() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many times this workspace built the default layout.</p>

#### `dialog_problem` {#function-dialog-problem}

<div class="function-declaration" id="function-dialog-problem-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;dialog_problem() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The sentence a dialog shows under its fields after a failure (&quot;&quot; when none).</p>

#### `dockspace_id` {#function-dockspace-id}

<div class="function-declaration" id="function-dockspace-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-u32">u32</a> dockspace_id() <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui id (ImGuiID) of the workspace&#x27;s dockspace node.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><span class="k">void</span> draw(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Draws the workspace: with a project the dockspace, the menu bar, the toolbar, the status bar, every open panel, the tab&#x27;s context menu and the dialogs; without one the menu bar, the start screen and, when they are open, the Themes panel, with its tab&#x27;s context menu, and the Preferences window. Either way the project trust question while the context&#x27;s <code>trust_prompt()</code> asks it. A module that came, went or was reloaded since <code><a href="#function-update-1">update</a>()</code> has its panels made again before any panel draws. Call inside an ImGui frame (nothing happens outside one).</p>

#### `drawers` {#function-drawers}

<div class="function-declaration" id="function-drawers-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../property-drawer/ui-property-drawer-registry.html">property_drawer_registry</a> &amp;drawers() <span class="k">noexcept</span>;</code></pre></div>

#### `drop_files` {#function-drop-files}

<div class="function-declaration" id="function-drop-files-1"><pre><code><span class="k">void</span> drop_files(
    std::span&lt;<span class="k">const</span> std::string&gt; paths);</code></pre></div>

<p>Files dropped on the editor window (<code><a href="../../../../engine/platform/event/drop-files-event.html">platform::drop_files_event</a></code>; UTF-8 paths, copied). The next draw with a project offers them to the Assets panel (<code>asset_browser_panel::offer_drop</code>), which imports them when they were dropped on it, and withdraws them once the panels drew: a drop anywhere else, with the panel closed or behind another tab, or with a menu or dialog open is not imported, and logs <code>DROP_NOT_TAKEN_LINE</code> once. While the pointer&#x27;s position is unknown (<code>kit::mouse_position</code>, as on Wayland until the next motion) the drop waits up to <code>DROP_POSITION_WAIT_FRAMES</code> draws and is then let go with the same line. Without a project nothing is kept, and nothing is logged.</p>

#### `export_question_pending` {#function-export-question-pending}

<div class="function-declaration" id="function-export-question-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> export_question_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the question &quot;An export is running. Stop it?&quot; holds an action.</p>

#### `find_panel` {#function-find-panel}

<div class="function-declaration" id="function-find-panel-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-panel/ui-editor-panel.html">editor_panel</a> *find_panel(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

#### `frames_drawn` {#function-frames-drawn}

<div class="function-declaration" id="function-frames-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> frames_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `import_question_pending` {#function-import-question-pending}

<div class="function-declaration" id="function-import-question-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> import_question_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a quit or project switch waits for Apply, Discard or Cancel on unapplied import settings.</p>

#### `instance_count` {#function-instance-count}

<div class="function-declaration" id="function-instance-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> instance_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The panels instantiated so far, open or hidden.</p>

#### `layout_file` {#function-layout-file}

<div class="function-declaration" id="function-layout-file-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;layout_file() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `layout_reset_pending` {#function-layout-reset-pending}

<div class="function-declaration" id="function-layout-reset-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> layout_reset_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `load_layout` {#function-load-layout}

<div class="function-declaration" id="function-load-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; load_layout(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Loads the layout file into the current ImGui context (ImGui&#x27;s ini text plus the open panels) and decides whether the default layout is due: when there is no file, or it holds no dock state for the dockspace. A file that cannot be read is one <code>WARN</code> and the default layout. Without a project or a layout file only that decision is taken. <code>INVALID_STATE</code> without an ImGui context.</p>

#### `menu_requests` {#function-menu-requests}

<div class="function-declaration" id="function-menu-requests-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::vector&lt;<a href="ui-menu-request.html">menu_request</a>&gt; menu_requests();</code></pre></div>

<p>Every request the menus fire with fixed arguments, as the menus send them (the items that build their arguments at click time, such as Delete, Open scene, Attach script or Create prefab, are not listed, nor is Compile scripts, whose <code>script.compile</code> goes through a tracked request and is followed by <code>script.reload</code> once the build succeeded). Tests validate them against the command registry&#x27;s schemas.</p>

#### `offer_drop_if_placed` {#function-offer-drop-if-placed}

<div class="function-declaration" id="function-offer-drop-if-placed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> offer_drop_if_placed();</code></pre></div>

<p>The drop step of <code><a href="#function-draw-1">draw</a>()</code>, before the panels draw: offers the dropped files, holds them while the pointer&#x27;s position is unknown, or lets them go once the hold ran out. True when they were offered.</p>

#### `offer_dropped_files` {#function-offer-dropped-files}

<div class="function-declaration" id="function-offer-dropped-files-1"><pre><code><span class="k">bool</span> offer_dropped_files(
    std::span&lt;<span class="k">const</span> std::string&gt; paths);</code></pre></div>

<p>Offers the paths to the Assets panel (<code>asset_browser_panel::offer_drop</code>): <code><a href="#function-draw-1">draw</a>()</code> offers the files dropped since the last draw before the panels draw (once the pointer&#x27;s position is known or the wait is over), then withdraws them (<code>withdraw_dropped_files</code>). False when there is no Assets panel to offer them to.</p>

#### `open_assets_folder` {#function-open-assets-folder}

<div class="function-declaration" id="function-open-assets-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string open_assets_folder(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The Assets panel&#x27;s open folder, where Import... and Create&#x27;s items put what they make (<code>asset_browser_panel::import_folder</code>); &quot;&quot; for the top of assets://, or without the panel.</p>

#### `open_panel` {#function-open-panel}

<div class="function-declaration" id="function-open-panel-1"><pre><code><span class="k">bool</span> open_panel(
    std::string_view name);</code></pre></div>

<p>Shows a registered panel, instantiating it the first time (its window&#x27;s identity is &quot;###&lt;name&gt;&quot;). False when unknown. Safe while the panels are being drawn: the new panel draws in the same frame.</p>

#### `open_panel_count` {#function-open-panel-count}

<div class="function-declaration" id="function-open-panel-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> open_panel_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The panels that are instantiated and open (hidden instances are not counted).</p>

#### `panel_to_front` {#function-panel-to-front}

<div class="function-declaration" id="function-panel-to-front-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view panel_to_front() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The panel <code><a href="#function-bring-forward-1">bring_forward</a>()</code> is bringing forward; &quot;&quot; when none.</p>

#### `panel_to_show` {#function-panel-to-show}

<div class="function-declaration" id="function-panel-to-show-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view panel_to_show() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The panel <code><a href="#function-show-panel-1">show_panel</a>()</code> will bring to the front at its next draw; &quot;&quot; when none.</p>

#### `panels` {#function-panels}

<div class="function-declaration" id="function-panels-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-panel/ui-panel-registry.html">panel_registry</a> &amp;panels() <span class="k">noexcept</span>;</code></pre></div>

#### `request_close` {#function-request-close}

<div class="function-declaration" id="function-request-close-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> request_close(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The window was asked to close (its close button, Alt+<code>F4</code>; the UI layer&#x27;s <code>layer::on_close_request</code>). True when a question about an export, import settings or scene changes holds a quit, or a question or Save scene as is up already. False when nothing needs asking and the caller can quit as it would.</p>

#### `request_create_project` {#function-request-create-project}

<div class="function-declaration" id="function-request-create-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_create_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view parentFolder,
    std::string_view name);</code></pre></div>

<p>File &gt; New project: checks the name and the folder to create the project in, then sends <code>project.create</code> for &lt;<code>parentFolder</code>&gt;/&lt;name&gt; and <code>project.open</code> after the same questions as <code>request_open_project</code>. The project starts from the template chosen in the dialog (Simple until one was). Fails like <code>request_open_project</code> (<code>ALREADY_EXISTS</code> for a folder in the way).</p>

#### `request_layout_reset` {#function-request-layout-reset}

<div class="function-declaration" id="function-request-layout-reset-1"><pre><code><span class="k">void</span> request_layout_reset() <span class="k">noexcept</span>;</code></pre></div>

<p>Asks for the default layout: at the start of the next draw, before the dockspace is submitted, the dock state is rebuilt as the default layout draws it, the default panels are opened and the others hidden, and the result is saved. What Window &gt; Reset layout and <code>editor.layout.reset</code> do.</p>

#### `request_new_scene` {#function-request-new-scene}

<div class="function-declaration" id="function-request-new-scene-1"><pre><code><span class="k">void</span> request_new_scene(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>File &gt; New scene: <code>scene.new</code>, or first the unsaved-changes prompt. Nothing while playing or paused.</p>

#### `request_open_project` {#function-request-open-project}

<div class="function-declaration" id="function-request-open-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_open_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view folder);</code></pre></div>

<p>File &gt; Open project and Recent projects: checks the folder (<code>project_flow</code>: a project&#x27;s folder or its <code>project.json</code>). After any trust question it asks about a running export, unapplied import settings and unsaved scene changes before sending <code>project.open</code>. The check&#x27;s error (<code>INVALID_ARGUMENT</code>, <code>NOT_FOUND</code>, with a sentence for the user), <code>INVALID_STATE</code> while playing or paused, or the command&#x27;s error.</p>

#### `request_open_scene` {#function-request-open-scene}

<div class="function-declaration" id="function-request-open-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; request_open_scene(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view path);</code></pre></div>

<p>File &gt; Open scene: sends <code>scene.open</code>, or first asks while the scene has unsaved changes. <code>INVALID_ARGUMENT</code> for an empty path, <code>INVALID_STATE</code> while playing or paused, or the command&#x27;s error.</p>

#### `request_quit` {#function-request-quit}

<div class="function-declaration" id="function-request-quit-1"><pre><code><span class="k">void</span> request_quit(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>File &gt; Quit: <code>editor.quit</code>, asking first about a running export, unapplied import settings and unsaved scene changes (also while playing or paused).</p>

#### `request_save_scene` {#function-request-save-scene}

<div class="function-declaration" id="function-request-save-scene-1"><pre><code><span class="k">void</span> request_save_scene(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>What File &gt; Save scene and Ctrl+S do: <code>scene.save</code> when the scene has a path, otherwise the Save scene as dialog (a scene made with New scene has no path yet). No-op without a scene and while playing or paused: saving is an editing-state command, the playing scene is not the one to keep.</p>

#### `request_save_scene_as` {#function-request-save-scene-as}

<div class="function-declaration" id="function-request-save-scene-as-1"><pre><code><span class="k">void</span> request_save_scene_as(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Opens Save Scene As with the scene&#x27;s name and folder on the next draw. A new scene starts in scenes. No-op without a scene, while playing or paused, or while the dialog is already pending.</p>

#### `request_start_screen` {#function-request-start-screen}

<div class="function-declaration" id="function-request-start-screen-1"><pre><code><span class="k">void</span> request_start_screen(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>File &gt; Show Start Screen: <code>project.close</code>, asking first about a running export, unapplied import settings and unsaved scene changes. Does nothing without a project or while playing.</p>

#### `resolve_export_question` {#function-resolve-export-question}

<div class="function-declaration" id="function-resolve-export-question-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; resolve_export_question(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> stop);</code></pre></div>

<p>Answers the question about the running export. True goes on to the import and scene questions if needed. The export ends only when the quit or the project switch happens, so Cancel in either question leaves it alone. False drops the action. <code>INVALID_STATE</code> without the question, else the action&#x27;s error.</p>

#### `resolve_unsaved_prompt` {#function-resolve-unsaved-prompt}

<div class="function-declaration" id="function-resolve-unsaved-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; resolve_unsaved_prompt(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../editor-workspace.html#symbol-ui-unsaved-choice">unsaved_choice</a> choice);</code></pre></div>

<p>Answers the unsaved-changes prompt. <code>SAVE</code> saves the scene and carries out the held action; while playing or paused it first stops play through <code>play.stop</code>, which keeps the values pinned during play. A scene without a file goes through Save scene as first, and the action follows that save (it is dropped when the dialog is cancelled or loses its scene); a failed stop or save keeps the prompt up with the error in <code><a href="#function-dialog-problem-1">dialog_problem</a>()</code>. <code>DISCARD</code> carries the action out at once; <code>CANCEL</code> drops it. <code>INVALID_STATE</code> without a prompt; otherwise the stop&#x27;s, the save&#x27;s or the action&#x27;s error.</p>

#### `save_as_error` {#function-save-as-error}

<div class="function-declaration" id="function-save-as-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;save_as_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of the last failed <code><a href="#function-save-scene-as-1">save_scene_as</a>()</code> (&quot;&quot; after a success or a new request).</p>

#### `save_as_path` {#function-save-as-path}

<div class="function-declaration" id="function-save-as-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;save_as_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The path suggested for Save Scene As, then the path from Name and Location as they change.</p>

#### `save_as_pending` {#function-save-as-pending}

<div class="function-declaration" id="function-save-as-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> save_as_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True from <code><a href="#function-request-save-scene-as-1">request_save_scene_as</a>()</code> until the dialog saves, is cancelled or loses its scene.</p>

#### `save_layout` {#function-save-layout}

<div class="function-declaration" id="function-save-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; save_layout(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Writes the current layout to the layout file atomically through the context&#x27;s file system, unless the file already holds exactly that text. Nothing is written while the default layout is due and not built yet (<code><a href="#function-default-layout-pending-1">default_layout_pending</a>()</code>, a degenerate display): that file would hold the dockspace without the default&#x27;s regions, and the next session would not build them. Success without a project or a layout file and while the default is due; <code>INVALID_STATE</code> without an ImGui context; the file system&#x27;s error when the file cannot be written.</p>

#### `save_scene_as` {#function-save-scene-as}

<div class="function-declaration" id="function-save-scene-as-1"><pre><code><span class="k">bool</span> save_scene_as(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view path);</code></pre></div>

<p>Saves the scene through <code>scene.save_as</code> (the path is relative to assets:// unless it names a scheme; .<code>scene.json</code> is added). True on success, which also closes the dialog and carries out an action the unsaved-changes prompt held for this save; on failure the error text is kept for the dialog (<code><a href="#function-save-as-error-1">save_as_error</a>()</code>) and <code>false</code> is returned.</p>

#### `script_error_count` {#function-script-error-count}

<div class="function-declaration" id="function-script-error-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> script_error_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The errors of the last Compile scripts whose build failed with an error among its diagnostics, the ones the Script errors dialog lists beside its warnings: 0 before any such build, and again from the next Compile scripts on (a build that fails without a diagnostic, or with warnings alone, is a message instead).</p>

#### `set_layout_file` {#function-set-layout-file}

<div class="function-declaration" id="function-set-layout-file-1"><pre><code><span class="k">void</span> set_layout_file(
    std::string path);</code></pre></div>

<p>The layout file as a virtual path (<code>LAYOUT_FILE</code> for a project); &quot;&quot; keeps the layout in memory only. Setting it makes the next draw load it again.</p>

#### `show` {#function-show}

<div class="function-declaration" id="function-show-1"><pre><code><span class="k">void</span> show(
    <a href="../prompt/ui-prompt.html">prompt</a> question);</code></pre></div>

<p>Asks or tells something once. Prompts come one after another, and each waits until no other popup is open. What a button does is up to its action.</p>

#### `show_panel` {#function-show-panel}

<div class="function-declaration" id="function-show-panel-1"><pre><code><span class="k">bool</span> show_panel(
    std::string_view name);</code></pre></div>

<p>Brings a registered panel to the front: opens it as <code><a href="#function-open-panel-1">open_panel</a>()</code> does and, when it next draws, gives its window the focus, which shows its tab in its dock node (from the frame after). What a Persist panel row&#x27;s go-to does with the Inspector. False when unknown. A later request replaces one not carried out yet.</p>

#### `start` {#function-start}

<div class="function-declaration" id="function-start-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../start-screen/ui-start-screen.html">start_screen</a> &amp;start() <span class="k">noexcept</span>;</code></pre></div>

#### `status` {#function-status}

<div class="function-declaration" id="function-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../status-bar/ui-status-bar.html">status_bar</a> &amp;status() <span class="k">noexcept</span>;</code></pre></div>

#### `sync_module_panels` {#function-sync-module-panels}

<div class="function-declaration" id="function-sync-module-panels-1"><pre><code><span class="k">void</span> sync_module_panels(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Makes the module panels of the registry those of the loaded modules. On the first call, and after the context&#x27;s module consumer reported a module that came, went or was reloaded (<code>on_records_changed</code>), every module panel&#x27;s descriptor and instance is removed and made again from the consumer&#x27;s entries, so no panel keeps the draw function of an unloaded binary (a <code>FULL</code> reload detaches and attaches again in one call); otherwise it does nothing. A module panel&#x27;s open state comes from the layout file when it names the panel, otherwise from its openByDefault; a panel whose module leaves or reloads keeps the state it had, for the module&#x27;s next load and for the layout file. Every call also points the property drawers (<code><a href="#function-drawers-1">drawers</a>()</code>) at the consumer, whose modules&#x27; drawers draw their types&#x27; values.</p>

#### `take_asset_properties_request` {#function-take-asset-properties-request}

<div class="function-declaration" id="function-take-asset-properties-request-1"><pre><code><span class="k">void</span> take_asset_properties_request();</code></pre></div>

<p>Follows the Assets selection or opens the requested file after shortcuts have acted on the file displayed in Properties this frame.</p>

#### `take_asset_scene_request` {#function-take-asset-scene-request}

<div class="function-declaration" id="function-take-asset-scene-request-1"><pre><code><span class="k">void</span> take_asset_scene_request(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Opens the scene the Assets panel asked for (<code>asset_browser_panel::take_open_scene_request</code>) as File &gt; Open scene does, through <code>request_open_scene</code>: at once while the scene has no unsaved changes, else after the unsaved-changes prompt; a refusal (playing) is shown as a message. The workspace calls it after its panels draw; nothing when no request waits or the panel is not there.</p>

#### `toolbar` {#function-toolbar}

<div class="function-declaration" id="function-toolbar-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../panels/toolbar-panel/ui-toolbar-panel.html">toolbar_panel</a> &amp;toolbar() <span class="k">noexcept</span>;</code></pre></div>

#### `trust_and_reload` {#function-trust-and-reload}

<div class="function-declaration" id="function-trust-and-reload-1"><pre><code><span class="k">void</span> trust_and_reload(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The Safe Mode bar&#x27;s &quot;Trust and Reload&quot;: trusts the open project and opens it again with its scripts and modules, after the same questions as File &gt; Open project. Cancelling one of them leaves the project untrusted and in Safe Mode. Nothing outside Safe Mode, or while another question is up.</p>

#### `trust_prompt_error` {#function-trust-prompt-error}

<div class="function-declaration" id="function-trust-prompt-error-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;trust_prompt_error() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The error of the last &quot;Trust and open&quot; whose <code>project.trust</code> failed, or that was refused while the workspace held an action for a question or Save scene as (&quot;&quot; otherwise).</p>

#### `unsaved_prompt_pending` {#function-unsaved-prompt-pending}

<div class="function-declaration" id="function-unsaved-prompt-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> unsaved_prompt_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the unsaved-changes prompt holds an action.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p><code>sync_module_panels</code>, then the per-frame updates of every panel instance (open or closed).</p>

#### `withdraw_dropped_files` {#function-withdraw-dropped-files}

<div class="function-declaration" id="function-withdraw-dropped-files-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> withdraw_dropped_files();</code></pre></div>

<p>Withdraws the offer from the Assets panel once the panels drew: <code>true</code> when the panel took it.</p>

### Private

#### `apply_saved_open_states` {#function-apply-saved-open-states}

<div class="function-declaration" id="function-apply-saved-open-states-1"><pre><code><span class="k">void</span> apply_saved_open_states();</code></pre></div>

#### `ask_for_project` {#function-ask-for-project}

<div class="function-declaration" id="function-ask-for-project-1"><pre><code><span class="k">void</span> ask_for_project(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `asks_person` {#function-asks-person}

<div class="function-declaration" id="function-asks-person-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> asks_person(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">noexcept</span>;</code></pre></div>

<p>True while the context holds a question for the person: whether to trust a project, or to go on without undo.</p>

#### `build_default_layout` {#function-build-default-layout}

<div class="function-declaration" id="function-build-default-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> build_default_layout();</code></pre></div>

#### `can_reveal_game` {#function-can-reveal-game}

<div class="function-declaration" id="function-can-reveal-game-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_reveal_game();</code></pre></div>

#### `capture_layout` {#function-capture-layout}

<div class="function-declaration" id="function-capture-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-workspace.html">layout_snapshot</a> capture_layout();</code></pre></div>

#### `check_play_tabs` {#function-check-play-tabs}

<div class="function-declaration" id="function-check-play-tabs-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> check_play_tabs(
    <span class="k">bool</span> stopping);</code></pre></div>

#### `close_others` {#function-close-others}

<div class="function-declaration" id="function-close-others-1"><pre><code><span class="k">void</span> close_others(
    <span class="k">const</span> <a href="../editor-panel/ui-editor-panel.html">editor_panel</a> &amp;panel);</code></pre></div>

#### `draw_assets_menu` {#function-draw-assets-menu}

<div class="function-declaration" id="function-draw-assets-menu-1"><pre><code><span class="k">void</span> draw_assets_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_attach_script_dialog` {#function-draw-attach-script-dialog}

<div class="function-declaration" id="function-draw-attach-script-dialog-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_attach_script_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_create_prefab_dialog` {#function-draw-create-prefab-dialog}

<div class="function-declaration" id="function-draw-create-prefab-dialog-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_create_prefab_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_dialog_body` {#function-draw-dialog-body}

<div class="function-declaration" id="function-draw-dialog-body-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_dialog_body(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../editor-workspace.html#symbol-ui-editor-workspace-dialog-kind">dialog_kind</a> kind);</code></pre></div>

#### `draw_dialogs` {#function-draw-dialogs}

<div class="function-declaration" id="function-draw-dialogs-1"><pre><code><span class="k">void</span> draw_dialogs(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_edit_menu` {#function-draw-edit-menu}

<div class="function-declaration" id="function-draw-edit-menu-1"><pre><code><span class="k">void</span> draw_edit_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_entity_menu` {#function-draw-entity-menu}

<div class="function-declaration" id="function-draw-entity-menu-1"><pre><code><span class="k">void</span> draw_entity_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_entity_script_items` {#function-draw-entity-script-items}

<div class="function-declaration" id="function-draw-entity-script-items-1"><pre><code><span class="k">void</span> draw_entity_script_items(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_file_menu` {#function-draw-file-menu}

<div class="function-declaration" id="function-draw-file-menu-1"><pre><code><span class="k">void</span> draw_file_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_help_menu` {#function-draw-help-menu}

<div class="function-declaration" id="function-draw-help-menu-1"><pre><code><span class="k">void</span> draw_help_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_import_question` {#function-draw-import-question}

<div class="function-declaration" id="function-draw-import-question-1"><pre><code><span class="k">void</span> draw_import_question(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_import_wait` {#function-draw-import-wait}

<div class="function-declaration" id="function-draw-import-wait-1"><pre><code><span class="k">void</span> draw_import_wait(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The dialog of an action that waits for the imports the start put off, with its Cancel.</p>

#### `draw_layout_dialog` {#function-draw-layout-dialog}

<div class="function-declaration" id="function-draw-layout-dialog-1"><pre><code><span class="k">void</span> draw_layout_dialog();</code></pre></div>

#### `draw_locate_dialog` {#function-draw-locate-dialog}

<div class="function-declaration" id="function-draw-locate-dialog-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_locate_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_menu_bar` {#function-draw-menu-bar}

<div class="function-declaration" id="function-draw-menu-bar-1"><pre><code><span class="k">void</span> draw_menu_bar(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_new_script_dialog` {#function-draw-new-script-dialog}

<div class="function-declaration" id="function-draw-new-script-dialog-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_new_script_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_panel` {#function-draw-panel}

<div class="function-declaration" id="function-draw-panel-1"><pre><code><span class="k">void</span> draw_panel(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="ui-editor-workspace-panel-instance.html">panel_instance</a> &amp;entry);</code></pre></div>

#### `draw_play_menu` {#function-draw-play-menu}

<div class="function-declaration" id="function-draw-play-menu-1"><pre><code><span class="k">void</span> draw_play_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_prompts` {#function-draw-prompts}

<div class="function-declaration" id="function-draw-prompts-1"><pre><code><span class="k">void</span> draw_prompts();</code></pre></div>

#### `draw_recovery` {#function-draw-recovery}

<div class="function-declaration" id="function-draw-recovery-1"><pre><code><span class="k">void</span> draw_recovery(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_save_as_modal` {#function-draw-save-as-modal}

<div class="function-declaration" id="function-draw-save-as-modal-1"><pre><code><span class="k">void</span> draw_save_as_modal(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_script_errors_dialog` {#function-draw-script-errors-dialog}

<div class="function-declaration" id="function-draw-script-errors-dialog-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_script_errors_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../kit/popups/kit-modal-dialog.html">kit::modal_dialog</a> &amp;dialog);</code></pre></div>

#### `draw_script_items` {#function-draw-script-items}

<div class="function-declaration" id="function-draw-script-items-1"><pre><code><span class="k">void</span> draw_script_items(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_script_move_prompt` {#function-draw-script-move-prompt}

<div class="function-declaration" id="function-draw-script-move-prompt-1"><pre><code><span class="k">void</span> draw_script_move_prompt(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>&quot;Move the scripts into assets?&quot; while the context&#x27;s <code>script_move_prompt()</code> has something to move: the files, the move itself (<code>project.move_scripts</code>, whose refusal the question shows) and &quot;Not now&quot;. The scripts are compiled once they were moved, as Assets &gt; Compile scripts does.</p>

#### `draw_script_wait` {#function-draw-script-wait}

<div class="function-declaration" id="function-draw-script-wait-1"><pre><code><span class="k">void</span> draw_script_wait(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The dialog of a Play that waits for the scripts to be compiled (<code><a href="../../editor-application.html">script_build</a></code>): its Cancel drops Play and lets the build finish. It opens after half a second.</p>

#### `draw_tab_menu` {#function-draw-tab-menu}

<div class="function-declaration" id="function-draw-tab-menu-1"><pre><code><span class="k">void</span> draw_tab_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_trust_prompt` {#function-draw-trust-prompt}

<div class="function-declaration" id="function-draw-trust-prompt-1"><pre><code><span class="k">void</span> draw_trust_prompt(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_unrecorded_prompt` {#function-draw-unrecorded-prompt}

<div class="function-declaration" id="function-draw-unrecorded-prompt-1"><pre><code><span class="k">void</span> draw_unrecorded_prompt(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The question about a change too large to undo (&quot;Continue without undo?&quot;).</p>

#### `draw_window_menu` {#function-draw-window-menu}

<div class="function-declaration" id="function-draw-window-menu-1"><pre><code><span class="k">void</span> draw_window_menu(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `ends_engine` {#function-ends-engine}

<div class="function-declaration" id="function-ends-engine-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> ends_engine(
    <a href="../editor-workspace.html#symbol-ui-editor-workspace-pending-kind">pending_kind</a> trigger) <span class="k">noexcept</span>;</code></pre></div>

#### `ensure_settings_handler` {#function-ensure-settings-handler}

<div class="function-declaration" id="function-ensure-settings-handler-1"><pre><code><span class="k">void</span> ensure_settings_handler();</code></pre></div>

#### `finish_locate` {#function-finish-locate}

<div class="function-declaration" id="function-finish-locate-1"><pre><code><span class="k">void</span> finish_locate(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> confirmed);</code></pre></div>

#### `focus_next_window` {#function-focus-next-window}

<div class="function-declaration" id="function-focus-next-window-1"><pre><code><span class="k">static</span> <span class="k">void</span> focus_next_window() <span class="k">noexcept</span>;</code></pre></div>

#### `front_persist_on_pin` {#function-front-persist-on-pin}

<div class="function-declaration" id="function-front-persist-on-pin-1"><pre><code><span class="k">void</span> front_persist_on_pin(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `game_takes_keys` {#function-game-takes-keys}

<div class="function-declaration" id="function-game-takes-keys-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> game_takes_keys() <span class="k">noexcept</span>;</code></pre></div>

#### `guard_action` {#function-guard-action}

<div class="function-declaration" id="function-guard-action-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; guard_action(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="ui-editor-workspace-pending-action.html">pending_action</a> action);</code></pre></div>

#### `handle_global_shortcuts` {#function-handle-global-shortcuts}

<div class="function-declaration" id="function-handle-global-shortcuts-1"><pre><code><span class="k">void</span> handle_global_shortcuts(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">bool</span> modalAtStart);</code></pre></div>

#### `hide_requested_panels` {#function-hide-requested-panels}

<div class="function-declaration" id="function-hide-requested-panels-1"><pre><code><span class="k">void</span> hide_requested_panels();</code></pre></div>

#### `imgui_frame` {#function-imgui-frame}

<div class="function-declaration" id="function-imgui-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../../../engine/core/types.html#symbol-u64">u64</a> imgui_frame() <span class="k">noexcept</span>;</code></pre></div>

#### `layout_save_due` {#function-layout-save-due}

<div class="function-declaration" id="function-layout-save-due-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">bool</span> layout_save_due() <span class="k">noexcept</span>;</code></pre></div>

#### `load_compiled_scripts` {#function-load-compiled-scripts}

<div class="function-declaration" id="function-load-compiled-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string load_compiled_scripts(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Loads the build Compile scripts made. &quot;: 3 classes loaded&quot; for the line in the Console, or nothing when it was not loaded; the message box says why where the editor doesn&#x27;t compile again by itself.</p>

#### `mark_layout_changed` {#function-mark-layout-changed}

<div class="function-declaration" id="function-mark-layout-changed-1"><pre><code><span class="k">static</span> <span class="k">void</span> mark_layout_changed() <span class="k">noexcept</span>;</code></pre></div>

#### `open_dialog` {#function-open-dialog}

<div class="function-declaration" id="function-open-dialog-1"><pre><code><span class="k">void</span> open_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../editor-workspace.html#symbol-ui-editor-workspace-dialog-kind">dialog_kind</a> kind);</code></pre></div>

#### `open_save_as` {#function-open-save-as}

<div class="function-declaration" id="function-open-save-as-1"><pre><code><span class="k">void</span> open_save_as(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string path,
    <span class="k">bool</span> allowMissing);</code></pre></div>

<p>Opens Save Scene As with this path filled in. <code>allowMissing</code>: its folder is made by the save.</p>

#### `others_in_node` {#function-others-in-node}

<div class="function-declaration" id="function-others-in-node-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> others_in_node(
    <span class="k">const</span> <a href="../editor-panel/ui-editor-panel.html">editor_panel</a> &amp;panel) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `paint_dock_chrome` {#function-paint-dock-chrome}

<div class="function-declaration" id="function-paint-dock-chrome-1"><pre><code><span class="k">void</span> paint_dock_chrome();</code></pre></div>

#### `perform` {#function-perform}

<div class="function-declaration" id="function-perform-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; perform(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="ui-editor-workspace-pending-action.html">pending_action</a> &amp;action);</code></pre></div>

#### `poll_script_requests` {#function-poll-script-requests}

<div class="function-declaration" id="function-poll-script-requests-1"><pre><code><span class="k">void</span> poll_script_requests(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `prepare_entity_dialog` {#function-prepare-entity-dialog}

<div class="function-declaration" id="function-prepare-entity-dialog-1"><pre><code><span class="k">void</span> prepare_entity_dialog(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../editor-workspace.html#symbol-ui-editor-workspace-dialog-kind">dialog_kind</a> kind);</code></pre></div>

#### `recheck_import` {#function-recheck-import}

<div class="function-declaration" id="function-recheck-import-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> recheck_import(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request);</code></pre></div>

#### `release_settings_handler` {#function-release-settings-handler}

<div class="function-declaration" id="function-release-settings-handler-1"><pre><code><span class="k">void</span> release_settings_handler() <span class="k">noexcept</span>;</code></pre></div>

#### `remember_game_tab` {#function-remember-game-tab}

<div class="function-declaration" id="function-remember-game-tab-1"><pre><code><span class="k">void</span> remember_game_tab();</code></pre></div>

#### `remember_open_state` {#function-remember-open-state}

<div class="function-declaration" id="function-remember-open-state-1"><pre><code><span class="k">void</span> remember_open_state(
    std::string_view name,
    <span class="k">bool</span> open);</code></pre></div>

#### `remove_module_panels` {#function-remove-module-panels}

<div class="function-declaration" id="function-remove-module-panels-1"><pre><code><span class="k">void</span> remove_module_panels();</code></pre></div>

#### `report_failed_open` {#function-report-failed-open}

<div class="function-declaration" id="function-report-failed-open-1"><pre><code><span class="k">void</span> report_failed_open(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Says why the project that was asked for is not open, when this frame is the first one after the attempt.</p>

#### `reset_open_states` {#function-reset-open-states}

<div class="function-declaration" id="function-reset-open-states-1"><pre><code><span class="k">void</span> reset_open_states();</code></pre></div>

#### `retire_closed_tabs` {#function-retire-closed-tabs}

<div class="function-declaration" id="function-retire-closed-tabs-1"><pre><code><span class="k">void</span> retire_closed_tabs();</code></pre></div>

#### `reveal_created` {#function-reveal-created}

<div class="function-declaration" id="function-reveal-created-1"><pre><code><span class="k">void</span> reveal_created(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `save_layout_now` {#function-save-layout-now}

<div class="function-declaration" id="function-save-layout-now-1"><pre><code><span class="k">void</span> save_layout_now(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `save_recovered_as` {#function-save-recovered-as}

<div class="function-declaration" id="function-save-recovered-as-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> save_recovered_as(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Save Scene As for the scene the recovery prompt tells about: the open one, or the copy that waits.</p>

#### `saved_open_state` {#function-saved-open-state}

<div class="function-declaration" id="function-saved-open-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> saved_open_state(
    std::string_view name,
    <span class="k">bool</span> &amp;outOpen) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `scene_gizmo` {#function-scene-gizmo}

<div class="function-declaration" id="function-scene-gizmo-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a> *scene_gizmo() <span class="k">noexcept</span>;</code></pre></div>

#### `settle_default_tabs` {#function-settle-default-tabs}

<div class="function-declaration" id="function-settle-default-tabs-1"><pre><code><span class="k">void</span> settle_default_tabs();</code></pre></div>

#### `settle_front_panel` {#function-settle-front-panel}

<div class="function-declaration" id="function-settle-front-panel-1"><pre><code><span class="k">void</span> settle_front_panel();</code></pre></div>

#### `show_message` {#function-show-message}

<div class="function-declaration" id="function-show-message-1"><pre><code><span class="k">void</span> show_message(
    std::string message);</code></pre></div>

#### `start_locate` {#function-start-locate}

<div class="function-declaration" id="function-start-locate-1"><pre><code><span class="k">void</span> start_locate(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> hash);</code></pre></div>

#### `start_script_compile` {#function-start-script-compile}

<div class="function-declaration" id="function-start-script-compile-1"><pre><code><span class="k">void</span> start_script_compile(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `submit_dockspace` {#function-submit-dockspace}

<div class="function-declaration" id="function-submit-dockspace-1"><pre><code><span class="k">void</span> submit_dockspace(
    <span class="k">bool</span> keepAlive = false) <span class="k">const</span>;</code></pre></div>

#### `take_compile_answer` {#function-take-compile-answer}

<div class="function-declaration" id="function-take-compile-answer-1"><pre><code><span class="k">void</span> take_compile_answer(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../protocol/protocol-message/protocol-response.html">protocol_response</a> &amp;answer);</code></pre></div>

#### `take_persist_go_to` {#function-take-persist-go-to}

<div class="function-declaration" id="function-take-persist-go-to-1"><pre><code><span class="k">void</span> take_persist_go_to();</code></pre></div>

#### `take_prefab_answer` {#function-take-prefab-answer}

<div class="function-declaration" id="function-take-prefab-answer-1"><pre><code><span class="k">void</span> take_prefab_answer(
    <span class="k">const</span> <a href="../../protocol/protocol-message/protocol-response.html">protocol_response</a> &amp;answer);</code></pre></div>

#### `track_open_states` {#function-track-open-states}

<div class="function-declaration" id="function-track-open-states-1"><pre><code><span class="k">void</span> track_open_states();</code></pre></div>

#### `trust_answer_waits` {#function-trust-answer-waits}

<div class="function-declaration" id="function-trust-answer-waits-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> trust_answer_waits();</code></pre></div>

<p>True, with <code><a href="#function-trust-prompt-error-1">trust_prompt_error</a>()</code> saying what to answer first, while a question or Save scene as holds an action that opening a project would drop.</p>

#### `undo_from_workspace` {#function-undo-from-workspace}

<div class="function-declaration" id="function-undo-from-workspace-1"><pre><code><span class="k">void</span> undo_from_workspace(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `update_play_tabs` {#function-update-play-tabs}

<div class="function-declaration" id="function-update-play-tabs-1"><pre><code><span class="k">void</span> update_play_tabs(
    <span class="k">bool</span> playing,
    <span class="k">bool</span> showOnPlay,
    <span class="k">bool</span> layoutChanged);</code></pre></div>

#### `use_layout` {#function-use-layout}

<div class="function-declaration" id="function-use-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> use_layout();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-draw-undo-history"></a>
<a id="function-draw-undo-history-1"></a>
<a id="function-guard-scene"></a>
<a id="function-guard-scene-1"></a>
<a id="function-load-layout-once"></a>
<a id="function-load-layout-once-1"></a>
<a id="function-unsaved-prompt-action"></a>
<a id="function-unsaved-prompt-action-1"></a>
<!-- doc-legacy-anchors:end -->
