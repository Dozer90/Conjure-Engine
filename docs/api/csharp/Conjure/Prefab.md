---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Prefab
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A prefab asset and its instantiation through the <code>prefab_*</code> entries. The asset must be resident (<code><a href="../Conjure.Interop/AssetNotLoadedException.html">AssetNotLoadedException</a></code> otherwise; <code><a href="Prefab.html#function-load">Load</a></code> it first and wait for <code><a href="Prefab.html#property-isloaded">IsLoaded</a></code>). Instances exist at once and the roots carry <code><a href="../Conjure.Components/PrefabInstance.html">PrefabInstance</a></code>; inside a query scope the instantiation is deferred to the scope end and the returned ids become alive then. AddComponent, SetComponent, RemoveComponent, AddScript, Destroy and the <code><a href="../Conjure.Components/Name.html">Name</a></code>, <code><a href="../Conjure.Components/Tag.html">Tag</a></code>, <code><a href="../Conjure.Components/Layer.html">Layer</a></code> and Enabled setters on such a root are recorded behind the instantiation and applied in call order when the scope closes (RemoveComponent always returns <code>true</code> then: the prefab's components are not known before the flush). The scripts AddScript records join the ones the prefab brings, and those that would take the root past the maximum of 8 are dropped at the scope end with a warning. A Destroy cancels the instantiation: neither the root nor any entity of the prefab is created. The facade writes (<code><a href="Transform.html">Transform</a></code> and the rest) on the root are made right after the scope closed, in call order.</p>

## Syntax

```csharp
public readonly struct Prefab
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-prefab-1"><td><code class="signature">Prefab(
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="PrefabAsset.html">PrefabAsset</a>&gt; asset)</code></td><td></td></tr>
<tr id="constructor-prefab-2"><td><code class="signature">Prefab(
    <a href="AssetId.html">AssetId</a> id)</code></td><td></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-asset"><td><code class="signature"><span class="k">readonly</span> <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="PrefabAsset.html">PrefabAsset</a>&gt; Asset</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isloaded"><td><code class="signature"><span class="k">bool</span> IsLoaded { <span class="k">get</span>; }</code></td><td><p>True when you can spawn the prefab. During reload you can use the previous version unless a code module change removed component values. In that case wait for a successful read. Instantiate and <code><a href="Prefab.html#function-instantiatemany">InstantiateMany</a></code> use the version available at the call, so a reload that finishes after this check but before the call gives you the new version. Reloading leaves existing instances unchanged.</p></td></tr>
<tr id="property-isvalid"><td><code class="signature"><span class="k">bool</span> IsValid { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `Find` {#function-find}

<div class="function-declaration" id="function-find-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="Prefab.html">Prefab</a> Find(
    <span class="k">string</span> path)</code></pre></div>

<p>The prefab at an asset path (an invalid <code><a href="Prefab.html">Prefab</a></code> when no source knows the path).</p>

#### `Instantiate` {#function-instantiate}

<div class="function-declaration" id="function-instantiate-1"><pre><code><span class="k">public</span> <a href="Entity.html">Entity</a> Instantiate(
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>,
    <a href="TransformData.html">TransformData</a>? local = <span class="k">null</span>)</code></pre></div>

<p>Instantiates the prefab under <code>parent</code> (<code><a href="Entity.html#field-null">Entity.Null</a></code> = a new root) with the root's local pose from the asset or <code>local</code> when given; returns the instance root. Throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentexception">ArgumentException</a></code> before creating or queuing the instance if <code>local</code> contains a non-finite component or a rotation of length at most 1e-6. Rotations outside the unit tolerance are normalised.</p>

#### `InstantiateMany` {#function-instantiatemany}

<div class="function-declaration" id="function-instantiatemany-1"><pre><code><span class="k">public</span> <span class="k">int</span> InstantiateMany(
    <span class="k">int</span> count,
    <a href="https://learn.microsoft.com/dotnet/api/system.span-1">Span</a>&lt;<a href="Entity.html">Entity</a>&gt; roots,
    <a href="Entity.html">Entity</a> parent = <span class="k">default</span>)</code></pre></div>

<p>Instantiates <code>count</code> copies under <code>parent</code>; <code>roots</code> must hold at least <code>count</code> entries. Returns the number of roots written.</p>

#### `IsInstanceRoot` {#function-isinstanceroot}

<div class="function-declaration" id="function-isinstanceroot-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsInstanceRoot(
    <a href="Entity.html">Entity</a> entity)</code></pre></div>

<p>True when the entity is the root of a prefab instance (<code>false</code> for a dead entity).</p>

#### `Load` {#function-load}

<div class="function-declaration" id="function-load-1"><pre><code><span class="k">public</span> <span class="k">void</span> Load(
    <a href="AssetLoadPriority.html">AssetLoadPriority</a> priority = AssetLoadPriority.Normal)</code></pre></div>

<p>Requests the asset (<code><a href="AssetRef-1.html#function-load">AssetRef.Load</a></code>).</p>

#### `SourceOf` {#function-sourceof}

<div class="function-declaration" id="function-sourceof-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="PrefabAsset.html">PrefabAsset</a>&gt; SourceOf(
    <a href="Entity.html">Entity</a> entity)</code></pre></div>

<p>The prefab an instance root came from; an invalid reference for an entity that is not an instance root (or is dead).</p>

#### `ToString` {#function-tostring}

<div class="function-declaration" id="function-tostring-1"><pre><code><span class="k">public</span> <span class="k">override</span> <span class="k">string</span> ToString()</code></pre></div>

<p>Overrides <code><a href="https://learn.microsoft.com/dotnet/api/system.object.tostring">Object.ToString()</a></code>.</p>
