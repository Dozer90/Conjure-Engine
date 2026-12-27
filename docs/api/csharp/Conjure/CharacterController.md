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

<p>The character controller facade of an entity: the desired velocity and the step's ground report through <code>physics_character_*</code>, which need a <code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code> on the entity (<code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing) otherwise; <code><a href="CharacterController.html#property-data">Data</a></code> goes through <code><a href="Entity.html#function-getcomponent">Entity.GetComponent</a></code> / SetComponent and throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> instead). <code><a href="CharacterController.html#property-isgrounded">IsGrounded</a></code> never throws. On an entity <code><a href="Entity.html#function-create">Entity.Create</a></code> or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope <code><a href="CharacterController.html#function-move">Move</a></code> and the <code><a href="CharacterController.html#property-data">Data</a></code> setter never throw: they are kept and made in call order once the scope closed and the entity exists (a failure then is logged at ERROR); <code><a href="CharacterController.html#property-velocity">Velocity</a></code> and the <code><a href="CharacterController.html#property-data">Data</a></code> getter throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then.</p>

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
<tr id="property-velocity"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Velocity { <span class="k">get</span>; }</code></td><td><p>The velocity the last step achieved, without the horizontal velocity the ground added to it: relative to the ground while the character is grounded, and in the air relative to the motion the ground it left gave it (the same as the world velocity after leaving ground that stood still). On a moving platform a character that stands still reads Vector3.Zero. The vertical part is not made relative: on a lift that rises, or sinks slower than 0.1 m/s, it reads the lift's vertical velocity. On a lift that sinks faster the vertical part is left unchanged (zero for a character that stands still) and <code><a href="../Conjure.Components/CharacterFlags.html#member-sticktofloor">CharacterFlags.StickToFloor</a></code> steps the character down after the lift, one step of the lift's motion behind.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Move` {#function-move}

<div class="function-declaration" id="function-move-1"><pre><code><span class="k">public</span> <span class="k">void</span> Move(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> velocity)</code></pre></div>

<p>Sets the velocity the next fixed step tries to achieve. It is the character's own velocity: while the character is grounded, the step adds the horizontal velocity of the ground under it, so on a moving platform Vector3.Zero stands still on the platform and a jump keeps the platform's speed until the character touches ground again.</p>
