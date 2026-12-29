---
kind: struct
---

[Engine](../../../engine.md) → [Assets](../../assets.md) → [asset_cooker.h](../asset-cooker.md)

# cook_control
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::assets` |
| Include File Path | `engine/include/conjure/assets/asset_cooker.h` |
| Source File Path | `engine/src/assets/asset_cooker.cpp` |
| C++ guides | [Cooking, caches and packs](../guides/cooking-and-packs.md), [Assets](../guides/index.md) |

## Syntax

```cpp
struct cook_control
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">main</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(usize,<wbr> <span class="k">const</span> std::<wbr>function&lt;<wbr><span class="k">void</span>(usize)&gt; &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">open<wbr>File<wbr>Limit</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature">std::<wbr>numeric_<wbr>limits&lt;<wbr><a href="../../core/types.html#symbol-u64">u64</a>&gt;::<wbr>max()</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">progress</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">bool</span>(cook_<wbr>part,<wbr> u64,<wbr> u64)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `next` {#function-next}

<div class="function-declaration" id="function-next-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> next(
    <a href="../asset-cooker.html#symbol-cook-part">cook_part</a> part,
    <a href="../../core/types.html#symbol-u64">u64</a> done,
    <a href="../../core/types.html#symbol-u64">u64</a> total) <span class="k">const</span>;</code></pre></div>

#### `perform` {#function-perform}

<div class="function-declaration" id="function-perform-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> perform(
    <a href="../../core/types.html#symbol-usize">usize</a> count,
    <span class="k">const</span> std::function&lt;<span class="k">void</span>(usize)&gt; &amp;operation) <span class="k">const</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
