---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [store.h](../store.md)

# presentation_store
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/store.h` |
| Source File Path | `engine/src/ui/store.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API presentation_store
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> presentation_store(
    std::span&lt;<span class="k">const</span> <a href="member-layout.html">member_layout</a>&gt; members);</code></td><td>A store of one member per layout entry, each published at its default with origin <code>DEFAULT</code>. A member of a kind the store does not hold (<code>is_stored_kind</code> <code>false</code>) asserts and holds a <code>BOOL</code>; contracts refuse those kinds before a store is built. A <code>STRING</code> default longer than <code>MAX_STRING_BYTES</code> is cut at it.</td></tr>
<tr><td>public</td><td><code class="signature">presentation_store(
    <a href="presentation-store.html">presentation_store</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~presentation_store();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Changed<wbr>Members</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../handles.html#symbol-member-index">member_<wbr>index</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Pending<wbr>Members</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../handles.html#symbol-member-index">member_<wbr>index</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPublishing</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSlots</code></td><td><code class="signature">std::vector&lt;<a href="presentation-store-member-slot.html">member_slot</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTexts</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="presentation-store-text-buffers.html">text_<wbr>buffers</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `direction_of` {#function-direction-of}

<div class="function-declaration" id="function-direction-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value.html#symbol-member-direction">member_direction</a> direction_of(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The member&#x27;s direction; <code>SHARED</code> for an unknown member.</p>

#### `flags` {#function-flags}

<div class="function-declaration" id="function-flags-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../store.html#symbol-member-flags">member_flags</a> flags(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The member&#x27;s state bits; <code>NONE</code> for an unknown member.</p>

#### `has_pending` {#function-has-pending}

<div class="function-declaration" id="function-has-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while any member holds a staged value.</p>

#### `kind_of` {#function-kind-of}

<div class="function-declaration" id="function-kind-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value.html#symbol-value-kind">value_kind</a> kind_of(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The member&#x27;s kind; <code>BOOL</code> for an unknown member.</p>

#### `last_cause` {#function-last-cause}

<div class="function-declaration" id="function-last-cause-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/change-cause.html">change_cause</a> last_cause(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The cause of the staged value while one waits, else of the published value.</p>

#### `last_change_frame` {#function-last-change-frame}

<div class="function-declaration" id="function-last-change-frame-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> last_change_frame(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The frame of the member&#x27;s last change, published or written by the frontend (0 before any).</p>

#### `last_origin` {#function-last-origin}

<div class="function-declaration" id="function-last-origin-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value.html#symbol-change-origin">change_origin</a> last_origin(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The origin of the published value (<code>DEFAULT</code> before any change).</p>

#### `last_writer` {#function-last-writer}

<div class="function-declaration" id="function-last-writer-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> last_writer(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The writer of the staged value while one waits, else of the published value (0: none).</p>

#### `member_count` {#function-member-count}

<div class="function-declaration" id="function-member-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> member_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The number of members.</p>

#### `publish` {#function-publish}

<div class="function-declaration" id="function-publish-1"><pre><code><a href="../../core/types.html#symbol-u32">u32</a> publish(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex,
    <a href="../handles/instance-handle.html">instance_handle</a> owner,
    <a href="change-sink.html">change_sink</a> &amp;changes);</code></pre></div>

<p>Step 3: each staged member whose final staged value differs from its published value under <code>values_equal</code> becomes published (the old one previous) with the staged value&#x27;s origin, cause and writer, and <code>changes</code> receives it; an equal one publishes nothing and keeps the published value&#x27;s origin, cause and writer. A member with <code>CONFLICT</code> set reaches <code>changes</code> as a <code><a href="write-conflict.html">write_conflict</a></code> either way. Clears every <code>PENDING</code> and <code>CONFLICT</code>, and the <code>CHANGED</code> marks left since the store&#x27;s previous publication, which may be several frames old: a store is published only in a frame something was staged into it, so a reader of changes uses <code>changes</code>, not <code>CHANGED</code> from an earlier frame. Visits the staged members only. Returns the number of changes. Called again from inside <code>changes</code>, it asserts and returns 0.</p>

#### `read_backend` {#function-read-backend}

<div class="function-declaration" id="function-read-backend-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/value-view.html">value_view</a> read_backend(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The value Game code reads (read-your-writes): the staged value while one waits, else the published value. An unknown member asserts and gives <code>BOOL</code> <code>false</code>.</p>

#### `read_previous` {#function-read-previous}

<div class="function-declaration" id="function-read-previous-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/value-view.html">value_view</a> read_previous(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The value published before the member&#x27;s last change (its default before any). An unknown member asserts and gives <code>BOOL</code> <code>false</code>.</p>

#### `read_published` {#function-read-published}

<div class="function-declaration" id="function-read-published-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/value-view.html">value_view</a> read_published(
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The value the frontend sees. An unknown member asserts and gives <code>BOOL</code> <code>false</code>.</p>

#### `stage` {#function-stage}

<div class="function-declaration" id="function-stage-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; stage(
    <a href="../handles.html#symbol-member-index">member_index</a> member,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <a href="../value.html#symbol-change-origin">change_origin</a> origin,
    <span class="k">const</span> <a href="../value/change-cause.html">change_cause</a> &amp;cause,
    <a href="../../core/types.html#symbol-u32">u32</a> writerTag = <span class="mi">0</span>);</code></pre></div>

<p>Stages a value for the next publication: <code>BACKEND</code>, <code>USER</code>, <code>EDITOR</code>, <code>AGENT</code>, <code>PREVIEW</code>, <code>APPLY_STATE</code>, <code>RELOAD</code> and <code>RESET</code> writes. A later stage of the same member replaces the earlier one. Fails with <code>UNKNOWN_MEMBER</code>, <code>KIND_MISMATCH</code>, <code>READ_ONLY</code> (a <code>BACKEND</code> write to an <code>OUTPUT</code> member, a <code>USER</code> write to an <code>INPUT</code> one), <code>INVALID_ARGUMENT</code> (a <code>STRING</code> over <code>MAX_STRING_BYTES</code>, naming the member; or a <code>FRONTEND</code> or <code>DEFAULT</code> origin, which never stages), <code>INVALID_STATE</code> (asserting: a sink staging inside publish) and writes nothing then. A <code>STRING</code> view the store returned for this member&#x27;s staged value is invalid after the next stage of it.</p>

#### `write_frontend` {#function-write-frontend}

<div class="function-declaration" id="function-write-frontend-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write_frontend(
    <a href="../../core/types.html#symbol-u64">u64</a> frameIndex,
    <a href="../handles.html#symbol-member-index">member_index</a> member,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <span class="k">const</span> <a href="../value/change-cause.html">change_cause</a> &amp;cause,
    <a href="../../core/types.html#symbol-u32">u32</a> writerTag = <span class="mi">0</span>);</code></pre></div>

<p>Writes a step-4 value straight to the published value with origin <code>FRONTEND</code>: the previous value is kept, <code>CHANGED</code> set and the cause, writer and <code>frameIndex</code> (the frame being run) recorded when it differs. A value staged for the member still publishes at the next step 3 if it differs from this one. Fails with <code>UNKNOWN_MEMBER</code>, <code>KIND_MISMATCH</code>, <code>READ_ONLY</code> (an <code>INPUT</code> member) and <code>INVALID_ARGUMENT</code> (a <code>STRING</code> over <code>MAX_STRING_BYTES</code>).</p>

### Private

#### `check_write` {#function-check-write}

<div class="function-declaration" id="function-check-write-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; check_write(
    <a href="../handles.html#symbol-member-index">member_index</a> member,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value,
    <span class="k">bool</span> frontend) <span class="k">const</span>;</code></pre></div>

#### `store_value` {#function-store-value}

<div class="function-declaration" id="function-store-value-1"><pre><code><span class="k">void</span> store_value(
    <a href="presentation-store-member-slot.html">member_slot</a> &amp;slot,
    <a href="presentation-store-value-cell.html">value_cell</a> &amp;cell,
    <a href="../../core/types.html#symbol-u8">u8</a> textBuffer,
    <span class="k">const</span> <a href="../value/value-view.html">value_view</a> &amp;value);</code></pre></div>

#### `view_of` {#function-view-of}

<div class="function-declaration" id="function-view-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/value-view.html">value_view</a> view_of(
    <span class="k">const</span> <a href="presentation-store-member-slot.html">member_slot</a> &amp;slot,
    <span class="k">const</span> <a href="presentation-store-value-cell.html">value_cell</a> &amp;cell,
    <a href="../../core/types.html#symbol-u8">u8</a> textBuffer) <span class="k">const</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="presentation-store.html">presentation_store</a> &amp;<span class="k">operator</span>=(
    <a href="presentation-store.html">presentation_store</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
