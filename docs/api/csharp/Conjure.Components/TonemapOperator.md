---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# TonemapOperator
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The curve that maps HDR to the display.</p>

## Syntax

```csharp
public enum TonemapOperator : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-acesfitted"><td><code>AcesFitted</code></td><td><code>0</code></td><td><p>Fit bright colours to the screen with a film-like contrast curve.</p></td></tr>
<tr id="member-reinhardextended"><td><code>ReinhardExtended</code></td><td><code>1</code></td><td><p>Use ReinhardWhitePoint to choose which brightness reaches white.</p></td></tr>
<tr id="member-agx"><td><code>AgX</code></td><td><code>2</code></td><td><p>Use the <code><a href="TonemapOperator.html#member-agx">AgX</a></code> contrast curve. Choose a colour style with <code><a href="AgxLook.html">AgxLook</a></code>.</p></td></tr>
<tr id="member-none"><td><code>None</code></td><td><code>3</code></td><td><p>No curve: values above 1 clip.</p></td></tr>
</tbody>
</table>
