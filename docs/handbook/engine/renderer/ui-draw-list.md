---
kind: header
---

[Engine](../../engine.md) → [Renderer](../renderer.md)

# ui_draw_list.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/renderer/ui_draw_list.h` |
| C++ guides | [Rendering](guides/index.md), [Rendering a frame](guides/rendering-a-frame.md) |

<p>The UI one context draws into one target in one frame. A list marked <code>gamePicture</code> is the game&#x27;s own UI on the picture the player sees: when no camera view renders into its target that frame, the renderer gives the target a UI-only view (cleared to opaque black, the UI drawn on it), so screen UI needs no camera.</p>

## Structs

| File | Description |
|---|---|
| [`ui_draw_command`](ui-draw-list/ui-draw-command.md) | One draw of a UI list: a range of its indices under one scissor, texture and material. |
| [`ui_draw_list`](ui-draw-list/ui-draw-list.md) | The UI one context draws into one target in one frame. A list marked <code>gamePicture</code> is the game&#x27;s own UI on the picture the player sees: when no camera view renders into its target that frame, the renderer gives the target a UI-only view (cleared to opaque black, the UI drawn on it), so screen UI needs no camera. |
| [`ui_vertex`](ui-draw-list/ui-vertex.md) | One UI vertex, laid out as <code><a href="../ui/draw-data/draw-vertex.html">ui::draw_vertex</a></code> so extraction copies whole arrays (24 bytes). |

## Enumerations

### `ui_material` {#symbol-ui-material}

```cpp
enum class ui_material : u8 {
    SOLID = 0,          // the vertex colour
    IMAGE,              // the vertex colour times the command's texture
    SDF_TEXT,           // the vertex colour, its alpha times the coverage of a signed distance field page
    COVERAGE_TEXT       // the vertex colour, its alpha times a one-channel coverage page (DYNAMIC text)
};
```

How a UI command colours what it covers. The values follow <code><a href="../ui/draw-data.html#symbol-draw-material">ui::draw_material</a></code>&#x27;s order, so extraction converts them as they are; later materials are appended when they are drawn.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-UI_MAX_EDGE_GAIN"></a><code>UI_MAX_EDGE_GAIN</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-f32">f32</a></code> | <code class="signature"><span class="mi">1048576.0</span>f</code> | The largest <code>SDF_TEXT</code> edge gain a command may carry (exclusive), the bound <code>soft_raster</code>&#x27;s fixed-point coverage has: 2^20 per <code><a href="../core/types.html#symbol-byte">byte</a></code> is a ramp far narrower than a pixel at any bake. |

## Functions

### Public

#### `ui_command_scissor` {#function-ui-command-scissor}

<div class="function-declaration" id="function-ui-command-scissor-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/math/rect/urect.html">math::urect</a> ui_command_scissor(
    <span class="k">const</span> <a href="../core/math/rect/rect.html">math::rect</a> &amp;clip,
    <span class="k">const</span> <a href="../core/math/rect/urect.html">math::urect</a> &amp;bounds) <span class="k">noexcept</span>;</code></pre></div>

<p>The scissor rectangle of a command: its clip clamped to <code>bounds</code> (the list&#x27;s viewport in target pixels) in floating point, then the minimum truncated and the maximum rounded up to whole pixels and clamped to <code>bounds</code> again, so a fractional clip edge keeps the pixel it cuts through. This is the rule of the ImGui backend&#x27;s scissor and of the CPU rasteriser the UI goldens use. A clip wholly outside <code>bounds</code>, with no area, inverted or with a NaN edge gives the empty rectangle {0, 0, 0, 0}, as does an empty <code>bounds</code>.</p>

#### `ui_target_is_display_referred` {#function-ui-target-is-display-referred}

<div class="function-declaration" id="function-ui-target-is-display-referred-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <span class="k">bool</span> ui_target_is_display_referred(
    <a href="../rhi/texture-format.html#symbol-texture-format">rhi::texture_format</a> format) <span class="k">noexcept</span>;</code></pre></div>

<p>True when a target of this format stores display-referred values the hardware does not encode: <code>RGBA8_UNORM</code>, or <code>BGRA8_UNORM</code> (a Vulkan swapchain&#x27;s substitute for it). UI blends there in display space, as authoring tools and the CPU goldens do; a list naming any other target is refused.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
