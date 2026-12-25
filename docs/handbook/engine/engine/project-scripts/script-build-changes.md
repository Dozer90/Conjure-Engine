---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [project_scripts.h](../project-scripts.md)

# script_build_changes
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/project_scripts.h` |
| Source File Path | `engine/src/engine/project_scripts.cpp` |
| C++ guides | N/A |

## Syntax

```cpp
struct CONJURE_API script_build_changes
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">added</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">assembly<wbr>Changed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">changed</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">hasNote</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">removed</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `is_current` {#function-is-current}

<div class="function-declaration" id="function-is-current-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_current() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the assembly is what a build of the files of now would give.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
