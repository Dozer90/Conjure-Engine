---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# RigidBodyFlags
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Switches of a rigid body: continuous collision for fast bodies, a kinematic body that follows its transform instead of its velocity, sleeping, starting asleep, rotation and translation locks, and gyroscopic force.</p>

## Syntax

```csharp
[Flags]
public enum RigidBodyFlags : ushort
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-continuouscollision"><td><code>ContinuousCollision</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-kinematicmoveswithtransform"><td><code>KinematicMovesWithTransform</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-allowsleeping"><td><code>AllowSleeping</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-startasleep"><td><code>StartAsleep</code></td><td><code>8</code></td><td></td></tr>
<tr id="member-lockrotation"><td><code>LockRotation</code></td><td><code>16</code></td><td></td></tr>
<tr id="member-lockrotationx"><td><code>LockRotationX</code></td><td><code>32</code></td><td></td></tr>
<tr id="member-lockrotationy"><td><code>LockRotationY</code></td><td><code>64</code></td><td></td></tr>
<tr id="member-lockrotationz"><td><code>LockRotationZ</code></td><td><code>128</code></td><td></td></tr>
<tr id="member-locktranslationx"><td><code>LockTranslationX</code></td><td><code>256</code></td><td></td></tr>
<tr id="member-locktranslationy"><td><code>LockTranslationY</code></td><td><code>512</code></td><td></td></tr>
<tr id="member-locktranslationz"><td><code>LockTranslationZ</code></td><td><code>1024</code></td><td></td></tr>
<tr id="member-usegyroscopicforce"><td><code>UseGyroscopicForce</code></td><td><code>2048</code></td><td></td></tr>
</tbody>
</table>
