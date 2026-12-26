---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# GameWindow
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The running game's window, on the main thread. In Play these settings start at the project's values and last until Stop. They never resize or rename the editor. Use <code><a href="Screen.html">Screen</a></code> for picture pixels.</p>

## Syntax

```csharp
public static class GameWindow
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-isfullscreen"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> IsFullscreen { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Switch borderless fullscreen on or off. The monitor under the window centre is used when available. For example, <code><a href="GameWindow.html#property-isfullscreen">GameWindow.IsFullscreen</a></code> = <code>true</code>.</p></td></tr>
<tr id="property-size"><td><code class="signature"><span class="k">static</span> (<span class="k">int</span>, <span class="k">int</span>) Size { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>Width and height in logical window units. For example, <code><a href="GameWindow.html#property-size">GameWindow.Size</a></code> = (1280, 720). Use positive dimensions. While fullscreen, the last different size you assign takes effect when you leave fullscreen. Assigning the current size does nothing. While minimised, reads return the last windowed size.</p></td></tr>
<tr id="property-title"><td><code class="signature"><span class="k">static</span> <span class="k">string</span> Title { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The text in the window's title bar. For example, <code><a href="GameWindow.html#property-title">GameWindow.Title</a></code> = "Sky Garden".</p></td></tr>
</tbody>
</table>
