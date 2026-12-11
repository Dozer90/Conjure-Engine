---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ForceMode
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How <code><a href="Rigidbody.html#function-addforce">Rigidbody.AddForce</a></code>, AddForceAtPosition and AddTorque apply their vector (<code>conjure_force_mode</code>): Force and <code><a href="ForceMode.html#member-acceleration">Acceleration</a></code> act over the next fixed step, <code><a href="ForceMode.html#member-impulse">Impulse</a></code> and <code><a href="ForceMode.html#member-velocitychange">VelocityChange</a></code> at once. The effect of <code><a href="ForceMode.html#member-force">Force</a></code> and <code><a href="ForceMode.html#member-impulse">Impulse</a></code> depends on the body's mass; <code><a href="ForceMode.html#member-acceleration">Acceleration</a></code> and <code><a href="ForceMode.html#member-velocitychange">VelocityChange</a></code> ignore it and need an explicit <code>rigid_body</code> mass. AddTorque takes <code><a href="ForceMode.html#member-force">Force</a></code> and <code><a href="ForceMode.html#member-impulse">Impulse</a></code> only.</p>

## Syntax

```csharp
public enum ForceMode : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-force"><td><code>Force</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-impulse"><td><code>Impulse</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-velocitychange"><td><code>VelocityChange</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-acceleration"><td><code>Acceleration</code></td><td><code>3</code></td><td></td></tr>
</tbody>
</table>
