---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [hierarchy_panel.h](../hierarchy-panel.md)

# ui::hierarchy_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/hierarchy_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/hierarchy_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API hierarchy_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::hierarchy_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">hierarchy_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~hierarchy_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ADD_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"add"</span></code></td><td>The keys of the panel&#x27;s kit widgets, which tests and automation find in the frame record: the header&#x27;s Add action, the filter field (its edit&#x27;s id is <code>kit::field_id(FILTER_KEY)</code>), the tree, the context menu&#x27;s popup and the empty states.</td></tr>
<tr><td>public</td><td><code class="signature">ADD_MENU_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"add_entity"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FILTER_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"filter"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAddMoment</code></td><td><code class="signature"><a href="../../../protocol/protocol-message/scene-moment.html">scene_moment</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAddParent</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAnchor</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCache</code></td><td><code class="signature"><a href="../../hierarchy-cache/ui-hierarchy-cache.html">hierarchy_cache</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragHolder</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragMoment</code></td><td><code class="signature"><a href="../../../protocol/protocol-message/scene-moment.html">scene_moment</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragTree</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropped</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><a href="../../../../../engine/core/uuid/uuid.html">core::<wbr>uuid</a>&gt;</code></td><td><code class="signature">std::<wbr>make_<wbr>shared&lt;<wbr><a href="../../../../../engine/core/uuid/uuid.html">core::<wbr>uuid</a>&gt;()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">MENU_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"entity_menu"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilterText</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterEnd</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFooterStart</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHintDirty</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Hint<wbr>Generation</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Inspect<wbr>Scene</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastPrimary</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuAnchor</code></td><td><code class="signature"><a href="../../../kit/layout/kit-rect.html">kit::rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuCamera</code></td><td><code class="signature"><a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Menu<wbr>Clipboard</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuGuid</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuMoment</code></td><td><code class="signature"><a href="../../../protocol/protocol-message/scene-moment.html">scene_moment</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMenuOnScene</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Rename<wbr>Buffer</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Rename<wbr>Rebuild</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameRow</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Rename<wbr>Row<wbr>Known</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameScene</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Rename<wbr>Session</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameStart</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenaming</code></td><td><code class="signature"><a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Reveal<wbr>Frames</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRowsDrawn</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scene<wbr>Expanded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSceneHint</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScenePath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">""</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Scroll<wbr>Target</code></td><td><code class="signature"><a href="../../../../../engine/core/uuid/uuid.html">core::uuid</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Seen<wbr>Revision</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Selected<wbr>Here</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_MATCH_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_match"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">NO_SCENE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"no_scene"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REVEAL_<wbr>FRAMES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">3</span></code></td><td>How many frames of the tree drawing a revealed row the reveal is asked for: a tree&#x27;s first frames may draw the row before its window knows its content&#x27;s height (a window ImGui keeps hidden as it appears, a dock node settling), which a scroll is held to, so the request is repeated until it holds. Asking again once the row shows changes nothing.</td></tr>
<tr><td>public</td><td><code class="signature">SCENE_<wbr>ROW_<wbr>KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td>The tree key of the scene&#x27;s own heading row: the packed bits of the <code>null</code> entity, which no live entity has, so it never names a row of an entity.</td></tr>
<tr><td>public</td><td><code class="signature">TREE_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"entities"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNSAVED_KEY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"title.unsaved"</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">UNSAVED_TIP</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code></td><td><code class="signature"><span class="s">"Unsaved changes"</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin_rename` {#function-begin-rename}

<div class="function-declaration" id="function-begin-rename-1"><pre><code><span class="k">void</span> begin_rename(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a> entity);</code></pre></div>

<p>Starts the inline rename of an entity&#x27;s row (what <code>F2</code> and the context menu&#x27;s Rename do): reveals the row, fills the field with the current name and gives it the keyboard on the next draw. No-op for an entity the scene does not hold.</p>

#### `cache` {#function-cache}

<div class="function-declaration" id="function-cache-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../hierarchy-cache/ui-hierarchy-cache.html">hierarchy_cache</a> &amp;cache() <span class="k">noexcept</span>;</code></pre></div>

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>The body begins at the window&#x27;s edges (<code>kit::panel_shell::set_flush</code>): the tool row, the tree and the footer run across the panel, as in the mockup.</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `icon_components_of` {#function-icon-components-of}

<div class="function-declaration" id="function-icon-components-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="ui-hierarchy-panel-icon-components.html">icon_components</a> icon_components_of(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>The camera, Skylight and script components by registered name. IDs are invalid for unloaded modules or when there is no scene.</p>

#### `is_renaming` {#function-is-renaming}

<div class="function-declaration" id="function-is-renaming-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_renaming() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a row shows the inline rename field.</p>

#### `rows_drawn` {#function-rows-drawn}

<div class="function-declaration" id="function-rows-drawn-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-u32">u32</a> rows_drawn() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Rows drawn by the last <code>draw_contents</code> (the tree&#x27;s visible rows, the scene&#x27;s row included).</p>

#### `scene_expanded` {#function-scene-expanded}

<div class="function-declaration" id="function-scene-expanded-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> scene_expanded() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the scene&#x27;s heading row shows the roots (collapsed by its chevron or Left).</p>

#### `type_icon` {#function-type-icon}

<div class="function-declaration" id="function-type-icon-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view type_icon(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../hierarchy-cache/ui-hierarchy-row.html">hierarchy_row</a> &amp;row);</code></pre></div>

<p>The first matching icon in order of priority. A prefab instance uses &quot;<code>entity.prefab</code>&quot;, a camera &quot;<code>entity.camera</code>&quot;, a Skylight &quot;<code>entity.light.skylight</code>&quot;, a scripted entity &quot;<code>entity.script</code>&quot; and a parent &quot;<code>entity.group</code>&quot;. Otherwise the name keeps the icon column and the result is empty.</p>

<div class="function-declaration" id="function-type-icon-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view type_icon(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../hierarchy-cache/ui-hierarchy-row.html">hierarchy_row</a> &amp;row,
    <span class="k">const</span> <a href="ui-hierarchy-panel-icon-components.html">icon_components</a> &amp;ids);</code></pre></div>

<p><code>type_icon</code> with the icon components already looked up (<code>icon_components_of</code>): what each drawn row uses, so a frame looks them up once whatever the rows. An invalid id gives no icon of that type.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">override</span>;</code></pre></div>

### Private

#### `apply_drop` {#function-apply-drop}

<div class="function-declaration" id="function-apply-drop-1"><pre><code><span class="k">void</span> apply_drop(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/views/kit-tree-drop.html">kit::tree_drop</a> &amp;drop);</code></pre></div>

#### `apply_rename` {#function-apply-rename}

<div class="function-declaration" id="function-apply-rename-1"><pre><code><span class="k">void</span> apply_rename(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <span class="k">const</span> <a href="../../../kit/widget/kit-edit-result.html">kit::edit_result</a> &amp;result);</code></pre></div>

#### `apply_select` {#function-apply-select}

<div class="function-declaration" id="function-apply-select-1"><pre><code><span class="k">void</span> apply_select(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> row,
    <a href="../../../kit/views.html#symbol-kit-select-mode">kit::select_mode</a> mode);</code></pre></div>

#### `apply_toggle` {#function-apply-toggle}

<div class="function-declaration" id="function-apply-toggle-1"><pre><code><span class="k">void</span> apply_toggle(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> row,
    <span class="k">bool</span> expand);</code></pre></div>

#### `draw_add_menu` {#function-draw-add-menu}

<div class="function-declaration" id="function-draw-add-menu-1"><pre><code><span class="k">void</span> draw_add_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell);</code></pre></div>

#### `draw_filter` {#function-draw-filter}

<div class="function-declaration" id="function-draw-filter-1"><pre><code><span class="k">void</span> draw_filter();</code></pre></div>

<div class="function-declaration" id="function-draw-filter-2"><pre><code><span class="k">static</span> <span class="k">void</span> draw_filter(
    <a href="../../hierarchy-cache/ui-hierarchy-cache.html">hierarchy_cache</a> &amp;cache,
    std::string &amp;text,
    std::string_view key);</code></pre></div>

#### `draw_menu` {#function-draw-menu}

<div class="function-declaration" id="function-draw-menu-1"><pre><code><span class="k">void</span> draw_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_rows` {#function-draw-rows}

<div class="function-declaration" id="function-draw-rows-1"><pre><code><span class="k">void</span> draw_rows(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/views/kit-tree-view-events.html">kit::tree_view_events</a> &amp;events,
    <span class="k">bool</span> &amp;keys);</code></pre></div>

#### `draw_tree` {#function-draw-tree}

<div class="function-declaration" id="function-draw-tree-1"><pre><code><span class="k">void</span> draw_tree(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `lookup_icons` {#function-lookup-icons}

<div class="function-declaration" id="function-lookup-icons-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="ui-hierarchy-panel-icon-components.html">icon_components</a> lookup_icons(
    <span class="k">const</span> <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `open_menu` {#function-open-menu}

<div class="function-declaration" id="function-open-menu-1"><pre><code><span class="k">void</span> open_menu(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> row,
    <span class="k">const</span> <a href="../../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;at);</code></pre></div>

#### `renamed_row` {#function-renamed-row}

<div class="function-declaration" id="function-renamed-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/types.html#symbol-usize">usize</a> renamed_row();</code></pre></div>

#### `reveal_created` {#function-reveal-created}

<div class="function-declaration" id="function-reveal-created-1"><pre><code><span class="k">void</span> reveal_created(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `reveal_rows` {#function-reveal-rows}

<div class="function-declaration" id="function-reveal-rows-1"><pre><code><span class="k">void</span> reveal_rows(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a> rename = {});</code></pre></div>

#### `select_range` {#function-select-range}

<div class="function-declaration" id="function-select-range-1"><pre><code><span class="k">void</span> select_range(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a> entity,
    <span class="k">bool</span> additive);</code></pre></div>

#### `select_row` {#function-select-row}

<div class="function-declaration" id="function-select-row-1"><pre><code><span class="k">void</span> select_row(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../../../engine/ecs/entity/entity.html">ecs::entity</a> entity,
    <span class="k">bool</span> additive);</code></pre></div>

#### `type_icon` {#function-type-icon}

<div class="function-declaration" id="function-type-icon-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string_view type_icon(
    <span class="k">const</span> scene::scene *target,
    <span class="k">const</span> <a href="../../hierarchy-cache/ui-hierarchy-row.html">hierarchy_row</a> &amp;row,
    <span class="k">const</span> <a href="ui-hierarchy-panel-icon-components.html">icon_components</a> &amp;ids);</code></pre></div>

#### `update_footer` {#function-update-footer}

<div class="function-declaration" id="function-update-footer-1"><pre><code><span class="k">void</span> update_footer(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-add-entity"></a>
<a id="function-add-entity-1"></a>
<a id="function-draw-context-menu"></a>
<a id="function-draw-context-menu-1"></a>
<a id="function-draw-rename-field"></a>
<a id="function-draw-rename-field-1"></a>
<a id="function-draw-row"></a>
<a id="function-draw-row-1"></a>
<a id="function-scene-title"></a>
<a id="function-scene-title-1"></a>
<a id="function-scroll-to-target"></a>
<a id="function-scroll-to-target-1"></a>
<!-- doc-legacy-anchors:end -->
