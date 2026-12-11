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

<p>The scene layer of the rendering settings, on any entity (the <code>conjure.renderer.render_settings</code> component, 100 bytes). Each set override flag makes the component a candidate for that whole group (<code><a href="RenderSettingsData.html#field-overrideantialiasing">OverrideAntiAliasing</a></code> for all three anti-aliasing fields together); per group the highest <code><a href="RenderSettingsData.html#field-priority">Priority</a></code> among the enabled candidates wins, a tie going to the lowest scene guid. A component with no flag set changes nothing. Conjure.RenderSettings.Resolve reports the result. The anti-aliasing group's winner renders every view unless a script has set Conjure.Rendering.AntiAliasing, which overrides it.</p>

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
<tr id="field-antialiasing"><td><code class="signature"><a href="../Conjure/AntiAliasingSettings.html">AntiAliasingSettings</a> AntiAliasing</code></td><td></td></tr>
<tr id="field-overrideantialiasing"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideAntiAliasing</code></td><td></td></tr>
<tr id="field-overridepostprocess"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverridePostProcess</code></td><td></td></tr>
<tr id="field-overrideshadows"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideShadows</code></td><td></td></tr>
<tr id="field-overridessao"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsao</code></td><td></td></tr>
<tr id="field-postprocess"><td><code class="signature"><a href="PostProcessSettings.html">PostProcessSettings</a> PostProcess</code></td><td></td></tr>
<tr id="field-priority"><td><code class="signature"><span class="k">int</span> Priority</code></td><td></td></tr>
<tr id="field-shadows"><td><code class="signature"><a href="ShadowSettings.html">ShadowSettings</a> Shadows</code></td><td></td></tr>
<tr id="field-ssao"><td><code class="signature"><a href="SsaoSettings.html">SsaoSettings</a> Ssao</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="RenderSettingsData.html">RenderSettingsData</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: priority 0, no override, every group at its <code><a href="RenderSettingsData.html#property-default">Default</a></code>.</p></td></tr>
</tbody>
</table>
