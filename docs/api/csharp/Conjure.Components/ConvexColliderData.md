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

<p>A convex collider: the convex hull of <code><a href="ConvexColliderData.html#field-mesh">Mesh</a></code>, a collision mesh asset, placed at <code><a href="ConvexColliderData.html#field-offset">Offset</a></code> and turned by <code><a href="ConvexColliderData.html#field-rotation">Rotation</a></code>; <code><a href="ConvexColliderData.html#field-convexradius">ConvexRadius</a></code> (metres) rounds the hull's corners. <code><a href="ConvexColliderData.html#field-istrigger">IsTrigger</a></code> makes it a trigger volume, which other bodies pass through. Clearing <code><a href="ConvexColliderData.html#field-mesh">Mesh</a></code> while the game runs takes the hull out of the body; a body left with no other collider is removed until one gives it a shape again.</p>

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
<tr id="field-oneway"><td><code class="signature"><a href="OneWayFace.html">OneWayFace</a> OneWay</code></td><td><p>The side that stops bodies. Triggers detect both ways regardless of this choice.</p></td></tr>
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

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<!-- doc-legacy-anchors:end -->
