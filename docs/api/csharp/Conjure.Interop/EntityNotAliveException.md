---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# EntityNotAliveException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Managed` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → [`ConjureNativeException`](ConjureNativeException.md) → `EntityNotAliveException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>The entity of the call is not alive (<code><a href="BindingStatus.html#member-entitynotalive">BindingStatus.EntityNotAlive</a></code>). Predicates never raise it; setters and getters do.</p>

## Syntax

```csharp
public sealed class EntityNotAliveException : ConjureNativeException
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-entitynotaliveexception-1"><td><code class="signature">EntityNotAliveException(
    <span class="k">string</span> message)</code></td><td></td></tr>
</tbody>
</table>
