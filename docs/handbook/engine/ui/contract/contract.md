---
kind: struct
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [contract.h](../contract.md)

# contract
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/contract.h` |
| Source File Path | `engine/src/ui/model/contract.cpp` |
| C++ guides | [Documents and registries](../guides/documents-and-registries.md), [UI](../guides/index.md) |

## Syntax

```cpp
struct CONJURE_API contract
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ancestors</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="contract-ancestor.html">contract_<wbr>ancestor</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">elements</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="contract-element.html">contract_<wbr>element</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">events</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="contract-event.html">contract_<wbr>event</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">hash</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">properties</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="contract-property.html">contract_<wbr>property</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `find_event` {#function-find-event}

<div class="function-declaration" id="function-find-event-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="contract-event.html">contract_event</a> *find_event(
    std::string_view memberName) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The event of that name, or <code>nullptr</code>.</p>

#### `find_property` {#function-find-property}

<div class="function-declaration" id="function-find-property-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="contract-property.html">contract_property</a> *find_property(
    std::string_view memberName) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The property of that name, or <code>nullptr</code>.</p>

#### `own_index` {#function-own-index}

<div class="function-declaration" id="function-own-index-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles.html#symbol-member-index">member_index</a> own_index(
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash,
    <a href="../handles.html#symbol-member-index">member_index</a> member) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>This <code><a href="contract.html">contract</a></code>&#x27;s index of a member that a facade of the <code><a href="contract.html">contract</a></code> with <code>contractHash</code> calls <code>member</code>: the same for its own hash, and the inherited member&#x27;s for an ancestor&#x27;s. <code>NO_MEMBER</code> for another hash and for an index the ancestor does not have.</p>

## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="contract.html">contract</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
