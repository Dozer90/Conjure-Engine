---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# EntityHandle
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>An entity reference inside a component struct: the entity's index and generation as two uints, 4-byte aligned. Entity packs the same bits into one ulong, whose 8-byte alignment would move the fields after it in <code><a href="Parent.html">Parent</a></code> and <code><a href="CharacterControllerData.html">CharacterControllerData</a></code>, so component structs hold this handle and convert at the boundary.</p>

## Syntax

```csharp
public readonly struct EntityHandle : IEquatable<EntityHandle>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-entityhandle-1"><td><code class="signature">EntityHandle(
    <span class="k">uint</span> index,
    <span class="k">uint</span> generation)</code></td><td></td></tr>
<tr id="constructor-entityhandle-2"><td><code class="signature">EntityHandle(
    <a href="../Conjure/Entity.html">Entity</a> entity)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-generation"><td><code class="signature"><span class="k">readonly</span> <span class="k">uint</span> Generation</code></td><td></td></tr>
<tr id="field-index"><td><code class="signature"><span class="k">readonly</span> <span class="k">uint</span> Index</code></td><td></td></tr>
<tr id="field-null"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <a href="EntityHandle.html">EntityHandle</a> Null</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-entity"><td><code class="signature"><a href="../Conjure/Entity.html">Entity</a> Entity { <span class="k">get</span>; }</code></td><td><p>The packed <code><a href="../Conjure/Entity.html">Entity</a></code> (index | generation &lt;&lt; 32).</p></td></tr>
<tr id="property-isnull"><td><code class="signature"><span class="k">bool</span> IsNull { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="EntityHandle.html">EntityHandle</a> other)</code></pre></div>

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

#### `implicit operator Entity` {#operator-implicit-operator-entity}

<div class="function-declaration" id="operator-implicit-operator-entity-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <a href="../Conjure/Entity.html">Entity</a>(
    <a href="EntityHandle.html">EntityHandle</a> handle)</code></pre></div>

#### `implicit operator EntityHandle` {#operator-implicit-operator-entityhandle}

<div class="function-declaration" id="operator-implicit-operator-entityhandle-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">implicit</span> <span class="k">operator</span> <a href="EntityHandle.html">EntityHandle</a>(
    <a href="../Conjure/Entity.html">Entity</a> entity)</code></pre></div>

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="EntityHandle.html">EntityHandle</a> left,
    <a href="EntityHandle.html">EntityHandle</a> right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="EntityHandle.html">EntityHandle</a> left,
    <a href="EntityHandle.html">EntityHandle</a> right)</code></pre></div>
