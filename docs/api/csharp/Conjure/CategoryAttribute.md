---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# CategoryAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `CategoryAttribute` |

<p>Groups consecutive script fields under a folding heading in the Inspector. Put <code>[Category("Movement")]</code> on each field in the group. The fields stay in the order you wrote them. If one changes during Play, its dot appears on the closed heading.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class CategoryAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-categoryattribute-1"><td><code class="signature">CategoryAttribute(
    <span class="k">string</span> name)</code></td><td><p>Use the same name on each field in the group. An empty name leaves the field ungrouped.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-name"><td><code class="signature"><span class="k">string</span> Name { <span class="k">get</span>; }</code></td><td><p>The heading above the fields. A blank name leaves the field outside any group.</p></td></tr>
</tbody>
</table>
