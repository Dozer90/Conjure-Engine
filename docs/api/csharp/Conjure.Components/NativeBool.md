---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# NativeBool
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A one-byte bool for component mirrors: the BOOL reflection kind with the exact size and alignment of a C++ bool, so a mirror's Marshal.SizeOf agrees with its managed size whatever the interop defaults do to System.Boolean.</p>

## Syntax

```csharp
public readonly struct NativeBool : IEquatable<NativeBool>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-nativebool-1"><td><code class="signature">NativeBool(
    <span class="k">bool</span> value)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-false"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="NativeBool.html">NativeBool</a> False</code></td><td></td></tr>
<tr id="field-true"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="NativeBool.html">NativeBool</a> True</code></td><td></td></tr>
<tr id="field-value"><td><code class="signature"><span class="k">readonly</span> <span class="k">byte</span> Value</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-istrue"><td><code class="signature"><span class="k">bool</span> IsTrue { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="NativeBool.html">NativeBool</a> other)</code></pre></div>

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

#### `implicit operator bool` {#operator-implicit-operator-bool}

<div class="function-declaration" id="operator-implicit-operator-bool-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <span class="k">bool</span>(
    <a href="NativeBool.html">NativeBool</a> value)</code></pre></div>

#### `implicit operator NativeBool` {#operator-implicit-operator-nativebool}

<div class="function-declaration" id="operator-implicit-operator-nativebool-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <a href="NativeBool.html">NativeBool</a>(
    <span class="k">bool</span> value)</code></pre></div>

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="NativeBool.html">NativeBool</a> left,
    <a href="NativeBool.html">NativeBool</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="NativeBool.html">NativeBool</a> left,
    <a href="NativeBool.html">NativeBool</a> right)</code></pre></div>
