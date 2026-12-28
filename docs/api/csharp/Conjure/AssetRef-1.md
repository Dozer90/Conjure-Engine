---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AssetRef&lt;T&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IAssetRef`](IAssetRef.md), [`IEquatable<T>`](https://learn.microsoft.com/dotnet/api/system.iequatable-1) |

<p>A reference to an asset of type T by id: the ASSET field kind of scripts. It holds the id and a link to the loaded asset, which the engine fills in when a component carrying the reference lands. T is an <code><a href="IAssetType.html">IAssetType</a></code> tag; any other T leaves the reference untyped. Residency goes through the <code>asset_*</code> entries: Load holds the asset for the scripts until <code><a href="AssetRef-1.html#function-release">Release</a></code> or an unload that leaves no objects alive. If you keep an object across levels with <code><a href="Scene.html#function-keep">Scene.Keep</a></code>, release the assets your scripts no longer need when leaving each level.</p>

## Syntax

```csharp
public readonly struct AssetRef<T> : IAssetRef, IEquatable<AssetRef<T>>
```

<!-- doc-content:notes:start -->
[`LoadBlocking`](#function-loadblocking) stops the frame until the asset has loaded, so a call while a frame runs,
from `OnUpdate` for example, can make the game stutter. The Console then shows a warning under the category
`assets`, at most once a frame, with the asset's UUID and the frame's number:

```text
AssetRef.LoadBlocking() of <uuid> inside frame <n> is a hitch; prefer AssetRef.Load() and check IsLoaded on a later frame
```

Do what it says: call [`Load`](#function-load) early, such as in `OnStart`, and use the asset once
[`IsLoaded`](#property-isloaded) is `true` on a later frame. Keep `LoadBlocking` for the moments when a pause does not
matter, such as a loading screen.

When the editor imports a loaded asset again, its references pick up the new version automatically.
[`Version`](#property-version) goes up when the new version is ready. You can keep using the previous
version in the meantime, even if the import fails. [`Prefab.Instantiate`](Prefab.md#function-instantiate)
uses the version available when you call it. Existing copies stay as they are.

If a code module change removes component values from the loaded prefab, `IsLoaded` returns `false` until
the engine reads the prefab again successfully. If that read fails, `State` reports `Failed`.

Importing an asset as another kind of asset, such as a model imported again as a collision mesh, keeps its UUID but
changes what it is. An `AssetRef<T>` of the old kind now returns `false` from `IsLoaded`. Its `State`, `Version`,
`Load` and `LoadBlocking` throw a `ConjureNativeException` (`AssetTypeMismatch`). Use an `AssetRef<T>` of the
new kind instead. If your scripts held the asset with `Load`, it loads again as the new kind automatically.
<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-assetref-1"><td><code class="signature">AssetRef(
    <a href="AssetId.html">AssetId</a> id)</code></td><td></td></tr>
<tr id="constructor-assetref-2"><td><code class="signature">AssetRef(
    <a href="../Conjure.Interop/UuidData.html">UuidData</a> id)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-id"><td><code class="signature"><span class="k">readonly</span> <a href="AssetId.html">AssetId</a> Id</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isbound"><td><code class="signature"><span class="k">bool</span> IsBound { <span class="k">get</span>; }</code></td><td><p>True once native bound the slot (the reference came out of a component).</p></td></tr>
<tr id="property-isloaded"><td><code class="signature"><span class="k">bool</span> IsLoaded { <span class="k">get</span>; }</code></td><td><p>True while a matching asset is loaded or its complete previous version remains available during reload. Returns <code>false</code> for a <code>null</code> id, an unknown asset, a different type or an asset waiting for a fresh copy after a code module removed component values. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> without an asset manager.</p></td></tr>
<tr id="property-isnull"><td><code class="signature"><span class="k">bool</span> IsNull { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-isvalid"><td><code class="signature"><span class="k">bool</span> IsValid { <span class="k">get</span>; }</code></td><td><p>True for a non-<code>null</code> id.</p></td></tr>
<tr id="property-path"><td><code class="signature"><span class="k">string</span> Path { <span class="k">get</span>; }</code></td><td><p>The asset path; "" when no source knows the id. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> where there is no asset database: a cooked or exported project has no path table and <code>asset_path_of</code> answers NOT_SUPPORTED. Use it for editor tooling and logging, not for gameplay logic that must run in a shipped build.</p></td></tr>
<tr id="property-state"><td><code class="signature"><a href="AssetState.html">AssetState</a> State { <span class="k">get</span>; }</code></td><td><p>The slot state, or Unloaded for a <code>null</code> or unknown id. Failed also covers a failed reload when a code module change left the previous version incomplete. Throws <code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code> on a type mismatch and <code><a href="https://learn.microsoft.com/dotnet/api/system.notsupportedexception">NotSupportedException</a></code> without an asset manager.</p></td></tr>
<tr id="property-typeid"><td><code class="signature"><span class="k">static</span> <span class="k">ulong</span> TypeId { <span class="k">get</span>; }</code></td><td><p>The native asset type id of T (0 for an untyped reference).</p></td></tr>
<tr id="property-version"><td><code class="signature"><span class="k">uint</span> Version { <span class="k">get</span>; }</code></td><td><p>The slot's reload counter, or 0 for a <code>null</code> or unknown id. Throws like <code><a href="AssetRef-1.html#property-state">State</a></code> on a type mismatch or without an asset manager.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Equals` {#function-equals}

<div class="function-declaration" id="function-equals-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Equals(
    <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; other)</code></pre></div>

<p>Implements <code><a href="https://learn.microsoft.com/dotnet/api/system.iequatable-1.equals">IEquatable&lt;T&gt;.Equals()</a></code>.</p>

<div class="function-declaration" id="function-equals-2"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">bool</span> Equals(
    <span class="k">object</span>? obj)</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.equals">Object.Equals()</a></code>.</p>

#### `Find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; Find(
    <span class="k">string</span> path)</code></pre></div>

<p>The reference of the asset at <code>path</code>, or an invalid reference when no source knows it.</p>

#### `GetHashCode` {#function-gethashcode}

<div class="function-declaration" id="function-gethashcode-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">int</span> GetHashCode()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.gethashcode">Object.GetHashCode()</a></code>.</p>

#### `Load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code><span class="k">public</span> <span class="k">void</span> Load(
    <a href="AssetLoadPriority.html">AssetLoadPriority</a> priority = AssetLoadPriority.Normal)</code></pre></div>

<p>Requests an asynchronous load and holds the asset for the scripts (<code>asset_load</code>).</p>

#### `LoadBlocking` {#function-loadblocking}

<div class="function-declaration" id="function-loadblocking-1"><pre><code><span class="k">public</span> <span class="k">void</span> LoadBlocking()</code></pre></div>

<p>Loads now, on the calling thread, and holds the asset for the scripts (<code>asset_load_blocking</code>).</p>

#### `Release` {#function-release}

<div class="function-declaration" id="function-release-1"><pre><code><span class="k">public</span> <span class="k">bool</span> Release()</code></pre></div>

<p>Drops the scripts' hold; <code>true</code> when one was held.</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>

## Operators

### Public

#### `operator !=` {#operator-21-3d}

<div class="function-declaration" id="operator-21-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> !=(
    <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; left,
    <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; right)</code></pre></div>

#### `operator ==` {#operator-3d-3d}

<div class="function-declaration" id="operator-3d-3d-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> <span class="k">operator</span> ==(
    <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; left,
    <a href="AssetRef-1.html">AssetRef</a>&lt;T&gt; right)</code></pre></div>
