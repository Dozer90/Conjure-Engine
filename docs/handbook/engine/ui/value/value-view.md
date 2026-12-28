---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [value.h](../value.md)

# value_view
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/value.h` |
| Source File Path | `engine/src/ui/value.cpp` |
| C++ guides | [UI](../guides/index.md), [Store and values](../guides/store-and-values.md) |

## Syntax

```cpp
class CONJURE_API value_view
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">constexpr</span> value_view() <span class="k">noexcept</span> = <span class="k">default</span>;</code></td><td></td></tr>
</tbody>
</table>



## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mBytes</code></td><td><code class="signature"><a href="../value.html#symbol-inline-value">inline_value</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKind</code></td><td><code class="signature"><a href="../value.html#symbol-value-kind">value_kind</a></code></td><td><code class="signature">value_kind::BOOL</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mText</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `as_anchor` {#function-as-anchor}

<div class="function-declaration" id="function-as-anchor-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="anchor-value.html">anchor_value</a> as_anchor() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>ANCHOR</code> value; asserts on another kind and returns no entity.</p>

#### `as_asset` {#function-as-asset}

<div class="function-declaration" id="function-as-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> as_asset() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>ASSET</code> value; asserts on another kind and returns the <code>null</code> id.</p>

#### `as_bool` {#function-as-bool}

<div class="function-declaration" id="function-as-bool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> as_bool() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>BOOL</code> value; asserts on another kind and returns <code>false</code>.</p>

#### `as_colour` {#function-as-colour}

<div class="function-declaration" id="function-as-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> as_colour() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>COLOUR</code> value; asserts on another kind and returns transparent black.</p>

#### `as_datetime` {#function-as-datetime}

<div class="function-declaration" id="function-as-datetime-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i64">i64</a> as_datetime() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>DATETIME</code> value&#x27;s milliseconds since 1970-01-01T00:00:00Z; asserts on another kind and returns 0.</p>

#### `as_duration` {#function-as-duration}

<div class="function-declaration" id="function-as-duration-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i64">i64</a> as_duration() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>DURATION</code> value&#x27;s milliseconds; asserts on another kind and returns 0.</p>

#### `as_enum` {#function-as-enum}

<div class="function-declaration" id="function-as-enum-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u32">u32</a> as_enum() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>ENUM</code> value&#x27;s place among the names of its enum; asserts on another kind and returns 0.</p>

#### `as_float` {#function-as-float}

<div class="function-declaration" id="function-as-float-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> as_float() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>FLOAT</code> value, bit for bit; asserts on another kind and returns 0.</p>

#### `as_id` {#function-as-id}

<div class="function-declaration" id="function-as-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-u64">u64</a> as_id() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>ID</code> value; asserts on another kind and returns 0.</p>

#### `as_int` {#function-as-int}

<div class="function-declaration" id="function-as-int-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i32">i32</a> as_int() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>INT</code> value; asserts on another kind and returns 0.</p>

#### `as_string` {#function-as-string}

<div class="function-declaration" id="function-as-string-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view as_string() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>STRING</code> value&#x27;s bytes; asserts on another kind and returns the empty string.</p>

#### `bytes` {#function-bytes}

<div class="function-declaration" id="function-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view bytes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The bytes a value views: a <code>STRING</code>&#x27;s text, or what <code>value_data.h</code> reads. Empty for an inline kind.</p>

#### `inline_bytes` {#function-inline-bytes}

<div class="function-declaration" id="function-inline-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="../value.html#symbol-inline-value">inline_value</a> &amp;inline_bytes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The storage of an inline kind&#x27;s value; all 0 for a kind that views bytes.</p>

#### `kind` {#function-kind}

<div class="function-declaration" id="function-kind-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value.html#symbol-value-kind">value_kind</a> kind() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The kind of the value.</p>

#### `of_anchor` {#function-of-anchor}

<div class="function-declaration" id="function-of-anchor-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_anchor(
    <span class="k">const</span> <a href="anchor-value.html">anchor_value</a> &amp;value) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>ANCHOR</code> value.</p>

#### `of_asset` {#function-of-asset}

<div class="function-declaration" id="function-of-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_asset(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>ASSET</code> value; the <code>null</code> id is &quot;no asset&quot;.</p>

#### `of_bool` {#function-of-bool}

<div class="function-declaration" id="function-of-bool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_bool(
    <span class="k">bool</span> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>BOOL</code> value.</p>

#### `of_bytes` {#function-of-bytes}

<div class="function-declaration" id="function-of-bytes-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_bytes(
    <a href="../value.html#symbol-value-kind">value_kind</a> kind,
    std::string_view encoded) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>LOCALISED_TEXT</code>, <code>RECORD</code> or <code>LIST</code> value viewing <code>encoded</code> (<code>value_data.h</code>), which must outlive the view; a <code>STRING</code> views its text. Another kind asserts and gives its zero value.</p>

#### `of_colour` {#function-of-colour}

<div class="function-declaration" id="function-of-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_colour(
    <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>COLOUR</code> value: linear r, g, b, a.</p>

#### `of_datetime` {#function-of-datetime}

<div class="function-declaration" id="function-of-datetime-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_datetime(
    <a href="../../core/types.html#symbol-i64">i64</a> milliseconds) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>DATETIME</code> value: milliseconds since 1970-01-01T00:00:00Z.</p>

#### `of_duration` {#function-of-duration}

<div class="function-declaration" id="function-of-duration-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_duration(
    <a href="../../core/types.html#symbol-i64">i64</a> milliseconds) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>DURATION</code> value: milliseconds, negative for a time the other way.</p>

#### `of_enum` {#function-of-enum}

<div class="function-declaration" id="function-of-enum-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_enum(
    <a href="../../core/types.html#symbol-u32">u32</a> place) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>ENUM</code> value: its place among the names of its enum.</p>

#### `of_float` {#function-of-float}

<div class="function-declaration" id="function-of-float-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_float(
    <a href="../../core/types.html#symbol-f32">f32</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>FLOAT</code> value, kept bit for bit (NaN payloads and -0 included; equality canonicalises them).</p>

#### `of_id` {#function-of-id}

<div class="function-declaration" id="function-of-id-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_id(
    <a href="../../core/types.html#symbol-u64">u64</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>ID</code> value.</p>

#### `of_inline` {#function-of-inline}

<div class="function-declaration" id="function-of-inline-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_inline(
    <a href="../value.html#symbol-value-kind">value_kind</a> kind,
    <span class="k">const</span> <a href="../value.html#symbol-inline-value">inline_value</a> &amp;bytes) <span class="k">noexcept</span>;</code></pre></div>

<p>A value of an inline kind from its storage. A kind that views bytes asserts and gives its zero value.</p>

#### `of_int` {#function-of-int}

<div class="function-declaration" id="function-of-int-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_int(
    <a href="../../core/types.html#symbol-i32">i32</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>INT</code> value.</p>

#### `of_string` {#function-of-string}

<div class="function-declaration" id="function-of-string-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_string(
    std::string_view utf8) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>STRING</code> value viewing <code>utf8</code>, which must outlive the view.</p>

#### `zero_of` {#function-zero-of}

<div class="function-declaration" id="function-zero-of-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> zero_of(
    <a href="../value.html#symbol-value-kind">value_kind</a> kind) <span class="k">noexcept</span>;</code></pre></div>

<p>The kind&#x27;s zero value: <code>false</code>, 0, 0.0, an enum&#x27;s first value, transparent black, the empty string or text, no asset, 1970-01-01T00:00:00Z, no entity, a list with no rows, and a record with no fields.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
