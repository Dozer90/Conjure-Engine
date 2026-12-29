---
kind: struct
---

[Editor](../../../editor.md) → [Applications](../../applications.md) → [user_settings.h](../user-settings.md)

# game_previews
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::editor` |
| Include File Path | `engine/include/conjure/editor/user_settings.h` |
| Source File Path | `engine/src/editor/core/user_settings.cpp` |
| C++ guides | [Fonts and code ligatures](../guides/fonts.md), [Headless mode and the command model](../guides/headless-and-commands.md), [The editor](../guides/index.md), [Themes](../guides/themes.md) |

## Syntax

```cpp
struct game_previews
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">custom</code></td><td><code class="signature">std::vector&lt;<a href="game-shape.html">game_shape</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">hidden</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{<span class="s">"800x600"</span>}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">selected</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"free"</span></code></td><td></td></tr>
</tbody>
</table>



## Operator Overloads

### Public

#### `operator==` {#operator-3d--3d}

<div class="function-declaration" id="operator-3d--3d-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> <span class="k">operator</span>==(
    <span class="k">const</span> <a href="game-previews.html">game_previews</a> &amp;) <span class="k">const</span> = <span class="k">default</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
