---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Rigidbody
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The rigid body facade of an entity: velocities, forces and kinematic moves through the <code>physics_*</code> entries, which need a <code><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a></code> on the entity (<code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing) otherwise; <code><a href="Rigidbody.html#property-data">Data</a></code> goes through <code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent and throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> instead) and a physics world (<code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> when physics is off). A request the entity's kind of body cannot take is an <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> (native WRONG_BODY_KIND): a force or torque on a body that is not dynamic, a velocity on a static body, <code><a href="Rigidbody.html#function-movekinematic">MoveKinematic</a></code> on anything but a kinematic body that does not follow its transform, and all of these on an entity that also carries a character controller. The kind is the one the <code>rigid_body</code> component describes now, so a motion type set this frame already counts; a body the engine has not created yet (added since the last fixed step) accepts every request and drops, with a count, what it cannot take. <code><a href="Rigidbody.html#property-issleeping">IsSleeping</a></code> never throws. On an entity <code><a href="Entity.html#function-create">Entity.Create</a></code> or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the requests and setters never throw: they are kept and made in call order once the scope closed and the entity exists (a failure then is logged at ERROR); the getters throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then.</p>

## Syntax

```csharp
public readonly struct Rigidbody
```

<!-- doc-content:notes:start -->
## Put A Body To Sleep

For a stack of crates that should start at rest, tick **Start Asleep** in the **Rigid Body** flags
before Play. To put an existing dynamic body to sleep, call `Sleep()`. Attach this script to a crate,
press S to put it to sleep, and press W to wake it.

```csharp
using Conjure;

namespace Game;

public sealed class RestCrate : ScriptBehaviour
{
    protected override void OnUpdate(float deltaTime)
    {
        Rigidbody crate = new Rigidbody(Entity);
        if (Input.IsKeyPressed(Key.S))
        {
            crate.Sleep();
        }
        if (Input.IsKeyPressed(Key.W))
        {
            crate.WakeUp();
        }
    }
}
```

Read `IsSleeping` after the next physics step. If you also change
[which objects collide](Physics.md#let-a-shot-pass-through-its-team), set that rule first, then call
`Sleep()`. Movement of the support, a change of gravity, or a later `WakeUp()` can wake the crate.
The creation flag is `RigidBodyFlags.StartAsleep` in `Conjure.Components`.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-rigidbody-1"><td><code class="signature">Rigidbody(
    <a href="Entity.html">Entity</a> entity)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The entity whose rigid body you move or read through this <code><a href="Rigidbody.html">Rigidbody</a></code>.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-angularvelocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> AngularVelocity { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-data"><td><code class="signature"><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a> Data { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The <code>rigid_body</code> component itself (mass, damping, flags, runtime velocities); the setter writes it back through <code>component_set</code>. Both throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity has no rigid body (<code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent).</p></td></tr>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The rigid body's own switch. Returns <code>false</code> if absent. Writes during a query take effect when its outermost scope closes. Setting it throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if the component is missing.</p></td></tr>
<tr id="property-exists"><td><code class="signature"><span class="k">bool</span> Exists { <span class="k">get</span>; }</code></td><td><p>True when the entity carries a rigid body; <code>false</code> in a world without the physics components (a build without physics), where <code><a href="Entity.html#function-hascomponent">Entity.HasComponent</a></code>&lt;<code><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a></code>&gt; throws.</p></td></tr>
<tr id="property-issleeping"><td><code class="signature"><span class="k">bool</span> IsSleeping { <span class="k">get</span>; }</code></td><td><p>True when the body is asleep; <code>false</code> for a dead entity or one without a body.</p></td></tr>
<tr id="property-linearvelocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> LinearVelocity { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `AddForce` {#function-addforce}

<div class="function-declaration" id="function-addforce-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddForce(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> force,
    <a href="ForceMode.html">ForceMode</a> mode = ForceMode.Force)</code></pre></div>

<p>Applies a force, impulse, velocity change or acceleration at the centre of mass in the next fixed step. All four modes work when the collider supplies the mass, even on the frame you create the body. Dynamic bodies only (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> otherwise).</p>

#### `AddForceAtPosition` {#function-addforceatposition}

<div class="function-declaration" id="function-addforceatposition-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddForceAtPosition(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> force,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> worldPoint,
    <a href="ForceMode.html">ForceMode</a> mode = ForceMode.Force)</code></pre></div>

<p>Applies a force at a world point, which can also produce torque. All four modes work when the collider supplies the mass. Dynamic bodies only (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> otherwise).</p>

#### `AddTorque` {#function-addtorque}

<div class="function-declaration" id="function-addtorque-1"><pre><code><span class="k">public</span> <span class="k">void</span> AddTorque(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> torque,
    <a href="ForceMode.html">ForceMode</a> mode = ForceMode.Force)</code></pre></div>

<p>Applies a torque (Force or Impulse only; the other modes are <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>). Dynamic bodies only (<code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> otherwise).</p>

#### `MoveKinematic` {#function-movekinematic}

<div class="function-declaration" id="function-movekinematic-1"><pre><code><span class="k">public</span> <span class="k">void</span> MoveKinematic(
    <span class="k">in</span> <a href="TransformData.html">TransformData</a> target)</code></pre></div>

<p>Moves a kinematic body to <code>target</code> over the next fixed step (velocity-driven, pushes dynamic bodies). The body stops at <code>target</code> after that step: the velocity the move gave it is zeroed, unless a velocity is set (or a new move made) after this call, or the body is made dynamic before the next step. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a static or dynamic body and for a kinematic body with KINEMATIC_MOVES_WITH_TRANSFORM, which is moved by writing its <code><a href="Transform.html">Transform</a></code>. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component is non-finite or the rotation length is at most 1e-6. Rotations outside the unit tolerance are normalised.</p>

#### `Sleep` {#function-sleep}

<div class="function-declaration" id="function-sleep-1"><pre><code><span class="k">public</span> <span class="k">void</span> Sleep()</code></pre></div>

<p>Requests sleep at the next physics step. A later <code><a href="Rigidbody.html#function-wakeup">WakeUp</a></code>, a change of gravity, or movement of a support can wake the body again. Static bodies are already asleep.</p>

#### `Teleport` {#function-teleport}

<div class="function-declaration" id="function-teleport-1"><pre><code><span class="k">public</span> <span class="k">void</span> Teleport(
    <span class="k">in</span> <a href="TransformData.html">TransformData</a> target)</code></pre></div>

<p>Sets the body pose at once, without sweeping. Works for every kind of body. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component is non-finite or the rotation length is at most 1e-6. Rotations outside the unit tolerance are normalised.</p>

#### `WakeUp` {#function-wakeup}

<div class="function-declaration" id="function-wakeup-1"><pre><code><span class="k">public</span> <span class="k">void</span> WakeUp()</code></pre></div>

<p>Wakes a sleeping body; does nothing for a static body, which cannot be woken (<code><a href="Rigidbody.html#property-issleeping">IsSleeping</a></code> stays <code>true</code>).</p>
