---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# StringId
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A 64-bit FNV-1a hash for comparing names. The engine can show the original text only if it has already stored that text. When a <code><a href="Name.html">Name</a></code> or <code><a href="Tag.html">Tag</a></code> component contains an unknown nonzero id, the engine displays and saves it as '#' followed by 16 hexadecimal digits. Set <code><a href="../Conjure/Entity.html#property-name">Entity.Name</a></code> or <code><a href="../Conjure/Entity.html#property-tag">Entity.Tag</a></code> to keep the text.</p>

## Syntax

```csharp
public readonly struct StringId : IEquatable<StringId>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-stringid-1"><td><code class="signature">StringId(
    <span class="k">ulong</span> hash)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-hash"><td><code class="signature"><span class="k">readonly</span> <span class="k">ulong</span> Hash</code></td><td></td></tr>
<tr id="field-null"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="StringId.html">StringId</a> Null</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isnull"><td><code class="signature"><span class="k">bool</span> IsNull { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="StringId.html">StringId</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `Of` {#function-of}

<div class="function-declaration" id="function-of-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="StringId.html">StringId</a> Of(
    <span class="k">string</span>? name)</code></pre></div>

<p>Hashes the name without registering its text with the engine. A <code>null</code> or empty name returns <code><a href="StringId.html#field-null">StringId.Null</a></code>. For a readable name or tag, set <code><a href="../Conjure/Entity.html#property-name">Entity.Name</a></code> or <code><a href="../Conjure/Entity.html#property-tag">Entity.Tag</a></code> instead of writing this hash to the component.</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="StringId.html">StringId</a> left,
    <a href="StringId.html">StringId</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="StringId.html">StringId</a> left,
    <a href="StringId.html">StringId</a> right)</code></pre></div>
