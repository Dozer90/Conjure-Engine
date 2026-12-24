---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Screen
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The game screen, the picture the player sees, read straight from the shared frame block (no native call): its size in pixels, written by the engine before every frame. Camera picking and <code><a href="Screen.html">Screen</a></code> sprites use the same pixels (origin top-left, y down). In an exported game it is the window, or the picture between the black bars when the project has an aspect ratio (Project settings &gt; Window). While you play in the editor it is the Game view's picture, not the editor window, so <code><a href="Screen.html#property-width">Width</a></code> and <code><a href="Screen.html#property-height">Height</a></code> change when the Game panel is resized, as they do when a player resizes the window: a value read once at the start stays the old one. Until the Game panel has been open once since the editor started, it is the editor window. Before the native handshake every value is the one of a missing window: 0 x 0, scales 1, every state <code>false</code>.</p>

## Syntax

```csharp
public static class Screen
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-aspectratio"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> AspectRatio { <span class="k">get</span>; }</code></td><td><p>Width / <code><a href="Screen.html#property-height">Height</a></code>; 0 when <code><a href="Screen.html#property-height">Height</a></code> is 0.</p></td></tr>
<tr id="property-contentscale"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> ContentScale { <span class="k">get</span>; }</code></td><td><p>Screen pixels per logical window unit, per axis: 1 on Windows and X11 whatever the DPI; the backing scale on a macOS Retina display or a scaled Wayland output; the last value while minimised. Input positions are logical; <code><a href="Screen.html#function-logicaltopixels">LogicalToPixels</a></code> converts them.</p></td></tr>
<tr id="property-height"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> Height { <span class="k">get</span>; }</code></td><td><p>The height in pixels; 0 while the window is minimised or when there is none.</p></td></tr>
<tr id="property-isfocused"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> IsFocused { <span class="k">get</span>; }</code></td><td><p>True while the window has the input focus.</p></td></tr>
<tr id="property-isfullscreen"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> IsFullscreen { <span class="k">get</span>; }</code></td><td><p>True while the window is borderless fullscreen.</p></td></tr>
<tr id="property-isminimised"><td><code class="signature"><span class="k">static</span> <span class="k">bool</span> IsMinimised { <span class="k">get</span>; }</code></td><td><p>True while the window is minimised (the screen is then 0 x 0).</p></td></tr>
<tr id="property-size"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> Size { <span class="k">get</span>; }</code></td><td><p>Width and <code><a href="Screen.html#property-height">Height</a></code> in pixels.</p></td></tr>
<tr id="property-uiscale"><td><code class="signature"><span class="k">static</span> <span class="k">float</span> UiScale { <span class="k">get</span>; }</code></td><td><p>The OS UI scale of the monitor under the window centre (DPI / 96 on Windows: 1.5 at 144 DPI), for sizing text and HUDs. When no monitor contains the centre, the primary monitor's scale (the first monitor's when none is primary); 1 when the platform reports no monitors or a scale that is not a positive number. On Wayland the window position is not known, so the monitor can be another one than the one showing the window.</p></td></tr>
<tr id="property-width"><td><code class="signature"><span class="k">static</span> <span class="k">int</span> Width { <span class="k">get</span>; }</code></td><td><p>The width in pixels; 0 while the window is minimised or when there is none.</p></td></tr>
</tbody>
</table>

## Methods

### Public

#### `LogicalToPixels` {#function-logicaltopixels}

<div class="function-declaration" id="function-logicaltopixels-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> LogicalToPixels(
    <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> logical)</code></pre></div>

<p>A position in logical units from the screen's top left corner (<code><a href="Input.html#property-mouseposition">Input.MousePosition</a></code>) in pixels: logical * <code><a href="Screen.html#property-contentscale">ContentScale</a></code>.</p>
