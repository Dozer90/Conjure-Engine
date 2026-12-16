---
kind: class
---

[Engine](../../../engine.md) → [Ui](../../ui.md) → [providers.h](../providers.md)

# image_metrics_provider
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::ui` |
| Include File Path | `engine/include/conjure/ui/providers.h` |
| Source File Path | `engine/src/ui/providers.cpp` |
| C++ guides | [UI](../guides/index.md), [Running the game UI](../guides/running-game-ui.md) |

## Syntax

```cpp
class CONJURE_API image_metrics_provider
```



## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">image_metrics_provider();</code></td><td></td></tr>
</tbody>
</table>

<div class="admonition important" role="note"><p class="admonition-title">Important</p><p>Copy constructor and assignment has been deleted.</p></div>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">virtual</span> ~image_metrics_provider();</code></td><td></td></tr>
</tbody>
</table>



## Functions

### Public

#### `find_image` {#function-find-image}

<div class="function-declaration" id="function-find-image-1"><pre><code>[[<span class="na">nodiscard</span>]] <span class="k">virtual</span> std::optional&lt;<a href="image-metrics.html">image_metrics</a>&gt; find_image(
    <a href="../../assets/asset-types.html#symbol-asset-id">assets::asset_id</a> image) <span class="k">const</span> <span class="k">noexcept</span> = <span class="mi">0</span>;</code></pre></div>

<p>The image&#x27;s metrics, or nothing while it is not loaded or is not an image: layout then sizes a <code>FIT</code> image at zero and draws it white until it is ready (13.2).</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
