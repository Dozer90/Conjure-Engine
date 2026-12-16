---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [ui_draw_list.h](../ui-draw-list.md)

# ui_draw_list
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/ui_draw_list.h` |
| Source File Path | `engine/src/renderer/ui_draw_list.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct CONJURE_API ui_draw_list
```







## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">commands</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="ui-draw-command.html">ui_<wbr>draw_<wbr>command</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">gamePicture</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">indices</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">target</code></td><td><code class="signature"><a href="../gpu-ids.html#symbol-render-target-id">render_target_id</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">vertices</code></td><td><code class="signature">std::vector&lt;<a href="ui-vertex.html">ui_vertex</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">viewport</code></td><td><code class="signature"><a href="../../core/math/rect/urect.html">math::urect</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Back to an empty list for the swapchain with no viewport, not the game picture&#x27;s; the three arrays keep their capacity, so a list kept from frame to frame (<code>render_scene::uiLists</code>) does not allocate in a steady frame.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
