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
<tr><td>public</td><td><code class="signature">CLIP_<wbr>KIND_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"clip_kind"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">COPY_<wbr>PATH_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"copy_path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">COPY_<wbr>RELATIVE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"copy_<wbr>relative_<wbr>path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">COPY_<wbr>UUID_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"copy_uuid"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">CREATE_<wbr>PREFAB_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"create_prefab"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DELETE_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete_<wbr>open_<wbr>scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">DELETE_ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">EMPTY_<wbr>FOLDER_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"empty_folder"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FILTER_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"filter"</span></code></td><td>The keys of the panel&#x27;s kit widgets (tests and automation find them in the frame record): the filter and import fields (their edits&#x27; ids are <code>kit::field_id</code> of the key), the List and Tiles switch, Import, the table, the tiles, a row&#x27;s context menu (keyed under the row&#x27;s index in the table&#x27;s rows) and a tile&#x27;s, their items, the delete dialog and the empty states.</td></tr>
<tr><td>public</td><td><code class="signature">FOLDER_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"delete_folder"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FOLDERS_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"tree"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>COUNT_<wbr>CAP</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">10000</span></code></td><td>A drop stops listing past this many files, so a dropped drive root cannot hold the editor up: the question then has no Import and asks for smaller folders.</td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import_many"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>FIELD_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import_path"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>FRAME_<wbr>BUDGET_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.008</span></code></td><td>How long a frame&#x27;s share of a drop&#x27;s import may run: files are imported until it is used up, at least one a frame.</td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>QUESTION_<wbr>BYTES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">100</span> * MIB</code></td><td>The most bytes a drop imports without asking, 100 MiB: more ask once, as more files do.</td></tr>
<tr><td>public</td><td><code class="signature">IMPORT_<wbr>QUESTION_<wbr>THRESHOLD</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">200</span></code></td><td>The most files a drop imports without asking: more ask once, with the count and the size (a folder dropped by mistake can hold thousands).</td></tr>
<tr><td>public</td><td><code class="signature">IMPORTING_<wbr>ROWS_<wbr>SECONDS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.25</span></code></td><td>While imports the start put off run, every frame changes the records. The rows follow no more often than this many seconds apart then, and at once when the last import is done.</td></tr>
<tr><td>public</td><td><code class="signature">INSTANTIATE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"instantiate"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Asked<wbr>Database</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../../../engine/assets/asset-database/asset-database.html">assets::<wbr>asset_<wbr>database</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Asked<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Ask<wbr>Missing<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBuiltAt</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Built<wbr>Database</code></td><td><code class="signature"><span class="k">const</span> <a href="../../../../../engine/assets/asset-database/asset-database.html">assets::<wbr>asset_<wbr>database</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBuiltFilter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBuiltFolder</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Built<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBuiltScene</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mBuiltTypes</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mClipKinds</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">clip_<wbr>kinds</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Confirm<wbr>Open<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDiskFolders</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">asset_<wbr>folder_<wbr>list</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropOffer</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropTaken</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"asset_menu"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mExpanded</code></td><td><code class="signature">std::<wbr>set&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{<span class="s">""</span>}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilesSince</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilter</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFolder</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Folder<wbr>Opened</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFolderRows</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFolders</code></td><td><code class="signature">std::vector&lt;<a href="ui-asset-browser-panel-folder-row.html">folder_row</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImport</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">drop_<wbr>progress</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImportList</code></td><td><code class="signature">std::shared_ptr&lt;<a href="../../prompt/ui-prompt.html">prompt</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mImportPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Import<wbr>Question<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MISSING_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"remove_missing"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLinkedFiles</code></td><td><code class="signature">std::<wbr>set&lt;<wbr>std::<wbr>string,<wbr> std::<wbr>less&lt;<wbr>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuDrawn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuRow</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuTarget</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMove</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">move_<wbr>state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Open<wbr>Scene<wbr>Request</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>Gone</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>Path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Delete<wbr>Uuid</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Folder</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">folder_<wbr>delete</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Missing</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">missing_<wbr>delete</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPendingPlan</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">drop_<wbr>plan</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPictures</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../asset-browser-panel.html">asset_<wbr>pictures</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Progress<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Properties<wbr>Request</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr><a href="ui-properties-request.html">properties_<wbr>request</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reveal<wbr>Folder</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reveal<wbr>Selected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRows</code></td><td><code class="signature">std::vector&lt;<a href="ui-asset-browser-panel-asset-row.html">asset_row</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsBuilt</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSelectedKey</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>Path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Shown<wbr>Folders</code></td><td><code class="signature">std::vector&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Status<wbr>Titles</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-asset-browser-panel-worded-title.html">worded_<wbr>title</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTileMenuAt</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTreeMenuAt</code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f)</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tree<wbr>Menu<wbr>Path</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tree<wbr>Selection</code></td><td><code class="signature">std::<wbr>optional&lt;<wbr>std::<wbr>string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypeTitles</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-asset-browser-panel-worded-title.html">worded_<wbr>title</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mViewWarned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>ASSETS_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_assets"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_<wbr>DATABASE_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_database"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_MATCH_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_match"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">OPEN_<wbr>SCENE_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"open_scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">OPEN_<wbr>SCRIPT_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"open_script"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PROGRESS_<wbr>DIALOG_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"import_<wbr>progress"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">PROPERTIES_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"properties"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"assets"</span></code></td><td>The panel&#x27;s registry name (the workspace&#x27;s Window menu and layout key).</td></tr>
<tr><td>public</td><td><code class="signature">REIMPORT_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"reimport"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">SHOW_<wbr>IN_<wbr>FOLDER_<wbr>ITEM</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"show_in_folder"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TABLE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"asset_rows"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TILE_<wbr>MENU_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"tile_menu"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">TILES_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"asset_tiles"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">VIEW_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"view"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `cancel_import` {#function-cancel-import}

<div class="function-declaration" id="function-cancel-import-1"><pre><code><span class="k">void</span> cancel_import() <span class="k">noexcept</span>;</code></pre></div>

<p>The progress dialog&#x27;s Cancel: the import stops at its next frame and takes back everything it did. Nothing when no import runs.</p>

#### `cancel_missing_delete` {#function-cancel-missing-delete}

<div class="function-declaration" id="function-cancel-missing-delete-1"><pre><code><span class="k">void</span> cancel_missing_delete() <span class="k">noexcept</span>;</code></pre></div>

<p>The question&#x27;s &quot;Cancel&quot;: the asset stays listed.</p>

#### `cancel_pending_delete` {#function-cancel-pending-delete}

<div class="function-declaration" id="function-cancel-pending-delete-1"><pre><code><span class="k">void</span> cancel_pending_delete() <span class="k">noexcept</span>;</code></pre></div>

<p>The dialog&#x27;s &quot;Cancel&quot;: forgets the pending delete; the scene and its file stay.</p>

#### `confirm_missing_delete` {#function-confirm-missing-delete}

<div class="function-declaration" id="function-confirm-missing-delete-1"><pre><code><span class="k">void</span> confirm_missing_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Remove References clears editable fields and removes the missing asset in one step. Remove Anyway, its name when some places can&#x27;t be cleared, leaves those as dead links. Closing an open scene also requires its separate confirmation. Nothing without a pending one, or when the file is back. When something else uses the asset by now, the question stays and names what does. It also stays, with the reason, when the command refuses.</p>

#### `confirm_pending_delete` {#function-confirm-pending-delete}

<div class="function-declaration" id="function-confirm-pending-delete-1"><pre><code><span class="k">void</span> confirm_pending_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The dialog&#x27;s &quot;Close and delete&quot;: one <code>asset.delete</code> with closeOpenScene, which deletes the scene&#x27;s file and closes the scene (unsaved changes are dropped). Nothing happens when no delete is pending. While playing or paused the command refuses closeOpenScene, so nothing is sent and the delete stays pending: the dialog disables the button and asks to stop playing first. When the file went away or came back since the question was put, nothing is sent either and the dialog asks about what is there now. A scene whose file is gone and that others use turns into the question that names them.</p>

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

<p>The filter&#x27;s text: an asset is listed when its path below the open folder holds it, ignoring case by Unicode simple case folding (&quot;écran&quot; finds Écran.png; no locale rules).</p>

#### `has_pending_delete` {#function-has-pending-delete}

<div class="function-declaration" id="function-has-pending-delete-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_delete() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the confirmation for deleting the open scene waits for an answer.</p>

#### `has_pending_import` {#function-has-pending-import}

<div class="function-declaration" id="function-has-pending-import-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_import() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the question about a drop waits for an answer.</p>

#### `has_pending_missing_delete` {#function-has-pending-missing-delete}

<div class="function-declaration" id="function-has-pending-missing-delete-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending_missing_delete() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the question for removing an asset whose file is gone waits for an answer.</p>

#### `import_files` {#function-import-files}

<div class="function-declaration" id="function-import-files-1"><pre><code><span class="k">void</span> import_files(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::span&lt;<span class="k">const</span> std::string&gt; paths);</code></pre></div>

<p>Imports dropped paths (see the header comment). The drop is planned first (<code>plan_drop</code>: every file listed, counted and sized before anything is copied). A single file is one <code>asset.import</code>; anything else starts the import over several frames, whose progress dialog the next draw opens. A drop past <code>IMPORT_QUESTION_THRESHOLD</code> files or <code>IMPORT_QUESTION_BYTES</code>, past <code>IMPORT_COUNT_CAP</code>, or larger than the free disk space waits instead for the question the next draw opens, with its plan kept for the answer; a drop while one waits replaces it. Refused (a <code>WARN</code>) while an import runs.</p>

#### `import_folder` {#function-import-folder}

<div class="function-declaration" id="function-import-folder-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string import_folder(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>The folder under assets:// an import from the editor goes to (&quot;textures/ui&quot;, &quot;&quot; for the top): the open one, or the nearest above it that is still on the disk.</p>

#### `import_progress` {#function-import-progress}

<div class="function-declaration" id="function-import-progress-1"><pre><code>[[<span class="na">nodiscard</span>]] std::pair&lt;usize, <a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt; import_progress() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The running import&#x27;s files handled so far and its files in all, (0, 0) when none runs.</p>

#### `importing` {#function-importing}

<div class="function-declaration" id="function-importing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> importing() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a drop&#x27;s files are being imported (the progress dialog is up).</p>

#### `instantiate` {#function-instantiate}

<div class="function-declaration" id="function-instantiate-1"><pre><code><span class="k">bool</span> instantiate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view uuid);</code></pre></div>

<p>Instantiate places a copy in the level, waiting for outstanding imports when needed.</p>

#### `offer_drop` {#function-offer-drop}

<div class="function-declaration" id="function-offer-drop-1"><pre><code><span class="k">void</span> offer_drop(
    std::span&lt;<span class="k">const</span> std::string&gt; paths);</code></pre></div>

<p>Paths dropped on the editor window (UTF-8, files or folders), copied in place of any offered before. The panel&#x27;s next draw imports them (<code>import_files</code>) when they land on its window (<code>kit::window_takes_drop</code>), and leaves them for <code><a href="#function-withdraw-drop-1">withdraw_drop</a>()</code> otherwise.</p>

#### `open_asset` {#function-open-asset}

<div class="function-declaration" id="function-open-asset-1"><pre><code><span class="k">bool</span> open_asset(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view path,
    std::string_view uuid);</code></pre></div>

<p>Opens an asset as a double click on its row does: a scene (&quot;.<code>scene.json</code>&quot;) becomes the request the workspace takes (<code>take_open_scene_request</code>), a prefab opens in a separate view, and a script opens by path through <code>script.open</code>. Other files ask for Properties. Returns whether an open was requested.</p>

#### `pending_delete_path` {#function-pending-delete-path}

<div class="function-declaration" id="function-pending-delete-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;pending_delete_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The asset path the confirmation asks about, &quot;&quot; when none is pending.</p>

#### `request_delete` {#function-request-delete}

<div class="function-declaration" id="function-request-delete-1"><pre><code><span class="k">void</span> request_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view uuid,
    std::string_view path);</code></pre></div>

<p>The Delete action of a row (tests call it directly). An asset is deleted at once through <code>asset.delete</code>. The file behind the open scene is not: it becomes the pending delete, and the next draw opens the confirmation dialog whose buttons are <code><a href="#function-confirm-pending-delete-1">confirm_pending_delete</a>()</code> and <code><a href="#function-cancel-pending-delete-1">cancel_pending_delete</a>()</code>. An asset whose file is gone leaves the list, at once when no scene or prefab uses it and after a question that names them otherwise (<code>confirm_missing_delete</code>, <code>cancel_missing_delete</code>). A question that already waits is dropped for the new one.</p>

#### `rows_drawn` {#function-rows-drawn}

<div class="function-declaration" id="function-rows-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> rows_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The rows the last draw drew (the list&#x27;s or the tiles&#x27; visible ones).</p>

#### `selected_path` {#function-selected-path}

<div class="function-declaration" id="function-selected-path-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::string &amp;selected_path() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The path of the selected row&#x27;s asset, &quot;&quot; when none is selected.</p>

#### `take_open_scene_request` {#function-take-open-scene-request}

<div class="function-declaration" id="function-take-open-scene-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;std::string&gt; take_open_scene_request() <span class="k">noexcept</span>;</code></pre></div>

<p>Takes the scene the panel last asked to open (its asset path), once: the workspace opens it through <code>request_open_scene</code>, which asks first while the open scene has unsaved changes (<code>scene.open</code> drops them and clears the undo stack). nullopt when none is waiting.</p>

#### `take_properties_request` {#function-take-properties-request}

<div class="function-declaration" id="function-take-properties-request-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="ui-properties-request.html">properties_request</a>&gt; take_properties_request() <span class="k">noexcept</span>;</code></pre></div>

<p>Takes this frame&#x27;s file selection or explicit Properties request once. Folders send neither.</p>

#### `withdraw_drop` {#function-withdraw-drop}

<div class="function-declaration" id="function-withdraw-drop-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> withdraw_drop() <span class="k">noexcept</span>;</code></pre></div>

<p>Takes the offer back once the panels drew (the workspace&#x27;s step): <code>true</code> when this panel&#x27;s draw took it to import, <code>false</code> when it was not taken (dropped elsewhere, the panel closed or behind another tab, a menu or dialog open). Either way nothing is kept for a later draw.</p>

### Private

#### `cancel_pending_import` {#function-cancel-pending-import}

<div class="function-declaration" id="function-cancel-pending-import-1"><pre><code><span class="k">void</span> cancel_pending_import() <span class="k">noexcept</span>;</code></pre></div>

#### `choose_view` {#function-choose-view}

<div class="function-declaration" id="function-choose-view-1"><pre><code><span class="k">void</span> choose_view(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../user-settings.html#symbol-assets-view">assets_view</a> view);</code></pre></div>

<p>Shows the open folder in another view and keeps the choice in the user settings.</p>

#### `collect_folders` {#function-collect-folders}

<div class="function-declaration" id="function-collect-folders-1"><pre><code><span class="k">void</span> collect_folders(
    std::span&lt;<span class="k">const</span> <a href="ui-asset-browser-panel-listed-asset.html">listed_asset</a>&gt; listed,
    std::span&lt;<span class="k">const</span> std::string_view&gt; pending);</code></pre></div>

<p>Builds <code>mFolders</code> from the folders the listed paths (relative to assets://) lie in and those on the disk.</p>

#### `collect_rows` {#function-collect-rows}

<div class="function-declaration" id="function-collect-rows-1"><pre><code><span class="k">void</span> collect_rows(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/assets/asset-database/asset-database.html">assets::asset_database</a> &amp;database);</code></pre></div>

<p>Builds the rows again when the database (its address, or the engine bound since: <code>scene_generation</code>), its records (<code>asset_database::revision</code>), the registered asset types, the open folder or the filter changed since the last build, and keeps them otherwise. An open folder that is gone gives way to the nearest one above it.</p>

#### `confirm_folder_delete` {#function-confirm-folder-delete}

<div class="function-declaration" id="function-confirm-folder-delete-1"><pre><code><span class="k">void</span> confirm_folder_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `delete_selected` {#function-delete-selected}

<div class="function-declaration" id="function-delete-selected-1"><pre><code><span class="k">void</span> delete_selected(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Del takes the same path as the selected row&#x27;s Delete. Nothing once it is no longer listed.</p>

#### `draw_delete_confirmation` {#function-draw-delete-confirmation}

<div class="function-declaration" id="function-draw-delete-confirmation-1"><pre><code><span class="k">void</span> draw_delete_confirmation(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_folder_delete` {#function-draw-folder-delete}

<div class="function-declaration" id="function-draw-folder-delete-1"><pre><code><span class="k">void</span> draw_folder_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> std::string &amp;path);</code></pre></div>

<p>One folder action for the tree, the table and the tiles. The preview supplies the token and the reason for asking. Only a confirmed permanent deletion may bypass the history budget.</p>

#### `draw_folder_question` {#function-draw-folder-question}

<div class="function-declaration" id="function-draw-folder-question-1"><pre><code><span class="k">void</span> draw_folder_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_folders` {#function-draw-folders}

<div class="function-declaration" id="function-draw-folders-1"><pre><code><span class="k">void</span> draw_folders(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> width,
    <span class="k">bool</span> deletePressed);</code></pre></div>

<p>The tree of folders, <code>width</code> wide, and what a click or a key in it asks for.</p>

#### `draw_import_progress` {#function-draw-import-progress}

<div class="function-declaration" id="function-draw-import-progress-1"><pre><code><span class="k">void</span> draw_import_progress();</code></pre></div>

#### `draw_import_question` {#function-draw-import-question}

<div class="function-declaration" id="function-draw-import-question-1"><pre><code><span class="k">void</span> draw_import_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_location` {#function-draw-location}

<div class="function-declaration" id="function-draw-location-1"><pre><code><span class="k">void</span> draw_location(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> std::string &amp;path,
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> *file);</code></pre></div>

<p>Shows the clicked entry in the file manager or copies the selected paths or identifiers.</p>

#### `draw_menu_items` {#function-draw-menu-items}

<div class="function-declaration" id="function-draw-menu-items-1"><pre><code><span class="k">void</span> draw_menu_items(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> &amp;row);</code></pre></div>

<p>The items of an asset&#x27;s menu, for its row and its tile.</p>

#### `draw_missing_question` {#function-draw-missing-question}

<div class="function-declaration" id="function-draw-missing-question-1"><pre><code><span class="k">void</span> draw_missing_question(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_row_menu` {#function-draw-row-menu}

<div class="function-declaration" id="function-draw-row-menu-1"><pre><code><span class="k">void</span> draw_row_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> &amp;row,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

#### `draw_strip` {#function-draw-strip}

<div class="function-declaration" id="function-draw-strip-1"><pre><code><span class="k">void</span> draw_strip(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_table` {#function-draw-table}

<div class="function-declaration" id="function-draw-table-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_table(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Draws the open folder as a list; <code>true</code> while the list has the keyboard.</p>

#### `draw_tile_menu` {#function-draw-tile-menu}

<div class="function-declaration" id="function-draw-tile-menu-1"><pre><code><span class="k">void</span> draw_tile_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The menu asked for on a tile: it stays with its asset, and closes when that is no longer listed.</p>

#### `draw_tiles` {#function-draw-tiles}

<div class="function-declaration" id="function-draw-tiles-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> draw_tiles(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The open folder as tiles (#183): the rows of <code>draw_table</code>, with its selection, opening and menu.</p>

#### `is_selected` {#function-is-selected}

<div class="function-declaration" id="function-is-selected-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_selected(
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> &amp;row) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `kind_of` {#function-kind-of}

<div class="function-declaration" id="function-kind-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-browser-panel.html#symbol-ui-clip-kind-shown">clip_kind_shown</a> kind_of(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> &amp;row);</code></pre></div>

<p>The kind of a row&#x27;s audio clip as far as it is read (<code><a href="../asset-browser-panel.html">clip_kinds</a>.h</code>); <code>UNKNOWN</code> for any other asset.</p>

#### `missing_delete_applies` {#function-missing-delete-applies}

<div class="function-declaration" id="function-missing-delete-applies-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> missing_delete_applies(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>False once the asset is gone from the records or its file is back while the question for it waits. Reads the disk (<code>support::presence_of</code>, the test of <code>asset.delete</code>), and updates what the question says.</p>

#### `note_question_checked` {#function-note-question-checked}

<div class="function-declaration" id="function-note-question-checked-1"><pre><code><span class="k">void</span> note_question_checked(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Remembers the records the waiting question was checked against.</p>

#### `open_folder` {#function-open-folder}

<div class="function-declaration" id="function-open-folder-1"><pre><code><span class="k">void</span> open_folder(
    std::string folder,
    <span class="k">bool</span> reveal);</code></pre></div>

<p>Opens a folder under assets:// (&quot;&quot; for its top). <code>reveal</code> also opens the tree down to it.</p>

#### `open_row` {#function-open-row}

<div class="function-declaration" id="function-open-row-1"><pre><code><span class="k">void</span> open_row(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

<p>Opens what a double click or Enter chose: a folder in the panel, an asset through <code>open_asset</code>.</p>

#### `question_is_stale` {#function-question-is-stale}

<div class="function-declaration" id="function-question-is-stale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> question_is_stale(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>True once for each change of the asset records since then: the disk is read again only for one, not every frame.</p>

#### `request_folder_delete` {#function-request-folder-delete}

<div class="function-declaration" id="function-request-folder-delete-1"><pre><code><span class="k">void</span> request_folder_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> std::string &amp;path);</code></pre></div>

#### `reveal_file` {#function-reveal-file}

<div class="function-declaration" id="function-reveal-file-1"><pre><code><span class="k">void</span> reveal_file(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../../../engine/assets/asset-types.html#symbol-asset-id">assets::asset_id</a> &amp;id);</code></pre></div>

#### `reveal_path` {#function-reveal-path}

<div class="function-declaration" id="function-reveal-path-1"><pre><code><span class="k">void</span> reveal_path(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view place);</code></pre></div>

<p>Shows a file or folder by its place from the assets folder on (&quot;assets/textures/door.png&quot;).</p>

#### `row_to_reveal` {#function-row-to-reveal}

<div class="function-declaration" id="function-row-to-reveal-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../../engine/core/types.html#symbol-usize">usize</a>&gt; row_to_reveal();</code></pre></div>

<p>The selected row&#x27;s index once after the view was switched, for the new view to scroll to.</p>

#### `select` {#function-select}

<div class="function-declaration" id="function-select-1"><pre><code><span class="k">void</span> select(
    <span class="k">const</span> <a href="ui-asset-browser-panel-asset-row.html">asset_row</a> *row);</code></pre></div>

<p>Selects a row; <code>nullptr</code> clears the selection.</p>

#### `select_for_move` {#function-select-for-move}

<div class="function-declaration" id="function-select-for-move-1"><pre><code><span class="k">void</span> select_for_move(
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <a href="../../../kit/views.html#symbol-kit-select-mode">kit::select_mode</a> mode);</code></pre></div>

#### `send_delete` {#function-send-delete}

<div class="function-declaration" id="function-send-delete-1"><pre><code><span class="k">bool</span> send_delete(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view uuid,
    std::string_view path,
    <span class="k">bool</span> closesScene,
    <span class="k">bool</span> confirmed);</code></pre></div>

<p>Asks what happens to an asset&#x27;s references when others use it, else deletes it if that is confirmed. False when neither happened.</p>

#### `shows_disk_folders` {#function-shows-disk-folders}

<div class="function-declaration" id="function-shows-disk-folders-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> shows_disk_folders() <span class="k">const</span>;</code></pre></div>

<p>True when <code>mFolders</code> holds the disk&#x27;s folders as they are now: each of them, and no empty one that went.</p>

#### `start_import` {#function-start-import}

<div class="function-declaration" id="function-start-import-1"><pre><code><span class="k">void</span> start_import(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../asset-browser-panel.html">drop_plan</a> plan);</code></pre></div>

<p>Runs a planned drop: one <code>asset.import</code> for a single file, else the import task and its progress dialog.</p>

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

<!-- doc-legacy-anchors:start -->
<a id="function-pending-import-bytes"></a>
<a id="function-pending-import-bytes-1"></a>
<a id="function-pending-import-count"></a>
<a id="function-pending-import-count-1"></a>
<!-- doc-legacy-anchors:end -->
