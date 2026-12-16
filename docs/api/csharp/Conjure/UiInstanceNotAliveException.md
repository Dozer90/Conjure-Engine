---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiInstanceNotAliveException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → [`ConjureNativeException`](../Conjure.Interop/ConjureNativeException.md) → `UiInstanceNotAliveException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>The <code><a href="UI.html">UI</a></code> instance a call names no longer exists (<code><a href="../Conjure.Interop/BindingStatus.html#member-instancenotalive">BindingStatus.InstanceNotAlive</a></code>).</p>

## Syntax

```csharp
public sealed class UiInstanceNotAliveException : ConjureNativeException
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-uiinstancenotaliveexception-1"><td><code class="signature">UiInstanceNotAliveException(
    <span class="k">string</span> message)</code></td><td><p>Creates the exception with the engine's message, which says which call found the instance gone.</p></td></tr>
</tbody>
</table>
