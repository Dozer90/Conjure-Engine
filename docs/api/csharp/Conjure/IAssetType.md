---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# IAssetType
<!-- doc-template:csharp-type -->

|---|---|
| Type | Interface |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Tag of an asset type for <code><a href="AssetRef-1.html">AssetRef</a></code>&lt;T&gt;: an empty struct whose <code><a href="IAssetType.html#property-typename">TypeName</a></code> is the registered asset type name. A type parameter that does not implement it (a plain class) makes the reference untyped: native skips the type check.</p>

## Syntax

```csharp
public interface IAssetType
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-typename"><td><code class="signature"><span class="k">string</span> TypeName { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Implemented By

<details><summary>Types that implement this interface</summary><ul><li><code><a href="AudioClipAsset.html">AudioClipAsset</a></code></li><li><code><a href="CollisionMeshAsset.html">CollisionMeshAsset</a></code></li><li><code><a href="EnvironmentAsset.html">EnvironmentAsset</a></code></li><li><code><a href="MaterialAsset.html">MaterialAsset</a></code></li><li><code><a href="MeshAsset.html">MeshAsset</a></code></li><li><code><a href="ModelAsset.html">ModelAsset</a></code></li><li><code><a href="PrefabAsset.html">PrefabAsset</a></code></li><li><code><a href="SceneAsset.html">SceneAsset</a></code></li><li><code><a href="TextureAsset.html">TextureAsset</a></code></li></ul></details>
