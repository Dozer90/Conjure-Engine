---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# PostAntiAliasing
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The filter run on the tonemapped image of every view that post-processes.</p>

## Syntax

```csharp
public enum PostAntiAliasing : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td><p>No filter.</p></td></tr>
<tr id="member-fxaa"><td><code>Fxaa</code></td><td><code>1</code></td><td><p>FXAA: a cheap edge filter that also smooths shading and alpha-test edges MSAA leaves; it softens pixel art.</p></td></tr>
</tbody>
</table>
