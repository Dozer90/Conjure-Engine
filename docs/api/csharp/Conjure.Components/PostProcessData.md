---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# PostProcessData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>The camera layer of the rendering settings (the <code>conjure.renderer.post_process</code> component, 56 bytes), read only on an entity that carries <code><a href="CameraSettings.html">CameraSettings</a></code>. Each set override flag replaces that whole group for the camera's view. Shadows are shared by every view and cannot be overridden here. Pad0 and <code><a href="PostProcessData.html#field-pad1">Pad1</a></code> are native padding: leave them 0.</p>

## Syntax

```csharp
public struct PostProcessData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-overridepostprocess"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverridePostProcess</code></td><td></td></tr>
<tr id="field-overridessao"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> OverrideSsao</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-postprocess"><td><code class="signature"><a href="PostProcessSettings.html">PostProcessSettings</a> PostProcess</code></td><td></td></tr>
<tr id="field-ssao"><td><code class="signature"><a href="SsaoSettings.html">SsaoSettings</a> Ssao</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="PostProcessData.html">PostProcessData</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: no override, both groups at their <code><a href="PostProcessData.html#property-default">Default</a></code>.</p></td></tr>
</tbody>
</table>
