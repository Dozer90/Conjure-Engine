---
kind: class
---

[Engine](../../../engine.md) → [Text](../../text.md) → [text_layout.h](../text-layout.md)

# font_family
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/text_layout.h` |
| Source File Path | N/A |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md), [Laying out text](../guides/laying-out-text.md) |

## Syntax

```cpp
class CONJURE_API font_family
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">font_family() = <span class="k">default</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> font_family(
    std::shared_ptr&lt;<span class="k">const</span> <a href="../text-layout.html">detail::font_family_data</a>&gt; data) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mData</code></td><td><code class="signature">std::<wbr>shared_<wbr>ptr&lt;<wbr><span class="k">const</span> <a href="../text-layout.html">detail::<wbr>font_<wbr>family_<wbr>data</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `advance` {#function-advance}

<div class="function-declaration" id="function-advance-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> advance(
    <a href="../../core/types.html#symbol-u16">u16</a> glyph) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A glyph&#x27;s advance and a pair&#x27;s kerning, in font units; <code><a href="#function-units-per-em-1">units_per_em</a>()</code> scales them to pixels.</p>

#### `create_fallback` {#function-create-fallback}

<div class="function-declaration" id="function-create-fallback-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="font-family.html">font_family</a> create_fallback();</code></pre></div>

<p>The tofu family the asset system hands out while a font loads or after it failed (12.8).</p>

#### `data` {#function-data}

<div class="function-declaration" id="function-data-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::shared_ptr&lt;<span class="k">const</span> <a href="../text-layout.html">detail::font_family_data</a>&gt; &amp;data() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The shared payload, for the glyph pool&#x27;s strong reference.</p>

#### `font_program` {#function-font-program}

<div class="function-declaration" id="function-font-program-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; font_program() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The face&#x27;s font program (the TrueType or OpenType bytes) the rasteriser reads; empty for tofu.</p>

#### `glyph_for` {#function-glyph-for}

<div class="function-declaration" id="function-glyph-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_for(
    char32_t character) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph of a character; 0 (the missing glyph, drawn as tofu) when the face lacks it.</p>

#### `hinting` {#function-hinting}

<div class="function-declaration" id="function-hinting-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-hinting">font_hinting</a> hinting() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `identity` {#function-identity}

<div class="function-declaration" id="function-identity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> identity() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A number naming this payload, unique for the life of the process: a counter stamped when the payload is created, never derived from its address, so a reloaded payload that the allocator places where a freed one was still gets a new identity (the glyph pool and the layout cache key by it, and the pool keeps an old payload&#x27;s glyphs until they age out). Equal for copies; 0 for the tofu family.</p>

#### `is_tofu` {#function-is-tofu}

<div class="function-declaration" id="function-is-tofu-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> is_tofu() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True for the tofu family.</p>

#### `kerning` {#function-kerning}

<div class="function-declaration" id="function-kerning-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i16">i16</a> kerning(
    <a href="../../core/types.html#symbol-u16">u16</a> left,
    <a href="../../core/types.html#symbol-u16">u16</a> right) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `licence` {#function-licence}

<div class="function-declaration" id="function-licence-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="font-licence-record.html">font_licence_record</a> licence() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document&#x27;s licence record (12.1.10); <code>UNDECLARED</code> and empty for tofu.</p>

#### `metrics_at` {#function-metrics-at}

<div class="function-declaration" id="function-metrics-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="line-metrics.html">line_metrics</a> metrics_at(
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The metrics at a pixel size (the em in pixels).</p>

#### `mode` {#function-mode}

<div class="function-declaration" id="function-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-render-mode">font_render_mode</a> mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document&#x27;s render settings: its mode, its hinting and the pixel size below which a coverage glyph is rasterised at four subpixel phases.</p>

#### `subpixel_below_px` {#function-subpixel-below-px}

<div class="function-declaration" id="function-subpixel-below-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> subpixel_below_px() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `units_per_em` {#function-units-per-em}

<div class="function-declaration" id="function-units-per-em-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> units_per_em() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
