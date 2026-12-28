---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [value_data.h](../value-data.md)

# list_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/value_data.h` |
| Source File Path | `engine/src/ui/value_data.cpp` |
| C++ guides | [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API list_view
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> list_view(
    std::string_view encoded) <span class="k">noexcept</span>;</code></td><td>The rows of <code>encoded</code>; none for bytes that do not hold the row table they say.</td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEnds</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRows</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `row` {#function-row}

<div class="function-declaration" id="function-row-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view row(
    <a href="../../core/types.html#symbol-u32">u32</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The fields of a row, for a <code><a href="field-reader.html">field_reader</a></code>; empty past the last row and where the table is not in order.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
