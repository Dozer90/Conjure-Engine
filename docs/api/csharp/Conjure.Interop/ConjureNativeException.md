---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Interop](index.md)

# ConjureNativeException
<!-- doc-template:csharp-type -->

|---|---|
| Type | Class |
| Namespace | [`Conjure.Interop`](index.md) |
| Assembly | `Conjure.Ui` |
| Inheritance | [`Exception`](https://learn.microsoft.com/dotnet/api/system.exception) → `ConjureNativeException` |
| Implements | [`ISerializable`](https://learn.microsoft.com/dotnet/api/system.runtime.serialization.iserializable) |

<p>A bindings entry failed with a status that has no closer .NET exception. Status is the native code; Message is "&lt;entry&gt;: &lt;detail&gt;" from the last-error buffer.</p>

## Syntax

```csharp
public class ConjureNativeException : Exception
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Constructors

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="constructor-conjurenativeexception-1"><td><code class="signature">ConjureNativeException(
    <a href="BindingStatus.html">BindingStatus</a> status,
    <span class="k">string</span> message)</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-status"><td><code class="signature"><a href="BindingStatus.html">BindingStatus</a> Status { <span class="k">get</span>; }</code></td><td><p>The engine's code for the failure.</p></td></tr>
</tbody>
</table>

## Derived Types

<details><summary>Types that use this as a base</summary><ul><li><code><a href="AssetNotLoadedException.html">AssetNotLoadedException</a></code></li><li><code><a href="EntityNotAliveException.html">EntityNotAliveException</a></code></li><li><code><a href="../Conjure/UiContractMismatchException.html">UiContractMismatchException</a></code></li><li><code><a href="../Conjure/UiInstanceNotAliveException.html">UiInstanceNotAliveException</a></code></li><li><code><a href="../Conjure/UiReadOnlyException.html">UiReadOnlyException</a></code></li></ul></details>
