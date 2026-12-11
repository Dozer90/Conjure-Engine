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

<p>An audio listener: the game's sound is heard from its entity. Gain is 0..2. When several listeners are <code><a href="AudioListenerData.html#field-active">Active</a></code>, the first one the engine finds is used.</p>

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
<tr id="field-active"><td><code class="signature"><a href="NativeBool.html">NativeBool</a> Active</code></td><td></td></tr>
<tr id="field-gain"><td><code class="signature"><span class="k">float</span> Gain</code></td><td></td></tr>
<tr id="field-pad0"><td><code class="signature"><span class="k">byte</span> Pad0</code></td><td></td></tr>
<tr id="field-pad1"><td><code class="signature"><span class="k">byte</span> Pad1</code></td><td></td></tr>
<tr id="field-pad2"><td><code class="signature"><span class="k">byte</span> Pad2</code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-default"><td><code class="signature"><span class="k">static</span> <a href="AudioListenerData.html">AudioListenerData</a> Default { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>
