---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# EntityGuid
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>The entity's editor identity: an id saved with the scene, so it stays the same from one load to the next, unlike the <code><a href="../Conjure/Entity.html">Entity</a></code> id. <code><a href="../Conjure/Entity.html#property-guid">Entity.Guid</a></code> reads it.</p>

## Syntax

```csharp
public struct EntityGuid : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-value"><td><code class="signature"><a href="../Conjure/AssetId.html">AssetId</a> Value</code></td><td></td></tr>
</tbody>
</table>
