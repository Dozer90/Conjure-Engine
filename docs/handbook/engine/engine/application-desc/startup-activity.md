---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [application_desc.h](../application-desc.md)

# startup_activity
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/application_desc.h` |
| Source File Path | `engine/src/engine/application_desc.cpp` |
| C++ guides | [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
struct startup_activity
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">compiling</code></td><td><code class="signature">std::atomic&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">drawn</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">failed</code></td><td><code class="signature">std::atomic&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">placed</code></td><td><code class="signature">std::<wbr>function&lt;<wbr><span class="k">void</span>(<span class="k">const</span> <a href="../engine-context/engine-context.html">engine_<wbr>context</a> &amp;)&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scanning</code></td><td><code class="signature">std::atomic&lt;<span class="k">bool</span>&gt;</code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `stage` {#function-stage}

<div class="function-declaration" id="function-stage-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../application-desc.html#symbol-startup-stage">startup_stage</a> stage() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The current operation, independent of the order in which the host samples it.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
