---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# ScriptPhase
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The script phases the engine runs each frame, in order; <code><a href="../Conjure/Time.html#property-currentphase">Time.CurrentPhase</a></code> names the one running (<code><a href="ScriptPhase.html#member-count">Count</a></code> outside them).</p>

## Syntax

```csharp
public enum ScriptPhase : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-fixedupdate"><td><code>FixedUpdate</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-update"><td><code>Update</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-lateupdate"><td><code>LateUpdate</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-count"><td><code>Count</code></td><td><code>3</code></td><td></td></tr>
</tbody>
</table>
