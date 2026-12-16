---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [instance.h](../instance.md)

# ui_instance
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/instance.h` |
| Source File Path | `engine/src/ui/instance.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API ui_instance
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ui_instance(
    <a href="../handles.html#symbol-context-id">context_id</a> context,
    <span class="k">const</span> <a href="instance-desc.html">instance_desc</a> &amp;desc);</code></td><td>An instance of <code>desc</code> in <code>context</code>, every member at its default.</td></tr>
<tr><td>public</td><td><code class="signature">ui_instance(
    <a href="ui-instance.html">ui_instance</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~ui_instance();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../handles.html#symbol-context-id">context_id</a></code></td><td><code class="signature">context_id::NONE</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Contract<wbr>Hash</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDocument</code></td><td><code class="signature"><a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOnDirtyList</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStore</code></td><td><code class="signature"><a href="../store/presentation-store.html">presentation_store</a></code></td><td>—</td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `context` {#function-context}

<div class="function-declaration" id="function-context-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../handles.html#symbol-context-id">context_id</a> context() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The context that owns the instance.</p>

#### `contract_hash` {#function-contract-hash}

<div class="function-declaration" id="function-contract-hash-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> contract_hash() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The hash of the contract the instance was created with.</p>

#### `document` {#function-document}

<div class="function-declaration" id="function-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> document() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document the instance shows.</p>

#### `matches` {#function-matches}

<div class="function-declaration" id="function-matches-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> matches(
    <a href="../../core/types.html#symbol-u64">u64</a> contractHash) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>contractHash</code> is the instance&#x27;s contract (a facade compiled against another contract fails with <code>CONTRACT_MISMATCH</code>).</p>

#### `store` {#function-store}

<div class="function-declaration" id="function-store-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../store/presentation-store.html">presentation_store</a> &amp;store() <span class="k">noexcept</span>;</code></pre></div>

<p>The instance&#x27;s members. A value staged here directly, not through <code>ui_context::stage</code>, publishes at a step 3 only if the context&#x27;s <code>stage()</code> also listed the instance that frame; Game, tool and protocol writes go through the context. Frontend writes (<code>presentation_store::write_frontend</code>) need no list.</p>

<div class="function-declaration" id="function-store-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../store/presentation-store.html">presentation_store</a> &amp;store() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The instance&#x27;s members, read-only.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="ui-instance.html">ui_instance</a> &amp;<span class="k">operator</span>=(
    <a href="ui-instance.html">ui_instance</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
