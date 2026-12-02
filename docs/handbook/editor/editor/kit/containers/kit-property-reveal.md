---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_reveal
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_reveal final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_reveal();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_reveal();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mHighlight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMisses</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPending</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRow</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSection</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStart</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">0.0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `cancel` {#function-cancel}

<div class="function-declaration" id="function-cancel-1"><pre><code><span class="k">void</span> cancel() <span class="k">noexcept</span>;</code></pre></div>

<p>Drops a pending request and the highlight.</p>

#### `highlighted` {#function-highlighted}

<div class="function-declaration" id="function-highlighted-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> highlighted() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The ImGui id of the header, row or block highlighted since the request was met (0: none).</p>

#### `pending` {#function-pending}

<div class="function-declaration" id="function-pending-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pending() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while a request waits for its target.</p>

#### `request` {#function-request}

<div class="function-declaration" id="function-request-1"><pre><code><span class="k">void</span> request(
    std::string_view section,
    std::string_view row = {});</code></pre></div>

<p>Asks the grid to show the section of key <code>section</code> and, when <code>row</code> is not empty, its row of that key. Replaces a request still pending (the texts are copied).</p>

#### `row` {#function-row}

<div class="function-declaration" id="function-row-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view row() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The row key of the pending (or last) request; empty for a section or a block.</p>

#### `section` {#function-section}

<div class="function-declaration" id="function-section-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view section() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The section key of the pending (or last) request.</p>

#### `strength` {#function-strength}

<div class="function-declaration" id="function-strength-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> strength(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id,
    <a href="../../../../engine/core/types.html#symbol-f64">f64</a> now) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The strength of the highlight of <code>id</code> at ImGui&#x27;s time <code>now</code> (<code>reveal_strength</code>); 0 for any other id.</p>

### Private

#### `meet` {#function-meet}

<div class="function-declaration" id="function-meet-1"><pre><code><span class="k">void</span> meet(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> id) <span class="k">noexcept</span>;</code></pre></div>

#### `passes_through` {#function-passes-through}

<div class="function-declaration" id="function-passes-through-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> passes_through(
    std::string_view groupKey) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `wants_row` {#function-wants-row}

<div class="function-declaration" id="function-wants-row-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> wants_row(
    std::string_view key) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `wants_section` {#function-wants-section}

<div class="function-declaration" id="function-wants-section-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> wants_section(
    std::string_view key) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
