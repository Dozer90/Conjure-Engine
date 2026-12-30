---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# CharacterController
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Controls an entity's movement and reports the ground under its feet. Without <code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code>, <code><a href="CharacterController.html#property-isgrounded">IsGrounded</a></code> and <code><a href="CharacterController.html#function-tryjump">TryJump</a></code> return <code>false</code>, <code><a href="CharacterController.html#function-move">Move</a></code> and <code><a href="CharacterController.html#property-velocity">Velocity</a></code> throw <code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing), and <code><a href="CharacterController.html#property-data">Data</a></code> throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> through <code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> or <code><a href="Entity.html#function-setcomponent">Entity.SetComponent</a></code>. On an entity reserved by <code><a href="Entity.html#function-create">Entity.Create</a></code> or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> in a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code>, <code><a href="CharacterController.html#function-move">Move</a></code> and the <code><a href="CharacterController.html#property-data">Data</a></code> setter wait until the scope closes and the entity exists. They run in call order and log a failure at ERROR. Velocity and the <code><a href="CharacterController.html#property-data">Data</a></code> getter throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then.</p>

## Syntax

```csharp
public readonly struct CharacterController
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-charactercontroller-1"><td><code class="signature">CharacterController(
    <a href="Entity.html">Entity</a> entity)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-data"><td><code class="signature"><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a> Data { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The <code>character_controller</code> component itself; the setter writes it back through <code>component_set</code>. Both throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity and <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when the entity has no character controller (<code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent).</p></td></tr>
<tr id="property-enabled"><td><code class="signature"><span class="k">bool</span> Enabled { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The character controller's own switch. Returns <code>false</code> if absent. Writes during a query take effect when its outermost scope closes. Setting it throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity or <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> if the component is missing.</p></td></tr>
<tr id="property-exists"><td><code class="signature"><span class="k">bool</span> Exists { <span class="k">get</span>; }</code></td><td><p>True when the entity carries a character controller; <code>false</code> in a world without the physics components (a build without physics), where <code><a href="Entity.html#function-hascomponent">Entity.HasComponent</a></code>&lt;<code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code>&gt; throws.</p></td></tr>
<tr id="property-isgrounded"><td><code class="signature"><span class="k">bool</span> IsGrounded { <span class="k">get</span>; }</code></td><td><p>True when the last step left the character on walkable ground; <code>false</code> otherwise, for a dead entity and for an entity without a controller.</p></td></tr>
<tr id="property-velocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Velocity { <span class="k">get</span>; }</code></td><td><p>The velocity the last step achieved, excluding any sideways speed the ground added or the character kept on leaving it. With RideMovingGround on, standing still on a platform moving horizontally reads Vector3.Zero. With the default settings, a character standing on a rising lift or one sinking slower than 0.1 m/s reads the lift's vertical velocity. If it sinks faster, the vertical part stays unchanged (zero at rest) and <code><a href="../Conjure.Components/CharacterFlags.html#member-sticktofloor">CharacterFlags.StickToFloor</a></code> follows the lift down one step behind.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Move` {#function-move}

<div class="function-declaration" id="function-move-1"><pre><code><span class="k">public</span> <span class="k">void</span> Move(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> velocity)</code></pre></div>

<p>Sets the character's own velocity for the next fixed step. With RideMovingGround on, the ground adds its sideways speed, so Vector3.Zero lets a platform carry the character. WhenLeavingAPlatform chooses how much speed a jump keeps. KeepSidewaysSpeed is the default. KeepAllSpeed includes a lift's rise and fall, KeepAllButDownwardSpeed leaves out the fall, and DropSpeed keeps none. Turning RideMovingGround off stops the carry regardless of that choice.</p>

#### `TryJump` {#function-tryjump}

<div class="function-declaration" id="function-tryjump-1"><pre><code><span class="k">public</span> <span class="k">bool</span> TryJump(
    <span class="k">float</span> speed)</code></pre></div>

<p>Requests a jump at speed metres per second straight up. Returns <code>true</code> if the last fixed step left you on walkable ground and this is the first request for the next step. Returns <code>false</code> in the air or without a live controller. A zero, negative, or non-finite speed throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code>. Call from OnUpdate or OnFixedUpdate. Move still steers sideways in either order. WhenLeavingAPlatform chooses how much of the platform's current speed to add if RideMovingGround is on. Losing support, dropping through, switching off, or teleporting can cancel a request before take-off. A ceiling can still stop you.</p>
