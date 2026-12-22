---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AssetId
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>The 128-bit id of an asset, as two ulongs, most significant first. Converts implicitly to and from <code><a href="../Conjure.Interop/UuidData.html">UuidData</a></code>.</p>

## Syntax

```csharp
public readonly struct AssetId : IEquatable<AssetId>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-assetid-1"><td><code class="signature">AssetId(
    <span class="k">ulong</span> high,
    <span class="k">ulong</span> low)</code></td><td></td></tr>
<tr id="constructor-assetid-2"><td><code class="signature">AssetId(
    <a href="../Conjure.Interop/UuidData.html">UuidData</a> value)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-high"><td><code class="signature"><span class="k">readonly</span> <span class="k">ulong</span> High</code></td><td></td></tr>
<tr id="field-low"><td><code class="signature"><span class="k">readonly</span> <span class="k">ulong</span> Low</code></td><td></td></tr>
<tr id="field-null"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="AssetId.html">AssetId</a> Null</code></td><td></td></tr>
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
    <a href="AssetId.html">AssetId</a> other)</code></pre></div>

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

#### `TryParse` {#function-tryparse}

<div class="function-declaration" id="function-tryparse-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> TryParse(
    <span class="k">string</span>? text,
    <span class="k">out</span> <a href="AssetId.html">AssetId</a> id)</code></pre></div>

<p>Parses one of the two proper spellings, case-insensitive: 36 characters in the 8-4-4-4-12 form, with a hyphen at each of the four places and nowhere else, or the same 32 hex digits without hyphens. Anything else returns <code>false</code> and leaves <code>id</code> at <code>default</code>, whose <code><a href="AssetId.html#property-isnull">IsNull</a></code> is <code>true</code>.</p>

## Operators

### Public

#### `implicit operator AssetId` {#operator-implicit-operator-assetid}

<div class="function-declaration" id="operator-implicit-operator-assetid-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <a href="AssetId.html">AssetId</a>(
    <a href="../Conjure.Interop/UuidData.html">UuidData</a> value)</code></pre></div>

#### `implicit operator UuidData` {#operator-implicit-operator-uuiddata}

<div class="function-declaration" id="operator-implicit-operator-uuiddata-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <a href="../Conjure.Interop/UuidData.html">UuidData</a>(
    <a href="AssetId.html">AssetId</a> id)</code></pre></div>

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="AssetId.html">AssetId</a> left,
    <a href="AssetId.html">AssetId</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="AssetId.html">AssetId</a> left,
    <a href="AssetId.html">AssetId</a> right)</code></pre></div>
