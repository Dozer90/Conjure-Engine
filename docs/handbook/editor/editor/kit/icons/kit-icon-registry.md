---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [icons.h](../icons.md)

# kit::icon_registry
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/icons.h` |
| Source File Path | `engine/src/editor/kit/icons.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API icon_registry
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">icon_registry();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~icon_registry();</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCache</code></td><td><code class="signature">std::<wbr>unique_<wbr>ptr&lt;<wbr><a href="../icons.html">icon_<wbr>mesh_<wbr>cache</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mIcons</code></td><td><code class="signature">std::vector&lt;<a href="kit-icon-registry-entry.html">entry</a>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">m<wbr>Warned<wbr>Missing</code></td><td><code class="signature">std::vector&lt;std::string&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `add` {#function-add}

<div class="function-declaration" id="function-add-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/result/result.html">core::result</a>&lt;<span class="k">void</span>&gt; add(
    std::string_view name,
    std::string_view svg);</code></pre></div>

<p>Parses and registers an icon. Fails with <code>INVALID_ARGUMENT</code> for an empty name or a file with problems (the message lists them) and with <code>ALREADY_EXISTS</code> when the name is taken.</p>

#### `cached_meshes` {#function-cached-meshes}

<div class="function-declaration" id="function-cached-meshes-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> cached_meshes() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many (icon, pixel size) meshes are cached.</p>

#### `contains` {#function-contains}

<div class="function-declaration" id="function-contains-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> contains(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when an icon of that name is registered.</p>

#### `draw` {#function-draw}

<div class="function-declaration" id="function-draw-1"><pre><code><a href="../../../../engine/core/types.html#symbol-u32">u32</a> draw(
    <a href="../icons.html">ImDrawList</a> &amp;drawList,
    std::string_view name,
    <span class="k">const</span> <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> &amp;position,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> pixelSize,
    <span class="k">const</span> <a href="../../theme/theme-colour.html">theme_colour</a> &amp;colour,
    <span class="k">const</span> <a href="../tokens/kit-token-set.html">token_set</a> &amp;tokens,
    <a href="../icons.html#symbol-kit-icon-tint">icon_tint</a> tint = icon_tint::OWN);</code></pre></div>

<p>Draws an icon into a draw list as a square of <code>pixelSize</code> pixels with its top-left corner at <code>position</code> (rounded to whole pixels): currentColor paints become <code>colour</code>, <code>var(--name)</code> paints the token&#x27;s colour in <code>tokens</code> and literals their own, unless <code>tint</code> is <code>CALLER</code>, which gives every paint <code>colour</code>. The mesh for that pixel size is flattened at <code>ICON_FLATTEN_TOLERANCE</code> on first use and cached until the draw list&#x27;s atlas changes or <code><a href="#function-drop-meshes-1">drop_meshes</a>()</code>. A name with no icon draws a crossed box in the error token and logs one <code>WARN</code> per name; so does an icon beyond <code>ICON_MAX_MESH_POINTS</code> or <code>ICON_MAX_MESH_VERTICES</code> at that size, or whose holes take more than the capped work of the header comment or cannot be cut into triangles (one <code>WARN</code> each time its mesh is built). A size that is not positive or above <code>ICON_MAX_PIXEL_SIZE</code> draws nothing. Returns the vertices written. Inside an ImGui frame.</p>

#### `drop_meshes` {#function-drop-meshes}

<div class="function-declaration" id="function-drop-meshes-1"><pre><code><span class="k">void</span> drop_meshes() <span class="k">noexcept</span>;</code></pre></div>

<p>Forgets every cached mesh (<code><a href="../kit-context/kit-kit-context.html">kit_context</a></code> calls it when the scale changes).</p>

#### `find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-icon-definition.html">icon_definition</a> *find(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The parsed icon of that name; <code>nullptr</code> when none.</p>

#### `missing_warnings` {#function-missing-warnings}

<div class="function-declaration" id="function-missing-warnings-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> missing_warnings() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many missing names have been warned about.</p>

#### `register_builtins` {#function-register-builtins}

<div class="function-declaration" id="function-register-builtins-1"><pre><code><a href="../../../../engine/core/types.html#symbol-usize">usize</a> register_builtins();</code></pre></div>

<p>Registers every built-in icon. A built-in that does not parse is a defect of the build (the kit tests parse every one): it is logged as an ERROR and left out. Returns how many were registered.</p>

#### `remove` {#function-remove}

<div class="function-declaration" id="function-remove-1"><pre><code><span class="k">bool</span> remove(
    std::string_view name);</code></pre></div>

<p>Unregisters an icon and drops its meshes; <code>false</code> when there is none of that name.</p>

#### `size` {#function-size}

<div class="function-declaration" id="function-size-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-usize">usize</a> size() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>How many icons are registered.</p>

### Private

#### `find_entry` {#function-find-entry}

<div class="function-declaration" id="function-find-entry-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">const</span> <a href="kit-icon-registry-entry.html">entry</a> *find_entry(
    std::string_view name) <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
