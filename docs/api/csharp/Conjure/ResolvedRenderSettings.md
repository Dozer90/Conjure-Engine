---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ResolvedRenderSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The rendering settings of the project, scene and camera layers, with the layer each group came from and whether the scene layer's choice of that group was a tie. They are the settings in effect, except the anti-aliasing group while a script has set <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code> (see <code><a href="ResolvedRenderSettings.html#property-antialiasing">AntiAliasing</a></code>). The values are the configured ones, unsanitised: an out-of-range value a component carries is reported as it is, while the renderer clamps it.</p>

## Syntax

```csharp
public readonly struct ResolvedRenderSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-antialiasing"><td><code class="signature"><a href="AntiAliasingSettings.html">AntiAliasingSettings</a> AntiAliasing { <span class="k">get</span>; }</code></td><td><p>The anti-aliasing group of the project and scene layers (a camera has none), which every view renders unless a script has set <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code>: that override wins and <code><a href="Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code> reads it.</p></td></tr>
<tr id="property-antialiasingambiguous"><td><code class="signature"><span class="k">bool</span> AntiAliasingAmbiguous { <span class="k">get</span>; }</code></td><td><p>As <code><a href="ResolvedRenderSettings.html#property-postprocessambiguous">PostProcessAmbiguous</a></code>, for the anti-aliasing group.</p></td></tr>
<tr id="property-antialiasingsource"><td><code class="signature"><a href="RenderSettingsSource.html">RenderSettingsSource</a> AntiAliasingSource { <span class="k">get</span>; }</code></td><td><p>Project or <code><a href="Scene.html">Scene</a></code>, never <code><a href="Camera.html">Camera</a></code>.</p></td></tr>
<tr id="property-postprocess"><td><code class="signature"><a href="../Conjure.Components/PostProcessSettings.html">PostProcessSettings</a> PostProcess { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-postprocessambiguous"><td><code class="signature"><span class="k">bool</span> PostProcessAmbiguous { <span class="k">get</span>; }</code></td><td><p>Two or more scene components override the post-process group at its top priority; the lowest scene guid won. Reported for the scene layer, also when the camera replaced the group.</p></td></tr>
<tr id="property-postprocessdisabled"><td><code class="signature"><span class="k">bool</span> PostProcessDisabled { <span class="k">get</span>; }</code></td><td><p>The camera turns post-processing off (<code><a href="../Conjure.Components/CameraSettings.html#field-postprocess">CameraSettings.PostProcess</a></code> <code>false</code>): <code><a href="ResolvedRenderSettings.html#property-postprocess">PostProcess</a></code> and <code><a href="ResolvedRenderSettings.html#property-ssao">Ssao</a></code> are what is configured, but the view renders without post-processing and without ambient occlusion.</p></td></tr>
<tr id="property-postprocesssource"><td><code class="signature"><a href="RenderSettingsSource.html">RenderSettingsSource</a> PostProcessSource { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-shadows"><td><code class="signature"><a href="../Conjure.Components/ShadowSettings.html">ShadowSettings</a> Shadows { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-shadowsambiguous"><td><code class="signature"><span class="k">bool</span> ShadowsAmbiguous { <span class="k">get</span>; }</code></td><td><p>As <code><a href="ResolvedRenderSettings.html#property-postprocessambiguous">PostProcessAmbiguous</a></code>, for the shadows group.</p></td></tr>
<tr id="property-shadowssource"><td><code class="signature"><a href="RenderSettingsSource.html">RenderSettingsSource</a> ShadowsSource { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-ssao"><td><code class="signature"><a href="../Conjure.Components/SsaoSettings.html">SsaoSettings</a> Ssao { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-ssaoambiguous"><td><code class="signature"><span class="k">bool</span> SsaoAmbiguous { <span class="k">get</span>; }</code></td><td><p>As <code><a href="ResolvedRenderSettings.html#property-postprocessambiguous">PostProcessAmbiguous</a></code>, for the ambient occlusion group.</p></td></tr>
<tr id="property-ssaosource"><td><code class="signature"><a href="RenderSettingsSource.html">RenderSettingsSource</a> SsaoSource { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
