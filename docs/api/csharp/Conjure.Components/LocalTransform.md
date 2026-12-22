---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# LocalTransform
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>An entity's transform relative to its parent: position, rotation (x, y, z, w) and scale. Start with <code><a href="LocalTransform.html#property-identity">LocalTransform.Identity</a></code>. The default struct has a zero rotation. AddComponent, SetComponent and Spawn require finite fields and a rotation longer than 1e-6. Direct writes through a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> span bypass these checks.</p>

## Syntax

```csharp
public struct LocalTransform : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-position"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Position</code></td><td></td></tr>
<tr id="field-rotation"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> Rotation</code></td><td></td></tr>
<tr id="field-scale"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Scale</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-identity"><td><code class="signature"><span class="k">static</span> <a href="LocalTransform.html">LocalTransform</a> Identity { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
