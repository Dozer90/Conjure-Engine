---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ProjectionType
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>How a camera projects the scene: Perspective, where things shrink with distance, or <code><a href="ProjectionType.html#member-orthographic">Orthographic</a></code>, where they keep their size.</p>

## Syntax

```csharp
public enum ProjectionType : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-perspective"><td><code>Perspective</code></td><td><code>0</code></td><td><p>Distant objects look smaller.</p></td></tr>
<tr id="member-orthographic"><td><code>Orthographic</code></td><td><code>1</code></td><td><p>Objects stay the same size as they move away from the camera.</p></td></tr>
</tbody>
</table>
