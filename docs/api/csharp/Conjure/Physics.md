---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Physics
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Scene queries, gravity and the layer table through the <code>physics_*</code> entries. <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> when the build or the configuration has no physics. Queries return what they hit and never throw for "nothing hit"; a short span truncates and the full count comes back. A query without a mask tests every layer; an explicit mask is used as given, so <code><a href="LayerMask.html#field-none">LayerMask.None</a></code> hits nothing. Each query has an overload with a required <code><a href="QueryFlags.html">QueryFlags</a></code> (right after the hit or result parameter) that can include trigger volumes or exclude static bodies; the overloads without it skip trigger volumes and include static bodies (<code><a href="QueryFlags.html#member-none">QueryFlags.None</a></code>). A <code><a href="QueryFlags.html">QueryFlags</a></code> value outside the defined bits throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>. Pass a body in <code>ignore</code> to skip the whole body. Passing a joined child skips only that child's solid colliders and its own trigger volume. Other parts of the body still count.</p>

## Syntax

```csharp
public static class Physics
```

<!-- doc-content:notes:start -->
Gravity has a limit: a vector at most 1000 m/s² long, about 100 g. That is far beyond what any game needs and well
short of the values that would break the physics simulation. Setting [`Gravity`](#property-gravity) past the limit
throws `ArgumentException` and the gravity in effect stays, so a script that scales gravity keeps the length at
1000 or less, or catches the exception. The gravity in **Project Settings**, under **Physics**, has the same limit.

## Let A Shot Pass Through Its Team

Attach this script to a projectile. Put its team under a root named `Allies`. The root can be an
empty folder. Its children count, including separate bodies and colliders joined to a parent.

```csharp
using Conjure;

namespace Game;

public sealed class FriendlyShot : ScriptBehaviour
{
    protected override void OnStart()
    {
        Entity team = Conjure.Entity.Find("Allies");
        if (team.IsAlive && team != Entity)
        {
            Physics.IgnoreCollision(Entity, team);
        }
    }
}
```

The two objects must be distinct and alive. From the next physics step they neither collide nor
trigger each other. The rule follows the children as they enter or leave the folder. It ends when
either named object is destroyed. For a pooled shot, call
`Physics.IgnoreCollision(Entity, team, false)` while both still exist to restore the usual layer and
joint rules. Either order works. Queries still see both objects.

## Find Several Hits In One Sweep

Use `SphereCastAll`, `BoxCastAll`, or `CapsuleCastAll` to move a shape along a line and get the nearest
hit on each part. Press Space to list up to four objects or parts below this one.

```csharp
using System;
using System.Numerics;
using Conjure;

namespace Game;

public sealed class CheckBelow : ScriptBehaviour
{
    protected override void OnUpdate(float deltaTime)
    {
        if (!Input.IsKeyPressed(Key.Space))
        {
            return;
        }

        Span<RaycastHit> hits = stackalloc RaycastHit[4];
        int found = Physics.BoxCastAll(Transform.World.Position, new Vector3(0.5f),
            Quaternion.Identity, -Vector3.UnitY, 8.0f, hits, ignore: Entity);
        for (int i = 0; i < System.Math.Min(found, hits.Length); ++i)
        {
            Log.Info($"{hits[i].Part.Name} at {hits[i].Distance} m");
        }
    }
}
```

The box takes half extents, so this box is one metre across. The results come nearest first.
Starting overlaps have distance zero. At equal distance, deeper measured overlaps come first.
A touch at the start can still count when the depth cannot be measured. `Part` identifies the
object with the collider and `Entity` the object with the body.

Only the nearest hits that fit are written. The count can exceed the space you supplied, up to
the larger of 1,024 and the length of your span. Pass `Span<RaycastHit>.Empty` to count up to 1,024.
To include trigger volumes, pass `QueryFlags.IncludeTriggers` just after `hits`.
<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-gravity"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Gravity { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The world gravity (m/s^2); setting it takes effect at the next fixed step. Setting a vector longer than 1000 m/s^2 (about 100 g), or one with a NaN or infinite component, throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> and keeps the gravity in effect.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `BoxCast` {#function-boxcast}

<div class="function-declaration" id="function-boxcast-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> BoxCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Sweeps an oriented box along a ray; <code>false</code> when nothing is hit. Skips trigger volumes. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite origin or half extents, or a rotation that is not a unit quaternion (such as default(<code><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a></code>); a slightly drifted one is accepted and normalised).</p>

<div class="function-declaration" id="function-boxcast-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> BoxCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-boxcast">BoxCast</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>

#### `BoxCastAll` {#function-boxcastall}

<div class="function-declaration" id="function-boxcastall-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> BoxCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Like <code><a href="Physics.html#function-boxcast">BoxCast</a></code>, writing the nearest hits first and skipping triggers. Returns the number found up to the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance, deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.</p>

<div class="function-declaration" id="function-boxcastall-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> BoxCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-boxcastall">BoxCastAll</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>

#### `CapsuleCast` {#function-capsulecast}

<div class="function-declaration" id="function-capsulecast-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> CapsuleCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <span class="k">float</span> halfHeight,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Sweeps a Y-axis capsule (total height 2 * (halfHeight + radius)) along a ray; <code>false</code> when nothing is hit. Skips trigger volumes. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite origin, radius or half height, or a rotation that is not a unit quaternion (such as default(<code><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a></code>); a slightly drifted one is accepted and normalised).</p>

<div class="function-declaration" id="function-capsulecast-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> CapsuleCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <span class="k">float</span> halfHeight,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-capsulecast">CapsuleCast</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>

#### `CapsuleCastAll` {#function-capsulecastall}

<div class="function-declaration" id="function-capsulecastall-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> CapsuleCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <span class="k">float</span> halfHeight,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Like <code><a href="Physics.html#function-capsulecast">CapsuleCast</a></code>, writing the nearest hits first and skipping triggers. Returns the number found up to the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance, deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.</p>

<div class="function-declaration" id="function-capsulecastall-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> CapsuleCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <span class="k">float</span> halfHeight,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-capsulecastall">CapsuleCastAll</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>

#### `DropThrough` {#function-dropthrough}

<div class="function-declaration" id="function-dropthrough-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> DropThrough(
    <a href="Entity.html">Entity</a> actor,
    <a href="Entity.html">Entity</a> platform)</code></pre></div>

<p>Lets a supported character or dynamic body pass through the platform's one-way colliders until clear. Pass a joined child to select only that child's colliders. Returns <code>true</code> for a drop already granted and <code>false</code> for <code><a href="Entity.html#field-null">Entity.Null</a></code> or no matching support. A destroyed entity throws <code><a href="../Conjure.Interop/EntityNotAliveException.html">EntityNotAliveException</a></code>. Gravity or your movement takes the actor through. A lower shelf still catches the actor, even when both shelves belong to one mesh. The permission ends early after half a second in which something else held the actor up, and after two seconds at the latest.</p>

#### `IgnoreCollision` {#function-ignorecollision}

<div class="function-declaration" id="function-ignorecollision-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">void</span> IgnoreCollision(
    <a href="Entity.html">Entity</a> a,
    <a href="Entity.html">Entity</a> b,
    <span class="k">bool</span> ignore = <span class="k">true</span>)</code></pre></div>

<p>Turns off contacts and triggers between two different live objects from the next physics step. Pass <code>false</code> to restore normal layer and joint rules. Either order works. A body includes all its colliders. A parent includes its children, even with separate bodies. Queries still see them. The setting lasts until you restore collisions, either object is destroyed, or the engine shuts down.</p>

#### `Layer` {#function-layer}

<div class="function-declaration" id="function-layer-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="LayerMask.html">LayerMask</a> Layer(
    <span class="k">string</span> name)</code></pre></div>

<p>The mask of the named layer; <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for a name the layer table lacks.</p>

#### `LayerIndex` {#function-layerindex}

<div class="function-declaration" id="function-layerindex-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> LayerIndex(
    <span class="k">string</span> name)</code></pre></div>

<p>The index of the named layer; <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> for a name the layer table lacks.</p>

#### `LayerName` {#function-layername}

<div class="function-declaration" id="function-layername-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> LayerName(
    <span class="k">int</span> layer)</code></pre></div>

<p>The name of a layer index; <code><a href="https://learn.microsoft.com/dotnet/api/system.collections.generic.keynotfoundexception">KeyNotFoundException</a></code> beyond the table.</p>

#### `LayersCollide` {#function-layerscollide}

<div class="function-declaration" id="function-layerscollide-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> LayersCollide(
    <span class="k">int</span> layerA,
    <span class="k">int</span> layerB)</code></pre></div>

<p>True when bodies on the two layers collide.</p>

#### `OverlapBox` {#function-overlapbox}

<div class="function-declaration" id="function-overlapbox-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapBox(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>)</code></pre></div>

<p>The bodies overlapping an oriented box, up to <code>entities.Length</code>; returns the total count (exact up to 1024 for a count query with an empty span; a longer span is always filled completely). Skips trigger volumes. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite center or half extents, or a rotation that is not a unit quaternion (such as default(<code><a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a></code>); a slightly drifted one is accepted and normalised).</p>

<div class="function-declaration" id="function-overlapbox-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapBox(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-overlapbox">OverlapBox</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count, and an entity left out of the result (<code>ignore</code>, typically the caller's own).</p>

<div class="function-declaration" id="function-overlapbox-3"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapBox(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> halfExtents,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.quaternion">Quaternion</a> rotation,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; parts,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Returns one result per body. The matching entry in parts names the first overlapping collider object, preferring the body itself, then the child with the lowest entity ID. Pass an empty span to omit parts. A nonempty parts span must be at least as long as entities and separate from it.</p>

#### `OverlapSphere` {#function-overlapsphere}

<div class="function-declaration" id="function-overlapsphere-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapSphere(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>)</code></pre></div>

<p>The bodies overlapping a sphere, up to <code>entities.Length</code>; returns the total count (exact up to 1024 for a count query with an empty span; a longer span is always filled completely). Skips trigger volumes. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite center, or a negative or non-finite radius.</p>

<div class="function-declaration" id="function-overlapsphere-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapSphere(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-overlapsphere">OverlapSphere</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count, and an entity left out of the result (<code>ignore</code>, typically the caller's own).</p>

<div class="function-declaration" id="function-overlapsphere-3"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> OverlapSphere(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> center,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; entities,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; parts,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Returns one result per body. The matching entry in parts names the first overlapping collider object, preferring the body itself, then the child with the lowest entity ID. Pass an empty span to omit parts. A nonempty parts span must be at least as long as entities and separate from it.</p>

#### `Raycast` {#function-raycast}

<div class="function-declaration" id="function-raycast-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> Raycast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>The closest hit along a ray; <code>false</code> when nothing is hit within <code>maxDistance</code>. Skips trigger volumes. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component of <code>origin</code> is non-finite.</p>

<div class="function-declaration" id="function-raycast-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> Raycast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>The closest hit along a ray, with <code>flags</code> choosing whether trigger volumes and static bodies count; <code>false</code> when nothing is hit within <code>maxDistance</code>. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component of <code>origin</code> is non-finite.</p>

#### `RaycastAll` {#function-raycastall}

<div class="function-declaration" id="function-raycastall-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> RaycastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Writes the nearest hit per part, closest first, up to <code>hits.Length</code>. A ray inside a mesh can hit the back of a triangle. A ray through the mesh counts the entry only. Skips trigger volumes. Returns the hit count up to the larger of 1024 and <code>hits.Length</code>. Pass an empty span to count only. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component of <code>origin</code> is non-finite.</p>

<div class="function-declaration" id="function-raycastall-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> RaycastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-raycastall">RaycastAll</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> if any component of <code>origin</code> is non-finite.</p>

#### `SphereCast` {#function-spherecast}

<div class="function-declaration" id="function-spherecast-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> SphereCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Sweeps a sphere along a ray; <code>false</code> when nothing is hit. Skips trigger volumes. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite origin or radius.</p>

<div class="function-declaration" id="function-spherecast-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> SphereCast(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <span class="k">out</span> <a href="RaycastHit.html">RaycastHit</a> hit,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-spherecast">SphereCast</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>

#### `SphereCastAll` {#function-spherecastall}

<div class="function-declaration" id="function-spherecastall-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> SphereCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p>Like <code><a href="Physics.html#function-spherecast">SphereCast</a></code>, writing the nearest hits first and skipping triggers. Returns the number found up to the larger of 1,024 and the span length. Each part contributes its nearest hit. At equal distance, deeper overlaps come first. Only the hits that fit are written. An empty span counts hits.</p>

<div class="function-declaration" id="function-spherecastall-2"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">int</span> SphereCastAll(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <span class="k">float</span> radius,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction,
    <span class="k">float</span> maxDistance,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="RaycastHit.html">RaycastHit</a>&gt; hits,
    <a href="QueryFlags.html">QueryFlags</a> flags,
    <a href="LayerMask.html">LayerMask</a>? mask = <span class="k">null</span>,
    <a href="Entity.html">Entity</a> ignore = <span class="k">default</span>)</code></pre></div>

<p><code><a href="Physics.html#function-spherecastall">SphereCastAll</a></code> with <code>flags</code> choosing whether trigger volumes and static bodies count.</p>
