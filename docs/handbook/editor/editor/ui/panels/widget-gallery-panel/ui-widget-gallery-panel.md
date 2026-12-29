---
kind: class
---

[Editor](../../../../../editor.md) → [User Interface](../../../../user-interface.md) → [widget_gallery_panel.h](../widget-gallery-panel.md)

# ui::widget_gallery_panel
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/panels/widget_gallery_panel.h` |
| Source File Path | `engine/src/editor/ui/panels/widget_gallery_panel.cpp` |
| C++ guides | [The editor](../../../guides/index.md), [The widget kit](../../../guides/widget-kit.md), [The workspace UI](../../../guides/workspace-ui.md) |

## Syntax

```cpp
class CONJURE_API widget_gallery_panel final : public editor_panel
```

## Inheritance Hierarchy


[`ui::editor_panel`](../../editor-panel/ui-editor-panel.md) → `ui::widget_gallery_panel`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">widget_gallery_panel();</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~widget_gallery_panel() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">FLOATING_<wbr>HEIGHT</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">720.0</span>f</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">FLOATING_<wbr>WIDTH</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1000.0</span>f</code></td><td>The gallery&#x27;s size when first opened floating, in pixels at 100 %: its widest sections&#x27; tables at once.</td></tr>
<tr><td>public</td><td><code class="signature">FRAME_<wbr>WIDGETS</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">5</span>&gt;</code></td><td><code class="signature">{ <span class="s">"menu_<wbr>bar"</span>,<wbr> <span class="s">"viewport_<wbr>bar"</span>,<wbr> <span class="s">"screen"</span>,<wbr> <span class="s">"panel_<wbr>shell"</span>,<wbr> <span class="s">"split_<wbr>view"</span>,<wbr> }</code></td><td>The catalogued widgets no section shows: the frames the gallery is drawn in (<code><a href="../../../kit/containers/kit-panel-shell.html">panel_shell</a></code>) or around (the workspace&#x27;s <code><a href="../../../kit/popups/kit-menu-bar.html">menu_bar</a></code> and <code><a href="../../../kit/containers/kit-viewport-bar.html">viewport_bar</a></code>, the start screen&#x27;s screen, the <code><a href="../../../kit/views/kit-split-view.html">split_view</a></code> a panel puts its panes in).</td></tr>
<tr><td>private</td><td><code class="signature">mAdjacent</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-i64">i64</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mAsset</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"cell_open"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mChoice</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCode</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"a != b -&gt; c"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mColour</code></td><td><code class="signature"><a href="../../../theme/theme-colour.html">theme_colour</a></code></td><td><code class="signature">{<span class="mi">0</span>xff,<wbr> <span class="mi">0</span>xe2,<wbr> <span class="mi">0</span>xb8,<wbr> <span class="mi">0</span>xff}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-i32">i32</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEmission</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">3</span>&gt;</code></td><td><code class="signature">{<span class="mi">0.2</span>f,<wbr> <span class="mi">0.6</span>f,<wbr> <span class="mi">1.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFieldOfView</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">60.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFilter</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFlip</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGlobalSpace</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGlow</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">4</span>&gt;</code></td><td><code class="signature">{<span class="mi">2.4</span>f,<wbr> <span class="mi">1.2</span>f,<wbr> <span class="mi">0.36</span>f,<wbr> <span class="mi">1.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGradient</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="../../../theme/theme-gradient-stop.html">theme_<wbr>gradient_<wbr>stop</a>&gt;</code></td><td><code class="signature">{ <a href="../../../theme/theme-gradient-stop.html">theme_<wbr>gradient_<wbr>stop</a>{<a href="../../../theme/theme-colour.html">theme_<wbr>colour</a>{<span class="mi">0</span>x2f,<wbr> <span class="mi">0</span>x4b,<wbr> <span class="mi">0</span>x7f,<wbr> <span class="mi">0</span>xff},<wbr> <span class="mi">0.0</span>f},<wbr> <a href="../../../theme/theme-gradient-stop.html">theme_<wbr>gradient_<wbr>stop</a>{<a href="../../../theme/theme-colour.html">theme_<wbr>colour</a>{<span class="mi">0</span>x3e,<wbr> <span class="mi">0</span>x72,<wbr> <span class="mi">0</span>xcf,<wbr> <span class="mi">0</span>xff},<wbr> <span class="mi">0.55</span>f},<wbr> <a href="../../../theme/theme-gradient-stop.html">theme_<wbr>gradient_<wbr>stop</a>{<a href="../../../theme/theme-colour.html">theme_<wbr>colour</a>{<span class="mi">0</span>x6a,<wbr> <span class="mi">0</span>x4f,<wbr> <span class="mi">0</span>xc8,<wbr> <span class="mi">0</span>xff},<wbr> <span class="mi">1.0</span>f},<wbr> }</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mGrid</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHints</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>History<wbr>Current</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">2</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMatrix</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">16</span>&gt;</code></td><td><code class="signature">{ <span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> }</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMessage</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mMine</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mName</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"Cell (19)"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNumber</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature">-<span class="mi">1.25</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOrder</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-i64">i64</a></code></td><td><code class="signature"><span class="mi">3</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPath</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"levels"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPaused</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPicked</code></td><td><code class="signature"><a href="../../../theme/theme-colour.html">theme_colour</a></code></td><td><code class="signature">{<span class="mi">0</span>x4c,<wbr> <span class="mi">0</span>x8d,<wbr> <span class="mi">0</span>xff,<wbr> <span class="mi">0</span>xff}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinned</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPosition</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">3</span>&gt;</code></td><td><code class="signature">{-<span class="mi">1.25</span>f,<wbr> -<span class="mi">0.5</span>f,<wbr> <span class="mi">0.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreviews</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>std::<wbr>string,<wbr> <span class="mi">3</span>&gt;</code></td><td><code class="signature">{<span class="s">"Crate"</span>,<wbr> <span class="s">""</span>,<wbr> <span class="s">"Crate"</span>}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRename</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"Cell (20)"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReveal</code></td><td><code class="signature"><a href="../../../kit/containers/kit-property-reveal.html">kit::property_reveal</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mRotation</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">3</span>&gt;</code></td><td><code class="signature">{<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">90.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScale</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">3</span>&gt;</code></td><td><code class="signature">{<span class="mi">1.0</span>f,<wbr> <span class="mi">1.0</span>f,<wbr> <span class="mi">1.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSearch</code></td><td><code class="signature">std::string</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSeed</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">1284</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mShare</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.6</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSize</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">2</span>&gt;</code></td><td><code class="signature">{<span class="mi">0.9</span>f, <span class="mi">0.9</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSnap</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSnapStep</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.5</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpace</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpeed</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-f64">f64</a></code></td><td><code class="signature"><span class="mi">4.5</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Sprite<wbr>Enabled</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Table<wbr>Selected</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTarget</code></td><td><code class="signature">std::string</code></td><td><code class="signature"><span class="s">"3c1f9e07-52d4-5b1e-8f0a-6b2d41c07e19"</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tile<wbr>Selected</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTint</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">4</span>&gt;</code></td><td><code class="signature">{<span class="mi">1.0</span>f,<wbr> <span class="mi">0.886</span>f,<wbr> <span class="mi">0.722</span>f,<wbr> <span class="mi">1.0</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTool</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mToolbarTool</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">1</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTreeClosed</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Tree<wbr>Selected</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">6</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUvRect</code></td><td><code class="signature">std::array&lt;f32, <span class="mi">4</span>&gt;</code></td><td><code class="signature">{<span class="mi">0.0</span>f,<wbr> <span class="mi">0.0</span>f,<wbr> <span class="mi">0.5</span>f,<wbr> <span class="mi">0.5</span>f}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mView</code></td><td><code class="signature"><a href="../../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">REGISTRY_<wbr>NAME</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <span class="k">const</span> <span class="k">char</span> *</code></td><td><code class="signature"><span class="s">"widget_gallery"</span></code></td><td>The panel&#x27;s registry name (the Window menu, the layout file).</td></tr>
<tr><td>public</td><td><code class="signature">STATES</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> std::<wbr>array&lt;<wbr>std::<wbr>string_<wbr>view,<wbr> <span class="mi">5</span>&gt;</code></td><td><code class="signature">{ <span class="s">"Rest"</span>,<wbr> <span class="s">"Hovered"</span>,<wbr> <span class="s">"Held"</span>,<wbr> <span class="s">"Focused"</span>,<wbr> <span class="s">"Disabled"</span>,<wbr> }</code></td><td>The state columns of the gallery&#x27;s tables, in order.</td></tr>
</tbody>
</table>

## Functions

### Public

#### `decorate` {#function-decorate}

<div class="function-declaration" id="function-decorate-1"><pre><code><span class="k">void</span> decorate(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

<p>Its size when first opened floating (<code>FLOATING_WIDTH</code> by <code>FLOATING_HEIGHT</code>, held to the work area).</p>

#### `draw_contents` {#function-draw-contents}

<div class="function-declaration" id="function-draw-contents-1"><pre><code><span class="k">void</span> draw_contents(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    <a href="../../../kit/containers/kit-panel-shell.html">kit::panel_shell</a> &amp;shell) <span class="k">override</span>;</code></pre></div>

#### `message` {#function-message}

<div class="function-declaration" id="function-message-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view message() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Why the last theme switch failed; &quot;&quot; after one that worked.</p>

#### `section_hint` {#function-section-hint}

<div class="function-declaration" id="function-section-hint-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::string section_hint(
    <span class="k">const</span> <a href="ui-widget-gallery-panel-section-desc.html">section_desc</a> &amp;section);</code></pre></div>

<p>A section title&#x27;s tooltip: one line per widget it shows, &quot;&lt;name&gt;: &quot; from the catalogue (<code>kit::find_widget_desc</code>), in its order; &quot;&quot; for a section that names no widget.</p>

#### `sections` {#function-sections}

<div class="function-declaration" id="function-sections-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> std::span&lt;<span class="k">const</span> <a href="ui-widget-gallery-panel-section-desc.html">section_desc</a>&gt; sections() <span class="k">noexcept</span>;</code></pre></div>

<p>The gallery&#x27;s sections, in the order it draws them.</p>

#### `show_theme` {#function-show-theme}

<div class="function-declaration" id="function-show-theme-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; show_theme(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context,
    std::string_view name);</code></pre></div>

<p><code>editor.theme.set</code> {name}: the theme row&#x27;s action. The command&#x27;s error (<code>INVALID_ARGS</code> for an unknown theme, <code>NOT_AVAILABLE</code> without the windowed UI); <code><a href="#function-message-1">message</a>()</code> says why it failed.</p>

### Private

#### `draw_buttons` {#function-draw-buttons}

<div class="function-declaration" id="function-draw-buttons-1"><pre><code><span class="k">void</span> draw_buttons();</code></pre></div>

#### `draw_colours` {#function-draw-colours}

<div class="function-declaration" id="function-draw-colours-1"><pre><code><span class="k">void</span> draw_colours();</code></pre></div>

#### `draw_dropdowns` {#function-draw-dropdowns}

<div class="function-declaration" id="function-draw-dropdowns-1"><pre><code><span class="k">void</span> draw_dropdowns();</code></pre></div>

#### `draw_fields` {#function-draw-fields}

<div class="function-declaration" id="function-draw-fields-1"><pre><code><span class="k">void</span> draw_fields();</code></pre></div>

#### `draw_grid` {#function-draw-grid}

<div class="function-declaration" id="function-draw-grid-1"><pre><code><span class="k">void</span> draw_grid();</code></pre></div>

#### `draw_icons` {#function-draw-icons}

<div class="function-declaration" id="function-draw-icons-1"><pre><code><span class="k">void</span> draw_icons();</code></pre></div>

#### `draw_inspector` {#function-draw-inspector}

<div class="function-declaration" id="function-draw-inspector-1"><pre><code><span class="k">void</span> draw_inspector();</code></pre></div>

#### `draw_lists` {#function-draw-lists}

<div class="function-declaration" id="function-draw-lists-1"><pre><code><span class="k">void</span> draw_lists();</code></pre></div>

#### `draw_marks` {#function-draw-marks}

<div class="function-declaration" id="function-draw-marks-1"><pre><code><span class="k">void</span> draw_marks();</code></pre></div>

#### `draw_overlays` {#function-draw-overlays}

<div class="function-declaration" id="function-draw-overlays-1"><pre><code><span class="k">void</span> draw_overlays(
    <span class="k">const</span> <a href="../../../kit/layout/kit-rect.html">kit::rect</a> &amp;area);</code></pre></div>

#### `draw_passive` {#function-draw-passive}

<div class="function-declaration" id="function-draw-passive-1"><pre><code><span class="k">void</span> draw_passive();</code></pre></div>

#### `draw_popups` {#function-draw-popups}

<div class="function-declaration" id="function-draw-popups-1"><pre><code><span class="k">void</span> draw_popups();</code></pre></div>

#### `draw_property_grid` {#function-draw-property-grid}

<div class="function-declaration" id="function-draw-property-grid-1"><pre><code><span class="k">void</span> draw_property_grid(
    <a href="../../../../../engine/core/types.html#symbol-f32">f32</a> width);</code></pre></div>

#### `draw_snap` {#function-draw-snap}

<div class="function-declaration" id="function-draw-snap-1"><pre><code><span class="k">void</span> draw_snap(
    <a href="../../../kit/containers/kit-toolbar-strip.html">kit::toolbar_strip</a> &amp;strip);</code></pre></div>

<p>The toolbar specimen&#x27;s Snap: the icon-only button with its step field joined to its right, as the editor&#x27;s.</p>

#### `draw_strips` {#function-draw-strips}

<div class="function-declaration" id="function-draw-strips-1"><pre><code><span class="k">void</span> draw_strips();</code></pre></div>

#### `draw_table` {#function-draw-table}

<div class="function-declaration" id="function-draw-table-1"><pre><code><span class="k">void</span> draw_table();</code></pre></div>

#### `draw_theme_row` {#function-draw-theme-row}

<div class="function-declaration" id="function-draw-theme-row-1"><pre><code><span class="k">void</span> draw_theme_row(
    <a href="../../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

#### `draw_toggles` {#function-draw-toggles}

<div class="function-declaration" id="function-draw-toggles-1"><pre><code><span class="k">void</span> draw_toggles();</code></pre></div>

#### `draw_tree` {#function-draw-tree}

<div class="function-declaration" id="function-draw-tree-1"><pre><code><span class="k">void</span> draw_tree();</code></pre></div>

#### `draw_views` {#function-draw-views}

<div class="function-declaration" id="function-draw-views-1"><pre><code><span class="k">void</span> draw_views();</code></pre></div>

#### `hint_of` {#function-hint-of}

<div class="function-declaration" id="function-hint-of-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view hint_of(
    std::string_view key) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The tooltip of the section <code>key</code> names; &quot;&quot; for a key no section has.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
