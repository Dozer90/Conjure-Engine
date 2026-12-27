---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# RaycastHit
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One hit of a physics query. <code><a href="RaycastHit.html#property-istrigger">IsTrigger</a></code> is <code>true</code> for a trigger volume, which a query hits only with <code><a href="QueryFlags.html#member-includetriggers">QueryFlags.IncludeTriggers</a></code>.</p>

## Syntax

```csharp
public readonly struct RaycastHit
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-raycasthit-1"><td><code class="signature">RaycastHit(
    <a href="Entity.html">Entity</a> entity,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> point,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> normal,
    <span class="k">float</span> distance,
    <span class="k">int</span> layer)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-distance"><td><code class="signature"><span class="k">readonly</span> <span class="k">float</span> Distance</code></td><td></td></tr>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The object that owns the body. For a compound this can be a parent of the object you hit.</p></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">readonly</span> <span class="k">int</span> Layer</code></td><td></td></tr>
<tr id="field-normal"><td><code class="signature"><span class="k">readonly</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Normal</code></td><td></td></tr>
<tr id="field-part"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Part</code></td><td><p>The object whose collider was hit. This is <code><a href="Entity.html">Entity</a></code> itself for the body's own colliders.</p></td></tr>
<tr id="field-point"><td><code class="signature"><span class="k">readonly</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Point</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-istrigger"><td><code class="signature"><span class="k">bool</span> IsTrigger { <span class="k">get</span>; }</code></td><td><p>True when the body hit is a trigger volume.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>
