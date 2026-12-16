---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_type_registry.h](../asset-type-registry.md)

# asset_type_registry
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_type_registry.h` |
| Source File Path | `engine/src/assets/asset_type_registry.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md), [Referencing and loading assets](../guides/referencing-and-loading.md) |

## Syntax

```cpp
class CONJURE_API asset_type_registry
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">asset_type_registry();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~asset_type_registry();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mHooks</code></td><td><code class="signature"><a href="asset-type-registry-hooks.html">asset_<wbr>type_<wbr>registry_<wbr>hooks</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIndexById</code></td><td><code class="signature"><a href="../../core/containers/flat-hash-map/flat-hash-map.html">core::<wbr>flat_<wbr>hash_<wbr>map</a>&lt;<wbr>asset_<wbr>type_<wbr>id,<wbr> <a href="../../core/types.html#symbol-usize">usize</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMutex</code></td><td><code class="signature"><span class="k">mutable</span> std::<wbr>shared_<wbr>mutex</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypes</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="asset-type-desc.html">asset_<wbr>type_<wbr>desc</a>&gt;&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mView</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><span class="k">const</span> <a href="asset-type-desc.html">asset_<wbr>type_<wbr>desc</a> *&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-type-desc.html">asset_type_desc</a> *find(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The description of a registered type, or <code>nullptr</code>. Any thread.</p>

<div class="function-declaration" id="function-find-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-type-desc.html">asset_type_desc</a> *find(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The description of the type whose name hashes to the id, or <code>nullptr</code>. Any thread.</p>

#### `find_loader` {#function-find-loader}

<div class="function-declaration" id="function-find-loader-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../asset-loader/asset-loader.html">asset_loader</a> *find_loader(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The loader of a registered type, or <code>nullptr</code> (unknown type, or one registered without a loader). Any thread.</p>

#### `find_loader_and_version` {#function-find-loader-and-version}

<div class="function-declaration" id="function-find-loader-and-version-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="asset-loader-lookup.html">asset_loader_lookup</a> find_loader_and_version(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The loader and the version of a type, read together under one lock so a load sees a consistent pair even while the main thread changes the registry. Any thread.</p>

#### `is_in_use` {#function-is-in-use}

<div class="function-declaration" id="function-is-in-use-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_in_use(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id) <span class="k">const</span>;</code></pre></div>

<p>Whether the owning manager reports a loaded or in-flight asset of the type (the <code>isInUse</code> hook), the state in which <code>unregister_type</code> refuses. False without a hook. Main thread only.</p>

#### `register_type` {#function-register-type}

<div class="function-declaration" id="function-register-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; register_type(
    <a href="asset-type-desc.html">asset_type_desc</a> desc);</code></pre></div>

<p>Main thread, before systems run. Fails with <code>TYPE_DUPLICATE</code> if the id is taken, with <code>INVALID_ARGUMENT</code> for an <code>INVALID</code> id, a name whose hash is not the id, a loader whose type differs from the id, or an export inspector on an <code>EXCLUDE_FROM_PACK</code> type (it would never run), and with <code>OUT_OF_RANGE</code> past <code>MAX_ASSET_TYPES</code>.</p>

#### `set_hooks` {#function-set-hooks}

<div class="function-declaration" id="function-set-hooks-1"><pre><code><span class="k">void</span> set_hooks(
    <a href="asset-type-registry-hooks.html">asset_type_registry_hooks</a> hooks);</code></pre></div>

<p>Installs the manager&#x27;s callbacks. Main thread only. Engine plumbing, not for general use.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Number of registered types. Any thread.</p>

#### `types` {#function-types}

<div class="function-declaration" id="function-types-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="asset-type-desc.html">asset_type_desc</a> *<span class="k">const</span>&gt; types() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Every registered type in registration order. Main thread only: no lock can cover a span after it is returned. The span is valid until the next registration or removal; the descriptions it points at follow the <code><a href="#function-find-1">find</a>()</code> rule.</p>

#### `unregister_type` {#function-unregister-type}

<div class="function-declaration" id="function-unregister-type-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; unregister_type(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id);</code></pre></div>

<p>Plugin unload. <code>TYPE_UNKNOWN</code> for an unregistered id; <code>INVALID_STATE</code> while any slot of the type is loaded or in flight. Otherwise the <code>onUnregistering</code> hook runs first, so the manager frees the type&#x27;s retired payloads while the module that defines the type is still loaded, and then the description goes. Only pointers to the removed description and to those payloads die.</p>

### Private

#### `find_locked` {#function-find-locked}

<div class="function-declaration" id="function-find-locked-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="asset-type-desc.html">asset_type_desc</a> *find_locked(
    <a href="../asset-types.html#symbol-asset-type-id">asset_type_id</a> id) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `rebuild_index_locked` {#function-rebuild-index-locked}

<div class="function-declaration" id="function-rebuild-index-locked-1"><pre><code><span class="k">void</span> rebuild_index_locked();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-legacy-anchors:start -->
<a id="function-rebuild-index"></a>
<a id="function-rebuild-index-1"></a>
<!-- doc-legacy-anchors:end -->
