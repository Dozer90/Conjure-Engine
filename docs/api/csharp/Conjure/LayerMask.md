---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# LayerMask
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A set of physics layers as a 32-bit mask (bit i = layer i); the filter of the physics queries.</p>

## Syntax

```csharp
public readonly struct LayerMask : IEquatable<LayerMask>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-layermask-1"><td><code class="signature">LayerMask(
    <span class="k">uint</span> bits)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-all"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="LayerMask.html">LayerMask</a> All</code></td><td><p>Every layer; what a physics query without a mask argument tests.</p></td></tr>
<tr id="field-bits"><td><code class="signature"><span class="k">readonly</span> <span class="k">uint</span> Bits</code></td><td></td></tr>
<tr id="field-none"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="LayerMask.html">LayerMask</a> None</code></td><td><p>No layer: a physics query with it hits nothing.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isempty"><td><code class="signature"><span class="k">bool</span> IsEmpty { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="LayerMask.html">LayerMask</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `FromIndex` {#function-fromindex}

<div class="function-declaration" id="function-fromindex-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="LayerMask.html">LayerMask</a> FromIndex(
    <span class="k">int</span> layer)</code></pre></div>

<p>The mask of one layer index (0..31); <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> otherwise.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `Includes` {#function-includes}

<div class="function-declaration" id="function-includes-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Includes(
    <span class="k">int</span> layer)</code></pre></div>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="LayerMask.html">LayerMask</a> left,
    <a href="LayerMask.html">LayerMask</a> right)</code></pre></div>

#### `operator &` {#operator-26}

<div class="function-declaration" id="operator-26-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="LayerMask.html">LayerMask</a> <span class="k">operator</span> &amp;(
    <a href="LayerMask.html">LayerMask</a> left,
    <a href="LayerMask.html">LayerMask</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="LayerMask.html">LayerMask</a> left,
    <a href="LayerMask.html">LayerMask</a> right)</code></pre></div>

#### `operator |` {#operator-7c}

<div class="function-declaration" id="operator-7c-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="LayerMask.html">LayerMask</a> <span class="k">operator</span> |(
    <a href="LayerMask.html">LayerMask</a> left,
    <a href="LayerMask.html">LayerMask</a> right)</code></pre></div>

#### `operator ~` {#operator-7e}

<div class="function-declaration" id="operator-7e-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="LayerMask.html">LayerMask</a> <span class="k">operator</span> ~(
    <a href="LayerMask.html">LayerMask</a> mask)</code></pre></div>
