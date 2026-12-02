---
kind: class
---

[Editor](../../../../editor.md) → [Widget Kit](../../../widget-kit.md) → [paint.h](../paint.md)

# kit::fixed_text_metrics
<!-- doc-template:type -->

|---|---|
| Type | Class |
| Namespace | `conjure::editor::kit` |
| Include File Path | `engine/include/conjure/editor/kit/paint.h` |
| Source File Path | `engine/src/editor/kit/paint.cpp` |
| API ↗ | [The editor](../../../../../api/editor/index.md), [The widget kit](../../../../../api/editor/widget-kit.md) |

## Syntax

```cpp
class CONJURE_API fixed_text_metrics final : public text_metrics
```

## Inheritance Hierarchy


[`kit::text_metrics`](kit-text-metrics.md) → `kit::fixed_text_metrics`

## Constructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature"><span class="k">explicit</span> fixed_text_metrics(
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> emAdvance = <span class="mi">0.6</span>f,
    <a href="../../../../engine/core/types.html#symbol-f32">f32</a> scale = <span class="mi">1.0</span>f) <span class="k">noexcept</span>;</code></td><td>Metrics of <code>emAdvance</code> ems per character, all times <code>scale</code>.</td></tr>
</tbody>
</table>

## Destructors

<table class="member-table">
<thead><tr><th>Access</th><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr><td>public</td><td><code class="signature">~fixed_text_metrics() <span class="k">override</span>;</code></td><td></td></tr>
</tbody>
</table>

## Variables

<table class="variable-table">
<thead><tr><th>Access</th><th>Name</th><th>Type</th><th>Default</th><th>Description</th></tr></thead>
<tbody>
<tr><td>private</td><td><code class="signature">mEmAdvance</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">0.6</span>f</code></td><td></td></tr>
<tr><td>private</td><td><code class="signature">mScale</code></td><td><code class="signature"><a href="../../../../engine/core/types.html#symbol-f32">f32</a></code></td><td><code class="signature"><span class="mi">1.0</span>f</code></td><td></td></tr>
</tbody>
</table>

## Functions

### Public

#### `measure` {#function-measure}

<div class="function-declaration" id="function-measure-1"><pre><code>[[<span class="na">nodiscard</span>]] <a href="../../../../engine/core/math/glm-types.html#symbol-vec2">math::vec2</a> measure(
    <a href="../tokens.html#symbol-kit-type-role">type_role</a> role,
    std::string_view text) <span class="k">const</span> <span class="k">override</span>;</code></pre></div>

<p>The text&#x27;s code points times the role&#x27;s size times <code>emAdvance</code>, by the role&#x27;s line height, all times scale.</p>

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
