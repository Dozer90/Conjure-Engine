---
kind: class
---

[Editor](../../../../editor.md) → [User Interface](../../../user-interface.md) → [theme_applier.h](../theme-applier.md)

# ui::theme_applier
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::ui` |
| Include File Path | `engine/include/conjure/editor/ui/theme_applier.h` |
| Source File Path | `engine/src/editor/ui/theme_applier.cpp` |
| C++ guides | [Fonts and code ligatures](../../guides/fonts.md), [The editor](../../guides/index.md), [Themes](../../guides/themes.md) |

## Syntax

```cpp
class CONJURE_API theme_applier final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">theme_applier();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~theme_applier();</code></td><td>Lets go of the ImGui context it watches (its shutdown hook), if that context still exists.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">m<wbr>Applied<wbr>Preview<wbr>Changes</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Applied<wbr>Revision</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Applied<wbr>Scale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContext</code></td><td><code class="signature"><a href="../theme-applier.html">ImGuiContext</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mContextHook</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFontFolders</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr>std::<wbr>filesystem::<wbr>path&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFontLoads</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mFontsLoaded</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Fonts<wbr>Requested</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Font<wbr>Texture<wbr>Cap</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mLoadedFonts</code></td><td><code class="signature"><a href="../../theme/theme-fonts.html">theme_fonts</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Loaded<wbr>Typography</code></td><td><code class="signature"><span class="k">const</span> <a href="../theme-applier.html">kit::typography</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Own<wbr>Typography</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../theme-applier.html">kit::<wbr>typography</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPreview</code></td><td><code class="signature">std::optional&lt;<a href="../../theme/theme.html">theme</a>&gt;</code></td><td><code class="signature">std::nullopt</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Preview<wbr>Changes</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Requested<wbr>Density</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Requested<wbr>Fonts</code></td><td><code class="signature"><a href="../../theme/theme-fonts.html">theme_fonts</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Requested<wbr>Scale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Requested<wbr>Texture<wbr>Limit</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Style<wbr>Applications</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mStyleDue</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">true</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mTypography</code></td><td><code class="signature"><a href="../theme-applier.html">kit::typography</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Uploaded<wbr>Glyphs</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `apply_style` {#function-apply-style}

<div class="function-declaration" id="function-apply-style-1"><pre><code><span class="k">bool</span> apply_style(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>When the shown theme may have changed (a refresh request, a new library revision, a preview set or ended, another ImGui context than last time, another kit context attached) or <code>editor_ui_scale()</code> is not the one it last applied (the uiScale setting changed, or the window moved to a display with another content scale), writes it into the current context&#x27;s style (through the attached kit context, whose tokens take <code>editor_ui_scale()</code>, otherwise <code>apply_theme_style</code>), ImGuizmo&#x27;s (<code>apply_gizmo_style</code>, <code>ACCENT</code>) and, when the editor has a renderer, the renderer&#x27;s back-buffer clear (<code>back_buffer_colour</code>). True when it applied; <code>false</code> without an ImGui context or when nothing changed. The typography follows the new scale at the next <code><a href="#function-load-fonts-1">load_fonts</a>()</code>.</p>

#### `attach_kit` {#function-attach-kit}

<div class="function-declaration" id="function-attach-kit-1"><pre><code><span class="k">void</span> attach_kit(
    <a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> *kit) <span class="k">noexcept</span>;</code></pre></div>

<p>Styles through a kit context (<code>kit_context::apply_theme</code>, which also resolves the kit&#x27;s tokens) instead of <code>apply_theme_style</code>; <code>nullptr</code> detaches. The style is applied again at the next <code><a href="#function-apply-style-1">apply_style</a>()</code>. The context must outlive the attachment.</p>

#### `clear_preview` {#function-clear-preview}

<div class="function-declaration" id="function-clear-preview-1"><pre><code><span class="k">void</span> clear_preview() <span class="k">noexcept</span>;</code></pre></div>

<p>Ends the preview: the active theme shows again from the next <code><a href="#function-apply-style-1">apply_style</a>()</code> and <code><a href="#function-load-fonts-1">load_fonts</a>()</code> on.</p>

#### `font_folders` {#function-font-folders}

<div class="function-declaration" id="function-font-folders-1"><pre><code>[[<span class="na">nodiscard</span>]] std::vector&lt;std::filesystem::path&gt; font_folders(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span>;</code></pre></div>

<p>The folders searched for font files, in order: <code><a href="#function-set-font-folders-1">set_font_folders</a>()</code> when given, otherwise &#x27;&lt;user configuration folder&gt;/fonts&#x27; (when the editor has one) and &#x27;&lt;executable folder&gt;/fonts&#x27;.</p>

#### `font_loads` {#function-font-loads}

<div class="function-declaration" id="function-font-loads-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> font_loads() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `font_texture_cap` {#function-font-texture-cap}

<div class="function-declaration" id="function-font-texture-cap-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> font_texture_cap() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The cap <code><a href="#function-set-font-texture-cap-1">set_font_texture_cap</a>()</code> set; 0 when there is none.</p>

#### `font_texture_limit` {#function-font-texture-limit}

<div class="function-declaration" id="function-font-texture-limit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> font_texture_limit(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The largest side the font atlas&#x27;s texture may have: <code>editor_max_texture_size()</code>, lowered to the cap when one is set.</p>

#### `fonts_due` {#function-fonts-due}

<div class="function-declaration" id="function-fonts-due-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> fonts_due(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the current context&#x27;s atlas does not hold the shown theme&#x27;s fonts (another context, other families or size, another UI scale or framebuffer scale, another texture limit, another typography, <code><a href="#function-reload-fonts-1">reload_fonts</a>()</code>) and no ImGui frame is open.</p>

#### `kit` {#function-kit}

<div class="function-declaration" id="function-kit-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../kit/kit-context/kit-kit-context.html">kit::kit_context</a> *kit() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `load_fonts` {#function-load-fonts}

<div class="function-declaration" id="function-load-fonts-1"><pre><code><span class="k">bool</span> load_fonts(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>When <code><a href="#function-fonts-due-1">fonts_due</a>()</code>, rebuilds the current context&#x27;s font atlas for the shown theme from the font folders (see <code>font_folders</code>) through the typography (<code>kit::typography::try_rebuild</code> at <code>editor_ui_scale()</code>, <code>editor_rasterizer_density()</code> and <code><a href="#function-font-texture-limit-1">font_texture_limit</a>()</code>) and tells the renderer&#x27;s ImGui backend to upload it. A family that has no usable file falls back as <code>resolve_theme_fonts</code> says (one <code>WARN</code> naming the replacements); with no usable file at all the atlas holds ImGui&#x27;s built-in font, so the UI never goes blank; an atlas past the texture limit gives way (the code ligatures, then the raster density) until it fits. True when it rebuilt the atlas. It also calls <code><a href="#function-ready-glyphs-1">ready_glyphs</a>()</code>, whether or not it did.</p>

#### `loaded_fonts` {#function-loaded-fonts}

<div class="function-declaration" id="function-loaded-fonts-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../theme/theme-fonts.html">theme_fonts</a> &amp;loaded_fonts() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The fonts the last <code><a href="#function-load-fonts-1">load_fonts</a>()</code> put into the atlas (families as resolved, &quot;&quot; for ImGui&#x27;s built-in font).</p>

#### `preview` {#function-preview}

<div class="function-declaration" id="function-preview-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::optional&lt;<a href="../../theme/theme.html">theme</a>&gt; &amp;preview() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `previewing` {#function-previewing}

<div class="function-declaration" id="function-previewing-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> previewing() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `ready_glyphs` {#function-ready-glyphs}

<div class="function-declaration" id="function-ready-glyphs-1"><pre><code><span class="k">void</span> ready_glyphs(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Between two frames, readies the font texture for the characters the next frame may show for the first time (<code>kit::typography::make_room</code>), and gives the stock widgets&#x27; fonts theirs while a legacy module panel is registered, whose texts the kit does not draw (<code>kit::typography::add_stock_characters</code>). Cheap when there is nothing to do; nothing inside a frame or before the first <code><a href="#function-load-fonts-1">load_fonts</a>()</code>.</p>

#### `release` {#function-release}

<div class="function-declaration" id="function-release-1"><pre><code><span class="k">void</span> release() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets the context it applied to (removing its shutdown hook while that context exists): the next <code><a href="#function-apply-style-1">apply_style</a>()</code> and <code><a href="#function-load-fonts-1">load_fonts</a>()</code> apply everything again.</p>

#### `reload_fonts` {#function-reload-fonts}

<div class="function-declaration" id="function-reload-fonts-1"><pre><code><span class="k">void</span> reload_fonts() <span class="k">noexcept</span>;</code></pre></div>

<p>Loads the fonts again at the next <code><a href="#function-load-fonts-1">load_fonts</a>()</code> even when the theme&#x27;s fonts did not change: a font file was installed or replaced (the Theme editor&#x27;s Reload fonts).</p>

#### `request_refresh` {#function-request-refresh}

<div class="function-declaration" id="function-request-refresh-1"><pre><code><span class="k">void</span> request_refresh() <span class="k">noexcept</span>;</code></pre></div>

<p>Applies the shown theme&#x27;s colours and metrics again at the next <code><a href="#function-apply-style-1">apply_style</a>()</code>, whether or not anything seems to have changed (<code>editor_ui_host::request_theme_refresh</code>). Fonts follow only when they differ.</p>

#### `set_font_folders` {#function-set-font-folders}

<div class="function-declaration" id="function-set-font-folders-1"><pre><code><span class="k">void</span> set_font_folders(
    std::vector&lt;std::filesystem::path&gt; folders);</code></pre></div>

<p>Replaces the default font folders (tests, embedders); an empty list restores them. Fonts load again at the next <code><a href="#function-load-fonts-1">load_fonts</a>()</code>.</p>

#### `set_font_texture_cap` {#function-set-font-texture-cap}

<div class="function-declaration" id="function-set-font-texture-cap-1"><pre><code><span class="k">void</span> set_font_texture_cap(
    <a href="../../../../engine/core/types.html#symbol-u32">u32</a> cap) <span class="k">noexcept</span>;</code></pre></div>

<p>Caps the font atlas&#x27;s texture below the GPU&#x27;s own limit (tests, an embedder that saves memory); 0 removes the cap. It never raises the limit past the GPU&#x27;s. Fonts load again at the next <code><a href="#function-load-fonts-1">load_fonts</a>()</code> when the limit changes. A cap below 512 cannot be met: ImGui&#x27;s narrowest atlas is 512 wide, so the typography falls back to ImGui&#x27;s built-in font in a 512-wide texture (<code>kit::typography::try_rebuild</code>).</p>

#### `set_preview` {#function-set-preview}

<div class="function-declaration" id="function-set-preview-1"><pre><code><span class="k">void</span> set_preview(
    <a href="../../theme/theme.html">theme</a> value);</code></pre></div>

<p>Shows <code>value</code> on the whole editor instead of the active theme (the Theme editor&#x27;s live preview) from the next <code><a href="#function-apply-style-1">apply_style</a>()</code> and <code><a href="#function-load-fonts-1">load_fonts</a>()</code> on. The caller passes a theme that passes <code>validate_theme</code>.</p>

#### `set_typography` {#function-set-typography}

<div class="function-declaration" id="function-set-typography-1"><pre><code><span class="k">void</span> set_typography(
    <a href="../theme-applier.html">kit::typography</a> *typography) <span class="k">noexcept</span>;</code></pre></div>

<p>The typography <code><a href="#function-load-fonts-1">load_fonts</a>()</code> bakes into instead of the attached kit context&#x27;s (<code>kit_context::type()</code>); <code>nullptr</code> goes back to that one, or to one of the applier&#x27;s own without a kit context (tests, a workspace drawn alone). Fonts load again at the next <code><a href="#function-load-fonts-1">load_fonts</a>()</code>. The typography must outlive its use.</p>

#### `shown` {#function-shown}

<div class="function-declaration" id="function-shown-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../../theme/theme.html">theme</a> &amp;shown(
    <span class="k">const</span> <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The theme the editor shows: the preview while there is one, otherwise the library&#x27;s active theme.</p>

#### `style_applications` {#function-style-applications}

<div class="function-declaration" id="function-style-applications-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-u32">u32</a> style_applications() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `typography` {#function-typography}

<div class="function-declaration" id="function-typography-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../theme-applier.html">kit::typography</a> &amp;typography();</code></pre></div>

<p>The typography in use: <code>set_typography</code>&#x27;s, else the attached kit context&#x27;s, else the applier&#x27;s own.</p>

#### `upload_glyphs` {#function-upload-glyphs}

<div class="function-declaration" id="function-upload-glyphs-1"><pre><code><span class="k">bool</span> upload_glyphs(
    <a href="../../editor-context/editor-context.html">editor_context</a> &amp;context);</code></pre></div>

<p>Tells the renderer&#x27;s ImGui backend to upload the font texture when the texts of this frame added glyphs to it: after the last text of the frame is drawn, before the renderer draws it (<code>editor_layer::on_imgui</code>), so a character shows in the frame that first uses it. True when it changed since the last upload.</p>

### Private

#### `attached_typography` {#function-attached-typography}

<div class="function-declaration" id="function-attached-typography-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../theme-applier.html">kit::typography</a> *attached_typography() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `track_current_context` {#function-track-current-context}

<div class="function-declaration" id="function-track-current-context-1"><pre><code><span class="k">void</span> track_current_context();</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
