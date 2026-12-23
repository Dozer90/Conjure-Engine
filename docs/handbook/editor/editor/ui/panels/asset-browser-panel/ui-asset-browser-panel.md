---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [asset_browser_panel.h](../asset-browser-panel.md)

# ui::asset_browser_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/asset_browser_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/asset_browser_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API asset_browser_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::asset_browser_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">asset_browser_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_browser_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">COPY_<wbr>UUID_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"copy_uuid"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DELETE_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete_<wbr>open_<wbr>scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DELETE_ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FILTER_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"filter"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): the filter and import fields (their edits&#x27; ids are <code>kit::field_id</code> of the key), Import, the table, a row&#x27;s context menu (keyed under the row&#x27;s index in the table&#x27;s rows), its items, the delete dialog and the empty states.</td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>FIELD_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import_path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">INSTANTIATE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"instantiate"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Confirm<wbr>Open<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"asset_menu"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImportPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Open<wbr>Scene<wbr>Request</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>Path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>Uuid</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRows</code></td><td><code class="signature">std::vector&lt;<a href="ui-asset-browser-panel-asset-row.html">asset_row</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>Path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Status<wbr>Titles</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-asset-browser-panel-worded-title.html">worded_<wbr>title</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypeTitles</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-asset-browser-panel-worded-title.html">worded_<wbr>title</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>ASSETS_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_assets"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>DATABASE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_database"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_MATCH_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_match"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">OPEN_<wbr>SCENE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"open_scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"assets"</span></code></td><td>The panel&#x27;s registry name (the workspace&#x27;s Window menu and layout key).</td></tr>
<tr><td>public</td><td><code class="signature">REIMPORT_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"reimport"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TABLE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"assets"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `cancel_pending_delete` {#function-cancel-pending-delete}

<div class="function-declaration" id="function-cancel-pending-delete-1"><pre><code><span class="k">void</span> cancel_pending_delete() <span class="k">noexcept</span>;</code></pre></div>

<p>The dialog&#x27;s &quot;Cancel&quot;: forgets the pending delete; the scene and its file stay.</p>

#### `confirm_pending_delete` {#function-confirm-pending-delete}

<div class="function-declaration" id="function-confirm-pending-delete-1"><pre><code><span class="k">void</span> confirm_pending_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The dialog&#x27;s &quot;Close and delete&quot;: one <code>asset.delete</code> with closeOpenScene, which deletes the scene&#x27;s file and closes the scene (unsaved changes are dropped). Nothing happens when no delete is pending. While playing or paused the command refuses closeOpenScene, so nothing is sent and the delete stays pending: the dialog disables the button and asks to stop playing first.</p>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the strip and the table run across the panel.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `filter` {#function-filter}

<div class="function-declaration" id="function-filter-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;filter() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The filter&#x27;s text: a row is listed when its path holds it, ignoring case by Unicode simple case folding (&quot;écran&quot; finds Écran.png; no locale rules).</p>

#### `has_pending_delete` {#function-has-pending-delete}

<div class="function-declaration" id="function-has-pending-delete-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_delete() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the confirmation for deleting the open scene waits for an answer.</p>

#### `open_asset` {#function-open-asset}

<div class="function-declaration" id="function-open-asset-1"><pre><code><span class="k">bool</span> open_asset(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view path,
    std::string_view uuid);</code></pre></div>

<p>Opens an asset as a double click on its row does: a scene (&quot;.<code>scene.json</code>&quot;) becomes the request the workspace takes (<code>take_open_scene_request</code>), a prefab (&quot;.<code>prefab.json</code>&quot;) is instantiated into the open scene through <code>prefab.instantiate</code>; nothing for another asset, or for a prefab without an open scene. Returns whether the asset was asked to open.</p>

#### `pending_delete_path` {#function-pending-delete-path}

<div class="function-declaration" id="function-pending-delete-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;pending_delete_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The asset path the confirmation asks about, &quot;&quot; when none is pending.</p>

#### `request_delete` {#function-request-delete}

<div class="function-declaration" id="function-request-delete-1"><pre><code><span class="k">void</span> request_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view uuid,
    std::string_view path);</code></pre></div>

<p>The Delete action of a row (tests call it directly). An asset is deleted at once through <code>asset.delete</code>. The file behind the open scene is not: it becomes the pending delete, and the next draw opens the confirmation dialog whose buttons are <code><a href="#function-confirm-pending-delete-1">confirm_pending_delete</a>()</code> and <code><a href="#function-cancel-pending-delete-1">cancel_pending_delete</a>()</code>.</p>

#### `rows_drawn` {#function-rows-drawn}

<div class="function-declaration" id="function-rows-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> rows_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rows the last draw drew (the table&#x27;s visible rows).</p>

#### `selected_path` {#function-selected-path}

<div class="function-declaration" id="function-selected-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;selected_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The path of the selected row&#x27;s asset, &quot;&quot; when none is selected.</p>

#### `take_open_scene_request` {#function-take-open-scene-request}

<div class="function-declaration" id="function-take-open-scene-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;std::string&gt; take_open_scene_request() <span class="k">noexcept</span>;</code></pre></div>

<p>Takes the scene the panel last asked to open (its asset path), once: the workspace opens it through <code>request_open_scene</code>, which asks first while the open scene has unsaved changes (<code>scene.open</code> drops them and clears the undo stack). nullopt when none is waiting.</p>

### Private

#### `collect_rows` {#function-collect-rows}

<div class="function-declaration" id="function-collect-rows-1"><pre><code><span class="k">void</span> collect_rows(
    <span class="k">const</span> <a href="../../../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> &amp;database);</code></pre></div>

#### `draw_delete_confirmation` {#function-draw-delete-confirmation}

<div class="function-declaration" id="function-draw-delete-confirmation-1"><pre><code><span class="k">void</span> draw_delete_confirmation(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_row_menu` {#function-draw-row-menu}

<div class="function-declaration" id="function-draw-row-menu-1"><pre><code><span class="k">void</span> draw_row_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> &amp;row);</code></pre></div>

#### `draw_strip` {#function-draw-strip}

<div class="function-declaration" id="function-draw-strip-1"><pre><code><span class="k">void</span> draw_strip(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_table` {#function-draw-table}

<div class="function-declaration" id="function-draw-table-1"><pre><code><span class="k">void</span> draw_table(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `title_of_status` {#function-title-of-status}

<div class="function-declaration" id="function-title-of-status-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view title_of_status(
    std::string_view name);</code></pre></div>

<p>The title of a record&#x27;s status (&quot;Missing source&quot; of <code>MISSING_SOURCE</code>), worded once as a type&#x27;s is.</p>

#### `title_of_type` {#function-title-of-type}

<div class="function-declaration" id="function-title-of-type-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view title_of_type(
    std::string_view name);</code></pre></div>

<p>The title of a type&#x27;s registered name (or an importer&#x27;s id), worded the first time it is asked for and kept, so steady frames word nothing.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
