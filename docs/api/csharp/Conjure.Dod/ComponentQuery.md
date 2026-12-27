---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Dod](index.md)

# ComponentQuery
<!-- doc-template:csharp-type -->

|---|---|
| Type | Ref struct |
| Namespace | [`Conjure.Dod`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A structural-locked scope over every chunk holding the requested components and none of the excluded ones (the <code><a href="ComponentQuery.html#function-begin">Begin</a></code> overloads taking a <code><a href="QueryExclude.html">QueryExclude</a></code> or excluded ids). A requested component must be switched on by default. Pass <code><a href="QueryExclude.html#property-nothingswitchedoff">QueryExclude.NothingSwitchedOff</a></code> to include switched-off components. An excluded component always disqualifies the entity, even when switched off. Use with <code>using</code>: the world stays locked until <code><a href="ComponentQuery.html#function-dispose">Dispose</a></code>. Structural requests made inside are deferred to the end of the scope, and a scope still open at the end of the phase is force-closed with a warning. <code><a href="../Conjure/Entity.html#function-create">Entity.Create</a></code> inside the scope returns a reserved entity that is not alive until the scope closes (IsAlive, HasComponent and GetComponent answer as for a dead entity); its AddComponent, SetComponent, RemoveComponent, AddScript and Destroy calls and its <code><a href="../Conjure.Components/Name.html">Name</a></code>, <code><a href="../Conjure.Components/Tag.html">Tag</a></code>, <code><a href="../Conjure.Components/Layer.html">Layer</a></code> and Enabled setters are recorded behind the create and applied when the scope closes (the component requests in call order), so the entity is created with its components and scripts then. The writes of the component facades (<code><a href="../Conjure/Transform.html">Transform</a></code>, <code><a href="../Conjure/Rigidbody.html">Rigidbody</a></code>, <code><a href="../Conjure/CharacterController.html">CharacterController</a></code>, <code><a href="../Conjure/AudioSource.html">AudioSource</a></code>) on it are kept in call order and made once the scope closes, right after the flush that created it, so after every component request of the scope; their reads throw as for a dead entity. The query is a mutable ref struct: a copy keeps the scope's chunk pointers after the original's <code><a href="ComponentQuery.html#function-dispose">Dispose</a></code>, and the spans of its chunks point into native memory. Neither a copy nor a span may be used after <code><a href="ComponentQuery.html#function-dispose">Dispose</a></code> (undefined; outside Distribution the native side overwrites the chunk views at the end of the scope, which catches some of these uses, never all). Every column is writable and counts as changed for the systems that run after the scope, unless the <code><a href="ComponentQuery.html#function-begin">Begin</a></code> call names it in a <code><a href="QueryReadOnly.html">QueryReadOnly</a></code>: a read-only column keeps its change version, and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> on it throws (<code><a href="ChunkView.html#function-getreadonly">ChunkView.GetReadOnly</a></code> reads it).</p>

## Syntax

```csharp
public ref struct ComponentQuery
```

<!-- doc-content:notes:start -->
[`Entity.AddScript`](../Conjure/Entity.md#function-addscript) works inside the scope on any live entity too, not only
on an entity `Entity.Create` reserved here. Like the other structural requests, it waits for the scope to close, and
the engine creates the script at the end of the phase; until then
[`Entity.GetScript`](../Conjure/Entity.md#function-getscript) returns `null` for it.
<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-chunkcount"><td><code class="signature"><span class="k">int</span> ChunkCount { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-entitycount"><td><code class="signature"><span class="k">int</span> EntityCount { <span class="k">get</span>; }</code></td><td><p>Total rows over every chunk.</p></td></tr>
<tr id="property-isopen"><td><code class="signature"><span class="k">bool</span> IsOpen { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Begin` {#function-begin}

<div class="function-declaration" id="function-begin-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1&gt;()
    <span class="k">where</span> T1 : <span class="k">unmanaged</span></code></pre></div>

<div class="function-declaration" id="function-begin-2"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2&gt;()
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span></code></pre></div>

<div class="function-declaration" id="function-begin-3"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3&gt;()
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span></code></pre></div>

<div class="function-declaration" id="function-begin-4"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3, T4&gt;()
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span>
    <span class="k">where</span> T4 : <span class="k">unmanaged</span></code></pre></div>

<div class="function-declaration" id="function-begin-5"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1&gt;(
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1&gt;() that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-6"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2&gt;(
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2&gt;() that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-7"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3&gt;(
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3&gt;() that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-8"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3, T4&gt;(
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span>
    <span class="k">where</span> T4 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3, T4&gt;() that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-9"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1&gt;() that only reads the components of <code>readOnly</code>: their columns are not stamped as changed and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (GetReadOnly reads them). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when <code>readOnly</code> names a component the query does not require.</p>

<div class="function-declaration" id="function-begin-10"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly,
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1&gt;(readOnly) that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-11"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2&gt;() that only reads the components of <code>readOnly</code>: their columns are not stamped as changed and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (GetReadOnly reads them). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when <code>readOnly</code> names a component the query does not require.</p>

<div class="function-declaration" id="function-begin-12"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly,
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2&gt;(readOnly) that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-13"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3&gt;() that only reads the components of <code>readOnly</code>: their columns are not stamped as changed and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (GetReadOnly reads them). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when <code>readOnly</code> names a component the query does not require.</p>

<div class="function-declaration" id="function-begin-14"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly,
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3&gt;(readOnly) that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-15"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3, T4&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span>
    <span class="k">where</span> T4 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3, T4&gt;() that only reads the components of <code>readOnly</code>: their columns are not stamped as changed and <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on them (GetReadOnly reads them). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when <code>readOnly</code> names a component the query does not require.</p>

<div class="function-declaration" id="function-begin-16"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin&lt;T1, T2, T3, T4&gt;(
    <span class="k">in</span> <a href="QueryReadOnly.html">QueryReadOnly</a> readOnly,
    <span class="k">in</span> <a href="QueryExclude.html">QueryExclude</a> exclude)
    <span class="k">where</span> T1 : <span class="k">unmanaged</span>
    <span class="k">where</span> T2 : <span class="k">unmanaged</span>
    <span class="k">where</span> T3 : <span class="k">unmanaged</span>
    <span class="k">where</span> T4 : <span class="k">unmanaged</span></code></pre></div>

<p>Begin&lt;T1, T2, T3, T4&gt;(readOnly) that skips the entities holding any component of <code>exclude</code>.</p>

<div class="function-declaration" id="function-begin-17"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin(
    <span class="k">uint</span>* ids,
    <span class="k">int</span> count)</code></pre></div>

<p>Opens a scope over explicit component ids (1..8). A refused scope throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> naming the reason, for example NOT_IN_PHASE outside the script phases and their flushes.</p>

<div class="function-declaration" id="function-begin-18"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin(
    <span class="k">uint</span>* ids,
    <span class="k">int</span> count,
    <span class="k">uint</span>* withoutIds,
    <span class="k">int</span> withoutCount)</code></pre></div>

<p>Opens a scope over explicit component ids (1..8) that skips the entities holding any of <code>withoutIds</code> (0..8 ids; <code>null</code> when <code>withoutCount</code> is 0). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> for a <code>withoutCount</code> outside 0..8, <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentnullexception">ArgumentNullException</a></code> for <code>null</code> <code>withoutIds</code> with a positive count, <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when an id is both required and excluded; a scope native refuses throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> naming the reason, as <code><a href="ComponentQuery.html#function-begin">Begin</a></code>(ids, count) does.</p>

<div class="function-declaration" id="function-begin-19"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="ComponentQuery.html">ComponentQuery</a> Begin(
    <span class="k">uint</span>* ids,
    <span class="k">int</span> count,
    <span class="k">uint</span> writeMask,
    <span class="k">uint</span>* withoutIds,
    <span class="k">int</span> withoutCount)</code></pre></div>

<p>Begin(ids, count, withoutIds, withoutCount) with a write mask: bit i set makes column i writable and stamps it as changed, a clear bit makes it read-only (not stamped; <code><a href="ChunkView.html#function-get">ChunkView.Get</a></code> throws on it, GetReadOnly reads it). <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> for a bit at or past <code>count</code>; otherwise it throws as <code><a href="ComponentQuery.html#function-begin">Begin</a></code>(ids, count, withoutIds, withoutCount) does.</p>

#### `Dispose` {#function-dispose}

<div class="function-declaration" id="function-dispose-1"><pre><code><span class="k">public</span> <span class="k">void</span> Dispose()</code></pre></div>

#### `NextChunk` {#function-nextchunk}

<div class="function-declaration" id="function-nextchunk-1"><pre><code><span class="k">public</span> <span class="k">bool</span> NextChunk(
    <span class="k">out</span> <a href="ChunkView.html">ChunkView</a> chunk)</code></pre></div>

<p>The next chunk; <code>false</code> when every chunk was visited.</p>
