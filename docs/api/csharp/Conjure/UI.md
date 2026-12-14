---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# UI
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The game's user interface. The Captures properties tell gameplay which input the game <code><a href="UI.html">UI</a></code> holds this frame, read straight from the shared frame block (no native call), so a game can skip its own handling of that input: a click on a button does not also fire the gun. The <code><a href="UI.html">UI</a></code> only ever holds presses, text and scrolling; key and button releases, mouse moves and stick positions always reach <code><a href="Input.html">Input</a></code> as well. Every value is <code>false</code> while nothing holds the input, and before the native handshake.</p>

## Syntax

```csharp
public static class UI
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-capturesgamepad"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesGamepad { <span class="k">get</span>; }</code></td><td><p>True while the game <code><a href="UI.html">UI</a></code> holds the gamepads this frame, for instance while a menu that takes the stick is open.</p></td></tr>
<tr id="property-captureskeyboard"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesKeyboard { <span class="k">get</span>; }</code></td><td><p>True while the game <code><a href="UI.html">UI</a></code> holds the keyboard this frame, for instance while a text field edits.</p></td></tr>
<tr id="property-capturespointer"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> CapturesPointer { <span class="k">get</span>; }</code></td><td><p>True while the game <code><a href="UI.html">UI</a></code> holds the pointer this frame: the mouse is over one of its interactive elements or under a blocking modal, a drag it started is still going, or an open popup takes the next press wherever it lands.</p></td></tr>
</tbody>
</table>
