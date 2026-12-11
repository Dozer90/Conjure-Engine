---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# LightType
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The kind of a light: Directional (parallel rays from far away, like the sun), <code><a href="LightType.html#member-point">Point</a></code> (every direction from one point) or <code><a href="LightType.html#member-spot">Spot</a></code> (a cone from one point).</p>

## Syntax

```csharp
public enum LightType : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-directional"><td><code>Directional</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-point"><td><code>Point</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-spot"><td><code>Spot</code></td><td><code>2</code></td><td></td></tr>
</tbody>
</table>
