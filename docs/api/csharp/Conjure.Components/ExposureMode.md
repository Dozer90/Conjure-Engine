---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ExposureMode
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Metered (automatic) or fixed (manual) exposure.</p>

## Syntax

```csharp
public enum ExposureMode : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-automatic"><td><code>Automatic</code></td><td><code>0</code></td><td><p>The exposure follows the scene's metered luminance between MinEv100 and MaxEv100.</p></td></tr>
<tr id="member-manual"><td><code>Manual</code></td><td><code>1</code></td><td><p>The exposure is ManualEv100.</p></td></tr>
</tbody>
</table>
