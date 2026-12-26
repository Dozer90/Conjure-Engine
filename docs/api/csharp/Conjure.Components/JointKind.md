---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# JointKind
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The motion allowed between two bodies.</p>

## Syntax

```csharp
public enum JointKind : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-hinge"><td><code>Hinge</code></td><td><code>0</code></td><td><p>Turns about Axis, like a door or a wheel.</p></td></tr>
<tr id="member-slider"><td><code>Slider</code></td><td><code>1</code></td><td><p>Moves along Axis without turning, like a drawer or a lift.</p></td></tr>
<tr id="member-fixed"><td><code>Fixed</code></td><td><code>2</code></td><td><p>Holds the two bodies together as they stood when the joint was made.</p></td></tr>
<tr id="member-distance"><td><code>Distance</code></td><td><code>3</code></td><td><p>Keeps the two anchors between MinimumLength and MaximumLength: a rope, a rod, or a spring.</p></td></tr>
</tbody>
</table>
