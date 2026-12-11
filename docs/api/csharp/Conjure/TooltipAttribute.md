---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# TooltipAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `TooltipAttribute` |

<p>A tooltip for a field. The text is saved with the script's fields, but the Inspector does not show it yet.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class TooltipAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-tooltipattribute-1"><td><code class="signature">TooltipAttribute(
    <span class="k">string</span> text)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-text"><td><code class="signature"><span class="k">string</span> Text { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
