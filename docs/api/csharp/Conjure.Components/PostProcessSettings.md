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
<tr id="field-adaptationspeeddown"><td><code class="signature"><span class="k">float</span> AdaptationSpeedDown</code></td><td></td></tr>
<tr id="field-adaptationspeedup"><td><code class="signature"><span class="k">float</span> AdaptationSpeedUp</code></td><td></td></tr>
<tr id="field-agxlook"><td><code class="signature"><a href="AgxLook.html">AgxLook</a> AgxLook</code></td><td></td></tr>
<tr id="field-bloomenabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> BloomEnabled</code></td><td></td></tr>
<tr id="field-bloomintensity"><td><code class="signature"><span class="k">float</span> BloomIntensity</code></td><td></td></tr>
<tr id="field-exposure"><td><code class="signature"><a href="ExposureMode.html">ExposureMode</a> Exposure</code></td><td></td></tr>
<tr id="field-exposurecompensation"><td><code class="signature"><span class="k">float</span> ExposureCompensation</code></td><td></td></tr>
<tr id="field-manualev100"><td><code class="signature"><span class="k">float</span> ManualEv100</code></td><td></td></tr>
<tr id="field-maxev100"><td><code class="signature"><span class="k">float</span> MaxEv100</code></td><td></td></tr>
<tr id="field-minev100"><td><code class="signature"><span class="k">float</span> MinEv100</code></td><td></td></tr>
<tr id="field-reinhardwhitepoint"><td><code class="signature"><span class="k">float</span> ReinhardWhitePoint</code></td><td></td></tr>
<tr id="field-tonemap"><td><code class="signature"><a href="TonemapOperator.html">TonemapOperator</a> Tonemap</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="PostProcessSettings.html">PostProcessSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: automatic exposure between EV100 -10 and 16 (manual 0, the EV 0 scale every scene the engine makes is lit at: a physically scaled scene, a ~100000 lux sun, sets about 12), no compensation, adaptation 3 per second up and 1 down, bloom on at 0.04, ACES fitted, the default AgX look, white point 4.</p></td></tr>
</tbody>
</table>
