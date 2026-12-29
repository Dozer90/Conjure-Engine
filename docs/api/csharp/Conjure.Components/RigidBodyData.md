---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# RigidBodyData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A rigid body: how the entity moves (<code><a href="MotionType.html">MotionType</a></code>), its mass, damping, gravity factor and speed limit. <code><a href="RigidBodyData.html#field-linearvelocity">LinearVelocity</a></code>, <code><a href="RigidBodyData.html#field-angularvelocity">AngularVelocity</a></code> and <code><a href="RigidBodyData.html#field-issleeping">IsSleeping</a></code> are written back by every physics step; change them through the <code><a href="../Conjure/Rigidbody.html">Rigidbody</a></code> facade. The velocities are the ones the body has: zero while it is Static, and the velocity of its last move while it is Kinematic and follows its transform. A Static body that is released starts at rest, unless a velocity is set with the change (in the same data, or through <code><a href="../Conjure/Rigidbody.html">Rigidbody</a></code> after it); one written into a Static body's data is dropped. A carried body that is let go keeps the velocity of its last move, as a thrown thing does, unless another is set with the change; from the step after a teleport it shows no velocity, and let go then it starts at rest where it was put (a Dynamic body then falls as usual). A body asleep on something that is moved, resized, made a trigger, put on another layer or destroyed wakes and falls, and so does one resting on a Kinematic body that starts to move.</p>

## Syntax

```csharp
public struct RigidBodyData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-angulardamping"><td><code class="signature"><span class="k">float</span> AngularDamping</code></td><td><p>How quickly the body loses spin on its own, per second. Zero turns off this drag.</p></td></tr>
<tr id="field-angularvelocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> AngularVelocity</code></td><td><p>Spin around the three axes in radians per second. Use <code><a href="../Conjure/Rigidbody.html">Rigidbody</a></code> to change it during play.</p></td></tr>
<tr id="field-flags"><td><code class="signature"><a href="RigidBodyFlags.html">RigidBodyFlags</a> Flags</code></td><td><p>Combine <code><a href="RigidBodyFlags.html">RigidBodyFlags</a></code> to control sleeping, fast collisions, and which axes can move or turn. Leave at least one direction of movement or rotation free or all the locks are ignored.</p></td></tr>
<tr id="field-gravityfactor"><td><code class="signature"><span class="k">float</span> GravityFactor</code></td><td><p>Multiply gravity for this body. Use 1 for normal gravity or 0 for weightlessness.</p></td></tr>
<tr id="field-issleeping"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> IsSleeping</code></td><td><p>True while a moving body rests. The running game fills it in, so writing it changes nothing. Use <code><a href="../Conjure/Rigidbody.html#function-sleep">Rigidbody.Sleep</a></code> or <code><a href="../Conjure/Rigidbody.html#function-wakeup">Rigidbody.WakeUp</a></code> instead.</p></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">byte</span> Layer</code></td><td><p>The collision layer number. Set which layers meet under Layers in Project Settings.</p></td></tr>
<tr id="field-lineardamping"><td><code class="signature"><span class="k">float</span> LinearDamping</code></td><td><p>How quickly the body loses speed on its own, per second. Zero turns off this drag.</p></td></tr>
<tr id="field-linearvelocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> LinearVelocity</code></td><td><p>Velocity along the three axes in metres per second. Use <code><a href="../Conjure/Rigidbody.html">Rigidbody</a></code> to change it during play.</p></td></tr>
<tr id="field-mass"><td><code class="signature"><span class="k">float</span> Mass</code></td><td><p>Mass in kilograms. Set it to zero to calculate the mass from the colliders.</p></td></tr>
<tr id="field-maxlinearvelocity"><td><code class="signature"><span class="k">float</span> MaxLinearVelocity</code></td><td><p>The speed limit in metres per second, 500 by default. Zero holds the body in place instead of removing the limit.</p></td></tr>
<tr id="field-motiontype"><td><code class="signature"><a href="MotionType.html">MotionType</a> MotionType</code></td><td><p>Choose whether the body stays fixed, follows your script, or moves under forces.</p></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td><p>Reserved. Leave at zero.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="RigidBodyData.html">RigidBodyData</a> Default { <span class="k">get</span>; }</code></td><td><p>The engine's defaults: a dynamic 1 kg body that may sleep.</p></td></tr>
</tbody>
</table>
