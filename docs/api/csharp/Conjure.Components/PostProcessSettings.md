---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# PostProcessSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Exposure, bloom and the tonemap operator. The EV100 values (exposure value at ISO 100) lie in -16..24 with <code><a href="PostProcessSettings.html#field-maxev100">MaxEv100</a></code> at least <code><a href="PostProcessSettings.html#field-minev100">MinEv100</a></code>; <code><a href="PostProcessSettings.html#field-exposurecompensation">ExposureCompensation</a></code> is EV in -10..10, applies in both modes and brightens above 0 (1 doubles the brightness, -1 halves it); the adaptation speeds are per second in 0..100; <code><a href="PostProcessSettings.html#field-bloomintensity">BloomIntensity</a></code> is 0..1; <code><a href="PostProcessSettings.html#field-reinhardwhitepoint">ReinhardWhitePoint</a></code> is linear luminance in 1..100.</p>

## Syntax

```csharp
public struct PostProcessSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-adaptationspeeddown"><td><code class="signature"><span class="k">float</span> AdaptationSpeedDown</code></td><td><p>How quickly automatic exposure adjusts when the scene gets darker. Zero stops that adjustment.</p></td></tr>
<tr id="field-adaptationspeedup"><td><code class="signature"><span class="k">float</span> AdaptationSpeedUp</code></td><td><p>How quickly automatic exposure adjusts when the scene gets brighter. Zero stops that adjustment.</p></td></tr>
<tr id="field-agxlook"><td><code class="signature"><a href="AgxLook.html">AgxLook</a> AgxLook</code></td><td><p>The colour and contrast style to use when <code><a href="PostProcessSettings.html#field-tonemap">Tonemap</a></code> is set to AgX.</p></td></tr>
<tr id="field-bloomenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> BloomEnabled</code></td><td><p>Add a glow around bright areas. The view needs a model or an environment for bloom.</p></td></tr>
<tr id="field-bloomintensity"><td><code class="signature"><span class="k">float</span> BloomIntensity</code></td><td><p>How much glow to add around bright areas. Start at 0.04 and adjust in small steps.</p></td></tr>
<tr id="field-exposure"><td><code class="signature"><a href="ExposureMode.html">ExposureMode</a> Exposure</code></td><td><p>Let the camera adapt to the light or keep a fixed exposure using <code><a href="PostProcessSettings.html#field-manualev100">ManualEv100</a></code>.</p></td></tr>
<tr id="field-exposurecompensation"><td><code class="signature"><span class="k">float</span> ExposureCompensation</code></td><td><p>Brighten or darken the picture in either mode. Use 1 to double the brightness or -1 to halve it. Automatic exposure still stays between <code><a href="PostProcessSettings.html#field-minev100">MinEv100</a></code> and <code><a href="PostProcessSettings.html#field-maxev100">MaxEv100</a></code>.</p></td></tr>
<tr id="field-manualev100"><td><code class="signature"><span class="k">float</span> ManualEv100</code></td><td><p>The exposure value for manual mode. Raising it by 1 halves the brightness.</p></td></tr>
<tr id="field-maxev100"><td><code class="signature"><span class="k">float</span> MaxEv100</code></td><td><p>The highest automatic exposure value. Raise it to let the camera darken bright scenes more.</p></td></tr>
<tr id="field-minev100"><td><code class="signature"><span class="k">float</span> MinEv100</code></td><td><p>The lowest automatic exposure value. Lower it to let the camera brighten dark scenes more.</p></td></tr>
<tr id="field-reinhardwhitepoint"><td><code class="signature"><span class="k">float</span> ReinhardWhitePoint</code></td><td><p>The brightness that reaches white with ReinhardExtended. Raise it to keep more highlight detail.</p></td></tr>
<tr id="field-tonemap"><td><code class="signature"><a href="TonemapOperator.html">TonemapOperator</a> Tonemap</code></td><td><p>Choose how to fit the scene's range of brightness to the screen.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="PostProcessSettings.html">PostProcessSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: automatic exposure between EV100 -7 and 16 (manual 0, the EV 0 scale every scene the engine makes is lit at: a physically scaled scene, a ~100000 lux sun, sets about 12), no compensation, adaptation 3 per second up and 1 down, bloom on at 0.04, ACES fitted, the default AgX look, white point 4.</p></td></tr>
</tbody>
</table>
