---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# NativeComponentAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `NativeComponentAttribute` |

<p>Marks a blittable struct as the C# form of an engine component, named by its registered name (for example "<code>conjure.scene.local_transform</code>"). The struct's layout hash must match the engine component's.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class NativeComponentAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-nativecomponentattribute-1"><td><code class="signature">NativeComponentAttribute(
    <span class="k">string</span> registeredName)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-registeredname"><td><code class="signature"><span class="k">string</span> RegisteredName { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
