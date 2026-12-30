---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# TrailData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A strip behind a moving object. Keeps the latest 256 samples in world space. Switching off the component or object removes the strip. Turn off <code><a href="TrailData.html#field-emitting">Emitting</a></code> to fade it out.</p>

## Syntax

```csharp
public struct TrailData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-emitting"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Emitting</code></td><td><p>Leave new points as the object moves. Existing points age either way.</p></td></tr>
<tr id="field-endcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> EndColour</code></td><td><p>Linear colour at expiry.</p></td></tr>
<tr id="field-endwidth"><td><code class="signature"><span class="k">float</span> EndWidth</code></td><td><p>Full width in metres at expiry.</p></td></tr>
<tr id="field-flat"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Flat</code></td><td><p>Use the world XY plane instead of facing each camera.</p></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">short</span> Layer</code></td><td><p>Draw on this sprite layer, after sprites with the same order.</p></td></tr>
<tr id="field-lifetime"><td><code class="signature"><span class="k">float</span> Lifetime</code></td><td><p>Seconds before each sample expires.</p></td></tr>
<tr id="field-material"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/MaterialAsset.html">MaterialAsset</a>&gt; Material</code></td><td><p>Leave empty for plain colour, or tint the material's base colour and texture.</p></td></tr>
<tr id="field-mindistance"><td><code class="signature"><span class="k">float</span> MinDistance</code></td><td><p>Minimum distance in metres between samples.</p></td></tr>
<tr id="field-order"><td><code class="signature"><span class="k">short</span> Order</code></td><td><p>Draw higher values later, within the layer.</p></td></tr>
<tr id="field-roundend"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> RoundEnd</code></td><td><p>Round the end of an open path.</p></td></tr>
<tr id="field-roundstart"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> RoundStart</code></td><td><p>Round the start of an open path.</p></td></tr>
<tr id="field-startcolour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> StartColour</code></td><td><p>Linear colour at birth.</p></td></tr>
<tr id="field-startwidth"><td><code class="signature"><span class="k">float</span> StartWidth</code></td><td><p>Full width in metres at birth.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="TrailData.html">TrailData</a> Default { <span class="k">get</span>; }</code></td><td><p>A white strip that tapers and fades over one second.</p></td></tr>
</tbody>
</table>
