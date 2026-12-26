---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# JointDrive
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A free joint, a spring returning to its starting pose, or a motor driving at a set speed.</p>

## Syntax

```csharp
public enum JointDrive : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-off"><td><code>Off</code></td><td><code>0</code></td><td><p>Moves freely, within the limits.</p></td></tr>
<tr id="member-spring"><td><code>Spring</code></td><td><code>1</code></td><td><p>Pulls back to the starting pose with Frequency and Damping.</p></td></tr>
<tr id="member-speed"><td><code>Speed</code></td><td><code>2</code></td><td><p>Drives at AngularSpeed (Hinge) or <code><a href="JointDrive.html#member-speed">Speed</a></code> (Slider), with at most MaxForce.</p></td></tr>
</tbody>
</table>
