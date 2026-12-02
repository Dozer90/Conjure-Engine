---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [containers.h](../containers.md)

# kit::property_group
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/containers.h` |
| Source File Path | `engine/src/editor/kit/containers.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API property_group final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">property_group(
    <a href="kit-property-section.html">property_section</a> &amp;section,
    std::string_view key,
    <span class="k">const</span> <a href="kit-property-group-props.html">property_group_props</a> &amp;props);</code></td><td>Submits the group&#x27;s row on the section&#x27;s next line (the section must be open).</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~property_group();</code></td><td>Ends the group: what follows is one depth out again.</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mPinPressed</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mSection</code></td><td><code class="signature"><a href="kit-property-section.html">property_section</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True while the group is open: submit its rows then.</p>

#### `pin_pressed` {#function-pin-pressed}

<div class="function-declaration" id="function-pin-pressed-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> pin_pressed() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True in the frame the group&#x27;s pin was pressed (never while covered).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
