---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Ray
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A half-line in world space (metres): an origin and a unit direction. <code><a href="Camera.html#function-screenpointtoray">Camera.ScreenPointToRay</a></code> makes one per pixel; <code><a href="Physics.html#function-raycast">Physics.Raycast</a></code> takes the two parts.</p>

## Syntax

```csharp
public readonly struct Ray : IEquatable<Ray>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-ray-1"><td><code class="signature">Ray(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> origin,
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> direction)</code></td><td><p>A ray from <code>origin</code> along <code>direction</code>, normalised here. <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a non-finite origin or a direction that is zero or not finite.</p></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-direction"><td><code class="signature"><span class="k">readonly</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Direction</code></td><td><p>Where it points, unit length.</p></td></tr>
<tr id="field-origin"><td><code class="signature"><span class="k">readonly</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> Origin</code></td><td><p>Where the ray starts.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="Ray.html">Ray</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `GetPoint` {#function-getpoint}

<div class="function-declaration" id="function-getpoint-1"><pre><code><span class="k">public</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector3">Vector3</a> GetPoint(
    <span class="k">float</span> distance)</code></pre></div>

<p>The point <code>distance</code> metres along the ray (behind the origin for a negative distance).</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="Ray.html">Ray</a> left,
    <a href="Ray.html">Ray</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="Ray.html">Ray</a> left,
    <a href="Ray.html">Ray</a> right)</code></pre></div>
