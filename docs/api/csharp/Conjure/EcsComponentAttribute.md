---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# EcsComponentAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `EcsComponentAttribute` |

<p>Marks an unmanaged struct as a user-defined ECS component registered at assembly load.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class EcsComponentAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-ecscomponentattribute-1"><td><code class="signature">EcsComponentAttribute()</code></td><td></td></tr>
</tbody>
</table>
