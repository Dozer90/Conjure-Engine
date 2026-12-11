---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# PhysicsMaterialData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Surface properties for the entity's colliders: Friction and <code><a href="PhysicsMaterialData.html#field-restitution">Restitution</a></code> (bounciness). Two touching bodies combine them as sqrt(f1 * f2) for friction and max(r1, r2) for restitution.</p>

## Syntax

```csharp
public struct PhysicsMaterialData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-friction"><td><code class="signature"><span class="k">float</span> Friction</code></td><td></td></tr>
<tr id="field-restitution"><td><code class="signature"><span class="k">float</span> Restitution</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="PhysicsMaterialData.html">PhysicsMaterialData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
