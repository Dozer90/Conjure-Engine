---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# CharacterFlags
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Switches of a character: stick to the floor when stepping down, walk up stairs, apply gravity while not on the ground, and keep walking while an object no heavier than the character lies on its head.</p>

## Syntax

```csharp
[Flags]
public enum CharacterFlags : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-sticktofloor"><td><code>StickToFloor</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-walkstairs"><td><code>WalkStairs</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-applygravity"><td><code>ApplyGravity</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-walkunderobjects"><td><code>WalkUnderObjects</code></td><td><code>8</code></td><td><p>Walks on at its full speed while an object no heavier than the character lies on its head. Without it, the object holds the character back as it would any other body.</p></td></tr>
</tbody>
</table>
