---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# TransformData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A pose: position, rotation as x,y,z,w, scale. <code><a href="Transform.html#property-local">Transform.Local</a></code>, World and Interpolated, <code><a href="Rigidbody.html#function-movekinematic">Rigidbody.MoveKinematic</a></code> and Teleport, and <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> take and return it. Start with <code><a href="TransformData.html#property-identity">TransformData.Identity</a></code>. The default struct has an all-zero rotation and cannot be written.</p>

## Syntax

```csharp
public struct TransformData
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
<tr id="property-identity"><td><code class="signature"><span class="k">static</span> <a href="TransformData.html">TransformData</a> Identity { <span class="k">get</span>; }</code></td><td><p>The origin, no rotation, unit scale.</p></td></tr>
</tbody>
</table>
