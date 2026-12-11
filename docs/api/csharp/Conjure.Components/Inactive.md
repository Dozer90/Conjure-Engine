---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# Inactive
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>Mirror of the scene.inactive tag: on every descendant of a disabled entity. The scene adds and removes it when an ancestor's <code><a href="Disabled.html">Disabled</a></code> changes, so scripts read it (<code><a href="../Conjure/Entity.html#property-isactiveinhierarchy">Entity.IsActiveInHierarchy</a></code>, a query exclusion) and never add or remove it themselves.</p>

## Syntax

```csharp
public struct Inactive : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
