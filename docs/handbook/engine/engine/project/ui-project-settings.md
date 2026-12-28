---
kind: struct
---

[Engine](../../../engine.md) → [Engine](../../engine.md) → [project.h](../project.md)

# ui_project_settings
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::engine` |
| Include File Path | `engine/include/conjure/engine/project.h` |
| Source File Path | `engine/src/engine/project.cpp` |
| C++ guides | [Engine: the application and the frame](../guides/index.md), [Running the engine](../guides/running-the-engine.md) |

## Syntax

```cpp
struct ui_project_settings
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">defaultFont</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">engine<wbr>Font<wbr>Fallback</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">reference<wbr>Size</code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::vec2</a></code></td><td><code class="signature"><a href="../../core/math/glm-types.html#symbol-vec2">math::<wbr>vec2</a>(<span class="mi">1920.0</span>f,<wbr> <span class="mi">1080.0</span>f)</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">registry</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">scalePolicy</code></td><td><code class="signature"><a href="../../ui/context.html#symbol-scale-policy">ui::scale_policy</a></code></td><td><code class="signature">ui::<wbr>scale_<wbr>policy::<wbr>MATCH_<wbr>MIN</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">text</code></td><td><code class="signature"><a href="ui-text-settings.html">ui_text_settings</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="ui-project-settings.html">ui_project_settings</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
