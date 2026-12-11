---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Parent
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of scene.parent: the parent entity and the sibling index (12 bytes; roots carry none).</p>

## Syntax

```csharp
public struct Parent : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-siblingindex"><td><code class="signature"><span class="k">uint</span> SiblingIndex</code></td><td></td></tr>
<tr id="field-value"><td><code class="signature"><a href="EntityHandle.html">EntityHandle</a> Value</code></td><td></td></tr>
</tbody>
</table>
