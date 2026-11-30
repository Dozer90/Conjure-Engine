---
kind: header
---

[Editor](../../../editor.md) → [User Interface](../../user-interface.md)

# theme_applier.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/editor/ui/theme_applier.h` |
| API ↗ | [The editor](../../../../api/editor/index.md) |

<p>The theme applier: what a theme looks like in the editor. <code>A</code> theme names roles, not widgets; the widget kit turns them into tokens and the ImGui style (04b 3.16.2, 3.16.7), and this applier keeps the editor showing the right theme:</p>



## Classes

| File | Description |
|---|---|
| [`ui::theme_applier`](theme-applier/ui-theme-applier.md) | Keeps the current ImGui context showing the theme the editor shows. <code>apply_style()</code> is cheap when nothing changed and may run inside a frame (<code><a href="editor-layer/ui-editor-layer.html">editor_layer</a></code> calls it before the workspace draws); <code>load_fonts()</code> rebuilds the font atlas and must run outside one (<code><a href="editor-layer/ui-editor-layer.html">editor_layer</a></code> calls it when it attaches and at the end of every frame). |

## Enumerations

### `kit::stock_style` {#symbol-kit-stock-style}

```cpp
enum class stock_style : u8;
```

### `ui::gizmo_highlight` {#symbol-ui-gizmo-highlight}

```cpp
enum class gizmo_highlight : u8 {
    ACCENT = 0,     // editing
    PLAY,           // playing or paused, and some dragged entity has no entity pin of its own: stopping keeps
                    // only what its field, component or ancestor pins cover
    PERSIST         // playing or paused and every dragged entity has an entity pin of its own: stopping keeps the
                    // drag
};
```

The role the gizmo highlights its active handle with.

## Forward Declarations

### `ImGuiContext` {#symbol-imguicontext}

```cpp
struct ImGuiContext;
```

### `ImGuiStyle` {#symbol-imguistyle}

```cpp
struct ImGuiStyle;
```

### `kit::kit_context` {#symbol-kit-kit-context}

```cpp
class kit_context;
```

### `kit::typography` {#symbol-kit-typography}

```cpp
class typography;
```

## Functions

### Public

#### `ui::apply_gizmo_style` {#function-ui-apply-gizmo-style}

<div class="function-declaration" id="function-ui-apply-gizmo-style-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> apply_gizmo_style(<span class="k">const</span> <a href="../theme/theme-colours.html">theme_colours</a> &amp;roles, <a href="theme-applier.html#symbol-ui-gizmo-highlight">gizmo_highlight</a> highlight);</code></pre></div>

<p>Colours ImGuizmo from the roles: the hovered and dragged handle and the rotation in progress in the highlight&#x27;s role (accent, play or persist), the idle lines in muted and faint, the labels in strong over a line2 shadow. The axes and their planes take the kit&#x27;s fixed axis colours (<code>X</code> #ef5b4f, <code>Y</code> #4fcf6a, <code>Z</code> #4c8dff, 04b 3.16.2), the planes keeping ImGuizmo&#x27;s own opacity. ImGuizmo has one style per process, so this sets it for every gizmo; the gizmo controller calls it before each draw, then sets the axes and planes from the kit&#x27;s axis tokens and, in an edit, the hovered or dragged axis handle in its own axis&#x27;s <code>gizmo_hover_colour</code> (<code><a href="gizmo-controller/ui-gizmo-controller.html">gizmo_controller</a>.h</code>; only the centre handles, and every handle in play, keep the highlight&#x27;s role).</p>

#### `ui::apply_theme_style` {#function-ui-apply-theme-style}

<div class="function-declaration" id="function-ui-apply-theme-style-1"><pre><code><span class="na">CONJURE_API</span> <span class="k">void</span> apply_theme_style(<span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;value, <a href="theme-applier.html">ImGuiStyle</a> &amp;style, <a href="../kit/kit-context.html#symbol-kit-stock-style">kit::stock_style</a> stockStyle);</code></pre></div>

<p>Replaces <code>style</code> with the theme&#x27;s style at 100 % <code>UI</code> scale (<code>kit::apply_stock_style</code>), the stock widgets&#x27; colours in <code>stockStyle</code>: <code>COMPAT</code>, the look a legacy module panel&#x27;s stock widgets take, or <code>kit::DEFAULT_STOCK_STYLE</code> as a kit context writes it (the canary in Debug builds). Nothing of the old style survives, so the result depends on the theme and the stock style alone.</p>

#### `ui::back_buffer_colour` {#function-ui-back-buffer-colour}

<div class="function-declaration" id="function-ui-back-buffer-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/math/glm-types.html#symbol-vec4">math::vec4</a> back_buffer_colour(<span class="k">const</span> <a href="../theme/theme.html">theme</a> &amp;value) <span class="k">noexcept</span>;</code></pre></div>

<p>The theme&#x27;s panel colour as the renderer&#x27;s back-buffer clear takes it: display-referred sRGB in 0 to 1.</p>

#### `ui::editor_max_texture_size` {#function-ui-editor-max-texture-size}

<div class="function-declaration" id="function-ui-editor-max-texture-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-u32">u32</a> editor_max_texture_size(<span class="k">const</span> <a href="../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">noexcept</span>;</code></pre></div>

<p>The largest texture side the GPU the editor renders with takes: its RHI device&#x27;s maxTextureDimension2d (<code><a href="../../../engine/engine/engine-context/engine-context.html">engine_context</a>()</code>.device), or 16384, the RHI&#x27;s default, without a device (headless, rendering off). The font atlas never exceeds it: a texture the GPU refuses would leave the editor without text.</p>

#### `ui::editor_rasterizer_density` {#function-ui-editor-rasterizer-density}

<div class="function-declaration" id="function-ui-editor-rasterizer-density-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> editor_rasterizer_density(<span class="k">const</span> <a href="../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">noexcept</span>;</code></pre></div>

<p>The window&#x27;s framebuffer scale (framebuffer width over window width; 1 without a window or a size): how much finer the typography rasterises its glyphs.</p>

#### `ui::editor_ui_scale` {#function-ui-editor-ui-scale}

<div class="function-declaration" id="function-ui-editor-ui-scale-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> editor_ui_scale(<span class="k">const</span> <a href="../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">noexcept</span>;</code></pre></div>

<p>What the kit&#x27;s sizes are scaled by besides the theme&#x27;s <code>fonts.size</code> (04b 3.16.2): <code>editor_ui_scale_for</code> the user&#x27;s uiScale (percent, <code><a href="../user-settings/editor-user-settings.html">editor_user_settings</a></code>), the OS <code>UI</code> scale of the monitor under the window&#x27;s centre (<code>engine::monitor_ui_scale</code>, <code>platform::monitor_info::contentScale</code>) and the window&#x27;s framebuffer scale (<code>editor_rasterizer_density</code>). The window&#x27;s own <code>content_scale()</code> is not the OS <code>UI</code> scale: it is the framebuffer to window ratio (1 on Windows and <code>X11</code>). Read again every time, so a window dragged to a monitor with another scale is followed in the next frame (Windows raises no event for it). Without a window (headless) both scales are 1.</p>

#### `ui::editor_ui_scale_for` {#function-ui-editor-ui-scale-for}

<div class="function-declaration" id="function-ui-editor-ui-scale-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../../../engine/core/types.html#symbol-f32">f32</a> editor_ui_scale_for( <a href="../../../engine/core/types.html#symbol-u32">u32</a> uiScalePercent, <a href="../../../engine/core/types.html#symbol-f32">f32</a> monitorScale, <a href="../../../engine/core/types.html#symbol-f32">f32</a> rasterizerDensity ) <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>UI</code> scale <code>editor_ui_scale</code> reports for these inputs: <code>uiScalePercent</code> (clamped to <code>MIN_UI_SCALE</code> to <code>MAX_UI_SCALE</code>) / 100 times <code>monitorScale</code> over <code>rasterizerDensity</code>. ImGui works in window coordinates, so a display whose framebuffer is larger than its window (a macOS Retina screen, a scaled Wayland output: an OS scale of 2 and a density of 2) is served by a finer raster rather than larger sizes, while a Windows or <code>X11</code> display at 150 % (an OS scale of 1.5, a density of 1) has window coordinates in pixels and scales the sizes by 1.5. <code>A</code> scale or density that is not a positive finite number counts as 1. Pure.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
