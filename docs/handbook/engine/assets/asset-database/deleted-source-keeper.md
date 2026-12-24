---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_database.h](../asset-database.md)

# deleted_source_keeper
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_database.h` |
| Source File Path | `engine/src/assets/asset_database.cpp` |
| C++ guides | [Database, importers and hot reload](../guides/database-and-import.md), [Assets](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API deleted_source_keeper
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">deleted_source_keeper();</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">deleted_source_keeper(
    <span class="k">const</span> <a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;) = <span class="k">default</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">deleted_source_keeper(
    <a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~deleted_source_keeper();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `give_back` {#function-give-back}

<div class="function-declaration" id="function-give-back-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; give_back(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;files,
    std::string_view path) = <span class="mi">0</span>;</code></pre></div>

<p>Moves a source that <code><a href="#function-keep-1">keep</a>()</code> moved away back to <code>path</code>, because a later file could not be deleted.</p>

#### `keep` {#function-keep}

<div class="function-declaration" id="function-keep-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">bool</span>&gt; keep(
    <span class="k">const</span> <a href="../asset-types.html#symbol-asset-id">asset_id</a> &amp;id,
    <a href="../../core/vfs/file-system/vfs-file-system.html">core::vfs::file_system</a> &amp;files,
    std::string_view path) = <span class="mi">0</span>;</code></pre></div>

<p>The source of <code>id</code> lies at <code>path</code> of <code>files</code>. True when it has been moved away from there; <code>false</code> leaves it to be removed. An error puts the whole deletion back.</p>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;<span class="k">operator</span>=(
    <span class="k">const</span> <a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;) = <span class="k">default</span>;</code></pre></div>

<div class="function-declaration" id="operator-3d-2"><pre><code><a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;<span class="k">operator</span>=(
    <a href="deleted-source-keeper.html">deleted_source_keeper</a> &amp;&amp;) <span class="k">noexcept</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
