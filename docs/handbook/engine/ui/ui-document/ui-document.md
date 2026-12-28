---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [ui_document.h](../ui-document.md)

# ui_document
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/ui_document.h` |
| Source File Path | `engine/src/ui/ui_document.cpp` |
| C++ guides | [Documents and registries](../guides/documents-and-registries.md), [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
class CONJURE_API ui_document
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">ui_document();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ui_document(
    <span class="k">const</span> <a href="ui-document.html">ui_document</a> &amp;other);</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">ui_document(
    <a href="ui-document.html">ui_document</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~ui_document();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mContract</code></td><td><code class="signature"><a href="../contract/contract.html">ui::contract</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mDefaults</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> std::<wbr>vector&lt;<wbr>std::<wbr>string&gt;&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mId</code></td><td><code class="signature"><a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMembers</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../store/member-layout.html">member_<wbr>layout</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProgram</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../ui-document.html">detail::<wbr>ui_<wbr>program</a>&gt;</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTextNodes</code></td><td><code class="signature">std::vector&lt;<a href="text-node.html">text_node</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `contract` {#function-contract}

<div class="function-declaration" id="function-contract-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../contract/contract.html">ui::contract</a> &amp;contract() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The exposed contract.</p>

#### `contract_hash` {#function-contract-hash}

<div class="function-declaration" id="function-contract-hash-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> contract_hash() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The contract&#x27;s hash (<code>contract.h</code>): what the generated C# facade checks before it binds.</p>

#### `from_payload` {#function-from-payload}

<div class="function-declaration" id="function-from-payload-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="../../core/result/result.html">core::result</a>&lt;<a href="ui-document.html">ui_document</a>&gt; from_payload(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> id,
    std::span&lt;<span class="k">const</span> std::byte&gt; payload);</code></pre></div>

<p>Reads a cooked document. Fails with <code>DOCUMENT_INVALID</code> for a payload this build did not cook or that is damaged.</p>

#### `id` {#function-id}

<div class="function-declaration" id="function-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document&#x27;s asset id (<code>null</code> for one read outside the asset manager).</p>

#### `members` {#function-members}

<div class="function-declaration" id="function-members-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../store/member-layout.html">member_layout</a>&gt; members() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The store layout by member index: the properties, then the members the exposed elements list.</p>

#### `program` {#function-program}

<div class="function-declaration" id="function-program-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::shared_ptr&lt;<span class="k">const</span> <a href="../ui-document.html">detail::ui_program</a>&gt; &amp;program() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The compiled program the runtime executes; <code>null</code> for a default-constructed document.</p>

#### `text_nodes` {#function-text-nodes}

<div class="function-declaration" id="function-text-nodes-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="text-node.html">text_node</a>&gt; text_nodes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The text-drawing nodes, in document order.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="ui-document.html">ui_document</a> &amp;<span class="k">operator</span>=(
    <span class="k">const</span> <a href="ui-document.html">ui_document</a> &amp;other);</code></pre></div>

<div class="function-declaration" id="operator-3d-2"><pre><code><a href="ui-document.html">ui_document</a> &amp;<span class="k">operator</span>=(
    <a href="ui-document.html">ui_document</a> &amp;&amp;other) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
