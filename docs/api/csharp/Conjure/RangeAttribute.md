---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# RangeAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `RangeAttribute` |

<p>Limits Inspector edits to an int, long, float or double, including each entry in a list. Use two finite bounds with the smaller first. Script assignments and Reset can go outside them.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false)]
public sealed class RangeAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-rangeattribute-1"><td><code class="signature">RangeAttribute(
    <span class="k">double</span> min,
    <span class="k">double</span> max)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-max"><td><code class="signature"><span class="k">double</span> Max { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-min"><td><code class="signature"><span class="k">double</span> Min { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
