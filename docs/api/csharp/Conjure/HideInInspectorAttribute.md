---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# HideInInspectorAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `HideInInspectorAttribute` |

<p>Marks a field to hide from the Inspector. The field is still serialised. The mark is saved with the script's fields, but the Inspector does not use it yet and still shows the field.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class HideInInspectorAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-hideininspectorattribute-1"><td><code class="signature">HideInInspectorAttribute()</code></td><td></td></tr>
</tbody>
</table>
