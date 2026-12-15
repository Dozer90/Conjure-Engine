---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Light
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A light, shining from its entity; its settings are in <code><a href="LightData.html">LightData</a></code>.</p>

## Syntax

```csharp
public struct Light : IComponent
```

<!-- doc-content:notes:start -->
How bright a light looks depends on the camera's exposure too: the notes of [`LightData`](LightData.md) give the
intensities Conjure's scenes use and the exposure each scale needs.
<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-lightdata"><td><code class="signature"><a href="LightData.html">LightData</a> LightData</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="Light.html">Light</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults (<code><a href="LightData.html#property-default">LightData.Default</a></code>).</p></td></tr>
</tbody>
</table>
