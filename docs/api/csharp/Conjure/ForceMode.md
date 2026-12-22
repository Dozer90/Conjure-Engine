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

<p>How <code><a href="Rigidbody.html#function-addforce">Rigidbody.AddForce</a></code> and AddForceAtPosition apply their vector. Force and <code><a href="ForceMode.html#member-acceleration">Acceleration</a></code> act over the next fixed step. Impulse and <code><a href="ForceMode.html#member-velocitychange">VelocityChange</a></code> apply at its start. Force and <code><a href="ForceMode.html#member-impulse">Impulse</a></code> depend on the body's mass. Acceleration and <code><a href="ForceMode.html#member-velocitychange">VelocityChange</a></code> specify the change in motion directly. They use the mass set at the call or, if <code><a href="../Conjure.Components/RigidBodyData.html#field-mass">RigidBodyData.Mass</a></code> is zero, the mass of the collider at the next physics step. AddTorque takes <code><a href="ForceMode.html#member-force">Force</a></code> and <code><a href="ForceMode.html#member-impulse">Impulse</a></code> only.</p>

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
