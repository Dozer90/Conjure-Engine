---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [value_data.h](../value-data.md)

# list_writer
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/value_data.h` |
| Source File Path | `engine/src/ui/value_data.cpp` |
| C++ guides | [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API list_writer
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">list_writer();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~list_writer();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mEncoded</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEnds</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRows</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add_row` {#function-add-row}

<div class="function-declaration" id="function-add-row-1"><pre><code><span class="k">void</span> add_row(
    std::string_view record);</code></pre></div>

<p>Adds a row, a <code>RECORD</code>&#x27;s bytes. A row that would take the list past <code>MAX_ENCODED_BYTES</code> is one too many: the list then fails <code>check_value</code>.</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Starts over with no rows.</p>

#### `finish` {#function-finish}

<div class="function-declaration" id="function-finish-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value/value-view.html">value_view</a> finish();</code></pre></div>

<p>The <code>LIST</code> of the rows added, which lives until the writer changes.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
