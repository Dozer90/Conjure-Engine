---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# VolumeShape
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The boundary where a Post Process Volume reaches full strength.</p>

## Syntax

```csharp
public enum VolumeShape : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-box"><td><code>Box</code></td><td><code>0</code></td><td><p>A box that rotates with its object. Size gives the full length along each local axis.</p></td></tr>
<tr id="member-sphere"><td><code>Sphere</code></td><td><code>1</code></td><td><p>A sphere whose radius follows the object's largest absolute scale.</p></td></tr>
</tbody>
</table>
