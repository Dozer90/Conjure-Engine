---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# font_document.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/font_document.h` |
| C++ guides | [Fonts and import](guides/fonts-and-import.md), [Text](guides/index.md) |

<p>A font document as parsed: the members it holds, in its current format version.</p>

## Structs

| File | Description |
|---|---|
| [`code_point_range`](font-document/code-point-range.md) | An inclusive range of code points. |
| [`font_atlas`](font-document/font-atlas.md) | <code>atlas</code>: page layout of the baked modes (<code>SDF</code>, <code>RASTER</code>); validated and kept for a <code>DYNAMIC</code> family, which draws from the run-time pool instead. |
| [`font_diagnostic`](font-document/font-diagnostic.md) | One failure of a document: the code, the file as the caller named it, the JSON pointer of the member (&quot;&quot; for the document itself, &quot;/render/mode&quot; for a member) and the 1-based line of its key (of the parent&#x27;s key for a missing member, of the failure for text that is not JSON), with one sentence saying what is wrong. |
| [`font_document`](font-document/font-document.md) | A font document as parsed: the members it holds, in its current format version. |
| [`font_dynamic_settings`](font-document/font-dynamic-settings.md) | <code>render.dynamic</code>. It holds no setting in this build (its <code>prewarm</code> arrives in a later version); an empty block is kept as written. |
| [`font_faces`](font-document/font-faces.md) | <code>faces</code>: the font files of the family, paths relative to the document. This build reads <code>regular</code> only. |
| [`font_glyphs`](font-document/font-glyphs.md) | <code>glyphs</code>: the characters the family is expected to draw. This build reads <code>sets</code> only. |
| [`font_licence`](font-document/font-licence.md) | <code>licence</code>: what the export lists for the family and whether it may ship it (doc .10). |
| [`font_raster_settings`](font-document/font-raster-settings.md) | <code>render.raster</code>: read when the mode is <code>RASTER</code> (a later version); validated and kept otherwise. |
| [`font_raster_sizes`](font-document/font-raster-sizes.md) | <code>render.raster.sizes</code>: &quot;<code>AUTO</code>&quot; (the sizes the project uses) or a list of positive pixel sizes at scale 1. |
| [`font_render_settings`](font-document/font-render-settings.md) | <code>render</code>: the mode and its settings. |
| [`font_sdf_settings`](font-document/font-sdf-settings.md) | <code>render.sdf</code>: read when the mode is <code>SDF</code> (a later version); validated and kept otherwise. |

## Enumerations

### `font_error` {#symbol-font-error}

```cpp
enum class font_error : u16 {
    NONE = 0,
    FONT_JSON_INVALID,          // the text is not JSON (or not UTF-8)
    FONT_FORMAT_INVALID,        // "format" is missing or is not "conjure.font"
    UNSUPPORTED_VERSION,        // "version" is newer than FONT_DOCUMENT_VERSION
    FONT_MEMBER_UNKNOWN,        // a member the schema does not define
    FONT_MEMBER_DUPLICATE,      // a member that appears twice in one object
    FONT_MEMBER_MISSING,        // a required member is absent ("version", "faces", "faces.regular")
    FONT_VALUE_INVALID,         // a member of the wrong JSON type, or a value outside its range or names
    FONT_PATH_INVALID,          // a file path that is empty, absolute, holds '..', '\' or a control character
    FONT_NOT_YET_SUPPORTED,     // a member a later version adds; the message names the member
    FONT_MODE_NOT_SUPPORTED,    // "render.mode" names a mode this build cannot render
    FONT_FACE_MISSING,          // the importer cannot read a face file the document names
    FONT_FACE_INVALID,          // a face file is not a font a rasteriser can read (the font check refuses it)
    FONT_LICENCE_INVALID,       // the licence file the document names is not UTF-8 text
    FONT_RASTERISER_MISMATCH,   // a rasteriser component of another build: its identity differs from the engine's
    COUNT
};
```

Failures of a font document, of the font importer that reads it and of the rasteriser&#x27;s installation (doc .2, 12.1.14, 12.1.15).

### `font_glyph_set` {#symbol-font-glyph-set}

```cpp
enum class font_glyph_set : u8 {
    BASIC_LATIN = 0,        // U+0020-007E
    LATIN_1,                // U+0020-007E and U+00A0-00FF
    LATIN_EXTENDED_A,       // U+0100-017F
    GREEK,                  // U+0370-03FF
    CYRILLIC,               // U+0400-04FF
    GENERAL_PUNCTUATION,    // U+2000-206F
    CURRENCY,               // U+20A0-20CF
    CJK_SYMBOLS,            // U+3000-303F
    HIRAGANA,               // U+3040-309F
    KATAKANA,               // U+30A0-30FF
    CJK_UNIFIED,            // U+4E00-9FFF
    HANGUL,                 // U+AC00-D7AF
    COUNT
};
```

The named blocks of <code>glyphs.sets</code> (doc .2).

### `font_hinting` {#symbol-font-hinting}

```cpp
enum class font_hinting : u8 {
    LIGHT = 0,
    NONE
};
```

Hinting of the coverage modes: <code>LIGHT</code> snaps outlines vertically only, so images agree with unhinted advances.

### `font_licence_type` {#symbol-font-licence-type}

```cpp
enum class font_licence_type : u8 {
    UNDECLARED = 0,
    OFL_1_1,                // "OFL-1.1"
    APACHE_2_0,             // "Apache-2.0"
    MIT,                    // "MIT"
    UBUNTU_FONT_1_0,        // "Ubuntu-font-1.0"
    CC0_1_0,                // "CC0-1.0"
    COMMERCIAL_EMBED,
    COMMERCIAL_BAKED,
    COMMERCIAL_DESKTOP,
    COUNT
};
```

The licence types a document declares (doc .10), by their SPDX identifiers where one exists. The engine does not interpret licences; the type selects what the export lists and whether it may ship the font.

### `font_render_mode` {#symbol-font-render-mode}

```cpp
enum class font_render_mode : u8 {
    DYNAMIC = 0,
    RASTER,
    SDF
};
```

How a family&#x27;s glyph images are made (doc .3). This build renders <code>DYNAMIC</code> only; <code>RASTER</code> and <code>SDF</code> are refused with <code>FONT_MODE_NOT_SUPPORTED</code> until a later version of Conjure adds them.

## Constants

| Name | Type | Value | Description |
|---|---|---|---|
| <a id="variable-DEFAULT_ATLAS_MAX_PAGES"></a><code>DEFAULT_ATLAS_MAX_PAGES</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">16</span></code> |  |
| <a id="variable-DEFAULT_ATLAS_PADDING_PX"></a><code>DEFAULT_ATLAS_PADDING_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> |  |
| <a id="variable-DEFAULT_ATLAS_PAGE_SIZE"></a><code>DEFAULT_ATLAS_PAGE_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1024</span></code> |  |
| <a id="variable-DEFAULT_SDF_BAKE_EM_PX"></a><code>DEFAULT_SDF_BAKE_EM_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">48</span></code> |  |
| <a id="variable-DEFAULT_SDF_SPREAD_PX"></a><code>DEFAULT_SDF_SPREAD_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">6</span></code> |  |
| <a id="variable-DEFAULT_SUBPIXEL_BELOW_PX"></a><code>DEFAULT_SUBPIXEL_BELOW_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">24</span></code> | The defaults of the optional settings (doc .2). |
| <a id="variable-FONT_DOCUMENT_EXTENSION"></a><code>FONT_DOCUMENT_EXTENSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">".font.json"</span></code> | The file name ending of a font document. |
| <a id="variable-FONT_DOCUMENT_FORMAT"></a><code>FONT_DOCUMENT_FORMAT</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> std::<wbr>string_<wbr>view</code> | <code class="signature"><span class="s">"conjure.font"</span></code> | The document&#x27;s &quot;format&quot; and the newest &quot;version&quot; this build reads. |
| <a id="variable-FONT_DOCUMENT_VERSION"></a><code>FONT_DOCUMENT_VERSION</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">1</span></code> |  |
| <a id="variable-MAX_ATLAS_PADDING_PX"></a><code>MAX_ATLAS_PADDING_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">8</span></code> |  |
| <a id="variable-MAX_ATLAS_PAGE_SIZE"></a><code>MAX_ATLAS_PAGE_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> |  |
| <a id="variable-MAX_SDF_BAKE_EM_PX"></a><code>MAX_SDF_BAKE_EM_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature">MAX_ATLAS_PAGE_SIZE</code> | The largest <code>SDF</code> bake em: a glyph baked at a larger em could not fit the largest atlas page. |
| <a id="variable-MAX_SDF_SPREAD_PX"></a><code>MAX_SDF_SPREAD_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">32</span></code> |  |
| <a id="variable-MAX_SUBPIXEL_BELOW_PX"></a><code>MAX_SUBPIXEL_BELOW_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">4096</span></code> | The ranges the schema allows for the numeric settings (doc .2; the spread is the range FreeType&#x27;s sdf module accepts). A larger subpixel threshold than <code>MAX_SUBPIXEL_BELOW_PX</code> is refused as a typo. |
| <a id="variable-MIN_ATLAS_PAGE_SIZE"></a><code>MIN_ATLAS_PAGE_SIZE</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">256</span></code> |  |
| <a id="variable-MIN_SDF_SPREAD_PX"></a><code>MIN_SDF_SPREAD_PX</code> | <code class="signature"><span class="k">inline</span> <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a></code> | <code class="signature"><span class="mi">2</span></code> |  |

## Macros

### `CONJURE_DECLARE_ERROR_CATEGORY` {#symbol-conjure-declare-error-category}

```cpp
CONJURE_DECLARE_ERROR_CATEGORY(conjure::text::font_error, "text.font", conjure::text::font_error_name)
```

## Functions

### Public

#### `display_name` {#function-display-name}

<div class="function-declaration" id="function-display-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view display_name(
    <a href="font-document.html#symbol-font-licence-type">font_licence_type</a> type) <span class="k">noexcept</span>;</code></pre></div>

<p>A licence type as the export&#x27;s notices show it (&quot;SIL Open Font License 1.1&quot;); &quot;&quot; outside the enumeration.</p>

#### `font_error_name` {#function-font-error-name}

<div class="function-declaration" id="function-font-error-name-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view font_error_name(
    <a href="font-document.html#symbol-font-error">font_error</a> code) <span class="k">noexcept</span>;</code></pre></div>

<p>The stable upper-case name of a code (&quot;<code>FONT_MODE_NOT_SUPPORTED</code>&quot;); &quot;&quot; for values outside the enumeration.</p>

#### `format_diagnostic` {#function-format-diagnostic}

<div class="function-declaration" id="function-format-diagnostic-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string format_diagnostic(
    <span class="k">const</span> <a href="font-document/font-diagnostic.html">font_diagnostic</a> &amp;diagnostic);</code></pre></div>

<p>The diagnostic as one line of text: &quot;&lt;file&gt;:&lt;line&gt;: &lt;pointer&gt;: &lt;message&gt;&quot; (the pointer is &quot;/&quot; for the document itself).</p>

#### `glyph_set_ranges` {#function-glyph-set-ranges}

<div class="function-declaration" id="function-glyph-set-ranges-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::span&lt;<span class="k">const</span> <a href="font-document/code-point-range.html">code_point_range</a>&gt; glyph_set_ranges(
    <a href="font-document.html#symbol-font-glyph-set">font_glyph_set</a> set) <span class="k">noexcept</span>;</code></pre></div>

<p>The code points of a glyph set, ascending and disjoint; empty outside the enumeration.</p>

#### `parse_font_document` {#function-parse-font-document}

<div class="function-declaration" id="function-parse-font-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="font-document/font-document.html">font_document</a>&gt; parse_font_document(
    std::string_view text,
    std::string_view file,
    std::vector&lt;<a href="font-document/font-diagnostic.html">font_diagnostic</a>&gt; &amp;outDiagnostics);</code></pre></div>

<p>Parses a font document. <code>file</code> names it in diagnostics. &quot;format&quot; and &quot;version&quot; are checked first: when either fails, that is the one failure reported (a newer version may hold members this build does not know). Otherwise every member is checked, so every failure of a well-formed JSON text is reported; text that is not JSON (or not UTF-8) gives one <code>FONT_JSON_INVALID</code>. The diagnostics are ordered by line (failures on one line in the order they were checked). On failure the error carries the first diagnostic&#x27;s code and every diagnostic, one <code><a href="#function-format-diagnostic-1">format_diagnostic</a>()</code> line each, and <code>outDiagnostics</code> receives them as records (it is cleared first, and left empty on success).</p>

<div class="function-declaration" id="function-parse-font-document-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="font-document/font-document.html">font_document</a>&gt; parse_font_document(
    std::string_view text,
    std::string_view file);</code></pre></div>

<p><code><a href="#function-parse-font-document-1">parse_font_document</a>()</code> without the diagnostic records.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="font-document.html#symbol-font-render-mode">font_render_mode</a> mode) <span class="k">noexcept</span>;</code></pre></div>

<p>The names the document uses: &quot;<code>DYNAMIC</code>&quot;, &quot;<code>LIGHT</code>&quot;, &quot;<code>LATIN_1</code>&quot;, &quot;OFL-1.1&quot;. &quot;&quot; for values outside an enumeration.</p>

<div class="function-declaration" id="function-to-string-2"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="font-document.html#symbol-font-hinting">font_hinting</a> hinting) <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-to-string-3"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="font-document.html#symbol-font-glyph-set">font_glyph_set</a> set) <span class="k">noexcept</span>;</code></pre></div>

<div class="function-declaration" id="function-to-string-4"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string_view to_string(
    <a href="font-document.html#symbol-font-licence-type">font_licence_type</a> type) <span class="k">noexcept</span>;</code></pre></div>

#### `write_font_document` {#function-write-font-document}

<div class="function-declaration" id="function-write-font-document-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string write_font_document(
    <span class="k">const</span> <a href="font-document/font-document.html">font_document</a> &amp;document);</code></pre></div>

<p>The canonical text of a document (see the header comment): the format and the current version, then the members it holds in the schema&#x27;s order. Parsing it gives the document back, and writing a parsed canonical text gives the same bytes.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
