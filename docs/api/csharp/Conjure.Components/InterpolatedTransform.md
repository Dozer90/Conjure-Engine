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

<p>The world poses of the two most recent fixed steps, <code><a href="InterpolatedTransform.html#field-previous">Previous</a></code> and <code><a href="InterpolatedTransform.html#field-current">Current</a></code>, on an entity physics moves. Physics adds, writes and removes it, and the engine draws the entity between the two poses so its motion looks smooth.</p>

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
