---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# ShadowFilter
<!-- doc-template:csharp-type -->

|---|---|
| Type | Enumeration |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The per-light shadow filter. Default resolves to the project's default filter at render time.</p>

## Syntax

```csharp
public enum ShadowFilter : byte
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Members

<table class="member-table">
<thead><tr><th>Name</th><th>Value</th><th>Description</th></tr></thead>
<tbody>
<tr id="member-default"><td><code>Default</code></td><td><code>0</code></td><td><p>Use the filter set in <code><a href="ShadowSettings.html#field-defaultfilter">ShadowSettings.DefaultFilter</a></code>. Choosing <code><a href="ShadowFilter.html#member-default">Default</a></code> for that setting itself gives <code><a href="ShadowFilter.html#member-pcf">Pcf</a></code>.</p></td></tr>
<tr id="member-hard"><td><code>Hard</code></td><td><code>1</code></td><td><p>Keep shadow edges sharp.</p></td></tr>
<tr id="member-pcf"><td><code>Pcf</code></td><td><code>2</code></td><td><p>Soften shadow edges evenly.</p></td></tr>
<tr id="member-pcss"><td><code>Pcss</code></td><td><code>3</code></td><td><p>Make a shadow softer as it gets farther from the object casting it.</p></td></tr>
</tbody>
</table>
