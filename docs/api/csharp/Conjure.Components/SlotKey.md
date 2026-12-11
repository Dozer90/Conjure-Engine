---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SlotKey
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A key into one of the engine's slot tables: the slot's index and the generation the slot had when the key was issued, so a key to a reused slot is told apart (8 bytes). The all-zero key is <code>null</code>.</p>

## Syntax

```csharp
public struct SlotKey
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-generation"><td><code class="signature"><span class="k">uint</span> Generation</code></td><td></td></tr>
<tr id="field-index"><td><code class="signature"><span class="k">uint</span> Index</code></td><td></td></tr>
</tbody>
</table>
