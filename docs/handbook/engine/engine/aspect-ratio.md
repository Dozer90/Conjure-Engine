---
kind: header
---

[Engine](../../engine.md) → [Engine](../engine.md)

# aspect_ratio.h
<!-- doc-template:header -->

|---|---|
| File Path | `engine/include/conjure/engine/aspect_ratio.h` |
| C++ guides | N/A |

<p>A picture&#x27;s width to its height, 16:9 as {16, 9}. The default, {0, 0}, fills whatever shows the picture.</p>

## Structs

| File | Description |
|---|---|
| [`aspect_ratio`](aspect-ratio/aspect-ratio.md) | A picture&#x27;s width to its height, 16:9 as {16, 9}. The default, {0, 0}, fills whatever shows the picture. |

## Functions

### Public

#### `framed_picture` {#function-framed-picture}

<div class="function-declaration" id="function-framed-picture-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/math/rect/urect.html">math::urect</a> framed_picture(
    <a href="../core/math/glm-types.html#symbol-uvec2">math::uvec2</a> surface,
    <span class="k">const</span> <a href="aspect-ratio/aspect-ratio.html">aspect_ratio</a> &amp;ratio) <span class="k">noexcept</span>;</code></pre></div>

<p>Where the picture goes in a surface of <code>surface</code> pixels: the largest rectangle of the ratio&#x27;s shape, centred, in whole pixels. Its shorter fit is rounded to the nearest pixel, at least 1; a spare pixel goes to the bar on the right or below. The whole surface for a ratio that fills and where no more than one pixel would be left over; an empty rectangle for a surface without area.</p>

#### `parse_aspect_ratio` {#function-parse-aspect-ratio}

<div class="function-declaration" id="function-parse-aspect-ratio-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> <a href="../core/result/result.html">core::result</a>&lt;<a href="aspect-ratio/aspect-ratio.html">aspect_ratio</a>&gt; parse_aspect_ratio(
    std::string_view text);</code></pre></div>

<p>Reads what <code>to_string</code> writes: &quot;fill&quot;, or two whole numbers from 1 to <code>aspect_ratio::MAX_SIDE</code> with a colon between them and nothing else. The numbers are kept as given (32:18 stays 32:18). Anything else is <code>INVALID_ARGUMENT</code>.</p>

#### `to_string` {#function-to-string}

<div class="function-declaration" id="function-to-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="na">CONJURE_API</span> std::string to_string(
    <span class="k">const</span> <a href="aspect-ratio/aspect-ratio.html">aspect_ratio</a> &amp;ratio);</code></pre></div>

<p>&quot;fill&quot;, or the two numbers with a colon between them: &quot;16:9&quot;.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

<!-- doc-content:threading:start -->

<!-- doc-content:threading:end -->

<!-- doc-content:extensions:start -->

<!-- doc-content:extensions:end -->

<!-- doc-content:tests:start -->

<!-- doc-content:tests:end -->
