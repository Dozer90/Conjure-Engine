---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [record.h](../record.md)

# kit::frame_record
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/record.h` |
| Source File Path | `engine/src/editor/kit/record.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API frame_record
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">frame_record();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">frame_record(
    <a href="kit-frame-record.html">frame_record</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~frame_record();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mEnabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFrame</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mItems</code></td><td><code class="signature">std::vector&lt;<a href="kit-record-item.html">record_item</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStrings</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add` {#function-add}

<div class="function-declaration" id="function-add-1"><pre><code><a href="../../../../engine/core/types.html#symbol-u32">u32</a> add(
    <span class="k">const</span> <a href="kit-record-item.html">record_item</a> &amp;item,
    std::string_view key);</code></pre></div>

<p>Records a widget with its key; returns its index, or <code>NO_RECORD_ITEM</code> while recording is disabled.</p>

#### `append_text` {#function-append-text}

<div class="function-declaration" id="function-append-text-1"><pre><code><span class="k">void</span> append_text(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> index,
    std::string_view text,
    <span class="k">bool</span> whole = false);</code></pre></div>

<p>Appends a text the widget at <code>index</code> drew; a second text is joined to the first with one space (&quot;Snap 0.5&quot;). <code>whole</code> says that a person can read all of it: <code>false</code> for a cut text and for a name that is only recorded. Nothing for <code>NO_RECORD_ITEM</code> or an index past the end.</p>

#### `begin_frame` {#function-begin-frame}

<div class="function-declaration" id="function-begin-frame-1"><pre><code><span class="k">void</span> begin_frame(
    <a href="../../../../engine/core/types.html#symbol-u64">u64</a> frame) <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets the previous frame&#x27;s items (keeping the memory) and starts frame <code>frame</code>.</p>

#### `count` {#function-count}

<div class="function-declaration" id="function-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> count(
    <a href="../record.html#symbol-kit-widget-kind">widget_kind</a> kind) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many items of a kind the frame recorded.</p>

#### `enabled` {#function-enabled}

<div class="function-declaration" id="function-enabled-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> enabled() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while <code><a href="#function-add-1">add</a>()</code> records (<code>set_enabled</code>).</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-record-item.html">record_item</a> *find(
    std::string_view key) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first item with this key; <code>nullptr</code> when none.</p>

#### `find_id` {#function-find-id}

<div class="function-declaration" id="function-find-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-record-item.html">record_item</a> *find_id(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first item with this ImGui id; <code>nullptr</code> when none (or for id 0).</p>

#### `frame` {#function-frame}

<div class="function-declaration" id="function-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u64">u64</a> frame() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The frame <code><a href="#function-begin-frame-1">begin_frame</a>()</code> last started.</p>

#### `items` {#function-items}

<div class="function-declaration" id="function-items-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="kit-record-item.html">record_item</a>&gt; items() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every widget recorded this frame, in submission order. Valid until the next <code><a href="#function-add-1">add</a>()</code> or <code><a href="#function-begin-frame-1">begin_frame</a>()</code>.</p>

#### `key_of` {#function-key-of}

<div class="function-declaration" id="function-key-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view key_of(
    <span class="k">const</span> <a href="kit-record-item.html">record_item</a> &amp;item) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The key <code>item</code> was recorded with, read at the item&#x27;s offsets in this record&#x27;s strings: a view valid until the next <code><a href="#function-add-1">add</a>()</code>, <code><a href="#function-append-text-1">append_text</a>()</code> or <code><a href="#function-begin-frame-1">begin_frame</a>()</code>. For an item of this record&#x27;s current frame (as <code><a href="#function-items-1">items</a>()</code>, <code><a href="#function-find-1">find</a>()</code> and <code><a href="#function-find-id-1">find_id</a>()</code> return them); empty when the offsets lie past the strings.</p>

#### `set_enabled` {#function-set-enabled}

<div class="function-declaration" id="function-set-enabled-1"><pre><code><span class="k">void</span> set_enabled(
    <span class="k">bool</span> enabled) <span class="k">noexcept</span>;</code></pre></div>

<p>Turns recording on or off (on by default); off, <code><a href="#function-add-1">add</a>()</code> records nothing and returns <code>NO_RECORD_ITEM</code>.</p>

#### `text_of` {#function-text-of}

<div class="function-declaration" id="function-text-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view text_of(
    <span class="k">const</span> <a href="kit-record-item.html">record_item</a> &amp;item) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The texts the widget drew, joined by one space (&quot;Snap 0.5&quot;); empty when it drew none. A view, valid and read as <code><a href="#function-key-of-1">key_of</a>()</code>&#x27;s.</p>

#### `update` {#function-update}

<div class="function-declaration" id="function-update-1"><pre><code><span class="k">void</span> update(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> index,
    <span class="k">const</span> <a href="kit-record-item.html">record_item</a> &amp;item) <span class="k">noexcept</span>;</code></pre></div>

<p>Replaces the item&#x27;s state and drawing tokens (the widget knows them only after it ran its behaviour).</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="kit-frame-record.html">frame_record</a> &amp;<span class="k">operator</span>=(
    <a href="kit-frame-record.html">frame_record</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
