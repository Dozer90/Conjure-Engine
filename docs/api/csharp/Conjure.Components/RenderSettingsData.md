---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# RenderSettingsData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>The scene layer of the rendering settings, on any entity. Each set override flag makes the component a candidate for that whole group (<code><a href="RenderSettingsData.html#field-overrideantialiasing">OverrideAntiAliasing</a></code> for all three anti-aliasing fields together); per group the highest <code><a href="RenderSettingsData.html#field-priority">Priority</a></code> among the enabled candidates wins, a tie going to the lowest scene guid. A component with no flag set changes nothing. Conjure.RenderSettings.Resolve reports the result. The anti-aliasing group's winner renders every view unless a script has set Conjure.Rendering.AntiAliasing, which overrides it.</p>

## Syntax

```csharp
public struct RenderSettingsData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-antialiasing"><td><code class="signature"><a href="../Conjure/AntiAliasingSettings.html">AntiAliasingSettings</a> AntiAliasing</code></td><td><p>How to smooth edges when <code><a href="RenderSettingsData.html#field-overrideantialiasing">OverrideAntiAliasing</a></code> is on.</p></td></tr>
<tr id="field-overrideantialiasing"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideAntiAliasing</code></td><td><p>Use this scene's anti-aliasing settings for every view unless a script sets <code><a href="../Conjure/Rendering.html#property-antialiasing">Rendering.AntiAliasing</a></code>.</p></td></tr>
<tr id="field-overridepostprocess"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverridePostProcess</code></td><td><p>Use this scene's exposure, bloom, and tone mapping wherever a camera leaves them to the scene.</p></td></tr>
<tr id="field-overrideshadows"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideShadows</code></td><td><p>Use this component's shadow settings for all views of the scene.</p></td></tr>
<tr id="field-overridessao"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsao</code></td><td><p>Use this scene's ambient occlusion wherever a camera leaves it to the scene.</p></td></tr>
<tr id="field-postprocess"><td><code class="signature"><a href="PostProcessSettings.html">PostProcessSettings</a> PostProcess</code></td><td><p>Exposure, bloom, and tone mapping to use when <code><a href="RenderSettingsData.html#field-overridepostprocess">OverridePostProcess</a></code> is on.</p></td></tr>
<tr id="field-priority"><td><code class="signature"><span class="k">int</span> Priority</code></td><td><p>For each group this component overrides, the highest priority wins. Use different values to avoid ties.</p></td></tr>
<tr id="field-shadows"><td><code class="signature"><a href="ShadowSettings.html">ShadowSettings</a> Shadows</code></td><td><p>How far shadows reach and how soft they look when <code><a href="RenderSettingsData.html#field-overrideshadows">OverrideShadows</a></code> is on.</p></td></tr>
<tr id="field-ssao"><td><code class="signature"><a href="SsaoSettings.html">SsaoSettings</a> Ssao</code></td><td><p>How much to darken corners and where objects meet when <code><a href="RenderSettingsData.html#field-overridessao">OverrideSsao</a></code> is on.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="RenderSettingsData.html">RenderSettingsData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: priority 0, no override, every group at its <code><a href="RenderSettingsData.html#property-default">Default</a></code>.</p></td></tr>
</tbody>
</table>
