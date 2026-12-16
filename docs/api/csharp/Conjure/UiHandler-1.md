---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiHandler&lt;TArgs&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Delegate |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>A handler of a <code><a href="UI.html">UI</a></code> event: <code>args</code> is valid only while the handler runs.</p>

## Syntax

```csharp
public delegate void UiHandler<TArgs>(
    in TArgs args)
    where TArgs : struct, IUiEventArgs<TArgs>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->
