---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiContractMismatchException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → [`ConjureNativeException`](../Conjure.Interop/ConjureNativeException.md) → `UiContractMismatchException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>A generated <code><a href="UI.html">UI</a></code> facade does not match the screen it was used on (<code><a href="../Conjure.Interop/BindingStatus.html#member-contractmismatch">BindingStatus.ContractMismatch</a></code>): the screen's members changed since the facade was generated. The message names the asset and the members that differ; regenerating the facades fixes it.</p>

## Syntax

```csharp
public sealed class UiContractMismatchException : ConjureNativeException
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-uicontractmismatchexception-1"><td><code class="signature">UiContractMismatchException(
    <span class="k">string</span> message)</code></td><td><p>Creates the exception with the engine's message, which names the asset and the members that differ.</p></td></tr>
</tbody>
</table>
