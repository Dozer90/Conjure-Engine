---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# MotionType
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How a rigid body moves: Static never moves, <code><a href="MotionType.html#member-kinematic">Kinematic</a></code> follows its transform or velocity and pushes dynamic bodies aside, <code><a href="MotionType.html#member-dynamic">Dynamic</a></code> is simulated (forces, gravity and collisions move it).</p>

## Syntax

```csharp
public enum MotionType : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-static"><td><code>Static</code></td><td><code>0</code></td><td><p>A fixed object, such as a wall or the floor.</p></td></tr>
<tr id="member-kinematic"><td><code>Kinematic</code></td><td><code>1</code></td><td><p>A body you move by script, such as a lift that carries other objects.</p></td></tr>
<tr id="member-dynamic"><td><code>Dynamic</code></td><td><code>2</code></td><td><p>A body that responds to gravity, forces, and collisions.</p></td></tr>
</tbody>
</table>
