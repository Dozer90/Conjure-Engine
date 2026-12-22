---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Collision
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One contact as delivered to OnCollisionEnter / OnCollisionExit: the other entity, the contact point, the normal pointing away from this entity and the impulse.</p>

## Syntax

```csharp
public readonly struct Collision
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-collision-1"><td><code class="signature">Collision(
    <a href="Entity.html">Entity</a> other,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> point,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> normal,
    <span class="k">float</span> impulse)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-impulse"><td><code class="signature"><span class="k">float</span> Impulse { <span class="k">get</span>; }</code></td><td><p>The impulse of the hit on OnCollisionEnter, while the project estimates contact impulses (it does unless <code>estimate_contact_impulses</code> is off); 0 on OnCollisionStay and OnCollisionExit. An enter reported late has 0, or only the impulse of another part of the body that touched in the step that reports it.</p></td></tr>
<tr id="property-normal"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Normal { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-other"><td><code class="signature"><a href="Entity.html">Entity</a> Other { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-point"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Point { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
