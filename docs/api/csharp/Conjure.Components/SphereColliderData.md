---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SphereColliderData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A sphere collider of <code><a href="SphereColliderData.html#field-radius">Radius</a></code> metres, centred at <code><a href="SphereColliderData.html#field-offset">Offset</a></code> in the entity's space. <code><a href="SphereColliderData.html#field-istrigger">IsTrigger</a></code> makes it a trigger volume, which other bodies pass through.</p>

## Syntax

```csharp
public struct SphereColliderData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-istrigger"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsTrigger</code></td><td></td></tr>
<tr id="field-offset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Offset</code></td><td></td></tr>
<tr id="field-oneway"><td><code class="signature"><a href="OneWayFace.html">OneWayFace</a> OneWay</code></td><td><p>The side that stops bodies. Triggers detect both ways regardless of this choice.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-radius"><td><code class="signature"><span class="k">float</span> Radius</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="SphereColliderData.html">SphereColliderData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<!-- doc-legacy-anchors:end -->
