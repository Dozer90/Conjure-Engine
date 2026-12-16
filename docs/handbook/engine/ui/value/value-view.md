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
<tr><td>private</td><td><code class="signature">mBytes</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>std::<wbr>byte,<wbr> <span class="mi">16</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKind</code></td><td><code class="signature"><a href="../value.html#symbol-value-kind">value_kind</a></code></td><td><code class="signature">value_kind::BOOL</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mText</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `as_asset` {#function-as-asset}

<div class="function-declaration" id="function-as-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> as_asset() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>ASSET</code> value; asserts on another kind and returns the <code>null</code> id.</p>

#### `as_bool` {#function-as-bool}

<div class="function-declaration" id="function-as-bool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> as_bool() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>BOOL</code> value; asserts on another kind and returns <code>false</code>.</p>

#### `as_colour` {#function-as-colour}

<div class="function-declaration" id="function-as-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> as_colour() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>COLOUR</code> value; asserts on another kind and returns transparent black.</p>

#### `as_float` {#function-as-float}

<div class="function-declaration" id="function-as-float-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-f32">f32</a> as_float() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>FLOAT</code> value, bit for bit; asserts on another kind and returns 0.</p>

#### `as_int` {#function-as-int}

<div class="function-declaration" id="function-as-int-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../core/types.html#symbol-i32">i32</a> as_int() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>INT</code> value; asserts on another kind and returns 0.</p>

#### `as_string` {#function-as-string}

<div class="function-declaration" id="function-as-string-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view as_string() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The <code>STRING</code> value&#x27;s bytes; asserts on another kind and returns the empty string.</p>

#### `kind` {#function-kind}

<div class="function-declaration" id="function-kind-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../value.html#symbol-value-kind">value_kind</a> kind() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The kind of the value.</p>

#### `of_asset` {#function-of-asset}

<div class="function-declaration" id="function-of-asset-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_asset(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>An <code>ASSET</code> value; the <code>null</code> id is &quot;no asset&quot;.</p>

#### `of_bool` {#function-of-bool}

<div class="function-declaration" id="function-of-bool-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_bool(
    <span class="k">bool</span> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>BOOL</code> value.</p>

#### `of_colour` {#function-of-colour}

<div class="function-declaration" id="function-of-colour-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_colour(
    <a href="../../core/math/glm-types.html#symbol-vec4">math::vec4</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>COLOUR</code> value: linear r, g, b, a.</p>

#### `of_float` {#function-of-float}

<div class="function-declaration" id="function-of-float-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">static</span> <a href="value-view.html">value_view</a> of_float(
    <a href="../../core/types.html#symbol-f32">f32</a> value) <span class="k">noexcept</span>;</code></pre></div>

<p>A <code>FLOAT</code> value, kept bit for bit (NaN payloads and -0 included; equality canonicalises them).</p>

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

<p>The kind&#x27;s zero value: <code>false</code>, 0, 0.0, transparent black, the empty string, no asset. Kinds the store does not hold give <code>BOOL</code> <code>false</code>.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
