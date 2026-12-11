---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Color
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>An RGBA colour with float channels (the COLOR field kind; 16 bytes).</p>

## Syntax

```csharp
public struct Color : IEquatable<Color>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-color-1"><td><code class="signature">Color(
    <span class="k">float</span> r,
    <span class="k">float</span> g,
    <span class="k">float</span> b,
    <span class="k">float</span> a = <span class="mi">1f</span>)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-a"><td><code class="signature"><span class="k">float</span> A</code></td><td></td></tr>
<tr id="field-b"><td><code class="signature"><span class="k">float</span> B</code></td><td></td></tr>
<tr id="field-g"><td><code class="signature"><span class="k">float</span> G</code></td><td></td></tr>
<tr id="field-r"><td><code class="signature"><span class="k">float</span> R</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-black"><td><code class="signature"><span class="k">static</span> <a href="Color.html">Color</a> Black { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-transparent"><td><code class="signature"><span class="k">static</span> <a href="Color.html">Color</a> Transparent { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-white"><td><code class="signature"><span class="k">static</span> <a href="Color.html">Color</a> White { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="Color.html">Color</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="Color.html">Color</a> left,
    <a href="Color.html">Color</a> right)</code></pre></div>

<p>Component-wise inequality, like !Equals.</p>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="Color.html">Color</a> left,
    <a href="Color.html">Color</a> right)</code></pre></div>

<p>Component-wise equality, like <code><a href="Color.html#function-equals">Equals</a></code>.</p>
