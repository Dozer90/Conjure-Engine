---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ShadowSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The shadow settings every light and every view share (the <code>conjure.renderer.shadow_settings</code> struct, 28 bytes). Distance is the metres the cascades cover (1..10000); <code><a href="ShadowSettings.html#field-splitlambda">SplitLambda</a></code> blends uniform (0) and logarithmic (1) splits; <code><a href="ShadowSettings.html#field-casterpadding">CasterPadding</a></code> is metres toward the light (0..1000); the PCF radius and the normal offset are texels (0..8); <code><a href="ShadowSettings.html#field-cascadecount">CascadeCount</a></code> is 1..4. <code><a href="ShadowSettings.html#field-defaultfilter">DefaultFilter</a></code> is the filter of lights whose filter is <code><a href="ShadowSettings.html#property-default">Default</a></code>; <code><a href="ShadowSettings.html#property-default">Default</a></code> itself is clamped to Pcf. Pad0 and <code><a href="ShadowSettings.html#field-pad1">Pad1</a></code> are native padding: leave them 0.</p>

## Syntax

```csharp
public struct ShadowSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-cascadecount"><td><code class="signature"><span class="k">uint</span> CascadeCount</code></td><td></td></tr>
<tr id="field-casterpadding"><td><code class="signature"><span class="k">float</span> CasterPadding</code></td><td></td></tr>
<tr id="field-defaultfilter"><td><code class="signature"><a href="ShadowFilter.html">ShadowFilter</a> DefaultFilter</code></td><td></td></tr>
<tr id="field-distance"><td><code class="signature"><span class="k">float</span> Distance</code></td><td></td></tr>
<tr id="field-enabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Enabled</code></td><td></td></tr>
<tr id="field-normaloffsettexels"><td><code class="signature"><span class="k">float</span> NormalOffsetTexels</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pcfradiustexels"><td><code class="signature"><span class="k">float</span> PcfRadiusTexels</code></td><td></td></tr>
<tr id="field-splitlambda"><td><code class="signature"><span class="k">float</span> SplitLambda</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="ShadowSettings.html">ShadowSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: shadows on over 100 m in 4 cascades, split lambda 0.7, caster padding 50 m, PCF with a 1.5 texel radius and a 1.5 texel normal offset.</p></td></tr>
</tbody>
</table>
