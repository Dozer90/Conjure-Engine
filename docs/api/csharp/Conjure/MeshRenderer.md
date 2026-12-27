---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# MeshRenderer
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The mesh, material slots, and shadow switches of one object. Setters on an entity reserved in a query run in call order when the query closes. A wrong asset type raises a <code><a href="../Conjure.Interop/ConjureNativeException.html">ConjureNativeException</a></code>. A replacement loads in the background. Getters return the old asset until the latest request for that slot can draw. Clearing a slot cancels its request immediately. Switching the component off cancels outstanding requests and keeps the current look.</p>

## Syntax

```csharp
public readonly struct MeshRenderer
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-meshrenderer-1"><td><code class="signature">MeshRenderer(
    <a href="Entity.html">Entity</a> entity)</code></td><td><p>The <code><a href="MeshRenderer.html#property-mesh">Mesh</a></code> Renderer of an entity. Check <code><a href="MeshRenderer.html#property-exists">Exists</a></code> where the entity may have none.</p></td></tr>
</tbody>
</table>

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-entity"><td><code class="signature"><span class="k">readonly</span> <a href="Entity.html">Entity</a> Entity</code></td><td><p>The entity whose <code><a href="MeshRenderer.html#property-mesh">Mesh</a></code> Renderer this is.</p></td></tr>
<tr id="field-materialslotcount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> MaterialSlotCount = <span class="mi">8</span></code></td><td><p>How many material slots an object has.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-castsshadows"><td><code class="signature"><span class="k">bool</span> CastsShadows { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Whether this object casts shadows.</p></td></tr>
<tr id="property-colour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> Colour { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Linear RGBA multiplied into each material on this object. White keeps the original colour.</p></td></tr>
<tr id="property-exists"><td><code class="signature"><span class="k">bool</span> Exists { <span class="k">get</span>; }</code></td><td><p>True if this entity has a <code><a href="MeshRenderer.html#property-mesh">Mesh</a></code> Renderer, even when switched off.</p></td></tr>
<tr id="property-mesh"><td><code class="signature"><a href="AssetRef-1.html">AssetRef</a>&lt;<a href="MeshAsset.html">MeshAsset</a>&gt; Mesh { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The current mesh. Assign default to clear it.</p></td></tr>
<tr id="property-receivesshadows"><td><code class="signature"><span class="k">bool</span> ReceivesShadows { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Whether this object receives shadows.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `GetMaterial` {#function-getmaterial}

<div class="function-declaration" id="function-getmaterial-1"><pre><code><span class="k">public</span> <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="MaterialAsset.html">MaterialAsset</a>&gt; GetMaterial(
    <span class="k">int</span> slot)</code></pre></div>

<p>Gets the current material of slot 0 through 7, or a <code>null</code> reference for the default material.</p>

#### `SetMaterial` {#function-setmaterial}

<div class="function-declaration" id="function-setmaterial-1"><pre><code><span class="k">public</span> <span class="k">void</span> SetMaterial(
    <span class="k">int</span> slot,
    <a href="AssetRef-1.html">AssetRef</a>&lt;<a href="MaterialAsset.html">MaterialAsset</a>&gt; material)</code></pre></div>

<p>Sets one material slot. Assign default to use the default material.</p>
