---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# SpawnOptions
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>What <code><a href="Entity.html#function-spawn">Entity.Spawn</a></code> makes (<code>conjure_spawn_flags</code>).</p>

## Syntax

```csharp
[Flags]
public enum SpawnOptions : uint
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-none"><td><code>None</code></td><td><code>0</code></td><td><p>Bare entities, as <code><a href="Entity.html#function-create">Entity.Create</a></code> makes: outside the scene hierarchy, with no guid.</p></td></tr>
<tr id="member-sceneentities"><td><code>SceneEntities</code></td><td><code>1</code></td><td><p>Scene entities under the parent given to Spawn (roots for <code><a href="Entity.html#field-null">Entity.Null</a></code>), as <code><a href="Entity.html#function-createmany">Entity.CreateMany</a></code> makes: each starts with an identity <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code>, which a <code><a href="../Conjure.Components/LocalTransform.html">LocalTransform</a></code> among the components replaces.</p></td></tr>
</tbody>
</table>
