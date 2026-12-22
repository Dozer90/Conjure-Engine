---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Transform
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The transform facade of an entity: the local pose through <code>transform_get_local</code> / <code>set_local</code>, the world pose through <code>transform_get_world</code> / <code>set_world</code> (composed up the parent chain by native) and the hierarchy edits of <code>transform_set_parent_ex</code>. Position, <code><a href="Transform.html#property-rotation">Rotation</a></code> and <code><a href="Transform.html#property-scale">Scale</a></code> are two native calls each (a get and a set); batch edits through <code><a href="Transform.html#property-local">Local</a></code>. Forward, <code><a href="Transform.html#property-right">Right</a></code> and <code><a href="Transform.html#property-up">Up</a></code> are the local axes in parent space, <code><a href="Transform.html#property-worldforward">WorldForward</a></code>, <code><a href="Transform.html#property-worldright">WorldRight</a></code> and <code><a href="Transform.html#property-worldup">WorldUp</a></code> the same axes in world space. Every pose getter and setter, the axes and <code><a href="Transform.html#function-setparent">SetParent</a></code> throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> on a dead entity; <code><a href="../Conjure.Components/Parent.html">Parent</a></code>, <code><a href="Transform.html#property-childcount">ChildCount</a></code> and <code><a href="Transform.html#function-getchildren">GetChildren</a></code> answer Null / 0. On an entity <code><a href="Entity.html#function-create">Entity.Create</a></code> or <code><a href="Prefab.html#function-instantiate">Prefab.Instantiate</a></code> reserved in the current <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> scope the writes (the pose setters, <code><a href="Transform.html#function-setparent">SetParent</a></code>, <code><a href="Transform.html#function-translate">Translate</a></code>, <code><a href="Transform.html#function-rotate">Rotate</a></code> and <code><a href="Transform.html#function-lookat">LookAt</a></code>; also <code><a href="Transform.html#function-setparent">SetParent</a></code> to such a parent) never throw: they are kept and made in call order once the scope closed and the entity exists, after every component request of the scope, so they see the pose those requests gave it. The getters and axes throw <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> until then. On a live entity a pose write throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite position or scale, or a rotation that is non-finite or at most 1e-6 long. A local edit may keep an existing invalid rotation bit for bit. On a reserved entity the check runs at scope close and logs failures.</p>

## Syntax

```csharp
public readonly struct Transform
```

<!-- doc-content:notes:start -->
Parent an entity with [`SetParent`](#function-setparent). A script can also write the
[`Parent`](../Conjure.Components/Parent.md) component itself, with `Entity.AddComponent`, `Entity.SetComponent` or
`Entity.RemoveComponent`, but that is not the way to parent. Each such write makes the Console show a warning under
the category `bindings`, at most once a frame, naming the entity by its index and generation:

```text
a script wrote the Parent component of entity <index:generation>; use Transform.SetParent(parent, keepWorld, index) to parent entities (reported once per frame)
```

Adding or removing the component is repaired: the engine updates the parent's list of children and the entity's depth
in the hierarchy. Setting a new value on an existing `Parent` component changes the link without that repair, so the
children of the old and new parents, and the entity's depth, can be wrong. `SetParent` does all of this at once, keeps
the world pose when you ask it to, and places the entity among its siblings.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-transform-1"><td><code class="signature">Transform(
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
<tr id="property-childcount"><td><code class="signature"><span class="k">int</span> ChildCount { <span class="k">get</span>; }</code></td><td><p>The number of children (0 for a dead entity).</p></td></tr>
<tr id="property-forward"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Forward { <span class="k">get</span>; }</code></td><td><p>The local -Z axis in parent space, from the local <code><a href="Transform.html#property-rotation">Rotation</a></code> (the engine is right-handed, Y up, -Z forward). For a child of a rotated parent it is not the world direction; that is <code><a href="Transform.html#property-worldforward">WorldForward</a></code>.</p></td></tr>
<tr id="property-interpolated"><td><code class="signature"><a href="TransformData.html">TransformData</a> Interpolated { <span class="k">get</span>; }</code></td><td><p>The pose of the last fixed step that physics wrote for the entity (<code><a href="../Conjure.Components/InterpolatedTransform.html#field-current">InterpolatedTransform.Current</a></code>). An entity with a <code><a href="../Conjure.Components/RigidBodyData.html">RigidBodyData</a></code> or a <code><a href="../Conjure.Components/CharacterControllerData.html">CharacterControllerData</a></code> that physics does not move gives its <code><a href="Transform.html#property-world">World</a></code> transform, which is where it is drawn: one whose body is not made yet (its collider is still loading or missing) and one whose body is static. Throws <code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>(ComponentMissing) for an entity with neither component.</p></td></tr>
<tr id="property-local"><td><code class="signature"><a href="TransformData.html">TransformData</a> Local { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The pose relative to the parent (or to the world for a root). Position and scale must be finite. A non-finite rotation or one at most 1e-6 long throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> unless it matches the existing local rotation bit for bit. This lets <code><a href="Transform.html#property-position">Position</a></code>, <code><a href="Transform.html#property-scale">Scale</a></code> and <code><a href="Transform.html#function-translate">Translate</a></code> work on an object whose rotation needs repair. Other rotations outside the unit tolerance are normalised.</p></td></tr>
<tr id="property-parent"><td><code class="signature"><a href="Entity.html">Entity</a> Parent { <span class="k">get</span>; }</code></td><td><p>The parent entity, or <code><a href="Entity.html#field-null">Entity.Null</a></code> for a root (and for a dead entity).</p></td></tr>
<tr id="property-position"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Position { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-right"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Right { <span class="k">get</span>; }</code></td><td><p>The local +X axis in parent space, from the local <code><a href="Transform.html#property-rotation">Rotation</a></code>; <code><a href="Transform.html#property-worldright">WorldRight</a></code> is the world direction.</p></td></tr>
<tr id="property-rotation"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> Rotation { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-scale"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Scale { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td></td></tr>
<tr id="property-up"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Up { <span class="k">get</span>; }</code></td><td><p>The local +Y axis in parent space, from the local <code><a href="Transform.html#property-rotation">Rotation</a></code>; <code><a href="Transform.html#property-worldup">WorldUp</a></code> is the world direction.</p></td></tr>
<tr id="property-world"><td><code class="signature"><a href="TransformData.html">TransformData</a> World { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The world pose: the locals composed up the parent chain; setting it rewrites the local so the world pose becomes <code>value</code>. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component is non-finite or the rotation length is at most 1e-6. Rotations outside the unit tolerance are normalised.</p></td></tr>
<tr id="property-worldforward"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> WorldForward { <span class="k">get</span>; }</code></td><td><p>The local -Z axis in world space: the -Z basis vector of <code><a href="Transform.html#property-worldmatrix">WorldMatrix</a></code>, normalised, so every rotation up the parent chain counts. It is the direction <code><a href="Transform.html#function-lookat">LookAt</a></code> aims, except that a negative world scale on Z mirrors it; a zero world scale on Z gives Vector3.Zero (only an exact zero: a tiny scale still gives a unit axis). Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity.</p></td></tr>
<tr id="property-worldmatrix"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.matrix4x4">Matrix4x4</a> WorldMatrix { <span class="k">get</span>; }</code></td><td><p>The world matrix (<code><a href="../Conjure.Components/WorldTransform.html">WorldTransform</a></code>): the local transform combined with those of all the parents.</p></td></tr>
<tr id="property-worldright"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> WorldRight { <span class="k">get</span>; }</code></td><td><p>The local +X axis in world space (<code><a href="Transform.html#property-worldmatrix">WorldMatrix</a></code>, normalised; mirrored by a negative world scale on X, Vector3.Zero only for an exactly zero one). Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity.</p></td></tr>
<tr id="property-worldup"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> WorldUp { <span class="k">get</span>; }</code></td><td><p>The local +Y axis in world space (<code><a href="Transform.html#property-worldmatrix">WorldMatrix</a></code>, normalised; mirrored by a negative world scale on Y, Vector3.Zero only for an exactly zero one). Throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code> for a dead entity.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `GetChildren` {#function-getchildren}

<div class="function-declaration" id="function-getchildren-1"><pre><code><span class="k">public</span> <span class="k">int</span> GetChildren(
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; children)</code></pre></div>

<p>Copies up to <code>children.Length</code> children in sibling order and returns the total number of children (more than written when the span is short; 0 for a dead entity).</p>

#### `LookAt` {#function-lookat}

<div class="function-declaration" id="function-lookat-1"><pre><code><span class="k">public</span> <span class="k">void</span> LookAt(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> target,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a>? up = <span class="k">null</span>)</code></pre></div>

<p>Rotates the entity in world space so its forward axis points at <code>target</code> (no-op when the target is the entity's own position): <code><a href="Transform.html#property-worldforward">WorldForward</a></code> then points at <code>target</code> unless a negative world scale on Z mirrors it (see <code><a href="Transform.html#property-worldforward">WorldForward</a></code>); <code><a href="Transform.html#property-forward">Forward</a></code> does so only for a root.</p>

#### `Rotate` {#function-rotate}

<div class="function-declaration" id="function-rotate-1"><pre><code><span class="k">public</span> <span class="k">void</span> Rotate(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation)</code></pre></div>

<p>Applies <code>rotation</code> after the current local rotation. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if the resulting rotation is non-finite, including for a zero quaternion.</p>

#### `SetParent` {#function-setparent}

<div class="function-declaration" id="function-setparent-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetParent(
    <a href="Entity.html">Entity</a> parent,
    <span class="k">bool</span> keepWorld = <span class="k">true</span>,
    <span class="k">int</span> index = -<span class="mi">1</span>)</code></pre></div>

<p>Reparents the entity (<code><a href="Entity.html#field-null">Entity.Null</a></code> detaches it to a root) at sibling position <code>index</code> (-1 appends), keeping its world pose when <code>keepWorld</code> is set and its local pose otherwise. Inside a query scope the edit is deferred to the scope end.</p>

#### `Translate` {#function-translate}

<div class="function-declaration" id="function-translate-1"><pre><code><span class="k">public</span> <span class="k">void</span> Translate(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> delta)</code></pre></div>

<p>Moves the local position by <code>delta</code>.</p>
