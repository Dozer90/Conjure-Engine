---
kind: header
---

[Engine](../../engine.md) → [Text](../text.md)

# byte_reader.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/text/byte_reader.h` |
| API ↗ | [Text](../../../api/text/index.md) |

<p>Big-endian reads from font data (moved from the editor kit&#x27;s text code). OpenType stores every number big-endian, and every offset in a font file is data a damaged or hostile file controls, so a read that would leave the bytes gives 0 instead of reading past them; <code>in_range()</code> tells a caller that must know whether a structure fits. Header-only; the OpenType reader, the font check and the kit&#x27;s GSUB reader share it.</p>

## Functions

### Public

#### `in_range` {#function-in-range}

<div class="function-declaration" id="function-in-range-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <span class="k">bool</span> in_range(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    <a href="../core/types.html#symbol-u64">u64</a> offset,
    <a href="../core/types.html#symbol-u64">u64</a> count) <span class="k">noexcept</span>;</code></pre></div>

<p>True when <code>count</code> bytes from <code>offset</code> lie inside the data (without overflowing).</p>

#### `opentype_tag` {#function-opentype-tag}

<div class="function-declaration" id="function-opentype-tag-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">constexpr</span> <a href="../core/types.html#symbol-u32">u32</a> opentype_tag(
    std::string_view name) <span class="k">noexcept</span>;</code></pre></div>

<p>A four-character OpenType tag (&quot;GSUB&quot;, &quot;calt&quot;, &quot;DFLT&quot;) as the <code><a href="../core/types.html#symbol-u32">u32</a></code> the font stores.</p>

#### `read_i16` {#function-read-i16}

<div class="function-declaration" id="function-read-i16-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/types.html#symbol-i16">i16</a> read_i16(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    <a href="../core/types.html#symbol-u64">u64</a> offset) <span class="k">noexcept</span>;</code></pre></div>

<p>The big-endian <code><a href="../core/types.html#symbol-i16">i16</a></code> at <code>offset</code>, 0 when it does not lie inside the data.</p>

#### `read_u16` {#function-read-u16}

<div class="function-declaration" id="function-read-u16-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/types.html#symbol-u16">u16</a> read_u16(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    <a href="../core/types.html#symbol-u64">u64</a> offset) <span class="k">noexcept</span>;</code></pre></div>

<p>The big-endian <code><a href="../core/types.html#symbol-u16">u16</a></code> at <code>offset</code>, 0 when it does not lie inside the data.</p>

#### `read_u32` {#function-read-u32}

<div class="function-declaration" id="function-read-u32-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/types.html#symbol-u32">u32</a> read_u32(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    <a href="../core/types.html#symbol-u64">u64</a> offset) <span class="k">noexcept</span>;</code></pre></div>

<p>The big-endian <code><a href="../core/types.html#symbol-u32">u32</a></code> at <code>offset</code>, 0 when it does not lie inside the data.</p>

#### `read_u8` {#function-read-u8}

<div class="function-declaration" id="function-read-u8-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">inline</span> <a href="../core/types.html#symbol-u8">u8</a> read_u8(
    std::span&lt;<span class="k">const</span> std::byte&gt; data,
    <a href="../core/types.html#symbol-u64">u64</a> offset) <span class="k">noexcept</span>;</code></pre></div>

<p>The <code><a href="../core/types.html#symbol-byte">byte</a></code> at <code>offset</code>, 0 outside the data.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
