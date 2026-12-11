---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ConvexColliderData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of <code>physics.convex_collider</code> (64 bytes).</p>

## Syntax

```csharp
public struct ConvexColliderData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-convexradius"><td><code class="signature"><span class="k">float</span> ConvexRadius</code></td><td></td></tr>
<tr id="field-istrigger"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsTrigger</code></td><td></td></tr>
<tr id="field-mesh"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/CollisionMeshAsset.html">CollisionMeshAsset</a>&gt; Mesh</code></td><td></td></tr>
<tr id="field-offset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Offset</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-pad3"><td><code class="signature"><span class="k">uint</span> Pad3</code></td><td></td></tr>
<tr id="field-rotation"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> Rotation</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="ConvexColliderData.html">ConvexColliderData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
