---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# MeshColliderData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A mesh collider: the triangles of <code><a href="MeshColliderData.html#field-mesh">Mesh</a></code>, a collision mesh asset. Only static and kinematic bodies use it: a body made dynamic leaves it out until it is static or kinematic again. <code><a href="MeshColliderData.html#field-istrigger">IsTrigger</a></code> makes it a trigger volume, which other bodies pass through. Clearing <code><a href="MeshColliderData.html#field-mesh">Mesh</a></code> while the game runs, like making the body dynamic, removes a body that has no other collider until one gives it a shape again.</p>

## Syntax

```csharp
public struct MeshColliderData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-istrigger"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsTrigger</code></td><td></td></tr>
<tr id="field-mesh"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/CollisionMeshAsset.html">CollisionMeshAsset</a>&gt; Mesh</code></td><td></td></tr>
<tr id="field-oneway"><td><code class="signature"><a href="OneWayFace.html">OneWayFace</a> OneWay</code></td><td><p>The side that stops bodies. Triggers detect both ways regardless of this choice.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
<tr id="field-pad3"><td><code class="signature"><span class="k">uint</span> Pad3</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-pad0"></a>
<!-- doc-legacy-anchors:end -->
