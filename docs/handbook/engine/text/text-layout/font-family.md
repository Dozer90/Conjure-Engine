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
    <a href="../../core/types.html#symbol-u16">u16</a> glyph,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A glyph&#x27;s advance and a pair&#x27;s kerning, in font units; <code><a href="#function-units-per-em-1">units_per_em</a>()</code> scales them to pixels.</p>

#### `chain_family` {#function-chain-family}

<div class="function-declaration" id="function-chain-family-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;chain_family(
    <a href="../../core/types.html#symbol-usize">usize</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `chain_size` {#function-chain-size}

<div class="function-declaration" id="function-chain-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-usize">usize</a> chain_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The effective chain: this family, then the families its <code>fallback</code> list leads to, depth first and each once; a fallback that failed to load is left out. <code><a href="#function-chain-size-1">chain_size</a>()</code> is at least 1 and <code><a href="#function-chain-family-1">chain_family</a>(0)</code> is this family; <code>index</code> is below <code><a href="#function-chain-size-1">chain_size</a>()</code> (asserted).</p>

#### `create_fallback` {#function-create-fallback}

<div class="function-declaration" id="function-create-fallback-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="font-family.html">font_family</a> create_fallback();</code></pre></div>

<p>The tofu family the asset system hands out while a font loads or after it failed (12.8).</p>

#### `data` {#function-data}

<div class="function-declaration" id="function-data-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> std::shared_ptr&lt;<span class="k">const</span> <a href="../text-layout.html">detail::font_family_data</a>&gt; &amp;data() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The shared payload, for the glyph pool&#x27;s strong reference.</p>

#### `document` {#function-document}

<div class="function-declaration" id="function-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> document() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The font document this family was loaded from: whose pages a baked glyph of a fallback is in. The nil id for the tofu family.</p>

#### `face_of` {#function-face-of}

<div class="function-declaration" id="function-face-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-face-style">font_face_style</a> face_of(
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The face text of a style draws with: that style&#x27;s when the family has it, else the regular one. There is no synthetic bold or italic.</p>

#### `find_in_chain` {#function-find-in-chain}

<div class="function-declaration" id="function-find-in-chain-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="font-chain-glyph.html">font_chain_glyph</a> find_in_chain(
    char32_t character,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The first family of the chain whose face for a style has the character. A baked family has only the characters its import baked.</p>

#### `font_program` {#function-font-program}

<div class="function-declaration" id="function-font-program-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> std::byte&gt; font_program(
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A face&#x27;s font program (the TrueType or OpenType bytes) the rasteriser reads; empty for tofu.</p>

#### `glyph_for` {#function-glyph-for}

<div class="function-declaration" id="function-glyph-for-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> glyph_for(
    char32_t character,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The glyph of a character; 0 (the missing glyph, drawn as tofu) when the face lacks it.</p>

#### `has_face` {#function-has-face}

<div class="function-declaration" id="function-has-face-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> has_face(
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the family has a face of its own for a style; <code>false</code> for the tofu family.</p>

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
    <a href="../../core/types.html#symbol-u16">u16</a> right,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `licence` {#function-licence}

<div class="function-declaration" id="function-licence-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="font-licence-record.html">font_licence_record</a> licence() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document&#x27;s licence record; <code>UNDECLARED</code> and empty for tofu.</p>

#### `metrics_at` {#function-metrics-at}

<div class="function-declaration" id="function-metrics-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="line-metrics.html">line_metrics</a> metrics_at(
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The regular face&#x27;s line metrics at a pixel size (the em in pixels); every style of the family uses them.</p>

#### `mode` {#function-mode}

<div class="function-declaration" id="function-mode-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../font-document.html#symbol-font-render-mode">font_render_mode</a> mode() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The document&#x27;s render settings: its mode, its hinting and the pixel size below which a coverage glyph is rasterised at four subpixel phases.</p>

#### `prewarm_characters` {#function-prewarm-characters}

<div class="function-declaration" id="function-prewarm-characters-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> char32_t&gt; prewarm_characters() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>What the glyph pool may rasterise ahead for a <code>DYNAMIC</code> family whose document asks for it (<code>render.dynamic.prewarm</code>): the characters of its glyph list, and the sizes the project draws them at, in pixels at scale 1. Both ascending; both empty for every other family.</p>

#### `prewarm_sizes` {#function-prewarm-sizes}

<div class="function-declaration" id="function-prewarm-sizes-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-f32">f32</a>&gt; prewarm_sizes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `subpixel_below_px` {#function-subpixel-below-px}

<div class="function-declaration" id="function-subpixel-below-px-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> subpixel_below_px() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `units_per_em` {#function-units-per-em}

<div class="function-declaration" id="function-units-per-em-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u16">u16</a> units_per_em(
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
