---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# NativeStructAttribute
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Attribute`](https://learn.microsoft.com/dotnet/api/system.attribute) → `NativeStructAttribute` |

<p>Marks a blittable struct as the C# form of an engine struct nested inside a component, named by its registered name (for example "<code>conjure.renderer.camera_data</code>"). Like a [<code><a href="NativeComponentAttribute.html">NativeComponent</a></code>] struct, its Pad&lt;digits&gt; fields are padding and its layout hash (LayoutHash.ComputeFor) must equal the registered struct's layout hash. The runtime does not check it: a component lookup hashes only the component's top-level fields, so a same-size reorder inside a nested struct is caught by the [dotnet] hash test of the shipped mirrors, not at run time.</p>

## Syntax

```csharp
[AttributeUsage(AttributeTargets.Struct, AllowMultiple = false)]
public sealed class NativeStructAttribute : Attribute
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-nativestructattribute-1"><td><code class="signature">NativeStructAttribute(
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
