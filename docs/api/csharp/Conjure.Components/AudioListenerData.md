---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure.Components](index.md)

# AudioListenerData
<!-- doc-template:csharp-type -->

|---|---|
| Type | Struct |
| Namespace | [`Conjure.Components`](index.md) |
| Assembly | `Conjure.Managed` |
| Implements | [`IComponent`](../Conjure/IComponent.md) |

<p>You hear the game from the first enabled listener. Gain ranges from 0 (silent) to 2 (double volume).</p>

## Syntax

```csharp
public struct AudioListenerData : IComponent
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-gain"><td><code class="signature"><span class="k">float</span> Gain</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-active"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Active { <span class="k">readonly</span> <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p><strong>Obsolete.</strong> Use <code><a href="../Conjure/Entity.html#function-setcomponentenabled">Entity.SetComponentEnabled</a></code>&lt;<code><a href="AudioListenerData.html">AudioListenerData</a></code>&gt;.</p><p>Use the listener's component switch to turn it on or off.</p></td></tr>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="AudioListenerData.html">AudioListenerData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

<!-- doc-legacy-anchors:start -->
<a id="field-active"></a>
<a id="field-pad0"></a>
<a id="field-pad1"></a>
<a id="field-pad2"></a>
<!-- doc-legacy-anchors:end -->
