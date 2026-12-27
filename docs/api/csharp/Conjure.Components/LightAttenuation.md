---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# LightAttenuation
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How a point light fades from its inner range to the edge of its reach.</p>

## Syntax

```csharp
public enum LightAttenuation : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-natural"><td><code>Natural</code></td><td><code>0</code></td><td><p>Brightness falls with the square of the distance and fades to zero at the edge.</p></td></tr>
<tr id="member-smooth"><td><code>Smooth</code></td><td><code>1</code></td><td><p>Brightness fades smoothly at a rate set by Falloff.</p></td></tr>
</tbody>
</table>
