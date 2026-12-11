---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Layer
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>The entity's layer, 0..31: a grouping index for scripts and the editor. It does not decide what a camera draws; layer masks do (<code><a href="CameraSettings.html#field-layermask">CameraSettings.LayerMask</a></code>).</p>

## Syntax

```csharp
public struct Layer : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-index"><td><code class="signature"><span class="k">byte</span> Index</code></td><td></td></tr>
</tbody>
</table>
