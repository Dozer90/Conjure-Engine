---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Dod](index.md)

# QueryReadOnly
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure.Dod`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The components a <code><a href="ComponentQuery.html">ComponentQuery</a></code> only reads: their columns are not stamped as changed when the scope opens, so the change filters of the systems after it (transform propagation for <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code>) do not see a write that never happened, and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (<code><a href="ChunkView.html#function-getreadonly">ChunkView.GetReadOnly</a></code> reads them). Holds up to <code><a href="QueryReadOnly.html#field-maxcount">MaxCount</a></code> component ids inline, so building one allocates nothing; each id is resolved when it is added, which throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> for a type that is not a registered component (as <code><a href="ComponentType-1.html">ComponentType</a></code>&lt;T&gt;.RequireId does). All makes every column of the query read-only. Naming a component the query does not require is refused by <code><a href="ComponentQuery.html#function-begin">ComponentQuery.Begin</a></code> with <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>.</p>

## Syntax

```csharp
public readonly struct QueryReadOnly
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-maxcount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> MaxCount = <span class="mi">8</span></code></td><td><p>The most component ids one list holds (QUERY_MAX_COMPONENTS).</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-all"><td><code class="signature"><span class="k">static</span> <a href="QueryReadOnly.html">QueryReadOnly</a> All { <span class="k">get</span>; }</code></td><td><p>Every column of the query read-only.</p></td></tr>
<tr id="property-count"><td><code class="signature"><span class="k">int</span> Count { <span class="k">get</span>; }</code></td><td><p>The number of component ids in the list (0 for <code><a href="QueryReadOnly.html#property-all">All</a></code>; a repeated component counts each time it was added).</p></td></tr>
<tr id="property-isall"><td><code class="signature"><span class="k">bool</span> IsAll { <span class="k">get</span>; }</code></td><td><p>True for <code><a href="QueryReadOnly.html#property-all">All</a></code>.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `And` {#function-and}

<div class="function-declaration" id="function-and-1"><pre><code><span class="k">public</span> <a href="QueryReadOnly.html">QueryReadOnly</a> And&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>This list with T added (<code><a href="QueryReadOnly.html#property-all">All</a></code> stays <code><a href="QueryReadOnly.html#property-all">All</a></code>); <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when it already holds <code><a href="QueryReadOnly.html#field-maxcount">MaxCount</a></code> ids.</p>

#### `Of` {#function-of}

<div class="function-declaration" id="function-of-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="QueryReadOnly.html">QueryReadOnly</a> Of&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>A list that makes the column of T read-only.</p>
