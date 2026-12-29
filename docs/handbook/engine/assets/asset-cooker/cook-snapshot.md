---
kind: class
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_cooker.h](../asset-cooker.md)

# cook_snapshot
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_cooker.h` |
| Source File Path | `engine/src/assets/asset_cooker.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Assets](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API cook_snapshot final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">cook_snapshot(
    <a href="../asset-database/asset-database.html">asset_database</a> &amp;live,
    <a href="cook-control.html">cook_control</a> control);</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~cook_snapshot();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mState</code></td><td><code class="signature">std::unique_ptr&lt;<a href="../../core/event/event-state.html">state</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `changed_input` {#function-changed-input}

<div class="function-declaration" id="function-changed-input-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string changed_input() <span class="k">const</span>;</code></pre></div>

#### `database` {#function-database}

<div class="function-declaration" id="function-database-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../asset-database/asset-database.html">asset_database</a> &amp;database();</code></pre></div>

#### `publish_metadata` {#function-publish-metadata}

<div class="function-declaration" id="function-publish-metadata-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result.html#symbol-status">core::status</a> publish_metadata();</code></pre></div>

#### `scan` {#function-scan}

<div class="function-declaration" id="function-scan-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="../asset-database/scan-report.html">scan_report</a>&gt; scan();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
