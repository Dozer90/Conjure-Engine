---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [project.h](../project.md)

# startup_problem
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/project.h` |
| Source File Path | `engine/src/engine/project.cpp` |
| C++ guides | [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
struct startup_problem
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">check</code></td><td><code class="signature"><a href="../project.html#symbol-startup-check">startup_check</a></code></td><td><code class="signature">startup_<wbr>check::<wbr>CONFIGURATION</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">message</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="startup-problem.html">startup_problem</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
