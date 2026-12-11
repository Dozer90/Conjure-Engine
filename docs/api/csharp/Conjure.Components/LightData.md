---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# LightData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A light's settings (the <code>conjure.renderer.light_data</code> struct, 68 bytes). Position is ignored: the extraction places the light at its entity's world position. Direction is in the entity's local space; the extraction rotates it by the entity's world transform. Intensity is lux for Directional and candela for Point and Spot; <code><a href="../Conjure/RangeAttribute.html">Range</a></code> is metres; the cone angles are radians; <code><a href="LightData.html#field-sourceradius">SourceRadius</a></code> (metres, an angular radius for Directional) widens PCSS penumbrae; <code><a href="LightData.html#field-shadowresolution">ShadowResolution</a></code> requests an atlas tile of 256, 512 or 1024 texels. Pad0 is the native runtime entityId: unreflected, set only in the extraction's copy and never saved; leave it 0.</p>

## Syntax

```csharp
public struct LightData
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-castsshadows"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> CastsShadows</code></td><td></td></tr>
<tr id="field-colour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Colour</code></td><td></td></tr>
<tr id="field-direction"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Direction</code></td><td></td></tr>
<tr id="field-filter"><td><code class="signature"><a href="ShadowFilter.html">ShadowFilter</a> Filter</code></td><td></td></tr>
<tr id="field-innerconeradians"><td><code class="signature"><span class="k">float</span> InnerConeRadians</code></td><td></td></tr>
<tr id="field-intensity"><td><code class="signature"><span class="k">float</span> Intensity</code></td><td></td></tr>
<tr id="field-outerconeradians"><td><code class="signature"><span class="k">float</span> OuterConeRadians</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">uint</span> Pad0</code></td><td></td></tr>
<tr id="field-position"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Position</code></td><td></td></tr>
<tr id="field-range"><td><code class="signature"><span class="k">float</span> Range</code></td><td></td></tr>
<tr id="field-shadowresolution"><td><code class="signature"><span class="k">ushort</span> ShadowResolution</code></td><td></td></tr>
<tr id="field-sourceradius"><td><code class="signature"><span class="k">float</span> SourceRadius</code></td><td></td></tr>
<tr id="field-type"><td><code class="signature"><a href="LightType.html">LightType</a> Type</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="LightData.html">LightData</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: a white 10 cd point light pointing down, range 10 m, cones 0.4 / 0.6 rad, source 0.05 m, no shadows, the default filter, a 512 tile.</p></td></tr>
</tbody>
</table>
