---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Dod](index.md)

# ChunkView
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly ref struct |
| Namespace | [`Conjure.Dod`](index.md) |
| Assembly | `Conjure.Managed` |

<p>One chunk of a <code><a href="ComponentQuery.html">ComponentQuery</a></code>: spans over the native columns, valid only until the query's Dispose. Being a ref struct, a <code><a href="ChunkView.html">ChunkView</a></code> and its spans cannot be stored in a field, boxed or captured, so the compiler keeps them on the stack; it does not keep them inside the scope. A span taken before Dispose, or a <code><a href="ChunkView.html">ChunkView</a></code> read from a copy of the query, must not be used after Dispose: doing so is undefined. Outside Distribution the native side overwrites the chunk views at the end of the scope, which catches some of these uses, never all.</p>

## Syntax

```csharp
public readonly ref struct ChunkView
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-count"><td><code class="signature"><span class="k">int</span> Count { <span class="k">get</span>; }</code></td><td><p>Rows in the chunk.</p></td></tr>
<tr id="property-entities"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;<a href="../Conjure/Entity.html">Entity</a>&gt; Entities { <span class="k">get</span>; }</code></td><td><p>The entity of every row.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Get` {#function-get}

<div class="function-declaration" id="function-get-1"><pre><code><span class="k">public</span> <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;T&gt; Get&lt;T&gt;(
    <span class="k">int</span> column)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>The column of the component at position <code>column</code> of the Begin call, writable. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> when T is not the component requested at that position of Begin (a wrong type or index would read and write another component's memory), and when the Begin call made the column read-only (<code><a href="QueryReadOnly.html">QueryReadOnly</a></code>): native did not stamp it as changed, so a write through it would be missed by the change filters of the systems that run after the scope. <code><a href="ChunkView.html#function-getreadonly">GetReadOnly</a></code> reads such a column.</p>

#### `GetReadOnly` {#function-getreadonly}

<div class="function-declaration" id="function-getreadonly-1"><pre><code><span class="k">public</span> <a href="https://learn.microsoft.com/dotnet/api/system.readonlyspan-1">ReadOnlySpan</a>&lt;T&gt; GetReadOnly&lt;T&gt;(
    <span class="k">int</span> column)
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>The column at <code>column</code>, read-only, whether the Begin call made it read-only or writable; throws like <code><a href="ChunkView.html#function-get">Get</a></code> when T is not the component of that column.</p>

#### `IsWritable` {#function-iswritable}

<div class="function-declaration" id="function-iswritable-1"><pre><code><span class="k">public</span> <span class="k">bool</span> IsWritable(
    <span class="k">int</span> column)</code></pre></div>

<p>True when the column at <code>column</code> is writable: the Begin call did not name its component in a <code><a href="QueryReadOnly.html">QueryReadOnly</a></code>.</p>
