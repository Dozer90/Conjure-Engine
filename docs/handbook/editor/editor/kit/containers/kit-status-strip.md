---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::status_strip
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API status_strip final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> status_strip(
    std::string_view key);</code></td><td>Opens a status strip named <code>key</code> in the frame record.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~status_strip();</code></td><td>Arranges and paints the strip and its segments (<code>widget_kind::CONTAINER</code> with one <code>LABEL</code> per segment).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mCount</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-usize">usize</a></code></td><td><code class="signature"><span class="mi">0</span></code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKey</code></td><td><code class="signature">std::string_view</code></td><td><code class="signature">{}</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSegments</code></td><td><code class="signature">std::<wbr>array&lt;<wbr>status_<wbr>segment,<wbr> MAX_<wbr>STATUS_<wbr>SEGMENTS&gt;</code></td><td><code class="signature">{}</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `segment` {#function-segment}

<div class="function-declaration" id="function-segment-1"><pre><code><span class="k">void</span> segment(
    <span class="k">const</span> <a href="kit-status-segment.html">status_segment</a> &amp;segment);</code></pre></div>

<p>Adds a segment. Asserts past <code>MAX_STATUS_SEGMENTS</code>; in a build without asserts the segment is dropped.</p>

#### `segments` {#function-segments}

<div class="function-declaration" id="function-segments-1"><pre><code>[[<span class="na">nodiscard</span>]] std::span&lt;<span class="k">const</span> <a href="kit-status-segment.html">status_segment</a>&gt; segments() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>The segments added so far, in the order they were added (at most <code>MAX_STATUS_SEGMENTS</code>). Their texts and icons are views the caller keeps alive until the strip closes.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
