---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# GroundState
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Where a character stands: on walkable ground, on ground too steep to walk, touching something that does not hold it up, or in the air.</p>

## Syntax

```csharp
public enum GroundState : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-onground"><td><code>OnGround</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-onsteepground"><td><code>OnSteepGround</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-notsupported"><td><code>NotSupported</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-inair"><td><code>InAir</code></td><td><code>3</code></td><td></td></tr>
</tbody>
</table>
