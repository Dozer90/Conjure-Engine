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

<p>A light's settings. Position is ignored: the engine places the light at its entity's world position. Direction is in the entity's local space; the engine rotates it by the entity's world transform. Intensity is lux for Directional and candela for Point and Spot; <code><a href="../Conjure/RangeAttribute.html">Range</a></code> is metres; the cone angles are radians; <code><a href="LightData.html#field-sourceradius">SourceRadius</a></code> (metres, an angular radius for Directional) widens PCSS penumbrae; <code><a href="LightData.html#field-shadowresolution">ShadowResolution</a></code> requests an atlas tile of 256, 512 or 1024 texels. Pad0 is reserved for the engine and never saved: leave it 0.</p>

## Syntax

```csharp
public struct LightData
```

<!-- doc-content:notes:start -->
How bright a light looks depends on the camera's exposure as much as on [`Intensity`](#field-intensity). Conjure's
own scenes are lit on an EV 0 scale, with small intensities meant for an exposure value of 0: a new light's
`Intensity` is 10 (candela for the point light it starts as, lux once you make it
[`Directional`](LightType.md#member-directional)). Manual exposure defaults to EV100 0 to match, so a scene on this
scale shows as you lit it when **Exposure** is **Manual**.

The lights are not all that makes a scene bright. An **Environment**'s **Intensity** lights every surface too, and so
does any sun in its sky image, without a shadow. A scene under a bright sky can need a **Manual EV100** above 0: the
feature_test sample's sky gives its ground more light than its Sun does, and its camera uses 0.75.

**Automatic**, the default, measures how bright the picture is on average and adjusts to it. It matches **Manual** at
EV100 0 only for a picture of about middle brightness. A brighter picture shows darker than at **Manual** EV100 0,
and a darker one brighter. Empty space, where nothing is drawn, does not count: a scene without a sky keeps its
brightness when the camera moves away from it.

A physically scaled scene, lit like the outdoors with a sun of about 100000 lux, needs **Automatic** exposure or
**Manual** exposure with **Manual EV100** around 12. At the default of 0 it shows white.

**Exposure** and **Manual EV100** are in the **Post process** settings, which you set in three places. Each one
replaces the whole **Post process** group of the one before it:

1. **Project settings** > **Rendering** > **Defaults** > **Post process**: the project's default.
2. A **Render settings** component on any entity of the scene, with **Override post process** ticked.
3. A **Post process** component on a camera's entity, with **Override post process** ticked: that camera alone.

A script reaches the same fields as [`PostProcessSettings.Exposure`](PostProcessSettings.md#field-exposure) and
[`PostProcessSettings.ManualEv100`](PostProcessSettings.md#field-manualev100), in
[`RenderSettingsData`](RenderSettingsData.md) and [`PostProcessData`](PostProcessData.md).
<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-attenuation"><td><code class="signature"><a href="LightAttenuation.html">LightAttenuation</a> Attenuation</code></td><td><p>How a point light fades with distance. Defaults to Natural.</p></td></tr>
<tr id="field-castsshadows"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> CastsShadows</code></td><td></td></tr>
<tr id="field-colour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Colour</code></td><td></td></tr>
<tr id="field-direction"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Direction</code></td><td></td></tr>
<tr id="field-falloff"><td><code class="signature"><span class="k">float</span> Falloff</code></td><td><p>How quickly a point light fades with Smooth attenuation, from 0.1 to 8. Higher values fade faster.</p></td></tr>
<tr id="field-filter"><td><code class="signature"><a href="ShadowFilter.html">ShadowFilter</a> Filter</code></td><td></td></tr>
<tr id="field-innerconeradians"><td><code class="signature"><span class="k">float</span> InnerConeRadians</code></td><td></td></tr>
<tr id="field-innerrange"><td><code class="signature"><span class="k">float</span> InnerRange</code></td><td><p>Distance in metres over which a point light keeps its brightness. Defaults to zero. The light uses at most <code><a href="../Conjure/RangeAttribute.html">Range</a></code>.</p></td></tr>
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
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="LightData.html">LightData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: a white 10 cd point light pointing down, range 10 m, cones 0.4 / 0.6 rad, source 0.05 m, no shadows, the default filter, and a 512 tile. Attenuation is Natural, <code><a href="LightData.html#field-innerrange">InnerRange</a></code> is zero, and <code><a href="LightData.html#field-falloff">Falloff</a></code> is 1.</p></td></tr>
</tbody>
</table>
