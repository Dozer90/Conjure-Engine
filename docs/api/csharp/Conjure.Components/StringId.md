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

<p>A name as the engine stores it: the FNV-1a 64 hash of the name, 8 bytes. The interned text lives on the native side; managed code compares hashes and builds ids from strings with <code><a href="StringId.html#function-of">Of</a></code>.</p>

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

<p>The id of a name: the hash native computes for <code>string_id</code>(name) (an empty name is the <code>null</code> id).</p>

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
