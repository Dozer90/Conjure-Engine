---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# SerializeFieldAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `SerializeFieldAttribute` |

<p>Serialises a private field of a <code><a href="ScriptBehaviour.html">ScriptBehaviour</a></code> (public fields are serialised by default).</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class SerializeFieldAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-serializefieldattribute-1"><td><code class="signature">SerializeFieldAttribute()</code></td><td></td></tr>
</tbody>
</table>
