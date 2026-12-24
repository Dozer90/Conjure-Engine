---
kind: class
---

[Engine](../../../engine.md) → [Text](../../text.md) → [text_layout.h](../text-layout.md)

# layout_cache
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::text` |
| Include File Path | `engine/include/conjure/text/text_layout.h` |
| Source File Path | N/A |
| C++ guides | [Fonts and import](../guides/fonts-and-import.md), [Text](../guides/index.md), [Laying out text](../guides/laying-out-text.md) |

## Syntax

```cpp
class CONJURE_API layout_cache
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> layout_cache(
    <a href="../../core/types.html#symbol-u32">u32</a> entryCapacity = DEFAULT_LAYOUT_CACHE_ENTRIES);</code></td><td></td></tr>
<tr><td>public</td><td><code class="signature">layout_cache(
    <a href="layout-cache.html">layout_cache</a> &amp;&amp;) <span class="k">noexcept</span>;</code></td><td></td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~layout_cache();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBuckets</code></td><td><code class="signature">std::vector&lt;<a href="../../core/types.html#symbol-u32">u32</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mEntries</code></td><td><code class="signature">std::vector&lt;<a href="layout-cache-entry.html">entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Global<wbr>Fallback</code></td><td><code class="signature"><a href="font-family.html">font_family</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Missing<wbr>Characters</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u64">u64</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mNewest</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOldest</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mReported</code></td><td><code class="signature">std::<wbr>vector&lt;<wbr><a href="layout-cache-missing-character.html">missing_<wbr>character</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mUsed</code></td><td><code class="signature"><a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">NO_ENTRY</code></td><td><code class="signature"><span class="k">static</span> <span class="k">constexpr</span> <a href="../../core/types.html#symbol-u32">u32</a></code></td><td><code class="signature">std::<wbr>numeric_<wbr>limits&lt;<wbr><a href="../../core/types.html#symbol-u32">u32</a>&gt;::<wbr>max()</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `capacity` {#function-capacity}

<div class="function-declaration" id="function-capacity-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> capacity() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The number of runs the cache holds at most (at least 1).</p>

#### `clear` {#function-clear}

<div class="function-declaration" id="function-clear-1"><pre><code><span class="k">void</span> clear() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets every run (after a font reload, for one).</p>

#### `family_at` {#function-family-at}

<div class="function-declaration" id="function-family-at-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;family_at(
    <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;family,
    <a href="../../core/types.html#symbol-u16">u16</a> index) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The family a glyph of a run is drawn with: <code>positioned_glyph::family</code>&#x27;s place in the chain of the run&#x27;s <code>family</code>, or past its end the global fallback. Valid while <code>family</code> and the global fallback are.</p>

#### `layout` {#function-layout}

<div class="function-declaration" id="function-layout-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="laid-out-text.html">laid_out_text</a>&gt; layout(
    <span class="k">const</span> <a href="layout-request.html">layout_request</a> &amp;request);</code></pre></div>

<p>Lays out a run. Fails with <code>INVALID_ARGUMENT</code> on text that is not UTF-8, a size outside 1 to 4096 pixels, a <code>wrapWidth</code> that is negative or not finite, or other than 0 beside <code>unbounded</code>, and a <code>minScale</code> that is not above 0 and up to 1. A tofu family lays out tofu boxes of the em&#x27;s width.</p>

#### `measure` {#function-measure}

<div class="function-declaration" id="function-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/result/result.html">core::result</a>&lt;<a href="text-metrics.html">text_metrics</a>&gt; measure(
    <span class="k">const</span> <a href="layout-request.html">layout_request</a> &amp;request);</code></pre></div>

<p>A run&#x27;s box without its glyphs (the same cache entry <code><a href="#function-layout-1">layout</a>()</code> fills). Errors as <code><a href="#function-layout-1">layout</a>()</code>.</p>

#### `missing_characters` {#function-missing-characters}

<div class="function-declaration" id="function-missing-characters-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> missing_characters() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many characters no family had, over every run laid out so far; a run that is found in the cache counts no more. Outside a Distribution build each such character is a warning, once for a family, in the log (<code>TEXT_CHARACTER_MISSING</code>).</p>

#### `set_global_fallback` {#function-set-global-fallback}

<div class="function-declaration" id="function-set-global-fallback-1"><pre><code><span class="k">void</span> set_global_fallback(
    <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;family) <span class="k">noexcept</span>;</code></pre></div>

<p>The family that ends every chain (the engine font while the project setting <code>ui.engine_font_fallback</code> is on): it draws the characters a run&#x27;s own chain lacks. The tofu family means none, the default. Another family forgets every run, so the caller measures its text again. Text of the tofu family itself stays tofu.</p>

### Private

#### `add_ellipsis` {#function-add-ellipsis}

<div class="function-declaration" id="function-add-ellipsis-1"><pre><code><span class="k">void</span> add_ellipsis(
    <a href="layout-cache-entry.html">entry</a> &amp;run,
    <span class="k">const</span> <a href="layout-request.html">layout_request</a> &amp;request,
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx,
    <a href="../../core/types.html#symbol-usize">usize</a> firstGlyph,
    <a href="layout-cache-line-end.html">line_end</a> &amp;line) <span class="k">const</span>;</code></pre></div>

#### `find_glyph` {#function-find-glyph}

<div class="function-declaration" id="function-find-glyph-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="font-chain-glyph.html">font_chain_glyph</a> find_glyph(
    <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;family,
    char32_t character,
    <a href="../font-document.html#symbol-font-face-style">font_face_style</a> style) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

#### `link_newest` {#function-link-newest}

<div class="function-declaration" id="function-link-newest-1"><pre><code><span class="k">void</span> link_newest(
    <a href="../../core/types.html#symbol-u32">u32</a> index) <span class="k">noexcept</span>;</code></pre></div>

#### `report_missing` {#function-report-missing}

<div class="function-declaration" id="function-report-missing-1"><pre><code><span class="k">void</span> report_missing(
    <span class="k">const</span> <a href="font-family.html">font_family</a> &amp;family,
    char32_t character,
    std::string_view text);</code></pre></div>

#### `set_line` {#function-set-line}

<div class="function-declaration" id="function-set-line-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="layout-cache-line-end.html">line_end</a> set_line(
    <a href="layout-cache-entry.html">entry</a> &amp;run,
    <span class="k">const</span> <a href="layout-request.html">layout_request</a> &amp;request,
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx,
    <span class="k">bool</span> wraps,
    <a href="../../core/types.html#symbol-usize">usize</a> &amp;offset) <span class="k">const</span>;</code></pre></div>

#### `set_lines` {#function-set-lines}

<div class="function-declaration" id="function-set-lines-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> set_lines(
    <a href="layout-cache-entry.html">entry</a> &amp;run,
    <span class="k">const</span> <a href="layout-request.html">layout_request</a> &amp;request,
    <a href="../../core/types.html#symbol-f32">f32</a> sizePx) <span class="k">const</span>;</code></pre></div>

#### `unlink_recent` {#function-unlink-recent}

<div class="function-declaration" id="function-unlink-recent-1"><pre><code><span class="k">void</span> unlink_recent(
    <a href="../../core/types.html#symbol-u32">u32</a> index) <span class="k">noexcept</span>;</code></pre></div>

## Operator Overloads

### Public

#### `operator=` {#operator-3d}

<div class="function-declaration" id="operator-3d-1"><pre><code><a href="layout-cache.html">layout_cache</a> &amp;<span class="k">operator</span>=(
    <a href="layout-cache.html">layout_cache</a> &amp;&amp;) <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
