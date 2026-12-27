---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# PlatformLeave
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How much of the ground's speed a character keeps on a jump or a step off the edge.</p>

## Syntax

```csharp
public enum PlatformLeave : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-keepsidewaysspeed"><td><code>KeepSidewaysSpeed</code></td><td><code>0</code></td><td><p>Keeps the ground's speed along the ground, not its rise or fall. The default.</p></td></tr>
<tr id="member-keepallspeed"><td><code>KeepAllSpeed</code></td><td><code>1</code></td><td><p>Keeps the ground's whole speed: a rising lift throws a jump higher, a sinking one holds it back.</p></td></tr>
<tr id="member-keepallbutdownwardspeed"><td><code>KeepAllButDownwardSpeed</code></td><td><code>2</code></td><td><p>Keeps the ground's speed except its fall, so a sinking lift never makes a jump lower.</p></td></tr>
<tr id="member-dropspeed"><td><code>DropSpeed</code></td><td><code>3</code></td><td><p>Keeps none of the ground's speed.</p></td></tr>
</tbody>
</table>
