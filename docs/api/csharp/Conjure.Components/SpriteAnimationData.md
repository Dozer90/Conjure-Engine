---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SpriteAnimationData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>A pose or clip from the object's <code><a href="Sprite.html">Sprite</a></code> sheet. Frame and <code><a href="SpriteAnimationData.html#field-clip">Clip</a></code> are names on that sheet.</p>

## Syntax

```csharp
public struct SpriteAnimationData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-clip"><td><code class="signature"><a href="StringId.html">StringId</a> Clip</code></td><td><p>The clip to play instead of the still frame.</p></td></tr>
<tr id="field-frame"><td><code class="signature"><a href="StringId.html">StringId</a> Frame</code></td><td><p>The still frame. Leave empty to show the first frame.</p></td></tr>
<tr id="field-loop"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Loop</code></td><td><p>Repeat instead of holding the last frame.</p></td></tr>
<tr id="field-speed"><td><code class="signature"><span class="k">float</span> Speed</code></td><td><p>Playback multiplier from 0 (paused) to 16.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="SpriteAnimationData.html">SpriteAnimationData</a> Default { <span class="k">get</span>; }</code></td><td><p>Show the first frame and play clips on repeat at their normal speed.</p></td></tr>
</tbody>
</table>
