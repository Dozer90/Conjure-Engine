---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiReadOnlyException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Sealed class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Ui` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → [`ConjureNativeException`](../Conjure.Interop/ConjureNativeException.md) → `UiReadOnlyException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>A write to a <code><a href="UI.html">UI</a></code> member the writer may not change (<code><a href="../Conjure.Interop/BindingStatus.html#member-readonly">BindingStatus.ReadOnly</a></code>), such as game code setting a value the screen itself produces. The message names the member.</p>

## Syntax

```csharp
public sealed class UiReadOnlyException : ConjureNativeException
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-uireadonlyexception-1"><td><code class="signature">UiReadOnlyException(
    <span class="k">string</span> message)</code></td><td><p>Creates the exception with the engine's message, which names the member.</p></td></tr>
</tbody>
</table>
