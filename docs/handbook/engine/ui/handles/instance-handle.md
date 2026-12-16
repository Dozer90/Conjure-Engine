---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [handles.h](../handles.md)

# instance_handle
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/handles.h` |
| Source File Path | `engine/src/ui/handles.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
struct instance_handle
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">generation</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">index</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `context` {#function-context}

<div class="function-declaration" id="function-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../handles.html#symbol-context-id">context_id</a> context() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The context that issued the handle (<code>NONE</code> for the <code>null</code> handle).</p>

#### `from_u64` {#function-from-u64}

<div class="function-declaration" id="function-from-u64-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <span class="k">constexpr</span> <a href="instance-handle.html">instance_handle</a> from_u64(
    <a href="../../core/types.html#symbol-u64">u64</a> packed) <span class="k">noexcept</span>;</code></pre></div>

<p>Inverse of <code><a href="#function-to-u64-1">to_u64</a>()</code>.</p>

#### `is_valid` {#function-is-valid}

<div class="function-declaration" id="function-is-valid-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> is_valid() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for every handle a context has issued; <code>false</code> for the <code>null</code> handle. A valid handle may still be stale: <code>ui_context::is_alive</code> says whether its instance lives.</p>

#### `slot` {#function-slot}

<div class="function-declaration" id="function-slot-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a> slot() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The slot in the context&#x27;s instance table.</p>

#### `to_u64` {#function-to-u64}

<div class="function-declaration" id="function-to-u64-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u64">u64</a> to_u64() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The packed form C# keeps: generation in the high 32 bits, index in the low.</p>

## Operator Overloads

### Public

#### `operator<=>` {#operator-3c--3d--3e}

<div class="function-declaration" id="operator-3c--3d--3e-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">auto</span> <span class="k">operator</span>&lt;=&gt;(
    <span class="k">const</span> <a href="instance-handle.html">instance_handle</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="instance-handle.html">instance_handle</a> &amp;) <span class="k">const</span> <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
