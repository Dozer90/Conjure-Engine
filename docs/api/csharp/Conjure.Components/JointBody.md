---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# JointBody
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>Which body supplies the pivot and axis of a joint.</p>

## Syntax

```csharp
public enum JointBody : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-self"><td><code>Self</code></td><td><code>0</code></td><td><p>The body of the entity that holds the joint.</p></td></tr>
<tr id="member-parent"><td><code>Parent</code></td><td><code>1</code></td><td><p>The body of that entity's parent, so one body can have several joints on its children.</p></td></tr>
</tbody>
</table>
