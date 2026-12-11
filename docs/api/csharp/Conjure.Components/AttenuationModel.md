---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# AttenuationModel
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How a spatial sound gets quieter with distance from the listener: not at all (<code><a href="AttenuationModel.html#member-none">None</a></code>), or along an inverse, linear or exponential curve.</p>

## Syntax

```csharp
public enum AttenuationModel : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-inverse"><td><code>Inverse</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-linear"><td><code>Linear</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-exponential"><td><code>Exponential</code></td><td><code>3</code></td><td></td></tr>
</tbody>
</table>
