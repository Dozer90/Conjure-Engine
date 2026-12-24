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

<p>The entity's parent and its place among the parent's children (<code><a href="Parent.html#field-siblingindex">SiblingIndex</a></code>). A root entity has no <code><a href="Parent.html">Parent</a></code>. Use <code><a href="../Conjure/Transform.html#function-setparent">Transform.SetParent</a></code> to move an entity. <code><a href="../Conjure/Entity.html#function-addcomponent">Entity.AddComponent</a></code>, SetComponent and RemoveComponent of <code><a href="Parent.html">Parent</a></code> keep the local transform and log a warning once per script type. The engine repairs child lists and depth before drawing. A missing or dead parent, a cycle or a hierarchy that would be too deep makes the entity a root. A write through a <code><a href="../Conjure.Dod/ComponentQuery.html">ComponentQuery</a></code> span bypasses both the warning and the hierarchy repair.</p>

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
