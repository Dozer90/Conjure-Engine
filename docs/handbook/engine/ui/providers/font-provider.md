---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [providers.h](../providers.md)

# font_provider
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/providers.h` |
| Source File Path | `engine/src/ui/providers.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
class CONJURE_API font_provider
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">font_provider();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~font_provider();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `find_family` {#function-find-family}

<div class="function-declaration" id="function-find-family-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> <span class="k">const</span> <a href="../../text/text-layout/font-family.html">text::font_family</a> *find_family(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> family) <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>The family <code>family</code> names, or for the <code>null</code> id the project&#x27;s default family (<code>ui.default_font</code>); <code>nullptr</code> when none resolves, and the text then draws with the tofu family. A family still loading is the asset system&#x27;s fallback, the tofu family. The family must stay alive until the next step 4.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
