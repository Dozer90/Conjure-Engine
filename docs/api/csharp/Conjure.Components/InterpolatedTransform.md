---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# InterpolatedTransform
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of <code>scene.interpolated_transform</code>: the poses of the two most recent fixed steps (80 bytes).</p>

## Syntax

```csharp
public struct InterpolatedTransform : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-current"><td><code class="signature"><a href="../Conjure/TransformData.html">TransformData</a> Current</code></td><td></td></tr>
<tr id="field-previous"><td><code class="signature"><a href="../Conjure/TransformData.html">TransformData</a> Previous</code></td><td></td></tr>
</tbody>
</table>
