---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# AssetTypeId&lt;T&gt;
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The native asset type id of a tag, resolved once per class load (and per native handshake) through <code>asset_type_id</code>; 0 for an untyped T or before the handshake.</p>

## Syntax

```csharp
public static class AssetTypeId<T>
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-typename"><td><code class="signature"><span class="k">static</span> <span class="k">readonly</span> <span class="k">string</span> TypeName</code></td><td><p>The registered type name of T, or "" when T is not an <code><a href="IAssetType.html">IAssetType</a></code> tag.</p></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-value"><td><code class="signature"><span class="k">static</span> <span class="k">ulong</span> Value { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
