---
kind: class
---

[Engine](../../../engine.md) → [Modules](../../modules.md) → [module_manager.h](../module-manager.md)

# module_export_layout
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::modules` |
| Include File Path | `engine/include/conjure/modules/module_manager.h` |
| Source File Path | `engine/src/modules/module_manager.cpp` |
| C++ guides | [Loading and managing modules](../guides/loading-and-managing.md) |

## Syntax

```cpp
class CONJURE_API module_export_layout final
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mSources</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="module-export-layout-layout-entry.html">layout_<wbr>entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `write` {#function-write}

<div class="function-declaration" id="function-write-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; write(
    <span class="k">const</span> std::filesystem::path &amp;outputDirectory,
    <a href="../module-types.html#symbol-build-config">build_config</a> targetConfig,
    <span class="k">const</span> std::function&lt;<span class="k">bool</span>(u64, u64)&gt; &amp;progress = {}) <span class="k">const</span>;</code></pre></div>

<p>Writes the captured layout. progress receives bytes done and total within each file. Returning <code>false</code> cancels the copy. As for <code>export_layout</code>, use a staging folder.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
