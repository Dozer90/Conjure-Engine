---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [popups.h](../popups.md)

# kit::menu
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/popups.h` |
| Source File Path | `engine/src/editor/kit/popups.cpp` |
| C++ guides | [The editor](../../guides/index.md), [The widget kit](../../guides/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API menu final
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">menu(
    std::string_view key,
    <span class="k">const</span> <a href="kit-menu-props.html">menu_props</a> &amp;props);</code></td><td>Submits the title (or row) and, when the menu is open, begins its popup: submit its items then.</td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Additional constructor overloads have been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~menu();</code></td><td>Ends the popup when it was begun (Left on a submenu without a target closes it, as ImGui&#x27;s EndMenu).</td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mChosen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mHost</code></td><td><code class="signature"><a href="../widget/kit-layout-host.html">layout_host</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mKit</code></td><td><code class="signature"><a href="../kit-context/kit-kit-context.html">kit_context</a> *</code></td><td><code class="signature">nullptr</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mOpen</code></td><td><code class="signature"><span class="k">bool</span></code></td><td><code class="signature">false</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `chosen` {#function-chosen}

<div class="function-declaration" id="function-chosen-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> chosen() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True on a split submenu when the name was clicked or activated with Enter. Right opens the actions.</p>

#### `open` {#function-open}

<div class="function-declaration" id="function-open-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">bool</span> open() <span class="k">const</span> <span class="k">noexcept</span>;</code></pre></div>

<p>True when the menu&#x27;s popup is open and begun this frame.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
