---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# CameraData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A camera's projection. The vertical field of view (radians) applies to a perspective camera, <code><a href="CameraData.html#field-orthographicheight">OrthographicHeight</a></code> (metres visible vertically) to an orthographic one. <code><a href="CameraData.html#field-nearplane">NearPlane</a></code> is in metres straight ahead. <code><a href="CameraData.html#field-farplane">FarPlane</a></code> is a distance from the camera in perspective, in metres, and an object that reaches across it is drawn whole. An orthographic camera measures <code><a href="CameraData.html#field-farplane">FarPlane</a></code> straight ahead, and cuts there.</p>

## Syntax

```csharp
public struct CameraData
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-farplane"><td><code class="signature"><span class="k">float</span> FarPlane</code></td><td><p>The far limit in metres. A perspective camera can show a whole object across that limit. An orthographic camera cuts it there.</p></td></tr>
<tr id="field-nearplane"><td><code class="signature"><span class="k">float</span> NearPlane</code></td><td><p>The nearest distance the camera shows, measured straight ahead in metres.</p></td></tr>
<tr id="field-orthographicheight"><td><code class="signature"><span class="k">float</span> OrthographicHeight</code></td><td><p>The height of the world visible to an orthographic camera, in metres. Lower it to zoom in.</p></td></tr>
<tr id="field-projection"><td><code class="signature"><a href="ProjectionType.html">ProjectionType</a> Projection</code></td><td><p>Choose perspective for a sense of depth or orthographic for a flat view.</p></td></tr>
<tr id="field-verticalfovradians"><td><code class="signature"><span class="k">float</span> VerticalFovRadians</code></td><td><p>The angle from the bottom of the picture to the top, in radians. Applies to perspective cameras.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="CameraData.html">CameraData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: perspective, 1.0472 rad (60 degrees), 10 m, near 0.1 m, far 1000 m.</p></td></tr>
</tbody>
</table>
