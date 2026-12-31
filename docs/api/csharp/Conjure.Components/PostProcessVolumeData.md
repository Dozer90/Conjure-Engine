---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# PostProcessVolumeData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Changes the picture near this object. Start with <code><a href="PostProcessVolumeData.html#property-default">Default</a></code>, set the values you want, and turn on their Override flags. Numbers fade outside the shape. Modes, looks, and switches change at half strength. Higher priorities apply later. The camera's own <code><a href="PostProcessData.html">PostProcessData</a></code> wins ties for the groups it overrides.</p>

## Syntax

```csharp
public struct PostProcessVolumeData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-adaptationspeeddown"><td><code class="signature"><span class="k">float</span> AdaptationSpeedDown</code></td><td><p>How fast automatic exposure responds to darker light, from 0 to 100 per second.</p></td></tr>
<tr id="field-adaptationspeedup"><td><code class="signature"><span class="k">float</span> AdaptationSpeedUp</code></td><td><p>How fast automatic exposure responds to brighter light, from 0 to 100 per second.</p></td></tr>
<tr id="field-agxlook"><td><code class="signature"><a href="AgxLook.html">AgxLook</a> AgxLook</code></td><td><p>Colour and contrast style when the curve is AgX.</p></td></tr>
<tr id="field-bloomenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> BloomEnabled</code></td><td><p>Turn bloom on or off. The view needs a model or an environment for bloom.</p></td></tr>
<tr id="field-bloomintensity"><td><code class="signature"><span class="k">float</span> BloomIntensity</code></td><td><p>Strength of the glow when bloom is on, from 0 to 1.</p></td></tr>
<tr id="field-exposure"><td><code class="signature"><a href="ExposureMode.html">ExposureMode</a> Exposure</code></td><td><p>Choose between automatic and manual exposure.</p></td></tr>
<tr id="field-exposurecompensation"><td><code class="signature"><span class="k">float</span> ExposureCompensation</code></td><td><p>Brightness change in either mode, from -10 to 10 EV. Use -1 to halve brightness or 1 to double it.</p></td></tr>
<tr id="field-fadedistance"><td><code class="signature"><span class="k">float</span> FadeDistance</code></td><td><p>Distance in world metres outside the boundary over which the effect fades to zero. Use zero for a hard edge.</p></td></tr>
<tr id="field-manualev100"><td><code class="signature"><span class="k">float</span> ManualEv100</code></td><td><p>Fixed exposure in manual mode, from -16 to 24 EV100. Raising it by one halves the brightness.</p></td></tr>
<tr id="field-maxev100"><td><code class="signature"><span class="k">float</span> MaxEv100</code></td><td><p>Upper limit in automatic mode, from -16 to 24 EV100. Keep it at least as high as <code><a href="PostProcessVolumeData.html#field-minev100">MinEv100</a></code>.</p></td></tr>
<tr id="field-minev100"><td><code class="signature"><span class="k">float</span> MinEv100</code></td><td><p>Lower limit in automatic mode, from -16 to 24 EV100.</p></td></tr>
<tr id="field-offset"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Offset</code></td><td><p>The centre relative to the object, in local metres. It follows the object's rotation and scale.</p></td></tr>
<tr id="field-overrideadaptationspeeddown"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideAdaptationSpeedDown</code></td><td><p>Let this volume change adaptation to darker light.</p></td></tr>
<tr id="field-overrideadaptationspeedup"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideAdaptationSpeedUp</code></td><td><p>Let this volume change adaptation to brighter light.</p></td></tr>
<tr id="field-overrideagxlook"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideAgxLook</code></td><td><p>Let this volume change the AgX look.</p></td></tr>
<tr id="field-overridebloomenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideBloomEnabled</code></td><td><p>Let this volume change the bloom switch.</p></td></tr>
<tr id="field-overridebloomintensity"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideBloomIntensity</code></td><td><p>Let this volume change the strength of bloom.</p></td></tr>
<tr id="field-overrideexposure"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideExposure</code></td><td><p>Let this volume change the exposure mode.</p></td></tr>
<tr id="field-overrideexposurecompensation"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideExposureCompensation</code></td><td><p>Let this volume change exposure compensation.</p></td></tr>
<tr id="field-overridemanualev100"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideManualEv100</code></td><td><p>Let this volume change manual exposure.</p></td></tr>
<tr id="field-overridemaxev100"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideMaxEv100</code></td><td><p>Let this volume change the maximum automatic exposure value.</p></td></tr>
<tr id="field-overrideminev100"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideMinEv100</code></td><td><p>Let this volume change the minimum automatic exposure value.</p></td></tr>
<tr id="field-overridereinhardwhitepoint"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideReinhardWhitePoint</code></td><td><p>Let this volume change the Reinhard white point.</p></td></tr>
<tr id="field-overridessaoenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsaoEnabled</code></td><td><p>Let this volume change the ambient occlusion switch.</p></td></tr>
<tr id="field-overridessaointensity"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsaoIntensity</code></td><td><p>Let this volume change the strength of ambient occlusion.</p></td></tr>
<tr id="field-overridessaoradius"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsaoRadius</code></td><td><p>Let this volume change the ambient occlusion radius.</p></td></tr>
<tr id="field-overridessaothickness"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsaoThickness</code></td><td><p>Let this volume change the thickness used for ambient occlusion.</p></td></tr>
<tr id="field-overridetonemap"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideTonemap</code></td><td><p>Let this volume change the tone mapping curve.</p></td></tr>
<tr id="field-priority"><td><code class="signature"><span class="k">int</span> Priority</code></td><td><p>Higher priorities blend later. At equal priority the lowest scene GUID blends last.</p></td></tr>
<tr id="field-radius"><td><code class="signature"><span class="k">float</span> Radius</code></td><td><p>Sphere radius in local metres. Use a positive value.</p></td></tr>
<tr id="field-reinhardwhitepoint"><td><code class="signature"><span class="k">float</span> ReinhardWhitePoint</code></td><td><p>Brightness that reaches white with ReinhardExtended, from 1 to 100.</p></td></tr>
<tr id="field-shape"><td><code class="signature"><a href="VolumeShape.html">VolumeShape</a> Shape</code></td><td><p>Use a box for a room or a sphere around a point of interest.</p></td></tr>
<tr id="field-size"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Size</code></td><td><p>Full box dimensions in local metres. Use a positive size on all three axes.</p></td></tr>
<tr id="field-ssaoenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> SsaoEnabled</code></td><td><p>Turn ambient occlusion on or off for this view.</p></td></tr>
<tr id="field-ssaointensity"><td><code class="signature"><span class="k">float</span> SsaoIntensity</code></td><td><p>Darkening around nearby surfaces when ambient occlusion is on, from 0 to 8.</p></td></tr>
<tr id="field-ssaoradius"><td><code class="signature"><span class="k">float</span> SsaoRadius</code></td><td><p>Distance in metres to search for nearby surfaces, from 0.05 to 10, when ambient occlusion is on.</p></td></tr>
<tr id="field-ssaothickness"><td><code class="signature"><span class="k">float</span> SsaoThickness</code></td><td><p>How much surfaces near the search radius darken corners, from 0 to 1.</p></td></tr>
<tr id="field-tonemap"><td><code class="signature"><a href="TonemapOperator.html">TonemapOperator</a> Tonemap</code></td><td><p>How bright colours fit onto the screen.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="PostProcessVolumeData.html">PostProcessVolumeData</a> Default { <span class="k">get</span>; }</code></td><td><p>A two-metre box with a one-metre fade and no overrides. Its stored values match the engine defaults.</p></td></tr>
</tbody>
</table>
