---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SsaoSettings
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Ground-truth ambient occlusion. Radius is metres (0.05..10); <code><a href="SsaoSettings.html#field-intensity">Intensity</a></code> is the exponent on visibility (0..8); <code><a href="SsaoSettings.html#field-thickness">Thickness</a></code> is the horizon search's thickness heuristic (0..1). Pad0 to <code><a href="SsaoSettings.html#field-pad2">Pad2</a></code> are padding: leave them 0.</p>

## Syntax

```csharp
public struct SsaoSettings
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-enabled"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Enabled</code></td><td><p>Dim ambient light where surfaces meet.</p></td></tr>
<tr id="field-intensity"><td><code class="signature"><span class="k">float</span> Intensity</code></td><td><p>How much to darken corners and contact points. Start at 1 or use 0 for no darkening.</p></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-radius"><td><code class="signature"><span class="k">float</span> Radius</code></td><td><p>How far to look for objects that block ambient light, in metres.</p></td></tr>
<tr id="field-thickness"><td><code class="signature"><span class="k">float</span> Thickness</code></td><td><p>How much objects near the edge of the radius still darken a corner. Raise it for darker corners.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="SsaoSettings.html">SsaoSettings</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: on, radius 1 m, intensity 1, thickness 0.5.</p></td></tr>
</tbody>
</table>
