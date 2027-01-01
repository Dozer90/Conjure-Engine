---
kind: class
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [editor_context.h](../editor-context.md)

# editor_context
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/editor_context.h` |
| Source File Path | `engine/src/editor/core/editor_context.cpp` |
| C++ guides | [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API editor_context
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">editor_context(
    <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine,
    <a href="editor-host.html">editor_host</a> *host,
    <a href="../editor-context.html#symbol-editor-display-mode">editor_display_mode</a> displayMode);</code></td><td>Binds to an initialised application. The built-in commands are registered, the console sink installed and the engine put into the <code>EDITING</code> mode (<code>PAUSED</code>). <code>host</code> may be <code>null</code> in tests (<code>editor.quit</code> and <code>project.open</code> then answer <code>NOT_AVAILABLE</code>). <code>displayMode</code> is kept for the context&#x27;s lifetime, across rebind.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~editor_context();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">DEFAULT_<wbr>VIEWPORT_<wbr>ASPECT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">16.0</span>f / <span class="mi">9.0</span>f</code></td><td>The width / height a view command assumes until a viewport panel reports its own (headless sessions keep it).</td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Asset<wbr>Folder<wbr>Revision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Asset<wbr>Folders<wbr>Moved</code></td><td><code class="signature"><a href="../../../engine/core/event/event.html">core::<wbr>event</a>&lt;<wbr><span class="k">const</span> <a href="../editor-context.html#symbol-editor-context-asset-folder-moves">asset_<wbr>folder_<wbr>moves</a> &amp;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAutosave</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context.html">scene_<wbr>autosave</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Bootstrap<wbr>Project</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCamera</code></td><td><code class="signature"><a href="../editor-camera/editor-camera.html">editor_camera</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mConsole</code></td><td><code class="signature"><a href="../console-buffer/console-buffer.html">console_buffer</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Consumer<wbr>Installed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDebugDraw</code></td><td><code class="signature"><a href="editor-context-debug-draw-flags.html">debug_draw_flags</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Deferred<wbr>Inbound</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../protocol/protocol-message/protocol-request.html">protocol_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDispatcher</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../command-dispatcher/command-dispatcher.html">command_<wbr>dispatcher</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDisplayMode</code></td><td><code class="signature"><a href="../editor-context.html#symbol-editor-display-mode">editor_display_mode</a></code></td><td><code class="signature">editor_<wbr>display_<wbr>mode::<wbr>HEADLESS</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dotnet<wbr>Executable</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"dotnet"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Dragged<wbr>Asset</code></td><td><code class="signature"><a href="../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDraggedPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Earlier<wbr>Export<wbr>Status</code></td><td><code class="signature"><a href="export-status.html">export_status</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Editing<wbr>Prefab</code></td><td><code class="signature"><a href="../editor-context.html">prefab_view</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditingWork</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEditQueries</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context.html">edit_<wbr>queries</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>End<wbr>Listening</code></td><td><code class="signature"><a href="../../../engine/core/event/event.html">core::event</a>&lt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEngine</code></td><td><code class="signature"><a href="../../../engine/engine/application/application.html">engine::application</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="../event-broadcaster/event-broadcaster.html">event_broadcaster</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExamples</code></td><td><code class="signature"><span class="k">mutable</span> std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../example-packs/example-packs.html">example_<wbr>packs</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Export<wbr>Cancel</code></td><td><code class="signature">std::weak_ptr&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExportLines</code></td><td><code class="signature"><a href="../editor-context.html#symbol-export-line-fn">export_line_fn</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Export<wbr>Review</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><a href="../../../engine/engine/export/export-review.html">engine::<wbr>export_<wbr>review</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Export<wbr>Reviewer</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Export<wbr>Status</code></td><td><code class="signature"><a href="export-status.html">export_status</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFileOpener</code></td><td><code class="signature"><a href="../editor-context.html#symbol-file-open-fn">file_open_fn</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Files<wbr>Of<wbr>Today</code></td><td><code class="signature">std::<wbr>unordered_<wbr>map&lt;<wbr>assets::<wbr>asset_<wbr>id,<wbr> <a href="editor-context-file-stamp.html">file_<wbr>stamp</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrameTasks</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="frame-task.html">frame_<wbr>task</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Gravity<wbr>Subscription</code></td><td><code class="signature"><a href="../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Held<wbr>Requests</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="editor-context-held-request.html">held_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="editor-host.html">editor_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImports</code></td><td><code class="signature"><a href="../background-imports/background-imports.html">background_imports</a></code></td><td>—</td><td></td></tr>
<tr><td>private</td><td><code class="signature">mInbound</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../protocol/protocol-message/protocol-request.html">protocol_<wbr>request</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keeps<wbr>Column<wbr>Widths</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Keep<wbr>Script<wbr>Gravity</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastLogSeq</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Last<wbr>Script<wbr>Configuration</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"Debug"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLeftClients</code></td><td><code class="signature">std::vector&lt;<a href="../../../engine/core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Module<wbr>Consumer</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-module-consumer/editor-module-consumer.html">editor_<wbr>module_<wbr>consumer</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Multiple<wbr>Drag</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Next<wbr>Prefab<wbr>View</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Notified<wbr>Theme<wbr>Revision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Object<wbr>Transfer</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../editor-context.html">held_<wbr>objects</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Opened<wbr>Render<wbr>Defaults</code></td><td><code class="signature"><a href="../../../engine/core/json/document/json-document.html">core::json::document</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Import<wbr>Query</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><a href="../editor-context.html#symbol-editor-context-pending-import-query">pending_<wbr>import_<wbr>query</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>List<wbr>Query</code></td><td><code class="signature">std::<wbr>weak_<wbr>ptr&lt;<wbr><a href="../editor-context.html#symbol-editor-context-pending-list-query">pending_<wbr>list_<wbr>query</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlay</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../play-controller/play-controller.html">play_<wbr>controller</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prebuilt<wbr>Managed<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Prefab<wbr>Follow</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context.html">prefab_<wbr>follow</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPrefabViews</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../editor-context.html">prefab_<wbr>view</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProject</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="../../../engine/engine/project/project.html">engine::<wbr>project</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRegistry</code></td><td><code class="signature"><a href="../command-registry/command-registry.html">command_registry</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Release<wbr>Target</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="editor-context.html">editor_<wbr>context</a> *&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Rename<wbr>Prompt</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../editor-context.html">project_<wbr>rename</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Replacing<wbr>Export</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Requests<wbr>Per<wbr>Frame</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">protocol_<wbr>server::<wbr>DEFAULT_<wbr>REQUESTS_<wbr>PER_<wbr>FRAME</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mResponses</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../protocol/protocol-message/protocol-response.html">protocol_<wbr>response</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Response<wbr>Sinks</code></td><td><code class="signature">std::vector&lt;<a href="editor-context-sink-entry.html">sink_entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Restored<wbr>Exports</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr>std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;&gt;</code></td><td><code class="signature">std::<wbr>make_<wbr>shared&lt;<wbr>std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;&gt;()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRevision</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSavedScene</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="editor-context-saved-scene-file.html">saved_<wbr>scene_<wbr>file</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneAssets</code></td><td><code class="signature"><a href="../scene-assets/scene-assets.html">scene_assets</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Assets<wbr>Subscription</code></td><td><code class="signature"><a href="../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneDirty</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneEdits</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneFlying</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Generation</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScenePath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneText</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../../../engine/scene/prefab-nested/scene-text.html">scene::<wbr>scene_<wbr>text</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneToken</code></td><td><code class="signature"><a href="../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">core::<wbr>uuid::<wbr>generate()</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScreenshots</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../screenshot-service/screenshot-service.html">screenshot_<wbr>service</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Compile<wbr>Token</code></td><td><code class="signature">std::weak_ptr&lt;<span class="k">void</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScriptDrag</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../editor-context.html">ui::<wbr>script_<wbr>attachment</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>Prompt</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context.html">script_<wbr>move_<wbr>offer</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Move<wbr>Prompt<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Script<wbr>Request</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../editor-context.html">ui::<wbr>script_<wbr>attachment</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScripts</code></td><td><code class="signature"><a href="../editor-context.html">script_build</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelection</code></td><td><code class="signature"><a href="../selection-set/selection-set.html">selection_set</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selection<wbr>Subscription</code></td><td><code class="signature"><a href="../../../engine/core/event/event-subscription.html">core::event_subscription</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mServer</code></td><td><code class="signature"><a href="../protocol/protocol-server/protocol-server.html">protocol_server</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mShadingMode</code></td><td><code class="signature"><a href="../editor-context.html#symbol-editor-context-shading-mode">shading_mode</a></code></td><td><code class="signature">shading_<wbr>mode::<wbr>LIT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStepFiles</code></td><td><code class="signature">std::vector&lt;<a href="editor-context-step-file.html">step_file</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>System<wbr>Dialogs</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mThemes</code></td><td><code class="signature"><a href="../theme-library/theme-library.html">theme_library</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ticks<wbr>Since<wbr>Theme<wbr>Scan</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTrust</code></td><td><code class="signature"><a href="../project-trust/project-trust.html">project_trust</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTrustPrompt</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Trust<wbr>Prompt<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUiHost</code></td><td><code class="signature"><a href="../editor-ui-host/editor-ui-host.html">editor_ui_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUnattended</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUndo</code></td><td><code class="signature"><a href="../undo-stack/undo-stack.html">undo_stack</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Undo<wbr>Payloads</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../editor-context.html">undo_<wbr>payload_<wbr>store</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Prompt</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="unrecorded-request.html">unrecorded_<wbr>request</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Unrecorded<wbr>Prompt<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>User<wbr>Config<wbr>Directory</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>User<wbr>Settings</code></td><td><code class="signature"><a href="../user-settings/editor-user-settings.html">editor_user_settings</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mValueDrag</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mViewMode</code></td><td><code class="signature"><a href="../editor-context.html#symbol-editor-context-view-mode">view_mode</a></code></td><td><code class="signature">view_<wbr>mode::<wbr>THREE_<wbr>D</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Viewport<wbr>Aspect</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature">DEFAULT_<wbr>VIEWPORT_<wbr>ASPECT</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Viewport<wbr>Height</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">720</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Viewport<wbr>Scale</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">THEME_<wbr>WATCH_<wbr>INTERVAL_<wbr>TICKS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">30</span></code></td><td>How often <code>tick()</code> looks at the user themes folder (<code>theme_library::rescan</code>): every this many ticks, about twice a second at 60 frames per second, so a theme saved from an external text editor is applied.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_frame_task` {#function-add-frame-task}

<div class="function-declaration" id="function-add-frame-task-1"><pre><code><span class="k">void</span> add_frame_task(
    std::unique_ptr&lt;<a href="frame-task.html">frame_task</a>&gt; task);</code></pre></div>

<p>Adds a task <code><a href="#function-tick-1">tick</a>()</code> advances every frame until it reports completion.</p>

#### `apply_undo_limits` {#function-apply-undo-limits}

<div class="function-declaration" id="function-apply-undo-limits-1"><pre><code><span class="k">void</span> apply_undo_limits() <span class="k">noexcept</span>;</code></pre></div>

<p>Gives the undo history the limits of <code><a href="#function-user-settings-1">user_settings</a>()</code>. Steps that no longer fit go at once.</p>

#### `asset_database` {#function-asset-database}

<div class="function-declaration" id="function-asset-database-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> *asset_database() <span class="k">noexcept</span>;</code></pre></div>

#### `asset_folder_revision` {#function-asset-folder-revision}

<div class="function-declaration" id="function-asset-folder-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> asset_folder_revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Advances whenever a command makes or removes a folder under assets:// (<code>asset.create_folder</code>, <code>asset.delete</code> of a folder, their undo and redo), so the Assets panel lists the folders again at once: a folder without an asset is no record of the asset database. A folder made outside the editor does not move it.</p>

#### `assets` {#function-assets}

<div class="function-declaration" id="function-assets-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/assets/asset-manager/asset-manager.html">assets::asset_manager</a> *assets() <span class="k">noexcept</span>;</code></pre></div>

#### `assets_of_scene` {#function-assets-of-scene}

<div class="function-declaration" id="function-assets-of-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../scene-assets/scene-assets.html">scene_assets</a> &amp;assets_of_scene() <span class="k">noexcept</span>;</code></pre></div>

<p>The assets the edits of the open scene brought into it, loaded and held while it names them. While the game plays, only what the editor changes counts (<code><a href="editor-context-editing-work.html">editing_work</a></code>): what the game itself is given must load, or fail to, as it does in an exported game. That holds for a script&#x27;s callbacks inside a command too (<code>script_runtime::runs_game_code</code>), such as OnCreate in <code>play.start</code>.</p>

#### `bootstrap_project` {#function-bootstrap-project}

<div class="function-declaration" id="function-bootstrap-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::filesystem::path &amp;bootstrap_project() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>Conjure.Bootstrap</code> project of the engine source this editor was built from, which <code>project.export</code> publishes while the file exists and <code><a href="#function-prebuilt-managed-directory-1">prebuilt_managed_directory</a>()</code> holds no prebuilt SDK manifest (an editor run from its build tree); empty for an editor built without scripting, and for one built to be installed (<code>CONJURE_TRIM_BUILD_PATHS</code> keeps no path of the machine that built it). An installed editor exports with <code><a href="#function-prebuilt-managed-directory-1">prebuilt_managed_directory</a>()</code>, which wins even where the path is known and still exists.</p>

#### `bump_revision` {#function-bump-revision}

<div class="function-declaration" id="function-bump-revision-1"><pre><code><a href="../../../engine/core/types.html#symbol-u64">u64</a> bump_revision();</code></pre></div>

<p>Increments the revision (every mutating command). Whether the scene is marked dirty as well is <code><a href="#function-scene-dirty-1">scene_dirty</a>()</code>&#x27;s rule.</p>

#### `camera` {#function-camera}

<div class="function-declaration" id="function-camera-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-camera/editor-camera.html">editor_camera</a> &amp;camera() <span class="k">noexcept</span>;</code></pre></div>

#### `can_run_scripts` {#function-can-run-scripts}

<div class="function-declaration" id="function-can-run-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> can_run_scripts() <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code><a href="#function-scripting-1">scripting</a>()</code> can run the project&#x27;s scripts. False without one, in Safe Mode, and in an editor whose .NET is missing or did not start: its runtime only keeps the script components of the scenes it opens.</p>

#### `cancel_held_export` {#function-cancel-held-export}

<div class="function-declaration" id="function-cancel-held-export-1"><pre><code><span class="k">bool</span> cancel_held_export(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>Answers every <code>project.export</code> of this client that still waits for the imports with <code>CANCELLED</code> and drops it. False when there is none.</p>

#### `close_trust_prompt_for` {#function-close-trust-prompt-for}

<div class="function-declaration" id="function-close-trust-prompt-for-1"><pre><code><span class="k">void</span> close_trust_prompt_for(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>Closes the question when it is about <code>projectRoot</code> (the same <code>project_trust::project_key</code>): the project was trusted by somebody, or it is the project that is now open. Another project&#x27;s question stays.</p>

#### `components` {#function-components}

<div class="function-declaration" id="function-components-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/ecs/component-registry/component-registry.html">ecs::component_registry</a> &amp;components() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `console` {#function-console}

<div class="function-declaration" id="function-console-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../console-buffer/console-buffer.html">console_buffer</a> &amp;console() <span class="k">noexcept</span>;</code></pre></div>

#### `current_shading_mode` {#function-current-shading-mode}

<div class="function-declaration" id="function-current-shading-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html#symbol-editor-context-shading-mode">shading_mode</a> current_shading_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The shading mode set for the Scene panel; <code>LIT</code> until <code>view.set_debug_view</code> changes it. Kept across rebind, as the view mode is. The Scene panel draws in it (<code>viewport_panel::update</code>, <code>apply_debug_view</code>) and the options strip&#x27;s Shaded menu shows and sets it.</p>

#### `current_view_mode` {#function-current-view-mode}

<div class="function-declaration" id="function-current-view-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html#symbol-editor-context-view-mode">view_mode</a> current_view_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `debug_draw` {#function-debug-draw}

<div class="function-declaration" id="function-debug-draw-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="editor-context-debug-draw-flags.html">debug_draw_flags</a> &amp;debug_draw() <span class="k">noexcept</span>;</code></pre></div>

#### `deliver_response` {#function-deliver-response}

<div class="function-declaration" id="function-deliver-response-1"><pre><code><span class="k">void</span> deliver_response(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-response.html">protocol_response</a> &amp;response);</code></pre></div>

<p>Hands a response to its client&#x27;s sink or to the server.</p>

#### `describe_state` {#function-describe-state}

<div class="function-declaration" id="function-describe-state-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> describe_state() <span class="k">const</span>;</code></pre></div>

<p>Writes {project, scene, playState, revision, selection, headless, offscreen, port, clients, agents, frame, trustPrompt}: <code>clients</code> counts every connection of the protocol server (<code>protocol_server::client_count</code>, in-process loopback clients such as the AI session panel included), <code>agents</code> only the TCP and stdio clients the status bar counts (<code>protocol_server::agent_count</code>); trustPrompt is the path of the project the window asks about, or <code>null</code>.</p>

#### `dismiss_script_move_prompt` {#function-dismiss-script-move-prompt}

<div class="function-declaration" id="function-dismiss-script-move-prompt-1"><pre><code><span class="k">void</span> dismiss_script_move_prompt() <span class="k">noexcept</span>;</code></pre></div>

<p>Closes the question: for &quot;Not now&quot;, which asks again when the project opens the next time, and once the scripts were moved.</p>

#### `dismiss_trust_prompt` {#function-dismiss-trust-prompt}

<div class="function-declaration" id="function-dismiss-trust-prompt-1"><pre><code><span class="k">void</span> dismiss_trust_prompt() <span class="k">noexcept</span>;</code></pre></div>

<p>Closes the question unanswered (&quot;Cancel&quot;): nothing is recorded, the project stays as it was.</p>

#### `dismiss_unrecorded_prompt` {#function-dismiss-unrecorded-prompt}

<div class="function-declaration" id="function-dismiss-unrecorded-prompt-1"><pre><code><span class="k">void</span> dismiss_unrecorded_prompt() <span class="k">noexcept</span>;</code></pre></div>

<p>Closes the question for &quot;Cancel&quot;: nothing was changed, and nothing will be.</p>

#### `dispatcher` {#function-dispatcher}

<div class="function-declaration" id="function-dispatcher-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../command-dispatcher/command-dispatcher.html">command_dispatcher</a> &amp;dispatcher() <span class="k">noexcept</span>;</code></pre></div>

#### `display_mode` {#function-display-mode}

<div class="function-declaration" id="function-display-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html#symbol-editor-display-mode">editor_display_mode</a> display_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The display mode given to the constructor.</p>

#### `dotnet_executable` {#function-dotnet-executable}

<div class="function-declaration" id="function-dotnet-executable-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;dotnet_executable() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The dotnet program <code>script.compile</code> spawns (&quot;dotnet&quot; by default; tests point it elsewhere).</p>

#### `dragged_asset_path` {#function-dragged-asset-path}

<div class="function-declaration" id="function-dragged-asset-path-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view dragged_asset_path(
    <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The source path at pickup, for messages only. Placement must look up the id again at delivery.</p>

#### `editing_prefab` {#function-editing-prefab}

<div class="function-declaration" id="function-editing-prefab-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html">prefab_view</a> *editing_prefab() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The prefab explicitly targeted by a local edit, <code>null</code> outside that scope.</p>

#### `editor_holds_pointer` {#function-editor-holds-pointer}

<div class="function-declaration" id="function-editor-holds-pointer-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> editor_holds_pointer() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Scene navigation and number drags can hide the pointer independently of the game&#x27;s cursor mode.</p>

#### `emit_selection_changed` {#function-emit-selection-changed}

<div class="function-declaration" id="function-emit-selection-changed-1"><pre><code><span class="k">void</span> emit_selection_changed();</code></pre></div>

<p>Emits <code>selection.changed</code> with <code><a href="#function-selection-payload-1">selection_payload</a>()</code>. The selection&#x27;s <code>on_changed</code> and <code>play.stop</code> both emit through it, so every <code>selection.changed</code> has the same shape.</p>

#### `end_transaction` {#function-end-transaction}

<div class="function-declaration" id="function-end-transaction-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; end_transaction(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p><code><a href="#function-undo-1">undo</a>()</code>.<code><a href="#function-end-transaction-1">end_transaction</a>()</code>, and tells the same.</p>

#### `engine` {#function-engine}

<div class="function-declaration" id="function-engine-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-engine-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `engine_context` {#function-engine-context}

<div class="function-declaration" id="function-engine-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engine_context() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-engine-context-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/engine/engine-context/engine-context.html">engine::engine_context</a> &amp;engine_context() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `events` {#function-events}

<div class="function-declaration" id="function-events-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../event-broadcaster/event-broadcaster.html">event_broadcaster</a> &amp;events() <span class="k">noexcept</span>;</code></pre></div>

#### `examples` {#function-examples}

<div class="function-declaration" id="function-examples-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../example-packs/example-packs.html">example_packs</a> &amp;examples() <span class="k">const</span>;</code></pre></div>

<p>The examples available to this editor, independent of the open project.</p>

<div class="function-declaration" id="function-examples-2"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../example-packs/example-packs.html">example_packs</a> &amp;examples();</code></pre></div>

#### `export_cancel_flag` {#function-export-cancel-flag}

<div class="function-declaration" id="function-export-cancel-flag-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<span class="k">bool</span>&gt; export_cancel_flag() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The cancel flag of the running <code>project.export</code>, <code>null</code> when none runs: set to <code>true</code>, it makes the export&#x27;s task cancel the export at its next tick.</p>

#### `export_review_for` {#function-export-review-for}

<div class="function-declaration" id="function-export-review-for-1"><pre><code>[[<span class="na">nodiscard</span>]] std::weak_ptr&lt;<a href="../../../engine/engine/export/export-review.html">engine::export_review</a>&gt; export_review_for(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Empty outside the matching dispatch. A task keeps only this weak reference.</p>

#### `export_status_of` {#function-export-status-of}

<div class="function-declaration" id="function-export-status-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="export-status.html">export_status</a> *export_status_of(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> number) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The status of the export with this number, <code>null</code> when it is neither the last one nor the one before it. An export can end and the next one begin before a panel looks again.</p>

#### `file_opener` {#function-file-opener}

<div class="function-declaration" id="function-file-opener-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../editor-context.html#symbol-file-open-fn">file_open_fn</a> &amp;file_opener() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `filesystem` {#function-filesystem}

<div class="function-declaration" id="function-filesystem-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;filesystem() <span class="k">noexcept</span>;</code></pre></div>

#### `frame_index` {#function-frame-index}

<div class="function-declaration" id="function-frame-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> frame_index() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `frame_task_count` {#function-frame-task-count}

<div class="function-declaration" id="function-frame-task-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> frame_task_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `has_project` {#function-has-project}

<div class="function-declaration" id="function-has-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_project() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `has_scene` {#function-has-scene}

<div class="function-declaration" id="function-has-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_scene() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `headless` {#function-headless}

<div class="function-declaration" id="function-headless-1"><pre><code>[[<span class="na">deprecated</span>(<span class="s">"use is_headless()"</span>)]] [[<span class="na">nodiscard</span>]] <span class="k">bool</span> headless() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The former name of <code><a href="#function-is-headless-1">is_headless</a>()</code>, kept for one wave; returns <code><a href="#function-is-headless-1">is_headless</a>()</code>.</p>

#### `host` {#function-host}

<div class="function-declaration" id="function-host-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="editor-host.html">editor_host</a> *host() <span class="k">noexcept</span>;</code></pre></div>

#### `imports` {#function-imports}

<div class="function-declaration" id="function-imports-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../background-imports/background-imports.html">background_imports</a> &amp;imports() <span class="k">noexcept</span>;</code></pre></div>

<p>The imports the start of a windowed editor put off, and whatever waits for them.</p>

<div class="function-declaration" id="function-imports-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../background-imports/background-imports.html">background_imports</a> &amp;imports() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `input` {#function-input}

<div class="function-declaration" id="function-input-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/platform/input/input.html">platform::input</a> *input() <span class="k">noexcept</span>;</code></pre></div>

#### `install_module_consumer` {#function-install-module-consumer}

<div class="function-declaration" id="function-install-module-consumer-1"><pre><code><span class="k">void</span> install_module_consumer();</code></pre></div>

<p>Installs the module consumer into the engine&#x27;s module manager. The engine loads its modules before the editor exists, so the consumer joins the loaded ones as they are (<code><a href="../../../engine/modules/module-manager/module-manager.html">module_manager</a></code>:: <code>add_late_consumer</code>): no module is unloaded or loaded for it. A module whose editor records it refuses stays loaded without them, with an ERROR that names it. Called by the constructor and <code><a href="#function-rebind-1">rebind</a>()</code>; public for tests that construct the context over a bare application.</p>

#### `is_dragging` {#function-is-dragging}

<div class="function-declaration" id="function-is-dragging-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_dragging() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether another writer must wait for the person&#x27;s gizmo, light handle, or value drag.</p>

#### `is_file_of_today` {#function-is-file-of-today}

<div class="function-declaration" id="function-is-file-of-today-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_file_of_today(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;file,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> size,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> writeTime) <span class="k">const</span>;</code></pre></div>

<p>True when <code><a href="#function-note-file-of-today-1">note_file_of_today</a>()</code> was told about <code>file</code> with this size and write time: the prefab&#x27;s or scene&#x27;s file was one of today (version 2) then, and it has not been written since. An Apply asks this about every file around its prefab, so that it reads only the files that are new to it or changed (#395).</p>

#### `is_headless` {#function-is-headless}

<div class="function-declaration" id="function-is-headless-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_headless() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for <code>HEADLESS</code> and <code>HEADLESS_OFFSCREEN</code>: the session has no window.</p>

#### `is_multiple_asset_drag` {#function-is-multiple-asset-drag}

<div class="function-declaration" id="function-is-multiple-asset-drag-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_multiple_asset_drag(
    <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the dragged asset is part of a multiple selection in Assets.</p>

#### `is_open_scene` {#function-is-open-scene}

<div class="function-declaration" id="function-is-open-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_open_scene(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id);</code></pre></div>

<p>True when the asset is the file behind the open scene (<code><a href="#function-names-asset-1">names_asset</a>()</code> of <code><a href="#function-scene-path-1">scene_path</a>()</code>): the one test <code>asset.delete</code> applies before it asks for closeOpenScene and the asset browser before it asks the user. False without an open scene and for a scene that has no path yet.</p>

#### `is_own_change` {#function-is-own-change}

<div class="function-declaration" id="function-is-own-change-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_own_change(
    <span class="k">const</span> <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request,
    <span class="k">const</span> <a href="../protocol/protocol-message/scene-moment.html">scene_moment</a> &amp;before) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>request</code>, just carried out, replaced the scene or changed the play state since <code>before</code>, and what its sender wrote behind it is meant for the new state. So it is for the scene that it opened itself. It is not for a request that waited while another scene came or Play changed: a <code>play.stop</code> then ended somebody else&#x27;s game.</p>

#### `is_unattended` {#function-is-unattended}

<div class="function-declaration" id="function-is-unattended-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_unattended() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `issuer_of` {#function-issuer-of}

<div class="function-declaration" id="function-issuer-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u32">u32</a> issuer_of(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The client on whose behalf <code>clientId</code> sends its requests, through any number of files; itself for a client that sends its own.</p>

#### `keep_scene_text` {#function-keep-scene-text}

<div class="function-declaration" id="function-keep-scene-text-1"><pre><code><span class="k">void</span> keep_scene_text(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../../../engine/scene/prefab-nested/scene-text.html">scene::scene_text</a>&gt; kept) <span class="k">noexcept</span>;</code></pre></div>

<p>The open scene was saved as the text <code><a href="#function-write-scene-1">write_scene</a>()</code> gave with this <code>kept</code>.</p>

#### `keeps_column_widths` {#function-keeps-column-widths}

<div class="function-declaration" id="function-keeps-column-widths-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> keeps_column_widths() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the UI keeps dragged column widths (#352, <code>user_width_store</code>) and the Assets panel&#x27;s view in the user settings; <code>false</code> until <code><a href="../editor-application/editor-application.html">editor_application</a></code> sets it (<code>editor_application::keeps_column_widths</code>).</p>

#### `kept_scene_text` {#function-kept-scene-text}

<div class="function-declaration" id="function-kept-scene-text-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::shared_ptr&lt;<span class="k">const</span> <a href="../../../engine/scene/prefab-nested/scene-text.html">scene::scene_text</a>&gt; &amp;kept_scene_text() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the open scene&#x27;s text keeps beside its entities, <code>nullptr</code> for a scene that was never a file or whose file is from before prefabs stayed connected: such a scene keeps nothing.</p>

#### `last_export_status` {#function-last-export-status}

<div class="function-declaration" id="function-last-export-status-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="export-status.html">export_status</a> &amp;last_export_status() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How far the running <code>project.export</code> is, or how far the last one came.</p>

#### `last_script_configuration` {#function-last-script-configuration}

<div class="function-declaration" id="function-last-script-configuration-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;last_script_configuration() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The build configuration of the last <code>script.compile</code> that succeeded (&quot;Debug&quot; until one did, and again after a <code>project.open</code>): <code>script.reload</code> loads its output.</p>

#### `leave_prefab` {#function-leave-prefab}

<div class="function-declaration" id="function-leave-prefab-1"><pre><code><span class="k">void</span> leave_prefab();</code></pre></div>

<p>Returns to the preceding document without reopening or saving either one.</p>

#### `look_for_old_scripts` {#function-look-for-old-scripts}

<div class="function-declaration" id="function-look-for-old-scripts-1"><pre><code><span class="k">void</span> look_for_old_scripts();</code></pre></div>

<p>Looks whether the open project has scripts or a <code>Game.csproj</code> where only earlier versions of the editor used them. The window then asks &quot;Move the scripts into assets?&quot;; where nobody is asked, one warning says how to move them. Nothing is moved here. The application calls this when a project has opened.</p>

#### `module_consumer` {#function-module-consumer}

<div class="function-declaration" id="function-module-consumer-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-module-consumer/editor-module-consumer.html">editor_module_consumer</a> &amp;module_consumer() <span class="k">noexcept</span>;</code></pre></div>

#### `modules` {#function-modules}

<div class="function-declaration" id="function-modules-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/modules/module-manager/module-manager.html">modules::module_manager</a> *modules() <span class="k">noexcept</span>;</code></pre></div>

#### `moment` {#function-moment}

<div class="function-declaration" id="function-moment-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-message/scene-moment.html">scene_moment</a> moment() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The scene that is open and the play state now, to tell later whether either was replaced.</p>

#### `names_asset` {#function-names-asset}

<div class="function-declaration" id="function-names-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> names_asset(
    std::string_view assetPath,
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id);</code></pre></div>

<p>True when <code>assetPath</code> names the source file of the registered asset <code>id</code>. Decided by file, not by spelling: the database looks a path up exactly, while a case-insensitive volume opens &quot;Scenes/Main&quot; as the file registered as scenes/main, so a path the lookup does not resolve to the asset is compared with the asset&#x27;s file on disk (assets:// only, the mount whose directory the project names). False for &quot;&quot;, for an unknown asset and without an asset database.</p>

#### `normalise_scene_path` {#function-normalise-scene-path}

<div class="function-declaration" id="function-normalise-scene-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string normalise_scene_path(
    std::string_view path);</code></pre></div>

<p>Resolves a scene argument to the canonical asset path the database registers: a &quot;scheme://&quot; path keeps its scheme, anything else is relative to assets://; the relative part gets forward slashes and loses empty, &quot;.&quot; and resolvable &quot;..&quot; segments and any leading separator; &quot;.<code>scene.json</code>&quot; is appended when missing (compared without case; a bare &quot;.json&quot; is replaced). &quot;&quot; for a blank path and for one that leaves its mount (&quot;..&quot;, &quot;../x&quot;, a drive-letter path).</p>

#### `note_asset_folders_changed` {#function-note-asset-folders-changed}

<div class="function-declaration" id="function-note-asset-folders-changed-1"><pre><code><span class="k">void</span> note_asset_folders_changed() <span class="k">noexcept</span>;</code></pre></div>

<p>Advances <code><a href="#function-asset-folder-revision-1">asset_folder_revision</a>()</code>.</p>

#### `note_file_of_today` {#function-note-file-of-today}

<div class="function-declaration" id="function-note-file-of-today-1"><pre><code><span class="k">void</span> note_file_of_today(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;file,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> size,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> writeTime);</code></pre></div>

<p>Notes that the prefab&#x27;s or scene&#x27;s file <code>file</code> was read as a file of today while it had this size and write time.</p>

#### `note_scene_saved` {#function-note-scene-saved}

<div class="function-declaration" id="function-note-scene-saved-1"><pre><code><span class="k">void</span> note_scene_saved(
    std::string_view path,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> digest,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> bytes);</code></pre></div>

<p>Notes that a Save of the person wrote the open scene&#x27;s file at the asset path <code>path</code>: <code>bytes</code> bytes with the digest <code>digest</code>. From then on the file is the person&#x27;s, and a step of History that wrote it before leaves it alone (<code>saved_by_person</code>). Opening, closing, or making a scene forgets the note.</p>

#### `note_step_file` {#function-note-step-file}

<div class="function-declaration" id="function-note-step-file-1"><pre><code><span class="k">void</span> note_step_file(
    std::string_view path,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> before,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> after,
    <span class="k">bool</span> takenBack,
    std::span&lt;<span class="k">const</span> std::pair&lt;std::string, std::string&gt;&gt; handed);</code></pre></div>

<p>Notes that a step, or History with it, wrote the prefab file at <code>path</code> while the open scene has unsaved changes or gets them by it: <code>before</code> and <code>after</code> are digests of the file&#x27;s contents, <code>handed</code> the parts the step gave to a prefab, each with the prefab&#x27;s name, and <code>takenBack</code> says that an Undo wrote. Until the scene is saved, its file and the prefab&#x27;s do not fit together (#395): <code><a href="#function-unsaved-file-lines-1">unsaved_file_lines</a>()</code> says how. Saving the scene, or opening another, forgets the notes: the scene&#x27;s file and the prefabs fit together again.</p>

#### `object_transfer` {#function-object-transfer}

<div class="function-declaration" id="function-object-transfer-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<a href="../editor-context.html">held_objects</a>&gt; &amp;object_transfer() <span class="k">noexcept</span>;</code></pre></div>

<p>An unfinished Cut belongs to this editor alone. Clipboard text can authorise only a copy.</p>

#### `offer_project_rename` {#function-offer-project-rename}

<div class="function-declaration" id="function-offer-project-rename-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; offer_project_rename(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../editor-context.html">project_rename</a>&gt; request);</code></pre></div>

<p>Ask before opening an older project, even if the folder was trusted previously.</p>

#### `offscreen` {#function-offscreen}

<div class="function-declaration" id="function-offscreen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> offscreen() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for <code>HEADLESS_OFFSCREEN</code> only: view commands are meant to render off-screen.</p>

#### `on_asset_folders_moved` {#function-on-asset-folders-moved}

<div class="function-declaration" id="function-on-asset-folders-moved-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/event/event.html">core::event</a>&lt;<span class="k">const</span> <a href="../editor-context.html#symbol-editor-context-asset-folder-moves">asset_folder_moves</a> &amp;&gt; &amp;on_asset_folders_moved() <span class="k">noexcept</span>;</code></pre></div>

<p>After a successful move, Undo, or Redo, before the Assets panel next lists folders.</p>

#### `on_end_listening` {#function-on-end-listening}

<div class="function-declaration" id="function-on-end-listening-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/event/event.html">core::event</a>&lt;&gt; &amp;on_end_listening() <span class="k">noexcept</span>;</code></pre></div>

<p>Stop listening to editor previews before the game&#x27;s scripts start or the mixer goes away.</p>

#### `open_prefab` {#function-open-prefab}

<div class="function-declaration" id="function-open-prefab-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; open_prefab(
    <span class="k">const</span> <a href="../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id);</code></pre></div>

<p>Opens the source in its own world. Outside a local prefab target the accessors below still address the level, even when the visible prefab uses the same entity handles.</p>

#### `opened_render_defaults` {#function-opened-render-defaults}

<div class="function-declaration" id="function-opened-render-defaults-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> &amp;opened_render_defaults() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>project.json</code> &quot;<code>rendering.defaults</code>&quot; the project held when the engine opened it (at startup and after <code>project.open</code>&#x27;s restart, which also clears the history), as the project parsed it (a legacy <code>rendering.anti_aliasing</code> already moved in); a <code>null</code> document without a project or without the key. In a build with the renderer, the defaults whose problems a replace (an undo) of <code>project.set_settings</code> may put back: every accepted edit since opening has problem paths among these. <code>project.set_settings</code> checks nothing without the renderer or while <code>engine_context::renderDefaults</code> is <code>null</code>, so there a later save may hold invalid values too.</p>

#### `pending_import_files` {#function-pending-import-files}

<div class="function-declaration" id="function-pending-import-files-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string pending_import_files();</code></pre></div>

<p>Files with unapplied import settings, empty without a workspace. May reconcile outside edits.</p>

#### `pending_list_question` {#function-pending-list-question}

<div class="function-declaration" id="function-pending-list-question-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string pending_list_question();</code></pre></div>

<p>Names pending project lists and the impact of applying them. Empty without a draft.</p>

#### `physics` {#function-physics}

<div class="function-declaration" id="function-physics-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/physics/physics-world/physics-world.html">physics::physics_world</a> *physics() <span class="k">noexcept</span>;</code></pre></div>

#### `play` {#function-play}

<div class="function-declaration" id="function-play-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../play-controller/play-controller.html">play_controller</a> &amp;play() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-play-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../play-controller/play-controller.html">play_controller</a> &amp;play() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `prebuilt_managed_directory` {#function-prebuilt-managed-directory}

<div class="function-declaration" id="function-prebuilt-managed-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] std::filesystem::path prebuilt_managed_directory() <span class="k">const</span>;</code></pre></div>

<p>The folder <code>project.export</code> copies the prebuilt SDK from whenever it holds the manifest <code>export_pipeline::MANAGED_SDK_MANIFEST_NAME</code>, before it considers <code><a href="#function-bootstrap-project-1">bootstrap_project</a>()</code>: the one <code><a href="#function-set-prebuilt-managed-directory-1">set_prebuilt_managed_directory</a>()</code> named, otherwise <code><a href="#function-engine-1">engine</a>()</code>.<code>managed_directory()</code>, the managed/ folder beside the editor that an installed editor also runs its scripts from. A build tree&#x27;s development SDK (bin/managed) never holds the manifest.</p>

#### `prefab_depth` {#function-prefab-depth}

<div class="function-declaration" id="function-prefab-depth-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-usize">usize</a> prefab_depth() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of prefab documents above the level, including the one on screen.</p>

#### `prefab_following` {#function-prefab-following}

<div class="function-declaration" id="function-prefab-following-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html">prefab_follow</a> &amp;prefab_following() <span class="k">noexcept</span>;</code></pre></div>

<p>What lets the copies in the open scene follow their prefabs, once per <code><a href="#function-tick-1">tick</a>()</code> and at the end of a play session.</p>

#### `project` {#function-project}

<div class="function-declaration" id="function-project-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/engine/project/project.html">engine::project</a> *project() <span class="k">noexcept</span>;</code></pre></div>

<p>The editor&#x27;s copy of the project (mutable: <code>project.set_settings</code> edits and saves it).</p>

<div class="function-declaration" id="function-project-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../../engine/engine/project/project.html">engine::project</a> *project() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `push_undo_step` {#function-push-undo-step}

<div class="function-declaration" id="function-push-undo-step-1"><pre><code><a href="../undo-stack.html#symbol-undo-push">undo_push</a> push_undo_step(
    <a href="../undo-stack/undo-entry.html">undo_entry</a> entry);</code></pre></div>

<p><code><a href="#function-undo-1">undo</a>()</code>.<code>push()</code>, and tells when the step was too large to be one: a <code>WARN</code> and warning {code: &quot;<code>UNDO_STEP_SPLIT</code>&quot;} saying how many of its commands can no longer be undone.</p>

#### `query_physics` {#function-query-physics}

<div class="function-declaration" id="function-query-physics-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">const</span> <a href="../../../engine/physics/physics-world/physics-world.html">physics::physics_world</a> *&gt; query_physics();</code></pre></div>

<p>Current collider queries, built lazily in Edit. Play and Pause use the simulation. Null when physics is unavailable. Edit queries read the selected project&#x27;s current collision layers and propagate read errors. Finish querying before the next request, edit, or frame.</p>

#### `raise_trust_prompt` {#function-raise-trust-prompt}

<div class="function-declaration" id="function-raise-trust-prompt-1"><pre><code><span class="k">bool</span> raise_trust_prompt(
    <span class="k">const</span> std::filesystem::path &amp;projectRoot);</code></pre></div>

<p>Makes <code>projectRoot</code> the project the window asks about (&quot;Do you trust the authors of this project?&quot;), replacing an earlier one, and returns <code>true</code>. The question keeps the folder as <code>project_trust::project_key</code> resolves it (absolute, links followed), which is what an answer records and what <code>PROJECT_NOT_TRUSTED</code> reports, so the person is shown the folder that would be trusted whatever spelling asked for it; the path as given only when it has no key. Does nothing and returns <code>false</code> while prompts are not enabled or for an empty path. The prompt is editor state, not a command: it survives an engine restart and is reported by <code>editor.state</code> as trustPrompt.</p>

#### `raise_unrecorded_prompt` {#function-raise-unrecorded-prompt}

<div class="function-declaration" id="function-raise-unrecorded-prompt-1"><pre><code><span class="k">bool</span> raise_unrecorded_prompt(
    <a href="unrecorded-request.html">unrecorded_request</a> asked);</code></pre></div>

<p>Keeps the refused request for the window&#x27;s question (&quot;Continue without undo?&quot;) and returns <code>true</code>. False, and nothing is kept, while the question is not enabled or already up: a text swapped above its buttons would get the wrong change confirmed. The question goes when it is answered or when another project opens. It neither holds up protocol clients nor changes with what they do. The dispatcher calls this.</p>

#### `rebind` {#function-rebind}

<div class="function-declaration" id="function-rebind-1"><pre><code><span class="k">void</span> rebind(
    <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine);</code></pre></div>

<p>Points the context at another initialised application (after <code>project.open</code> restarted the engine): scene state, undo stack and selection are cleared, every pending asynchronous request answers <code>CANCELLED</code>, the frame tasks are dropped, the UI host is forgotten (its layer belonged to the old engine) and the module consumer re-installed. The user configuration folder and the user settings are kept: they belong to the user, not to the engine, and so are the requests that <code><a href="#function-tick-1">tick</a>()</code> held back behind the <code>project.open</code>, which run on the new project.</p>

#### `refresh_prefab_titles` {#function-refresh-prefab-titles}

<div class="function-declaration" id="function-refresh-prefab-titles-1"><pre><code><span class="k">void</span> refresh_prefab_titles();</code></pre></div>

<p>Reflects moved sources and dirty marks in the path and foreground title.</p>

#### `refresh_scene_gravity` {#function-refresh-scene-gravity}

<div class="function-declaration" id="function-refresh-scene-gravity-1"><pre><code><span class="k">void</span> refresh_scene_gravity();</code></pre></div>

<p>Queues the scene override or the current project&#x27;s gravity for the next physics push.</p>

#### `register_response_sink` {#function-register-response-sink}

<div class="function-declaration" id="function-register-response-sink-1"><pre><code><span class="k">void</span> register_response_sink(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <a href="../editor-context.html#symbol-editor-context-response-sink">response_sink</a> sink,
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> issuer = <span class="mi">0</span>);</code></pre></div>

<p>Routes the responses of a client to an in-process sink instead of the server (the headless runner registers its exec client here). A later registration for the same id replaces it. <code>issuer</code> is the client whose request the in-process one carries out (<code>editor.exec_file</code>); 0: nobody&#x27;s.</p>

#### `registry` {#function-registry}

<div class="function-declaration" id="function-registry-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../command-registry/command-registry.html">command_registry</a> &amp;registry() <span class="k">noexcept</span>;</code></pre></div>

#### `release_engine_work` {#function-release-engine-work}

<div class="function-declaration" id="function-release-engine-work-1"><pre><code><span class="k">void</span> release_engine_work();</code></pre></div>

<p>The engine is shutting down: every frame task&#x27;s <code>release_engine()</code> runs now and the scene&#x27;s assets are let go, while the engine&#x27;s asset manager and database still exist. The editor&#x27;s frame layer calls it when the engine detaches it (<code>editor_application::engine_stopping</code>); the tasks themselves are destroyed later, by <code><a href="#function-rebind-1">rebind</a>()</code> or the destructor.</p>

#### `rename_prompt` {#function-rename-prompt}

<div class="function-declaration" id="function-rename-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::shared_ptr&lt;<span class="k">const</span> <a href="../editor-context.html">project_rename</a>&gt; &amp;rename_prompt() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `renderer` {#function-renderer}

<div class="function-declaration" id="function-renderer-1"><pre><code>[[<span class="na">nodiscard</span>]] renderer::renderer *renderer() <span class="k">noexcept</span>;</code></pre></div>

#### `replacing_export` {#function-replacing-export}

<div class="function-declaration" id="function-replacing-export-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> replacing_export() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the export can replace an earlier game. Used by the cancellation question.</p>

#### `rescan_themes` {#function-rescan-themes}

<div class="function-declaration" id="function-rescan-themes-1"><pre><code><span class="k">bool</span> rescan_themes();</code></pre></div>

<p>The folder watch <code><a href="#function-tick-1">tick</a>()</code> runs every <code>THEME_WATCH_INTERVAL_TICKS</code> ticks, callable at any time: reads the themes folder again when a theme file appeared, vanished or changed (<code>theme_library::rescan</code>), then <code><a href="#function-sync-themes-1">sync_themes</a>()</code>. True when the folder had changed.</p>

#### `restored_exports` {#function-restored-exports}

<div class="function-declaration" id="function-restored-exports-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;std::vector&lt;std::filesystem::path&gt;&gt; restored_exports() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Folders repaired in this project, kept until a successful export reports them.</p>

#### `revision` {#function-revision}

<div class="function-declaration" id="function-revision-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> revision() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `safe_mode` {#function-safe-mode}

<div class="function-declaration" id="function-safe-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> safe_mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the project is open in Safe Mode: none of its scripts, native modules, and builds runs, and the commands flagged <code>RUNS_PROJECT_CODE</code> answer <code>SAFE_MODE</code>. Read from the running engine (<code>engine_config::runsProjectCode</code>), so it cannot differ from what the engine loaded.</p>

#### `saved_by_person` {#function-saved-by-person}

<div class="function-declaration" id="function-saved-by-person-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> saved_by_person(
    std::string_view path,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> digest,
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> bytes) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the file at the asset path <code>path</code> holds what the person&#x27;s last Save of the open scene wrote.</p>

#### `scene` {#function-scene}

<div class="function-declaration" id="function-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] scene::scene &amp;scene() <span class="k">noexcept</span>;</code></pre></div>

<p>The one scene over the world (asserts that the scene manager exists).</p>

<div class="function-declaration" id="function-scene-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> scene::scene &amp;scene() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `scene_dirty` {#function-scene-dirty}

<div class="function-declaration" id="function-scene-dirty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> scene_dirty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the open scene differs from its file. A successful undoable mutation that is not <code>ON_DISK</code> marks it dirty (an <code>ON_DISK</code> command changes the project&#x27;s files, not the scene); Undo and Redo clear the mark on returning to the saved step. <code>NO_UNDO</code> commands (<code>scene.save</code>, <code>scene.new</code>, ...) manage the flag themselves; <code>play.stop</code> puts back the flag of before play, or sets it after a failed restore or when pinned values were applied.</p>

#### `scene_edits` {#function-scene-edits}

<div class="function-declaration" id="function-scene-edits-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> scene_edits() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Advances whenever the scene is marked dirty, also when it was dirty before: a request that waits compares it to tell whether the unsaved changes are still the ones its client knew of.</p>

#### `scene_flying` {#function-scene-flying}

<div class="function-declaration" id="function-scene-flying-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> scene_flying() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while Scene owns the flight gesture, including a pointer lock in Play.</p>

#### `scene_generation` {#function-scene-generation}

<div class="function-declaration" id="function-scene-generation-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u64">u64</a> scene_generation() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Advances whenever the scene the editor shows is replaced or closed: <code><a href="#function-set-scene-state-1">set_scene_state</a>()</code> (<code>scene.new</code>, <code>scene.open</code>, <code>scene.close</code>), an engine bound by <code><a href="#function-rebind-1">rebind</a>()</code> and the startup scene <code><a href="#function-bind-engine-1">bind_engine</a>()</code> adopts. An asynchronous command compares it at completion with the value at dispatch to tell that the scene it started on is gone. A play session restores its snapshot into the same scene without moving it: <code>play_controller::state_changes()</code> covers that.</p>

#### `scene_manager` {#function-scene-manager}

<div class="function-declaration" id="function-scene-manager-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/scene/scene-manager/scene-manager.html">scene::scene_manager</a> &amp;scene_manager() <span class="k">noexcept</span>;</code></pre></div>

#### `scene_path` {#function-scene-path}

<div class="function-declaration" id="function-scene-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;scene_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The asset path of the open scene (&quot;assets://scenes/main.scene.json&quot;), &quot;&quot; for an unsaved one.</p>

#### `scene_title` {#function-scene-title}

<div class="function-declaration" id="function-scene-title-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view scene_title() <span class="k">const</span>;</code></pre></div>

<p>The Hierarchy heading and the first part of a prefab path. Prefer the saved file&#x27;s exact spelling.</p>

#### `scene_token` {#function-scene-token}

<div class="function-declaration" id="function-scene-token-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> scene_token() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Identifies this opening of a scene even across process boundaries. A reopened file gets a new token.</p>

#### `screenshots` {#function-screenshots}

<div class="function-declaration" id="function-screenshots-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../screenshot-service/screenshot-service.html">screenshot_service</a> &amp;screenshots() <span class="k">noexcept</span>;</code></pre></div>

#### `script_compile_pending` {#function-script-compile-pending}

<div class="function-declaration" id="function-script-compile-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> script_compile_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a <code>script.compile</code> runs: its task holds the token registered with <code>set_script_compile_token</code>, and the token expires when the task finishes or is dropped.</p>

#### `script_drag` {#function-script-drag}

<div class="function-declaration" id="function-script-drag-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<a href="../editor-context.html">ui::script_attachment</a>&gt; &amp;script_drag() <span class="k">noexcept</span>;</code></pre></div>

<p>The document, selection and source at the start of a script drag.</p>

#### `script_move_prompt` {#function-script-move-prompt}

<div class="function-declaration" id="function-script-move-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../editor-context.html">script_move_offer</a> *script_move_prompt() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the window offers to move; <code>null</code> when it asks nothing.</p>

#### `script_request` {#function-script-request}

<div class="function-declaration" id="function-script-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::shared_ptr&lt;<a href="../editor-context.html">ui::script_attachment</a>&gt; &amp;script_request() <span class="k">noexcept</span>;</code></pre></div>

<p>A script choice or refusal waiting for the workspace to show its prompt.</p>

#### `scripting` {#function-scripting}

<div class="function-declaration" id="function-scripting-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/scripting/script-runtime/script-runtime.html">scripting::script_runtime</a> *scripting() <span class="k">noexcept</span>;</code></pre></div>

#### `scripts` {#function-scripts}

<div class="function-declaration" id="function-scripts-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html">script_build</a> *scripts() <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the build of the project&#x27;s scripts belongs to their files, or <code>nullptr</code> (a build without the scripting module, a context built over a bare application in tests). The <code><a href="../editor-application/editor-application.html">editor_application</a></code> owns it.</p>

#### `selection` {#function-selection}

<div class="function-declaration" id="function-selection-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../selection-set/selection-set.html">selection_set</a> &amp;selection() <span class="k">noexcept</span>;</code></pre></div>

#### `selection_payload` {#function-selection-payload}

<div class="function-declaration" id="function-selection-payload-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> selection_payload() <span class="k">const</span>;</code></pre></div>

<p>The current selection as {guids, primary}: the sorted guids and the primary guid, <code>null</code> when nothing is selected. The one builder of that shape: <code>selection.changed</code> carries exactly this, and the selection.* answers add &quot;entities&quot; and &quot;count&quot; to it.</p>

#### `server` {#function-server}

<div class="function-declaration" id="function-server-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../protocol/protocol-server/protocol-server.html">protocol_server</a> *server() <span class="k">noexcept</span>;</code></pre></div>

<p>The protocol server the application runs, or <code>nullptr</code> (tests without one).</p>

#### `set_asset_drag` {#function-set-asset-drag}

<div class="function-declaration" id="function-set-asset-drag-1"><pre><code><span class="k">void</span> set_asset_drag(
    <a href="../../../engine/core/uuid/uuid.html">core::uuid</a> id,
    <span class="k">bool</span> multiple);</code></pre></div>

<p>Remembers the Assets row for drop diagnostics even if the record disappears. A <code>null</code> id ends the drag.</p>

#### `set_bootstrap_project` {#function-set-bootstrap-project}

<div class="function-declaration" id="function-set-bootstrap-project-1"><pre><code><span class="k">void</span> set_bootstrap_project(
    std::filesystem::path project);</code></pre></div>

<p>Replaces <code><a href="#function-bootstrap-project-1">bootstrap_project</a>()</code>; an empty path stands for an editor without a source tree (tests stand in for an installed editor so).</p>

#### `set_dotnet_executable` {#function-set-dotnet-executable}

<div class="function-declaration" id="function-set-dotnet-executable-1"><pre><code><span class="k">void</span> set_dotnet_executable(
    std::string executable);</code></pre></div>

#### `set_export_cancel_flag` {#function-set-export-cancel-flag}

<div class="function-declaration" id="function-set-export-cancel-flag-1"><pre><code><span class="k">void</span> set_export_cancel_flag(
    <span class="k">const</span> std::shared_ptr&lt;<span class="k">bool</span>&gt; &amp;flag,
    <span class="k">bool</span> replacing = false) <span class="k">noexcept</span>;</code></pre></div>

<p>Registers the flag the running <code>project.export</code> task owns (see <code>export_cancel_flag</code>).</p>

#### `set_export_line_sink` {#function-set-export-line-sink}

<div class="function-declaration" id="function-set-export-line-sink-1"><pre><code><span class="k">void</span> set_export_line_sink(
    <a href="../editor-context.html#symbol-export-line-fn">export_line_fn</a> sink);</code></pre></div>

<p>Who shows the lines of a running export that the Console doesn&#x27;t get. Nobody for an empty function.</p>

#### `set_export_piece` {#function-set-export-piece}

<div class="function-declaration" id="function-set-export-piece-1"><pre><code><span class="k">void</span> set_export_piece(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> number,
    <a href="../../../engine/engine/export/export-piece.html">engine::export_piece</a> piece);</code></pre></div>

#### `set_export_review` {#function-set-export-review}

<div class="function-declaration" id="function-set-export-review-1"><pre><code><span class="k">void</span> set_export_review(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId,
    <span class="k">const</span> std::shared_ptr&lt;<a href="../../../engine/engine/export/export-review.html">engine::export_review</a>&gt; &amp;review) <span class="k">noexcept</span>;</code></pre></div>

<p>Lends a decision channel to the Export window&#x27;s own request during dispatch. Other clients cannot request an interactive wait or answer on the person&#x27;s behalf.</p>

#### `set_export_status` {#function-set-export-status}

<div class="function-declaration" id="function-set-export-status-1"><pre><code><span class="k">void</span> set_export_status(
    <a href="export-status.html">export_status</a> status);</code></pre></div>

#### `set_file_opener` {#function-set-file-opener}

<div class="function-declaration" id="function-set-file-opener-1"><pre><code><span class="k">void</span> set_file_opener(
    <a href="../editor-context.html#symbol-file-open-fn">file_open_fn</a> opener);</code></pre></div>

<p>What <code>script.open</code> hands a file to. The editor&#x27;s layer sets it for a session run by a person while its window is there, where a protocol client may use it too; empty in a --headless, --exec or --export run.</p>

#### `set_keeps_column_widths` {#function-set-keeps-column-widths}

<div class="function-declaration" id="function-set-keeps-column-widths-1"><pre><code><span class="k">void</span> set_keeps_column_widths(
    <span class="k">bool</span> keeps) <span class="k">noexcept</span>;</code></pre></div>

#### `set_last_script_configuration` {#function-set-last-script-configuration}

<div class="function-declaration" id="function-set-last-script-configuration-1"><pre><code><span class="k">void</span> set_last_script_configuration(
    std::string configuration);</code></pre></div>

<p>Records the configuration of a <code>script.compile</code> that succeeded (<code>compile_task</code> calls it); <code><a href="#function-rebind-1">rebind</a>()</code> resets it to &quot;Debug&quot;.</p>

#### `set_pending_import_query` {#function-set-pending-import-query}

<div class="function-declaration" id="function-set-pending-import-query-1"><pre><code><span class="k">void</span> set_pending_import_query(
    <span class="k">const</span> std::shared_ptr&lt;<a href="../editor-context.html#symbol-editor-context-pending-import-query">pending_import_query</a>&gt; &amp;query) <span class="k">noexcept</span>;</code></pre></div>

<p>Register the workspace&#x27;s query until that workspace goes away or the engine rebinds.</p>

#### `set_pending_list_query` {#function-set-pending-list-query}

<div class="function-declaration" id="function-set-pending-list-query-1"><pre><code><span class="k">void</span> set_pending_list_query(
    <span class="k">const</span> std::shared_ptr&lt;<a href="../editor-context.html#symbol-editor-context-pending-list-query">pending_list_query</a>&gt; &amp;query) <span class="k">noexcept</span>;</code></pre></div>

<p>Register the draft query until this workspace closes or the editor rebinds.</p>

#### `set_prebuilt_managed_directory` {#function-set-prebuilt-managed-directory}

<div class="function-declaration" id="function-set-prebuilt-managed-directory-1"><pre><code><span class="k">void</span> set_prebuilt_managed_directory(
    std::filesystem::path directory);</code></pre></div>

<p>Names the folder of <code><a href="#function-prebuilt-managed-directory-1">prebuilt_managed_directory</a>()</code>; empty restores the default.</p>

#### `set_requests_per_frame` {#function-set-requests-per-frame}

<div class="function-declaration" id="function-set-requests-per-frame-1"><pre><code><span class="k">void</span> set_requests_per_frame(
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> count) <span class="k">noexcept</span>;</code></pre></div>

#### `set_scene_dirty` {#function-set-scene-dirty}

<div class="function-declaration" id="function-set-scene-dirty-1"><pre><code><span class="k">void</span> set_scene_dirty(
    <span class="k">bool</span> dirty) <span class="k">noexcept</span>;</code></pre></div>

#### `set_scene_flying` {#function-set-scene-flying}

<div class="function-declaration" id="function-set-scene-flying-1"><pre><code><span class="k">void</span> set_scene_flying(
    <span class="k">bool</span> flying) <span class="k">noexcept</span>;</code></pre></div>

<p>Reserve or release the Scene pointer so Game never releases Scene&#x27;s capture.</p>

#### `set_scene_path` {#function-set-scene-path}

<div class="function-declaration" id="function-set-scene-path-1"><pre><code><span class="k">void</span> set_scene_path(
    std::string path);</code></pre></div>

<p>The open scene was saved under another path (<code>scene.save_as</code>): sets the path and clears the dirty flag. The scene is the same one, so <code><a href="#function-scene-generation-1">scene_generation</a>()</code> does not move.</p>

#### `set_scene_settings` {#function-set-scene-settings}

<div class="function-declaration" id="function-set-scene-settings-1"><pre><code><span class="k">void</span> set_scene_settings(
    <a href="../../../engine/core/json/document/json-document.html">core::json::document</a> settings);</code></pre></div>

<p>Edits scene settings without replacing a script&#x27;s gravity for an unrelated change.</p>

#### `set_scene_state` {#function-set-scene-state}

<div class="function-declaration" id="function-set-scene-state-1"><pre><code><span class="k">void</span> set_scene_state(
    <span class="k">bool</span> open,
    std::string path);</code></pre></div>

<p>The scene was opened, created or closed: sets whether one is open and its path, clears the dirty flag and advances <code><a href="#function-scene-generation-1">scene_generation</a>()</code>.</p>

#### `set_script_compile_token` {#function-set-script-compile-token}

<div class="function-declaration" id="function-set-script-compile-token-1"><pre><code><span class="k">void</span> set_script_compile_token(
    <span class="k">const</span> std::shared_ptr&lt;<span class="k">void</span>&gt; &amp;token) <span class="k">noexcept</span>;</code></pre></div>

<p>Registers the token the running <code>script.compile</code> task owns (see <code>script_compile_pending</code>).</p>

#### `set_script_move_prompt_enabled` {#function-set-script-move-prompt-enabled}

<div class="function-declaration" id="function-set-script-move-prompt-enabled-1"><pre><code><span class="k">void</span> set_script_move_prompt_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the editor window asks its user before it moves the scripts of an old project into the assets folder. The application turns it on for a session run by a person. Kept when the engine restarts.</p>

#### `set_scripts` {#function-set-scripts}

<div class="function-declaration" id="function-set-scripts-1"><pre><code><span class="k">void</span> set_scripts(
    <a href="../editor-context.html">script_build</a> *scripts) <span class="k">noexcept</span>;</code></pre></div>

#### `set_server` {#function-set-server}

<div class="function-declaration" id="function-set-server-1"><pre><code><span class="k">void</span> set_server(
    <a href="../protocol/protocol-server/protocol-server.html">protocol_server</a> *server) <span class="k">noexcept</span>;</code></pre></div>

#### `set_shading_mode` {#function-set-shading-mode}

<div class="function-declaration" id="function-set-shading-mode-1"><pre><code><span class="k">void</span> set_shading_mode(
    <a href="../editor-context.html#symbol-editor-context-shading-mode">shading_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

<p>Sets the shading mode for the Scene panel (<code>view.set_debug_view</code>). Screenshots are not affected: each one names its own.</p>

#### `set_system_dialogs_enabled` {#function-set-system-dialogs-enabled}

<div class="function-declaration" id="function-set-system-dialogs-enabled-1"><pre><code><span class="k">void</span> set_system_dialogs_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the path fields&#x27; &quot;...&quot; shows the system&#x27;s file picker, which waits for the person. The application turns it on for a session run by a person, as the trust prompt; no command shows one. It also lets the editor&#x27;s layer set <code><a href="#function-file-opener-1">file_opener</a>()</code>.</p>

#### `set_trust` {#function-set-trust}

<div class="function-declaration" id="function-set-trust-1"><pre><code><span class="k">void</span> set_trust(
    <a href="../project-trust/project-trust.html">project_trust</a> *answers) <span class="k">noexcept</span>;</code></pre></div>

#### `set_trust_prompt_enabled` {#function-set-trust-prompt-enabled}

<div class="function-declaration" id="function-set-trust-prompt-enabled-1"><pre><code><span class="k">void</span> set_trust_prompt_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether a refused project is asked about in the editor window. The application turns it on for a windowed session that runs neither --exec nor --export; everywhere else nobody could answer.</p>

#### `set_ui_host` {#function-set-ui-host}

<div class="function-declaration" id="function-set-ui-host-1"><pre><code><span class="k">void</span> set_ui_host(
    <a href="../editor-ui-host/editor-ui-host.html">editor_ui_host</a> *host) <span class="k">noexcept</span>;</code></pre></div>

<p>Registers the UI (the UI layer when it attaches) or, with <code>nullptr</code>, forgets it (when it detaches). The host must stay alive while registered; <code><a href="#function-rebind-1">rebind</a>()</code> forgets it.</p>

#### `set_unattended` {#function-set-unattended}

<div class="function-declaration" id="function-set-unattended-1"><pre><code><span class="k">void</span> set_unattended(
    <span class="k">bool</span> unattended) <span class="k">noexcept</span>;</code></pre></div>

<p>A run nobody watches (--exec, --export): a <code>project.export</code> whose folder a program uses then fails after a moment, instead of waiting until somebody closes that program. The application sets it.</p>

#### `set_unrecorded_prompt_enabled` {#function-set-unrecorded-prompt-enabled}

<div class="function-declaration" id="function-set-unrecorded-prompt-enabled-1"><pre><code><span class="k">void</span> set_unrecorded_prompt_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Whether the editor window asks its user before a change of its UI that is too large to undo. The application turns it on for a session run by a person; everywhere else such a change is only refused. Kept when the engine restarts.</p>

#### `set_user_config_directory` {#function-set-user-config-directory}

<div class="function-declaration" id="function-set-user-config-directory-1"><pre><code><span class="k">void</span> set_user_config_directory(
    std::filesystem::path directory);</code></pre></div>

<p>Replaces the folder; the theme library reads its user themes from &lt;directory&gt;/themes (none for an empty directory) and the active theme is resolved again (<code><a href="#function-sync-themes-1">sync_themes</a>()</code>).</p>

#### `set_user_settings` {#function-set-user-settings}

<div class="function-declaration" id="function-set-user-settings-1"><pre><code><span class="k">void</span> set_user_settings(
    <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> settings);</code></pre></div>

<p>Replaces the settings and applies their activeTheme (<code><a href="#function-sync-themes-1">sync_themes</a>()</code>) and undo limits. Nothing is written.</p>

#### `set_value_drag` {#function-set-value-drag}

<div class="function-declaration" id="function-set-value-drag-1"><pre><code><span class="k">void</span> set_value_drag(
    <span class="k">bool</span> held) <span class="k">noexcept</span>;</code></pre></div>

<p>A held value in the workspace, including frames without a change.</p>

#### `set_view_mode` {#function-set-view-mode}

<div class="function-declaration" id="function-set-view-mode-1"><pre><code><span class="k">void</span> set_view_mode(
    <a href="../editor-context.html#symbol-editor-context-view-mode">view_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

#### `set_viewport_aspect` {#function-set-viewport-aspect}

<div class="function-declaration" id="function-set-viewport-aspect-1"><pre><code><span class="k">void</span> set_viewport_aspect(
    <a href="../../../engine/core/types.html#symbol-f32">f32</a> aspect) <span class="k">noexcept</span>;</code></pre></div>

<p>Records the viewport&#x27;s width / height; a value that is not finite or not positive is ignored.</p>

#### `set_viewport_height` {#function-set-viewport-height}

<div class="function-declaration" id="function-set-viewport-height-1"><pre><code><span class="k">void</span> set_viewport_height(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> height,
    <a href="../../../engine/core/types.html#symbol-f32">f32</a> scale = <span class="mi">1.0</span>f) <span class="k">noexcept</span>;</code></pre></div>

<p>Records the height and matching scale for box sampling, icon limits and screen-space pictures.</p>

#### `start_new_history` {#function-start-new-history}

<div class="function-declaration" id="function-start-new-history-1"><pre><code><span class="k">void</span> start_new_history(
    std::string_view command,
    std::string_view label,
    std::string_view reason);</code></pre></div>

<p>Starts the undo history new after <code>command</code> changed something without an undo record: every step, what open transactions recorded and the file edits the play session kept go, since none of them can be taken back correctly across that change. A <code>WARN</code> and warning {code: &quot;<code>UNDO_HISTORY_RESET</code>&quot;, message, cmd}.</p>

#### `submit_prefab_view` {#function-submit-prefab-view}

<div class="function-declaration" id="function-submit-prefab-view-1"><pre><code><span class="k">void</span> submit_prefab_view();</code></pre></div>

<p>Shows the current prefab instead of the level in this frame&#x27;s Scene picture.</p>

#### `sync_themes` {#function-sync-themes}

<div class="function-declaration" id="function-sync-themes-1"><pre><code><span class="k">void</span> sync_themes();</code></pre></div>

<p>Requests <code><a href="#function-user-settings-1">user_settings</a>()</code>.activeTheme from the library and, when the active theme changed since the last call (another theme, or new values of the same one), emits <code>theme.changed</code> {active} and asks the UI host, when one is registered, to refresh. Every change the context or a command makes to the themes ends with it; code that changes the library directly calls it too.</p>

#### `system_dialogs_enabled` {#function-system-dialogs-enabled}

<div class="function-declaration" id="function-system-dialogs-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> system_dialogs_enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `take_unrecorded_prompt` {#function-take-unrecorded-prompt}

<div class="function-declaration" id="function-take-unrecorded-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../protocol/protocol-message/protocol-request.html">protocol_request</a>&gt; take_unrecorded_prompt();</code></pre></div>

<p>Closes the question for &quot;Continue without undo&quot; and hands out the request to dispatch, which now carries allowUnrecorded. It counts as sent when the question was raised: a scene edit is refused once another scene is open or play started or stopped, and unsaved changes made meanwhile are not discarded. nullopt when nothing is asked.</p>

#### `tell_export_line` {#function-tell-export-line}

<div class="function-declaration" id="function-tell-export-line-1"><pre><code><span class="k">void</span> tell_export_line(
    <a href="../../../engine/core/types.html#symbol-u64">u64</a> number,
    <a href="../../../engine/core/log.html#symbol-log-level">core::log_level</a> level,
    std::string_view line) <span class="k">const</span>;</code></pre></div>

#### `themes` {#function-themes}

<div class="function-declaration" id="function-themes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../theme-library/theme-library.html">theme_library</a> &amp;themes() <span class="k">noexcept</span>;</code></pre></div>

<p>The built-in and user themes and the active one. Its folder is &lt;user config&gt;/themes, set with <code><a href="#function-set-user-config-directory-1">set_user_config_directory</a>()</code>; the requested theme is <code><a href="#function-user-settings-1">user_settings</a>()</code>.activeTheme.</p>

<div class="function-declaration" id="function-themes-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../theme-library/theme-library.html">theme_library</a> &amp;themes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `tick` {#function-tick}

<div class="function-declaration" id="function-tick-1"><pre><code><span class="k">void</span> tick();</code></pre></div>

<p>The per-frame body (docs 3.2): server poll, completed async replies, inbound requests (capped), play tick, screenshot tick, log events, server flush. Called by the editor layer&#x27;s <code>on_update</code> or by <code>editor_application::headless_tick</code>. Once a request leaves a <code>project.open</code> pending, the requests after it are not dispatched on the project about to close: they are held, in order, and dispatched first in the next tick (within the same cap), after the restart; those of a client that disconnected meanwhile are dropped. While imports the start put off are left (<code><a href="#function-imports-1">imports</a>()</code>), a client&#x27;s requests are held the same way: the types and dependencies of those sources are not known yet, and an answer without them would look complete. <code>session.hello</code>, <code>session.ping</code>, <code>session.subscribe</code>, <code>project.trust</code>, <code>project.<a href="../project-trust.html#symbol-trust-state">trust_state</a></code>, <code>editor.quit</code> and <code>project.open</code> run at once, unless the client has an earlier request waiting; <code>project.cancel_export</code> always does. A progress event tells how far the imports are. An action of the person that waits for imports follows the held requests, which were sent before it could happen. A held scene edit is refused with <code>STALE_STATE</code> when another scene was opened or the play state changed meanwhile, unless a request of the same client did that, and <code><a href="#function-rebind-1">rebind</a>()</code> answers what waits for the old project&#x27;s imports with <code>CANCELLED</code>.</p>

#### `trust` {#function-trust}

<div class="function-declaration" id="function-trust-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../project-trust/project-trust.html">project_trust</a> *trust() <span class="k">noexcept</span>;</code></pre></div>

<p>The answers about which projects may be opened, or <code>nullptr</code> (a context built over a bare application in tests: <code>project.trust</code>, <code>project.revoke_trust</code> and <code>project.<a href="../project-trust.html#symbol-trust-state">trust_state</a></code> then answer <code>NOT_AVAILABLE</code>). The <code><a href="../editor-application/editor-application.html">editor_application</a></code> owns it and applies it where a project is opened.</p>

#### `trust_prompt` {#function-trust-prompt}

<div class="function-declaration" id="function-trust-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;std::filesystem::path&gt; &amp;trust_prompt() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The project the window asks about, as <code>raise_trust_prompt</code> kept it; nullopt when it asks about none.</p>

#### `trust_prompt_enabled` {#function-trust-prompt-enabled}

<div class="function-declaration" id="function-trust-prompt-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> trust_prompt_enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `ui_host` {#function-ui-host}

<div class="function-declaration" id="function-ui-host-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-ui-host/editor-ui-host.html">editor_ui_host</a> *ui_host() <span class="k">noexcept</span>;</code></pre></div>

<p>The UI that serves commands such as <code>editor.layout.reset</code>, or <code>nullptr</code>: headless, or no UI layer is attached. Commands that need it answer <code>NOT_AVAILABLE</code> without one.</p>

<div class="function-declaration" id="function-ui-host-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../editor-ui-host/editor-ui-host.html">editor_ui_host</a> *ui_host() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `undo` {#function-undo}

<div class="function-declaration" id="function-undo-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../undo-stack/undo-stack.html">undo_stack</a> &amp;undo() <span class="k">noexcept</span>;</code></pre></div>

#### `undo_payloads` {#function-undo-payloads}

<div class="function-declaration" id="function-undo-payloads-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html">undo_payload_store</a> &amp;undo_payloads() <span class="k">noexcept</span>;</code></pre></div>

<p>The files the undo history keeps on disk (editor/core/undo_payload_store.h). A new one is made for each project that is opened.</p>

#### `unrecorded_prompt` {#function-unrecorded-prompt}

<div class="function-declaration" id="function-unrecorded-prompt-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="unrecorded-request.html">unrecorded_request</a>&gt; &amp;unrecorded_prompt() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the window asks about; nullopt when it asks nothing.</p>

#### `unrecorded_prompt_enabled` {#function-unrecorded-prompt-enabled}

<div class="function-declaration" id="function-unrecorded-prompt-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> unrecorded_prompt_enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `unregister_response_sink` {#function-unregister-response-sink}

<div class="function-declaration" id="function-unregister-response-sink-1"><pre><code><span class="k">void</span> unregister_response_sink(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

#### `unsaved_file_lines` {#function-unsaved-file-lines}

<div class="function-declaration" id="function-unsaved-file-lines-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;std::string&gt; unsaved_file_lines() <span class="k">const</span>;</code></pre></div>

<p>What the question about unsaved changes adds for the prefab files that are no longer as they were when the scene was saved last: at most one sentence about parts that a prefab has now and the scene&#x27;s file still has too (&quot;<code>light</code> is in <code>wheel</code> now. Without saving, it&#x27;s there twice.&quot;), and one about parts an Undo took back from a prefab after the scene was saved (&quot;<code>door</code> was taken back by Undo after this scene was saved. Without saving, it&#x27;s gone from the scene.&quot;). Empty when every file is as it was.</p>

#### `user_config_directory` {#function-user-config-directory}

<div class="function-declaration" id="function-user-config-directory-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::filesystem::path &amp;user_config_directory() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The per-user configuration folder (--user-config or <code>platform::user_config_directory()</code>), empty when none could be resolved: the user settings then live in memory only.</p>

#### `user_settings` {#function-user-settings}

<div class="function-declaration" id="function-user-settings-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> &amp;user_settings() <span class="k">noexcept</span>;</code></pre></div>

<p>The user settings this editor uses (active theme, recent projects), as loaded at startup and changed since. Changing them here does not save them: a change that must last goes through <code>update_user_settings()</code> on <code><a href="#function-user-config-directory-1">user_config_directory</a>()</code>, which re-reads the file other editors share. A theme chosen here takes effect at the next <code><a href="#function-sync-themes-1">sync_themes</a>()</code> (the folder watch calls it twice a second).</p>

<div class="function-declaration" id="function-user-settings-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../user-settings/editor-user-settings.html">editor_user_settings</a> &amp;user_settings() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `viewed_prefab` {#function-viewed-prefab}

<div class="function-declaration" id="function-viewed-prefab-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../editor-context.html">prefab_view</a> *viewed_prefab() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The top prefab document, or <code>null</code> when looking at the level.</p>

#### `viewport_aspect` {#function-viewport-aspect}

<div class="function-declaration" id="function-viewport-aspect-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-f32">f32</a> viewport_aspect() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The width / height of the viewport the UI draws (<code>DEFAULT_VIEWPORT_ASPECT</code> until a viewport panel reports one): <code>view.pick</code> builds its ray with it when the request names no aspect.</p>

#### `viewport_height` {#function-viewport-height}

<div class="function-declaration" id="function-viewport-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-u32">u32</a> viewport_height() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Last Scene picture height in framebuffer pixels. A headless editor starts at 720.</p>

#### `viewport_scale` {#function-viewport-scale}

<div class="function-declaration" id="function-viewport-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/types.html#symbol-f32">f32</a> viewport_scale() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>UI scale in pixels of the last Scene picture, one before the first picture or headless.</p>

#### `waits_for_export` {#function-waits-for-export}

<div class="function-declaration" id="function-waits-for-export-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> waits_for_export(
    std::string_view command) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for the commands that would end a running <code>project.export</code>, <code>editor.quit</code> and <code>project.open</code>, while one runs: whoever dispatches a client&#x27;s request waits with them until the export has ended. The window asks its person instead, and what they then choose ends the export.</p>

#### `world` {#function-world}

<div class="function-declaration" id="function-world-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/ecs/world/world.html">ecs::world</a> &amp;world() <span class="k">noexcept</span>;</code></pre></div>

#### `write_scene` {#function-write-scene}

<div class="function-declaration" id="function-write-scene-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;std::string&gt; write_scene(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../../../engine/scene/prefab-nested/scene-text.html">scene::scene_text</a>&gt; *kept = nullptr);</code></pre></div>

<p>The text of the open scene as Save writes it, made by <code>scene::write_scene_text</code> from the entities and from what the scene&#x27;s text keeps beside them since it was opened or last saved: what it says that no entity shows at the moment, such as the changes of a copy whose prefab is missing. Every writer of the open scene takes its text here (Save, the autosave, File Recovery, the size line), or the next file loses those. <code>kept</code> gets what stays beside the scene once this text is its file: a Save hands it to <code><a href="#function-keep-scene-text-1">keep_scene_text</a>()</code> after the file is written, a writer of a copy leaves it out.</p>

### Private

#### `bind_engine` {#function-bind-engine}

<div class="function-declaration" id="function-bind-engine-1"><pre><code><span class="k">void</span> bind_engine(
    <a href="../../../engine/engine/application/application.html">engine::application</a> &amp;engine);</code></pre></div>

#### `cancel_requests_of_the_old_project` {#function-cancel-requests-of-the-old-project}

<div class="function-declaration" id="function-cancel-requests-of-the-old-project-1"><pre><code><span class="k">void</span> cancel_requests_of_the_old_project();</code></pre></div>

<p><code><a href="#function-rebind-1">rebind</a>()</code> only: answers what waited for the imports of the project that is gone.</p>

#### `discard_edit_queries` {#function-discard-edit-queries}

<div class="function-declaration" id="function-discard-edit-queries-1"><pre><code><span class="k">void</span> discard_edit_queries() <span class="k">noexcept</span>;</code></pre></div>

#### `enter_prefab` {#function-enter-prefab}

<div class="function-declaration" id="function-enter-prefab-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; enter_prefab(
    std::shared_ptr&lt;<a href="../editor-context.html">prefab_view</a>&gt; view);</code></pre></div>

#### `follow_drafts` {#function-follow-drafts}

<div class="function-declaration" id="function-follow-drafts-1"><pre><code><span class="k">void</span> follow_drafts();</code></pre></div>

#### `follow_own_change` {#function-follow-own-change}

<div class="function-declaration" id="function-follow-own-change-1"><pre><code><span class="k">void</span> follow_own_change(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId);</code></pre></div>

<p>A request of this client replaced the scene or changed the play state: what it sent behind that one is meant for the new state (<code>protocol_request::heldSince</code>).</p>

#### `forward_log_events` {#function-forward-log-events}

<div class="function-declaration" id="function-forward-log-events-1"><pre><code><span class="k">void</span> forward_log_events();</code></pre></div>

#### `hold_request` {#function-hold-request}

<div class="function-declaration" id="function-hold-request-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> hold_request(
    <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request);</code></pre></div>

<p>Takes the request into <code>mHeldRequests</code> and returns <code>true</code> when it waits for the running export or for the imports the start put off, or its client already has one there: a client&#x27;s requests keep their order. <code>project.cancel_export</code> never waits, and neither does an ending command that the client&#x27;s token refuses. A <code>project.export</code> that waits for the imports, what its client sent before it, and an <code>editor.quit</code> or <code>project.open</code> behind it, are recorded now and carried out although their client leaves, as they are once the export runs.</p>

#### `holds_work_of` {#function-holds-work-of}

<div class="function-declaration" id="function-holds-work-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> holds_work_of(
    <a href="../../../engine/core/types.html#symbol-u32">u32</a> clientId) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while something of the client is still with the editor: a request held back behind a <code>project.open</code>, for an export or for the imports, one that is pending, or an answer not sent yet.</p>

#### `keep_without_client` {#function-keep-without-client}

<div class="function-declaration" id="function-keep-without-client-1"><pre><code><span class="k">void</span> keep_without_client(
    <a href="../protocol/protocol-message/protocol-request.html">protocol_request</a> &amp;request);</code></pre></div>

<p><code><a href="#function-hold-request-1">hold_request</a>()</code> only: the request is carried out although its client leaves, and the audit log has it.</p>

#### `release_held_requests` {#function-release-held-requests}

<div class="function-declaration" id="function-release-held-requests-1"><pre><code><span class="k">void</span> release_held_requests();</code></pre></div>

<p>Hands what waited for something that has ended to the frame&#x27;s requests, ahead of the others. They are looked at again there: one may have to wait for something else now.</p>

#### `release_scene_text_values` {#function-release-scene-text-values}

<div class="function-declaration" id="function-release-scene-text-values-1"><pre><code><span class="k">void</span> release_scene_text_values(
    std::span&lt;<span class="k">const</span> <a href="../../../engine/core/types.html#symbol-u16">u16</a>&gt; ids);</code></pre></div>

<p>The kept text of the open scene lets go of the values of these components (<code>scene::without_component_values</code>): the module whose code made them is about to close.</p>

#### `report_modules_failed_before` {#function-report-modules-failed-before}

<div class="function-declaration" id="function-report-modules-failed-before-1"><pre><code><span class="k">void</span> report_modules_failed_before();</code></pre></div>

<p>Logs an ERROR for each module that failed to load before this context existed. The first engine of an editor loads its modules before the Console listens to the log, which replays nothing, so without it the Console says nothing of a plugin that is missing, one that is not built yet for example. A later engine (rebind) starts with the Console listening.</p>

#### `report_scripts_unavailable_before` {#function-report-scripts-unavailable-before}

<div class="function-declaration" id="function-report-scripts-unavailable-before-1"><pre><code><span class="k">void</span> report_scripts_unavailable_before();</code></pre></div>

<p>Logs one <code>WARN</code> when the open project&#x27;s scripts can&#x27;t run (<code>can_run_scripts</code>), for the same reason: the engine&#x27;s own warning of a missing .NET runtime came before the Console listened.</p>

#### `requests_go_first` {#function-requests-go-first}

<div class="function-declaration" id="function-requests-go-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> requests_go_first() <span class="k">const</span>;</code></pre></div>

<p>True while requests of clients go before the action of the person that waits for its imports: all that wait, for an action that needs the whole list, and otherwise those that can change the scene or the play state. What such a request started has to end too (an <code>editor.exec_file</code>).</p>

#### `tell_undo_push` {#function-tell-undo-push}

<div class="function-declaration" id="function-tell-undo-push-1"><pre><code><span class="k">void</span> tell_undo_push(
    <a href="../undo-stack.html#symbol-undo-push">undo_push</a> pushed,
    std::string_view label,
    <a href="../../../engine/core/types.html#symbol-usize">usize</a> commands);</code></pre></div>

<p><code><a href="#function-push-undo-step-1">push_undo_step</a>()</code> and <code><a href="#function-end-transaction-1">end_transaction</a>()</code>: the notice about a step of <code>commands</code> commands, when one is due.</p>

## Implementation Notes

<!-- doc-content:notes:start -->
Use `can_run_scripts()` before offering an action that runs code. A non-null `scripting()` also serves an editor
that can retain a scene's script entries but has no working .NET runtime. An explicitly requested null host
supports headless commands. `scripts()` tracks the project's build independently of the host.
<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-hold-for-export"></a>
<a id="function-hold-for-export-1"></a>
<a id="function-script-build-succeeded"></a>
<a id="function-script-build-succeeded-1"></a>
<!-- doc-legacy-anchors:end -->
