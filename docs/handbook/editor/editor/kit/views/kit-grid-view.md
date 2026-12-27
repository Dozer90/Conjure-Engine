---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [views.h](../views.md)

# kit::grid_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/views.h` |
| Source File Path | `engine/src/editor/kit/views.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API grid_view final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">grid_view(
    std::string_view key,
    <span class="k">const</span> <a href="kit-grid-view-props.html">grid_view_props</a> &amp;props);</code></td><td>Opens the view&#x27;s window at the layout cursor and reads the keyboard. Asserts without a key.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~grid_view();</code></td><td>Ends the tiles (when the caller stopped early) and closes the view&#x27;s window.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mColumns</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursor</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorDrawn</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Cursor<wbr>Drawn<wbr>Id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorFound</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorLost</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorMoved</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCursorStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Cursor<wbr>Start<wbr>Id</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDisabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragging</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragKey</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDragTile</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEvents</code></td><td><code class="signature"><a href="kit-grid-view-events.html">grid_view_events</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFinished</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../views.html">detail::view_frame</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLastTile</code></td><td><code class="signature"><a href="kit-grid-tile-parts.html">grid_tile_parts</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLeft</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavPending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNavSeen</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProps</code></td><td><code class="signature"><a href="kit-grid-view-props.html">grid_view_props</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReveal</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature">NO_VIEW_ROW</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRows</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRunRow</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRunTop</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStepped</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `columns` {#function-columns}

<div class="function-declaration" id="function-columns-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> columns() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many tiles a row holds this frame.</p>

#### `cursor` {#function-cursor}

<div class="function-declaration" id="function-cursor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> cursor() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The keyboard&#x27;s tile (<code>NO_VIEW_ROW</code> before the view had one).</p>

#### `events` {#function-events}

<div class="function-declaration" id="function-events-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-grid-view-events.html">grid_view_events</a> &amp;events() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the user asked of the view this frame; complete once <code><a href="#function-step-1">step</a>()</code> returned <code>false</code>.</p>

#### `first` {#function-first}

<div class="function-declaration" id="function-first-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> first() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first tile of the current run.</p>

#### `has_keyboard` {#function-has-keyboard}

<div class="function-declaration" id="function-has-keyboard-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_keyboard() <span class="k">const</span>;</code></pre></div>

<p>True while the view has the keyboard and is not disabled: the panel&#x27;s own keys for the selection (Delete, <code>F2</code>) apply.</p>

#### `last` {#function-last}

<div class="function-declaration" id="function-last-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> last() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>One past the last tile of the current run.</p>

#### `last_tile` {#function-last-tile}

<div class="function-declaration" id="function-last-tile-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-grid-tile-parts.html">grid_tile_parts</a> &amp;last_tile() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The last tile&#x27;s layout for an inline field or a drop from another view.</p>

#### `reveal` {#function-reveal}

<div class="function-declaration" id="function-reveal-1"><pre><code><span class="k">void</span> reveal(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> tile);</code></pre></div>

<p>Scrolls the view so tile <code>tile</code> shows (its row centred when it was outside) and makes it the keyboard&#x27;s tile. Before the first <code><a href="#function-step-1">step</a>()</code>; nothing for a tile past the end.</p>

#### `step` {#function-step}

<div class="function-declaration" id="function-step-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> step();</code></pre></div>

<p>The next run of tiles to draw (<code>tree_view::step</code>).</p>

#### `tile` {#function-tile}

<div class="function-declaration" id="function-tile-1"><pre><code><span class="k">void</span> tile(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-grid-tile.html">grid_tile</a> &amp;tile);</code></pre></div>

<p>Draws tile <code>index</code> of the current run (a <code>GRID_TILE</code> item keyed &quot;tile&quot; under its index, or under its key in a keyed grid, recording its caption) and takes what the user did to it.</p>

### Private

#### `begin_rows` {#function-begin-rows}

<div class="function-declaration" id="function-begin-rows-1"><pre><code><span class="k">void</span> begin_rows();</code></pre></div>

#### `finish` {#function-finish}

<div class="function-declaration" id="function-finish-1"><pre><code><span class="k">void</span> finish();</code></pre></div>

#### `move_cursor` {#function-move-cursor}

<div class="function-declaration" id="function-move-cursor-1"><pre><code><span class="k">void</span> move_cursor(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> target,
    <span class="k">bool</span> extend);</code></pre></div>

#### `read_keys` {#function-read-keys}

<div class="function-declaration" id="function-read-keys-1"><pre><code><span class="k">void</span> read_keys();</code></pre></div>

#### `take_drag` {#function-take-drag}

<div class="function-declaration" id="function-take-drag-1"><pre><code><span class="k">void</span> take_drag(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="kit-grid-tile.html">grid_tile</a> &amp;tile,
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> identity);</code></pre></div>

#### `take_pointer` {#function-take-pointer}

<div class="function-declaration" id="function-take-pointer-1"><pre><code><span class="k">void</span> take_pointer(
    <a href="../../../../engine/core/types.html#symbol-usize">usize</a> index,
    <span class="k">const</span> <a href="../widget/kit-widget-scope.html">widget_scope</a> &amp;item);</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
