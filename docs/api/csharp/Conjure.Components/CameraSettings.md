---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# CameraSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of renderer.camera (32 bytes): the camera component. <code><a href="../Conjure/LayerMask.html">LayerMask</a></code> selects the mesh layers it draws. Conjure.Camera.Main picks, among the cameras that are enabled, not under a disabled ancestor and have a render world transform: <code><a href="CameraSettings.html#field-ismain">IsMain</a></code> cameras before the others, then the highest <code><a href="CameraSettings.html#field-priority">Priority</a></code>, then the first in world order. <code><a href="CameraSettings.html#field-postprocess">PostProcess</a></code> <code>false</code> renders the view without post-processing. The Conjure.Camera facade owns the short name.</p>

## Syntax

```csharp
public struct CameraSettings : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-cameradata"><td><code class="signature"><a href="CameraData.html">CameraData</a> CameraData</code></td><td></td></tr>
<tr id="field-ismain"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsMain</code></td><td></td></tr>
<tr id="field-layermask"><td><code class="signature"><span class="k">uint</span> LayerMask</code></td><td></td></tr>
<tr id="field-postprocess"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> PostProcess</code></td><td></td></tr>
<tr id="field-priority"><td><code class="signature"><span class="k">int</span> Priority</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="CameraSettings.html">CameraSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: <code><a href="CameraData.html#property-default">CameraData.Default</a></code>, every layer, priority 0, main, post-processing on.</p></td></tr>
</tbody>
</table>
