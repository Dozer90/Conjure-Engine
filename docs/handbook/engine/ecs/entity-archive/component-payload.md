---
kind: class
---

[Engine](../../../engine.md) → [ECS](../../ecs.md) → [entity_archive.h](../entity-archive.md)

# component_payload
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ecs` |
| Include File Path | `engine/include/conjure/ecs/entity_archive.h` |
| Source File Path | `engine/src/ecs/entity_archive.cpp` |
| C++ guides | [Archives and serialisation](../guides/archives-and-serialization.md) |

## Syntax

```cpp
class CONJURE_API component_payload final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">component_payload() <span class="k">noexcept</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">component_payload(
    <a href="component-payload.html">component_payload</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~component_payload();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mOutside</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr>std::<wbr>byte[]&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPlace</code></td><td><code class="signature"><span class="k">alignas</span>(PLACE_<wbr>ALIGNMENT) std::<wbr>array&lt;<wbr>std::<wbr>byte,<wbr> PLACE_<wbr>SIZE&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSize</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">PLACE_<wbr>ALIGNMENT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">8</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">PLACE_SIZE</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">40</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `begin` {#function-begin}

<div class="function-declaration" id="function-begin-1"><pre><code>[[<span class="na">nodiscard</span>]] std::byte *begin() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-begin-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::byte *begin() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Holds nothing from now on.</p>

#### `copy_of` {#function-copy-of}

<div class="function-declaration" id="function-copy-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="component-payload.html">component_payload</a> copy_of(
    <span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;info,
    <span class="k">const</span> <span class="k">void</span> *object);</code></pre></div>

<p>A copy of <code>object</code>, one of the type <code>info</code>, made by <code>ops.copy</code>, or memcpy for a type without it.</p>

#### `data` {#function-data}

<div class="function-declaration" id="function-data-1"><pre><code>[[<span class="na">nodiscard</span>]] std::byte *data() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-data-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::byte *data() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `end` {#function-end}

<div class="function-declaration" id="function-end-1"><pre><code>[[<span class="na">nodiscard</span>]] std::byte *end() <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-end-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::byte *end() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `outside_size` {#function-outside-size}

<div class="function-declaration" id="function-outside-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> outside_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bytes it holds outside itself.</p>

#### `plain` {#function-plain}

<div class="function-declaration" id="function-plain-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="component-payload.html">component_payload</a> plain(
    std::span&lt;<span class="k">const</span> std::byte&gt; value,
    <a href="../../core/types.html#symbol-usize">usize</a> alignment);</code></pre></div>

<p>The bytes of a plain value aligned to <code>alignment</code>.</p>

#### `plain_copy` {#function-plain-copy}

<div class="function-declaration" id="function-plain-copy-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="component-payload.html">component_payload</a> plain_copy() <span class="k">const</span>;</code></pre></div>

<p>A <code><a href="../../core/types.html#symbol-byte">byte</a></code> by <code><a href="../../core/types.html#symbol-byte">byte</a></code> copy. Only for plain data, as a C# struct is.</p>

#### `resize` {#function-resize}

<div class="function-declaration" id="function-resize-1"><pre><code><span class="k">void</span> resize(
    <a href="../../core/types.html#symbol-usize">usize</a> size);</code></pre></div>

<p><code>size</code> zeroed bytes in place of what it held, at an address that never changes.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `zeroed` {#function-zeroed}

<div class="function-declaration" id="function-zeroed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="component-payload.html">component_payload</a> zeroed(
    <span class="k">const</span> <a href="../component/component-info.html">component_info</a> &amp;info);</code></pre></div>

<p>Zeroed storage for one object of the type <code>info</code>.</p>

### Private

#### `storage` {#function-storage}

<div class="function-declaration" id="function-storage-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="component-payload.html">component_payload</a> storage(
    <a href="../../core/types.html#symbol-usize">usize</a> size,
    <a href="../../core/types.html#symbol-usize">usize</a> alignment,
    <span class="k">bool</span> isPlain);</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="component-payload.html">component_payload</a> &amp;<span class="k">operator</span>=(
    <a href="component-payload.html">component_payload</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
