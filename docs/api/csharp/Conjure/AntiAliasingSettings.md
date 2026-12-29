---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AntiAliasingSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The anti-aliasing settings: the anti-aliasing of every view the renderer draws, <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code>'s value and the anti-aliasing group of <code><a href="../Conjure.Components/RenderSettingsData.html">RenderSettingsData</a></code>. MSAA and the post filter are independent: either, both or neither can be on. Pad0 to <code><a href="AntiAliasingSettings.html#field-pad2">Pad2</a></code> are padding: leave them 0. A value built without .Default has a sample count of 0, which <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code> refuses; start from <code><a href="AntiAliasingSettings.html#property-default">Default</a></code>.</p>

## Syntax

```csharp
public struct AntiAliasingSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-fxaasubpixel"><td><code class="signature"><span class="k">float</span> FxaaSubpixel</code></td><td><p>How much FXAA softens, in [0, 1]: 0 filters edges only (sharpest), 1 is the softest.</p></td></tr>
<tr id="field-msaasamplecount"><td><code class="signature"><span class="k">uint</span> MsaaSampleCount</code></td><td><p>The MSAA sample count: 1 (off), 2, 4 or 8. A count the GPU lacks renders with the largest one it has below it (<code><a href="Rendering.html#property-supportedmsaasamplecounts">Rendering.SupportedMsaaSampleCounts</a></code>).</p></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-post"><td><code class="signature"><a href="PostAntiAliasing.html">PostAntiAliasing</a> Post</code></td><td><p>The filter run on the tonemapped image; views without post-processing skip it.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="AntiAliasingSettings.html">AntiAliasingSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: one sample (MSAA off), no post filter, a sub-pixel amount of 0.75.</p></td></tr>
</tbody>
</table>
