---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::screen
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API screen final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> screen(
    std::string_view name,
    <span class="k">const</span> <a href="kit-screen-props.html">screen_props</a> &amp;props = {});</code></td><td>Opens the screen&#x27;s window named <code>name</code> (an ImGui window name such as &quot;Start###<code>conjure_start_screen</code>&quot;). Asserts when it is empty or longer than <code>MAX_BAR_NAME</code> (a build without asserts names an empty one &quot;##<code>kit_screen</code>&quot; and cuts a long one), and without a current kit context (whose tokens size the column). Inside an ImGui frame.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~screen();</code></td><td>Closes the window (whether or not it was visible).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mColumnWidth</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHeight</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.0</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mName</code></td><td><code class="signature">std::<wbr>array&lt;<wbr><span class="k">char</span>,<wbr> MAX_<wbr>BAR_<wbr>NAME + <span class="mi">1</span>&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mVisible</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `column_width` {#function-column-width}

<div class="function-declaration" id="function-column-width-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> column_width() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The column&#x27;s width in pixels, the same with and without the scrollbar, which stands in the margin. <code>available_width()</code> gives way to it, so what is centred or right-aligned by that moves when it shows.</p>

#### `height` {#function-height}

<div class="function-declaration" id="function-height-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/types.html#symbol-f32">f32</a> height() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The work area&#x27;s height in pixels: what is taller scrolls.</p>

#### `name` {#function-name}

<div class="function-declaration" id="function-name-1"><pre><code>[[<span class="na">nodiscard</span>]] std::string_view name() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The window&#x27;s name as ImGui knows it.</p>

#### `visible` {#function-visible}

<div class="function-declaration" id="function-visible-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> visible() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>False when ImGui skips the window&#x27;s contents this frame: draw nothing then.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
