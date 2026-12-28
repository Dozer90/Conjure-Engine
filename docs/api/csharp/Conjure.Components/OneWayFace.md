---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# OneWayFace
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Choose which local face blocks movement. The collider's rotation turns the face with it.</p>

## Syntax

```csharp
public enum OneWayFace : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-off"><td><code>Off</code></td><td><code>0</code></td><td><p>Block from either side.</p></td></tr>
<tr id="member-up"><td><code>Up</code></td><td><code>1</code></td><td><p>Block from local +Y.</p></td></tr>
<tr id="member-down"><td><code>Down</code></td><td><code>2</code></td><td><p>Block from local -Y.</p></td></tr>
<tr id="member-right"><td><code>Right</code></td><td><code>3</code></td><td><p>Block from local +X.</p></td></tr>
<tr id="member-left"><td><code>Left</code></td><td><code>4</code></td><td><p>Block from local -X.</p></td></tr>
<tr id="member-forward"><td><code>Forward</code></td><td><code>5</code></td><td><p>Block from local -Z.</p></td></tr>
<tr id="member-back"><td><code>Back</code></td><td><code>6</code></td><td><p>Block from local +Z.</p></td></tr>
</tbody>
</table>
