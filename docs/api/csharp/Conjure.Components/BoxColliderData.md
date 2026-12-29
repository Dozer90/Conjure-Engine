---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# BoxColliderData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A box collider: <code><a href="BoxColliderData.html#field-halfextents">HalfExtents</a></code> are its half-sizes in metres, placed at <code><a href="BoxColliderData.html#field-offset">Offset</a></code> and turned by <code><a href="BoxColliderData.html#field-rotation">Rotation</a></code> in the entity's space. <code><a href="BoxColliderData.html#field-istrigger">IsTrigger</a></code> makes it a trigger volume, which other bodies pass through.</p>

## Syntax

```csharp
public struct BoxColliderData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-halfextents"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> HalfExtents</code></td><td><p>Half the size of the box along each axis, in metres before the object's scale applies.</p></td></tr>
<tr id="field-istrigger"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsTrigger</code></td><td><p>Let other bodies pass through the box and report overlaps to scripts. For a separate trigger on a solid object, put this box on a child.</p></td></tr>
<tr id="field-offset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Offset</code></td><td><p>Where the centre of the box sits relative to the object, in metres before scaling.</p></td></tr>
<tr id="field-oneway"><td><code class="signature"><a href="OneWayFace.html">OneWayFace</a> OneWay</code></td><td><p>The side that stops bodies. Triggers detect both ways regardless of this choice.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-rotation"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> Rotation</code></td><td><p>How the box is turned relative to the object.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="BoxColliderData.html">BoxColliderData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<!-- doc-legacy-anchors:end -->
