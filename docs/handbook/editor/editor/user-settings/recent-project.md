---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [user_settings.h](../user-settings.md)

# recent_project
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/user_settings.h` |
| Source File Path | `engine/src/editor/core/user_settings.cpp` |
| C++ guides | [Fonts and code ligatures](../guides/fonts.md), [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md), [Themes](../guides/themes.md) |

## Syntax

```cpp
struct recent_project
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">lastOpened</code></td><td><code class="signature"><a href="../../../engine/core/types.html#symbol-i64">i64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">name</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">root</code></td><td><code class="signature">std::filesystem::path</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="recent-project.html">recent_project</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
