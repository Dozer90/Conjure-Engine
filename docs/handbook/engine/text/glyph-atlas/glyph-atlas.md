---
kind: class
---

[Engine](../../../engine.md) → [Text](../../text.md) → [glyph_atlas.h](../glyph-atlas.md)

# glyph_atlas
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/glyph_atlas.h` |
| Source File Path | `engine/src/text/glyph_atlas.cpp` |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md) |

## Syntax

```cpp
class CONJURE_API glyph_atlas
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">glyph_atlas() = <span class="k">default</span>;</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> glyph_atlas(
    <span class="k">const</span> <a href="../text-layout/font-family.html">font_family</a> &amp;family) <span class="k">noexcept</span>;</code></td><td></td></tr>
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

#### `empty` {#function-empty}

<div class="function-declaration" id="function-empty-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> empty() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when there are no baked glyphs to draw from: the family is <code>DYNAMIC</code>, tofu or none.</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] std::optional&lt;<a href="../glyph-pool/glyph-placement.html">glyph_placement</a>&gt; find(
    <span class="k">const</span> <a href="glyph-atlas-size.html">glyph_atlas_size</a> &amp;size,
    <a href="../../core/types.html#symbol-u16">u16</a> glyph,
    <a href="../../core/types.html#symbol-u8">u8</a> phase = <span class="mi">0</span>,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style = font_face_style::REGULAR) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>Where the image of a glyph lies at a size <code><a href="#function-size-at-1">size_at</a>()</code> gave, for a subpixel phase below its phases: a rectangle without area for a glyph without ink, and nothing for a glyph the bake does not hold, which draws as the missing-glyph box. A style the family has no face for finds the regular face&#x27;s glyphs.</p>

#### `page_count` {#function-page-count}

<div class="function-declaration" id="function-page-count-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> page_count() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `page_pixels` {#function-page-pixels}

<div class="function-declaration" id="function-page-pixels-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="../../core/types.html#symbol-u8">u8</a>&gt; page_pixels(
    <a href="../../core/types.html#symbol-u16">u16</a> page) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>A page&#x27;s bytes, <code><a href="#function-page-size-1">page_size</a>()</code> squared, rows top first: coverage for <code>RASTER</code>, distance for <code>SDF</code> (128 on the outline, more inside); empty past <code><a href="#function-page-count-1">page_count</a>()</code>.</p>

#### `page_size` {#function-page-size}

<div class="function-declaration" id="function-page-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> page_size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The width and height of a page in pixels, and how many pages there are; 0 when empty.</p>

#### `size_at` {#function-size-at}

<div class="function-declaration" id="function-size-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="glyph-atlas-size.html">glyph_atlas_size</a> size_at(
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How text of <code>sizePx</code> draws; the size counts in quarter pixels for <code>RASTER</code>, as in the <code>DYNAMIC</code> pool. <code>sizePx</code> is above 0 (asserted). The default value when empty.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
