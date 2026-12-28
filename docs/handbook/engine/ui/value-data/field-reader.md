---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [value_data.h](../value-data.md)

# field_reader
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/value_data.h` |
| Source File Path | `engine/src/ui/value_data.cpp` |
| C++ guides | [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API field_reader
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> field_reader(
    std::string_view encoded) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mRest</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `at_end` {#function-at-end}

<div class="function-declaration" id="function-at-end-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> at_end() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True once every <code><a href="../../core/types.html#symbol-byte">byte</a></code> was read.</p>

#### `next` {#function-next}

<div class="function-declaration" id="function-next-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../value/value-view.html">value_view</a>&gt; next() <span class="k">noexcept</span>;</code></pre></div>

<p>The next field, or nothing at the end and at bytes that are no field; <code><a href="#function-at-end-1">at_end</a>()</code> tells the two apart.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
