---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# ModuleKind
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>What a module is: Engine, a built-in engine library; <code><a href="ModuleKind.html#member-plugin">Plugin</a></code>, any other module that is not the game; <code><a href="ModuleKind.html#member-game">Game</a></code>, the project's own module, always loaded last.</p>

## Syntax

```csharp
public enum ModuleKind : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-engine"><td><code>Engine</code></td><td><code>0</code></td><td></td></tr>
<tr id="member-plugin"><td><code>Plugin</code></td><td><code>1</code></td><td></td></tr>
<tr id="member-game"><td><code>Game</code></td><td><code>2</code></td><td></td></tr>
</tbody>
</table>
