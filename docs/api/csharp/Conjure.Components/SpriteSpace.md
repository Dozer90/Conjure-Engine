---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# SpriteSpace
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Where a sprite is drawn.</p>

## Syntax

```csharp
public enum SpriteSpace : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-world"><td><code>World</code></td><td><code>0</code></td><td><p>A world-space quad, drawn into the HDR target after the blended meshes.</p></td></tr>
<tr id="member-screen"><td><code>Screen</code></td><td><code>1</code></td><td><p>A pixel-space quad (origin top-left, y down), drawn after tonemapping.</p></td></tr>
</tbody>
</table>
