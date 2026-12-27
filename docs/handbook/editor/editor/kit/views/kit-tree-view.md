---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::tree_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API tree_view final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">tree_view(
    std::string_view key,
    <span class="k">const</span> <a href="kit-tree-view-props.html">tree_view_props</a> &amp;props);</code></td><td>Opens the view&#x27;s window at the layout cursor and reads the keyboard. Asserts without a key.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~tree_view();</code></td><td>Ends the rows (when the caller stopped early) and closes the view&#x27;s window.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Convert<wbr>Depth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u16">u16</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mConvertFill</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Convert<wbr>For<wbr>Drop</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mConvertRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorDrawn</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Cursor<wbr>Drawn<wbr>Id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Cursor<wbr>Start<wbr>Id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDisabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragging</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragKey</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragSeen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragSource</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Drop<wbr>Delivered</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropPlace</code></td><td><code class="signature"><a href="../views.html#symbol-kit-drop-place">drop_place</a></code></td><td><code class="signature">drop_<wbr>place::<wbr>BEFORE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDropTarget</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="kit-tree-view-events.html">tree_view_events</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFinished</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../views.html">detail::view_frame</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeyExtend</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeyMove</code></td><td><code class="signature"><a href="../views.html#symbol-kit-tree-view-key-move">key_move</a></code></td><td><code class="signature">key_move::NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastFill</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarker</code></td><td><code class="signature"><a href="../layout/kit-rect.html">rect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarkerAbove</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMarkerBelow</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Below<wbr>Row</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Marker<wbr>Inside</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavPending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavSeen</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPage</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPendingKey</code></td><td><code class="signature"><a href="../views.html#symbol-kit-tree-view-pending-key">pending_key</a></code></td><td><code class="signature">pending_<wbr>key::<wbr>NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPendingRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviewing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Preview<wbr>Place</code></td><td><code class="signature"><a href="../views.html#symbol-kit-drop-place">drop_place</a></code></td><td><code class="signature">drop_<wbr>place::<wbr>BEFORE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviewRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviousRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Previous<wbr>Selected</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProps</code></td><td><code class="signature"><a href="kit-tree-view-props.html">tree_view_props</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameStart</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRenameText</code></td><td><code class="signature">std::string *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReveal</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStepped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `cursor` {#function-cursor}

<div class="function-declaration" id="function-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> cursor() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The keyboard&#x27;s row (<code>NO_VIEW_ROW</code> before the view had one).</p>

#### `drag_key` {#function-drag-key}

<div class="function-declaration" id="function-drag-key-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/types.html#symbol-u64">u64</a>&gt; drag_key() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>tree_row::key</code> of the row being dragged from a keyed tree, while one is, known from construction: the caller marks the rows that may not take it (<code>tree_row::drops</code> <code>NONE</code> on its descendants) as it draws them. nullopt in a tree that is not keyed.</p>

#### `drag_source` {#function-drag-source}

<div class="function-declaration" id="function-drag-source-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../../../../engine/core/types.html#symbol-usize">usize</a>&gt; drag_source() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The row being dragged from this view, while one is: where the view last drew it (this frame&#x27;s index once its row was drawn). In a keyed tree, mark the rows that may not take it by <code><a href="#function-drag-key-1">drag_key</a>()</code>, which rows coming or going above it do not change.</p>

#### `events` {#function-events}

<div class="function-declaration" id="function-events-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-tree-view-events.html">tree_view_events</a> &amp;events() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the user asked of the view this frame; complete once <code><a href="#function-step-1">step</a>()</code> returned <code>false</code>.</p>

#### `first` {#function-first}

<div class="function-declaration" id="function-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> first() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first row of the current run.</p>

#### `has_keyboard` {#function-has-keyboard}

<div class="function-declaration" id="function-has-keyboard-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_keyboard() <span class="k">const</span>;</code></pre></div>

<p>True while the view has the keyboard, no rename is open and it is not disabled: the panel&#x27;s own keys for the selection (Delete, <code>F2</code>) apply.</p>

#### `last` {#function-last}

<div class="function-declaration" id="function-last-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> last() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>One past the last row of the current run.</p>

#### `last_fill` {#function-last-fill}

<div class="function-declaration" id="function-last-fill-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../layout/kit-rect.html">rect</a> last_fill() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The last row&#x27;s fill for a drop from another view.</p>

#### `preview_drop` {#function-preview-drop}

<div class="function-declaration" id="function-preview-drop-1"><pre><code><span class="k">void</span> preview_drop(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> row,
    <a href="../views.html#symbol-kit-drop-place">drop_place</a> place);</code></pre></div>

<p>Shows the marker of a drop at <code>place</code> of row <code>row</code> without a drag, as <code><a href="../widget/kit-state-preview-scope.html">kit::state_preview_scope</a></code> shows a state: the Widget gallery&#x27;s sample of the look. <code>INSIDE</code> shows the row&#x27;s outline; <code>BEFORE</code> and <code>AFTER</code> the insert line at the drop&#x27;s depth (<code>AFTER</code> an expanded row, before its first child, as a drag shows it); <code>END</code> the line below the rows (<code>row</code> unused). A drag of a row shows its own marker instead, and nothing is reported. Before the first <code><a href="#function-step-1">step</a>()</code>; nothing for a row past the end.</p>

#### `rename` {#function-rename}

<div class="function-declaration" id="function-rename-1"><pre><code><span class="k">void</span> rename(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> row,
    std::string &amp;text,
    <span class="k">bool</span> start);</code></pre></div>

<p>Shows row <code>row</code> with a rename field over its name, editing <code>text</code> (the caller&#x27;s, kept across frames until <code><a href="#function-events-1">events</a>()</code>.rename reports it committed or cancelled). <code>start</code> is <code>true</code> in the frame the rename begins: the field takes the keyboard with its text selected, and the row is revealed. Before the first <code><a href="#function-step-1">step</a>()</code>, each frame of the rename, with the row&#x27;s index in that frame (in a keyed tree the field is keyed by the row&#x27;s key, so its edit goes on when rows above it come or go). A rename of a row past the end reports cancelled.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code><span class="k">void</span> reveal(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> row);</code></pre></div>

<p>Scrolls the view so row <code>row</code> shows (centred when it was outside) and makes it the keyboard&#x27;s row: a selection made elsewhere (a pick in the Scene view). Before the first <code><a href="#function-step-1">step</a>()</code>; nothing for <code>NO_VIEW_ROW</code> or a row past the end.</p>

#### `row` {#function-row}

<div class="function-declaration" id="function-row-1"><pre><code><span class="k">void</span> row(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row);</code></pre></div>

<p>Draws row <code>index</code> of the current run (a <code>TREE_ROW</code> item keyed &quot;row&quot; under its index, or under its key in a keyed tree) and takes what the user did to it.</p>

#### `source_id` {#function-source-id}

<div class="function-declaration" id="function-source-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> source_id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Source for <code>drop_tree_row</code>. Only a keyed tree can send a row to a target outside the tree.</p>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> step();</code></pre></div>

<p>The next run of rows to draw: <code>true</code> while there is one (draw <code><a href="#function-first-1">first</a>()</code> to <code><a href="#function-last-1">last</a>()</code>), <code>false</code> once every shown row was drawn, when the view finishes its frame (the area below the rows, the drop marker).</p>

### Private

#### `begin_rows` {#function-begin-rows}

<div class="function-declaration" id="function-begin-rows-1"><pre><code><span class="k">void</span> begin_rows();</code></pre></div>

#### `finish` {#function-finish}

<div class="function-declaration" id="function-finish-1"><pre><code><span class="k">void</span> finish();</code></pre></div>

#### `follow_cursor` {#function-follow-cursor}

<div class="function-declaration" id="function-follow-cursor-1"><pre><code><span class="k">void</span> follow_cursor(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index);</code></pre></div>

#### `move_cursor` {#function-move-cursor}

<div class="function-declaration" id="function-move-cursor-1"><pre><code><span class="k">void</span> move_cursor(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> target,
    <span class="k">bool</span> extend);</code></pre></div>

#### `move_target` {#function-move-target}

<div class="function-declaration" id="function-move-target-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> move_target(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> from) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `paint_marker` {#function-paint-marker}

<div class="function-declaration" id="function-paint-marker-1"><pre><code><span class="k">void</span> paint_marker(
    <span class="k">const</span> <a href="../paint/kit-painter.html">painter</a> &amp;paint) <span class="k">const</span>;</code></pre></div>

#### `place_end_marker` {#function-place-end-marker}

<div class="function-declaration" id="function-place-end-marker-1"><pre><code><span class="k">void</span> place_end_marker(
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;area,
    <span class="k">const</span> <a href="../tokens/kit-token-set.html">token_set</a> &amp;tokens);</code></pre></div>

#### `place_marker` {#function-place-marker}

<div class="function-declaration" id="function-place-marker-1"><pre><code><span class="k">void</span> place_marker(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row,
    <span class="k">const</span> <a href="../layout/kit-rect.html">rect</a> &amp;fill,
    <a href="../views.html#symbol-kit-drop-place">drop_place</a> place);</code></pre></div>

#### `read_keys` {#function-read-keys}

<div class="function-declaration" id="function-read-keys-1"><pre><code><span class="k">void</span> read_keys();</code></pre></div>

#### `resolve_conversion` {#function-resolve-conversion}

<div class="function-declaration" id="function-resolve-conversion-1"><pre><code><span class="k">void</span> resolve_conversion(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row,
    <span class="k">bool</span> dragged);</code></pre></div>

#### `resolve_key` {#function-resolve-key}

<div class="function-declaration" id="function-resolve-key-1"><pre><code><span class="k">void</span> resolve_key(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row);</code></pre></div>

#### `take_drag` {#function-take-drag}

<div class="function-declaration" id="function-take-drag-1"><pre><code><span class="k">void</span> take_drag(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row,
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> identity);</code></pre></div>

#### `take_drop` {#function-take-drop}

<div class="function-declaration" id="function-take-drop-1"><pre><code><span class="k">void</span> take_drop(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row,
    <span class="k">const</span> <a href="kit-tree-row-parts.html">tree_row_parts</a> &amp;parts);</code></pre></div>

#### `take_pointer` {#function-take-pointer}

<div class="function-declaration" id="function-take-pointer-1"><pre><code><span class="k">void</span> take_pointer(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-tree-row.html">tree_row</a> &amp;row,
    <span class="k">const</span> <a href="kit-tree-row-parts.html">tree_row_parts</a> &amp;parts,
    <span class="k">const</span> <a href="../widget/kit-widget-scope.html">widget_scope</a> &amp;item);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
