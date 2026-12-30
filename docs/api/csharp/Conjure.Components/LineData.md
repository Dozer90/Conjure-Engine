---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# LineData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>An unlit line. Use <code><a href="../Conjure/Entity.html#property-line">Entity.Line.SetPoints</a></code> for a temporary path at runtime.</p>

## Syntax

```csharp
public struct LineData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-closed"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Closed</code></td><td><p>Join the last point to the first instead of drawing caps.</p></td></tr>
<tr id="field-endcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> EndColour</code></td><td><p>Linear colour at the end.</p></td></tr>
<tr id="field-endwidth"><td><code class="signature"><span class="k">float</span> EndWidth</code></td><td><p>Full width in metres at the end.</p></td></tr>
<tr id="field-flat"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Flat</code></td><td><p>Use the world XY plane instead of facing each camera.</p></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">short</span> Layer</code></td><td><p>Draw on this sprite layer, after sprites with the same order.</p></td></tr>
<tr id="field-material"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/MaterialAsset.html">MaterialAsset</a>&gt; Material</code></td><td><p>Leave empty for plain colour, or tint the material's base colour and texture.</p></td></tr>
<tr id="field-order"><td><code class="signature"><span class="k">short</span> Order</code></td><td><p>Draw higher values later, within the layer.</p></td></tr>
<tr id="field-pointcount"><td><code class="signature"><span class="k">uint</span> PointCount</code></td><td><p>How many saved points to draw, up to 64.</p></td></tr>
<tr id="field-points"><td><code class="signature"><a href="LinePoints.html">LinePoints</a> Points</code></td><td><p>Local positions in drawing order.</p></td></tr>
<tr id="field-roundend"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> RoundEnd</code></td><td><p>Round the end of an open path.</p></td></tr>
<tr id="field-roundstart"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> RoundStart</code></td><td><p>Round the start of an open path.</p></td></tr>
<tr id="field-startcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> StartColour</code></td><td><p>Linear colour at the start.</p></td></tr>
<tr id="field-startwidth"><td><code class="signature"><span class="k">float</span> StartWidth</code></td><td><p>Full width in metres at the start.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="LineData.html">LineData</a> Default { <span class="k">get</span>; }</code></td><td><p>An open, white line one metre long and five centimetres wide.</p></td></tr>
</tbody>
</table>
