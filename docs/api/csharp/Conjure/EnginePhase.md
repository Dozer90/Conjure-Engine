---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# EnginePhase
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The phases the engine runs every frame, in the order it runs them; <code><a href="FrameStats.html#function-phasems">FrameStats.PhaseMs</a></code> reports the milliseconds spent in each.</p>

## Syntax

```csharp
public enum EnginePhase : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-framebegin"><td><code>FrameBegin</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-fixedupdate"><td><code>FixedUpdate</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-physicsstep"><td><code>PhysicsStep</code></td><td><code>2</code></td><td></td></tr>
<tr id="member-fixedend"><td><code>FixedEnd</code></td><td><code>3</code></td><td></td></tr>
<tr id="member-update"><td><code>Update</code></td><td><code>4</code></td><td></td></tr>
<tr id="member-lateupdate"><td><code>LateUpdate</code></td><td><code>5</code></td><td></td></tr>
<tr id="member-transform"><td><code>Transform</code></td><td><code>6</code></td><td></td></tr>
<tr id="member-sync"><td><code>Sync</code></td><td><code>7</code></td><td></td></tr>
<tr id="member-extract"><td><code>Extract</code></td><td><code>8</code></td><td></td></tr>
<tr id="member-frameend"><td><code>FrameEnd</code></td><td><code>9</code></td><td></td></tr>
</tbody>
</table>
