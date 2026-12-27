---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Dod](index.md)

# QueryExclude
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure.Dod`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The components a <code><a href="ComponentQuery.html">ComponentQuery</a></code> skips: an entity holding any of them is not visited (the <code>query_begin</code> exclusion list). Holds up to <code><a href="QueryExclude.html#field-maxcount">MaxCount</a></code> component ids inline, so building one allocates nothing; each id is resolved when it is added, which throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code> for a type that is not a registered component (as <code><a href="ComponentType-1.html">ComponentType</a></code>&lt;T&gt;.RequireId does). Excluding a component the query also requires is refused by <code><a href="ComponentQuery.html#function-begin">ComponentQuery.Begin</a></code> with <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>.</p>

## Syntax

```csharp
public readonly struct QueryExclude
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-maxcount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> MaxCount = <span class="mi">8</span></code></td><td><p>The most component ids one exclusion list holds (QUERY_MAX_COMPONENTS).</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-count"><td><code class="signature"><span class="k">int</span> Count { <span class="k">get</span>; }</code></td><td><p>The number of component ids in the list (a repeated component counts each time it was added).</p></td></tr>
<tr id="property-inactive"><td><code class="signature"><span class="k">static</span> <a href="QueryExclude.html">QueryExclude</a> Inactive { <span class="k">get</span>; }</code></td><td><p>Skips the entities holding <code><a href="../Conjure.Components/Disabled.html">Disabled</a></code> or <code><a href="../Conjure.Components/Inactive.html">Inactive</a></code>: a disabled entity and every descendant of one, the same "not active" meaning the script callbacks use.</p></td></tr>
<tr id="property-nothingswitchedoff"><td><code class="signature"><span class="k">static</span> <a href="QueryExclude.html">QueryExclude</a> NothingSwitchedOff { <span class="k">get</span>; }</code></td><td><p>Visits every entity holding the requested components, even when one of them is switched off. This option uses none of the eight exclusions.</p></td></tr>
<tr id="property-this"><td><code class="signature"><span class="k">uint</span> <span class="k">this</span>[
    <span class="k">int</span> index] { <span class="k">get</span>; }</code></td><td><p>The component id at <code>index</code> (0..Count-1); <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code> otherwise.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `And` {#function-and}

<div class="function-declaration" id="function-and-1"><pre><code><span class="k">public</span> <a href="QueryExclude.html">QueryExclude</a> And&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>This list with T added; <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> when it already holds <code><a href="QueryExclude.html#field-maxcount">MaxCount</a></code> ids.</p>

#### `AndKeepSwitchedOff` {#function-andkeepswitchedoff}

<div class="function-declaration" id="function-andkeepswitchedoff-1"><pre><code><span class="k">public</span> <a href="QueryExclude.html">QueryExclude</a> AndKeepSwitchedOff()</code></pre></div>

<p>Keeps the exclusions in this list and includes rows where a requested component is switched off. Combine this with <code><a href="../Conjure.Components/Inactive.html">Inactive</a></code> to skip disabled objects and their descendants.</p>

#### `Of` {#function-of}

<div class="function-declaration" id="function-of-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="QueryExclude.html">QueryExclude</a> Of&lt;T&gt;()
    <span class="k">where</span> T : <span class="k">unmanaged</span></code></pre></div>

<p>Skips every entity holding T, even when T is switched off.</p>
