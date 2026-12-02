---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::banner
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API banner final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">banner(
    std::string_view key,
    <span class="k">const</span> <a href="kit-banner-props.html">banner_props</a> &amp;props = {});</code></td><td>Starts a banner keyed <code>key</code> (copied; a longer one asserts and is cut at <code>MAX_OVERLAY_KEY</code> bytes).</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~banner();</code></td><td>Arranges and paints the banner and its spans (line breaks are ignored: a banner is one line).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKey</code></td><td><code class="signature">std::<wbr>array&lt;<wbr><span class="k">char</span>,<wbr> MAX_<wbr>OVERLAY_<wbr>KEY&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKeyLength</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mProps</code></td><td><code class="signature"><a href="kit-banner-props.html">banner_props</a></code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSpans</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>overlay_<wbr>span,<wbr> MAX_<wbr>OVERLAY_<wbr>SPANS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `span` {#function-span}

<div class="function-declaration" id="function-span-1"><pre><code><span class="k">void</span> span(
    <span class="k">const</span> <a href="kit-overlay-span.html">overlay_span</a> &amp;span);</code></pre></div>

<p>Adds a span. Asserts past <code>MAX_OVERLAY_SPANS</code>; in a build without asserts the span is dropped.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
