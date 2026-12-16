---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiInstance
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A game <code><a href="UI.html">UI</a></code> instance: the packed 64-bit handle (index | generation &lt;&lt; 32) and nothing else. The generated facades read and write its members through it, passing their contract hash, so a facade older than a reloaded document fails with <code><a href="UiContractMismatchException.html">UiContractMismatchException</a></code> instead of reaching the wrong member. Writes are staged and published at the start of SYNC; reads see this frame's earlier writes. <code><a href="UiInstance.html#property-isalive">IsAlive</a></code> and <code><a href="UiInstance.html#function-matches">Matches</a></code> never throw; every getter and setter throws <code><a href="UiInstanceNotAliveException.html">UiInstanceNotAliveException</a></code> for a dead instance and <code><a href="UiReadOnlyException.html">UiReadOnlyException</a></code> for a write to a member only the <code><a href="UI.html">UI</a></code> writes. Main thread only.</p>

## Syntax

```csharp
public readonly struct UiInstance : IEquatable<UiInstance>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isalive"><td><code class="signature"><span class="k">bool</span> IsAlive { <span class="k">get</span>; }</code></td><td><p>True when the instance exists. One native call; <code>false</code>, never an exception, when it cannot be answered (no <code><a href="UI.html">UI</a></code> runtime, or a call off the main thread).</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="UiInstance.html">UiInstance</a> other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `GetAsset` {#function-getasset}

<div class="function-declaration" id="function-getasset-1"><pre><code><span class="k">public</span> <a href="AssetId.html">AssetId</a> GetAsset(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The ASSET member at index <code>member</code> of the contract <code>contractHash</code>; <code><a href="AssetId.html#field-null">AssetId.Null</a></code> when it names none.</p>

#### `GetBoolean` {#function-getboolean}

<div class="function-declaration" id="function-getboolean-1"><pre><code><span class="k">public</span> <span class="k">bool</span> GetBoolean(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The BOOL member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `GetColor` {#function-getcolor}

<div class="function-declaration" id="function-getcolor-1"><pre><code><span class="k">public</span> <a href="Color.html">Color</a> GetColor(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The COLOUR member at index <code>member</code> of the contract <code>contractHash</code>, in linear RGBA.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `GetInt32` {#function-getint32}

<div class="function-declaration" id="function-getint32-1"><pre><code><span class="k">public</span> <span class="k">int</span> GetInt32(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The INT member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `GetSingle` {#function-getsingle}

<div class="function-declaration" id="function-getsingle-1"><pre><code><span class="k">public</span> <span class="k">float</span> GetSingle(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The FLOAT member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `GetString` {#function-getstring}

<div class="function-declaration" id="function-getstring-1"><pre><code><span class="k">public</span> <span class="k">string</span> GetString(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member)</code></pre></div>

<p>The STRING member at index <code>member</code> of the contract <code>contractHash</code>. Allocates the string.</p>

#### `Matches` {#function-matches}

<div class="function-declaration" id="function-matches-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Matches(
    <span class="k">ulong</span> contractHash)</code></pre></div>

<p>True while the instance is alive and its contract hash is <code>contractHash</code>. One native call; <code>false</code>, never an exception, for a dead instance or when it cannot be answered (no <code><a href="UI.html">UI</a></code> runtime, or a call off the main thread).</p>

#### `SetAsset` {#function-setasset}

<div class="function-declaration" id="function-setasset-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetAsset(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <a href="AssetId.html">AssetId</a> value)</code></pre></div>

<p>Stages <code>value</code> for the ASSET member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `SetBoolean` {#function-setboolean}

<div class="function-declaration" id="function-setboolean-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetBoolean(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <span class="k">bool</span> value)</code></pre></div>

<p>Stages <code>value</code> for the BOOL member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `SetColor` {#function-setcolor}

<div class="function-declaration" id="function-setcolor-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetColor(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <a href="Color.html">Color</a> value)</code></pre></div>

<p>Stages <code>value</code> (linear RGBA) for the COLOUR member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `SetInt32` {#function-setint32}

<div class="function-declaration" id="function-setint32-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetInt32(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <span class="k">int</span> value)</code></pre></div>

<p>Stages <code>value</code> for the INT member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `SetSingle` {#function-setsingle}

<div class="function-declaration" id="function-setsingle-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetSingle(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <span class="k">float</span> value)</code></pre></div>

<p>Stages <code>value</code> for the FLOAT member at index <code>member</code> of the contract <code>contractHash</code>.</p>

#### `SetString` {#function-setstring}

<div class="function-declaration" id="function-setstring-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetString(
    <span class="k">ulong</span> contractHash,
    <span class="k">int</span> member,
    <span class="k">string</span>? value)</code></pre></div>

<p>Stages <code>value</code> ("" for <code>null</code>) for the STRING member at index <code>member</code> of the contract <code>contractHash</code>. A value over 64 KiB of UTF-8 throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code>.</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="UiInstance.html">UiInstance</a> left,
    <a href="UiInstance.html">UiInstance</a> right)</code></pre></div>

<p>True when the two name different instances.</p>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="UiInstance.html">UiInstance</a> left,
    <a href="UiInstance.html">UiInstance</a> right)</code></pre></div>

<p>True when both name the same instance.</p>
