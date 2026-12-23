---
kind: struct
---

[Engine](../../../engine.md) → [Renderer](../../renderer.md) → [imgui_renderer.h](../imgui-renderer.md)

# imgui_sampled_texture
<!-- doc-template:type -->

|---|---|
| Type | Struct |
| Namespace | `conjure::renderer` |
| Include File Path | `engine/include/conjure/renderer/imgui_renderer.h` |
| Source File Path | `engine/src/renderer/imgui/imgui_renderer.cpp` |
| C++ guides | [Rendering](../guides/index.md), [Rendering a frame](../guides/rendering-a-frame.md) |

## Syntax

```cpp
struct imgui_sampled_texture
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">imgui_sampled_texture() = <span class="k">default</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">imgui_sampled_texture(
    nvrhi::ITexture *source,
    <a href="../texture-asset.html#symbol-sampler-filter">sampler_filter</a> sourceFilter = sampler_filter::LINEAR) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">filter</code></td><td><code class="signature"><a href="../texture-asset.html#symbol-sampler-filter">sampler_filter</a></code></td><td><code class="signature">sampler_<wbr>filter::<wbr>LINEAR</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">texture</code></td><td><code class="signature">nvrhi::ITexture *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
