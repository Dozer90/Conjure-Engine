---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UiEventInfo
<!-- doc-template:csharp-type -->

|---|---|
| Type | Readonly struct |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>What every <code><a href="UI.html">UI</a></code> event handler receives about the occurrence: the instance that raised it, the player and how it came about.</p>

## Syntax

```csharp
public readonly struct UiEventInfo
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-instance"><td><code class="signature"><a href="UiInstance.html">UiInstance</a> Instance { <span class="k">get</span>; }</code></td><td><p>The instance that raised the event.</p></td></tr>
<tr id="property-method"><td><code class="signature"><a href="UiChangeMethod.html">UiChangeMethod</a> Method { <span class="k">get</span>; }</code></td><td><p>How the event came about: DIRECT for a click, SCRIPT for a change a Game script wrote.</p></td></tr>
<tr id="property-player"><td><code class="signature"><span class="k">int</span> Player { <span class="k">get</span>; }</code></td><td><p>The index of the player whose <code><a href="UI.html">UI</a></code> raised the event (0 to 3), or 255 when no one player's did: a change a Game script wrote carries 255.</p></td></tr>
</tbody>
</table>
