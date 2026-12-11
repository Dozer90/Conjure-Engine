---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# AssetNotLoadedException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → [`ConjureNativeException`](ConjureNativeException.md) → `AssetNotLoadedException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>The asset the call needs is not resident (<code><a href="BindingStatus.html#member-assetnotloaded">BindingStatus.AssetNotLoaded</a></code>): load it first.</p>

## Syntax

```csharp
public sealed class AssetNotLoadedException : ConjureNativeException
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-assetnotloadedexception-1"><td><code class="signature">AssetNotLoadedException(
    <span class="k">string</span> message)</code></td><td></td></tr>
</tbody>
</table>
