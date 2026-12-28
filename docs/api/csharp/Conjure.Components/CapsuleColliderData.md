---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# CapsuleColliderData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A capsule collider along the entity's Y axis: Radius and <code><a href="CapsuleColliderData.html#field-halfheight">HalfHeight</a></code> (metres) make a total height of 2 * (<code><a href="CapsuleColliderData.html#field-halfheight">HalfHeight</a></code> + <code><a href="CapsuleColliderData.html#field-radius">Radius</a></code>), placed at <code><a href="CapsuleColliderData.html#field-offset">Offset</a></code> and turned by <code><a href="CapsuleColliderData.html#field-rotation">Rotation</a></code>. <code><a href="CapsuleColliderData.html#field-istrigger">IsTrigger</a></code> makes it a trigger volume, which other bodies pass through.</p>

## Syntax

```csharp
public struct CapsuleColliderData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-halfheight"><td><code class="signature"><span class="k">float</span> HalfHeight</code></td><td></td></tr>
<tr id="field-istrigger"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsTrigger</code></td><td></td></tr>
<tr id="field-offset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Offset</code></td><td></td></tr>
<tr id="field-oneway"><td><code class="signature"><a href="OneWayFace.html">OneWayFace</a> OneWay</code></td><td><p>The side that stops bodies. Triggers detect both ways regardless of this choice.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-radius"><td><code class="signature"><span class="k">float</span> Radius</code></td><td></td></tr>
<tr id="field-rotation"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> Rotation</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="CapsuleColliderData.html">CapsuleColliderData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<!-- doc-legacy-anchors:end -->
