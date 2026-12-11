---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Dod](index.md)

# ComponentType&lt;T&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure.Dod`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The native component id of a mirror or [<code><a href="../Conjure/EcsComponentAttribute.html">EcsComponent</a></code>] struct, resolved once per type and per native handshake (NativeBridge.Generation: every start or shutdown of the script host may bring a registry with other ids). 0 means the mirror does not match the native layout: <code><a href="ComponentType-1.html#function-requireid">RequireId</a></code> then throws <code><a href="https://learn.microsoft.com/dotnet/api/system.invalidoperationexception">InvalidOperationException</a></code>, and 0 is never cached. The reflected part (the attributes, the layout and its hash) never changes for a type, so it is computed, and an undescribable layout logged, once per type; an unresolved id only repeats the cheap native lookup.</p>

## Syntax

```csharp
public static class ComponentType<T>
    where T : unmanaged
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-id"><td><code class="signature"><span class="k">static</span> <span class="k">uint</span> Id { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `RequireId` {#function-requireid}

<div class="function-declaration" id="function-requireid-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">uint</span> RequireId()</code></pre></div>
