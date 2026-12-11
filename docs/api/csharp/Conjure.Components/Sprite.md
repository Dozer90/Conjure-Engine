---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Sprite
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of renderer.sprite (72 bytes): a textured quad of <code><a href="Sprite.html#field-size">Size</a></code> metres (World) or pixels (<code><a href="../Conjure/Screen.html">Screen</a></code>), tinted by <code><a href="Sprite.html#field-colour">Colour</a></code> (linear RGBA) over the <code><a href="Sprite.html#field-uvrect">UvRect</a></code> (min u, min v, max u, max v in texture space; the default 0, 0, 1, 1 is the whole texture). Layer, then <code><a href="Sprite.html#field-order">Order</a></code>, sort sprites.</p>

## Syntax

```csharp
public struct Sprite : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-colour"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> Colour</code></td><td></td></tr>
<tr id="field-layer"><td><code class="signature"><span class="k">short</span> Layer</code></td><td></td></tr>
<tr id="field-order"><td><code class="signature"><span class="k">short</span> Order</code></td><td></td></tr>
<tr id="field-size"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> Size</code></td><td></td></tr>
<tr id="field-space"><td><code class="signature"><a href="SpriteSpace.html">SpriteSpace</a> Space</code></td><td></td></tr>
<tr id="field-texture"><td><code class="signature"><a href="../Conjure/AssetRef-1.html">AssetRef</a>&lt;<a href="../Conjure/TextureAsset.html">TextureAsset</a>&gt; Texture</code></td><td></td></tr>
<tr id="field-uvrect"><td><code class="signature"><a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector4">Vector4</a> UvRect</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="Sprite.html">Sprite</a> Default { <span class="k">get</span>; }</code></td><td><p>The native defaults: no texture, the whole texture, white, 1 x 1, World.</p></td></tr>
</tbody>
</table>
