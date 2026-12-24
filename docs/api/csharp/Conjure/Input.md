---
kind: csharp-type
---

[Create with Conjure](../../index.md) → [C# API Reference](../index.md) → [Conjure](index.md)

# Input
<!-- doc-template:csharp-type -->

|---|---|
| Type | Static class |
| Namespace | [`Conjure`](index.md) |
| Assembly | `Conjure.Managed` |

<p>The input snapshot of the frame, read straight from the shared frame block: no native call per query. Key codes follow GLFW numbering (<code><a href="Key.html">Key</a></code>). Pressed and Released are <code>true</code> for exactly the frame the transition happened in; Down stays <code>true</code> from the press frame on and Held from the frame after it.</p>

## Syntax

```csharp
public static class Input
```

<!-- doc-content:notes:start -->

<!-- doc-content:notes:end -->

## Nested Types

| Type | Description |
|---|---|
| [`Input.Inject`](Input.Inject.md) | Synthetic input (tests, replays, accessibility tools): each call feeds the platform input accumulator like a window event, so it is visible from the next frame on. |

## Fields

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="field-gamepadcount"><td><code class="signature"><span class="k">const</span> <span class="k">int</span> GamepadCount = <span class="mi">4</span></code></td><td></td></tr>
</tbody>
</table>

## Properties

<table class="member-table">
<thead><tr><th>Signature</th><th>Description</th></tr></thead>
<tbody>
<tr id="property-clipboard"><td><code class="signature"><span class="k">static</span> <span class="k">string</span> Clipboard { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The system clipboard text ("" when empty).</p></td></tr>
<tr id="property-cursormode"><td><code class="signature"><span class="k">static</span> <a href="CursorMode.html">CursorMode</a> CursorMode { <span class="k">get</span>; <span class="k">set</span>; }</code></td><td><p>The cursor mode of the main window.</p></td></tr>
<tr id="property-mousedelta"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> MouseDelta { <span class="k">get</span>; }</code></td><td></td></tr>
<tr id="property-mouseposition"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> MousePosition { <span class="k">get</span>; }</code></td><td><p>The cursor position in logical window units, from the top left corner of the game screen (y down). While you play in the editor that is the corner of the Game view's picture, not of the editor window.</p></td></tr>
<tr id="property-mousescreenposition"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> MouseScreenPosition { <span class="k">get</span>; }</code></td><td><p><code><a href="Input.html#property-mouseposition">MousePosition</a></code> in game screen pixels (<code><a href="Screen.html#function-logicaltopixels">Screen.LogicalToPixels</a></code>), the coordinates <code><a href="Camera.html">Camera</a></code> picking and <code><a href="Screen.html">Screen</a></code> sprites use.</p></td></tr>
<tr id="property-scrolldelta"><td><code class="signature"><span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> ScrollDelta { <span class="k">get</span>; }</code></td><td></td></tr>
</tbody>
</table>

## Methods

### Public

#### `GamepadAxis` {#function-gamepadaxis}

<div class="function-declaration" id="function-gamepadaxis-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">float</span> GamepadAxis(
    <span class="k">int</span> index,
    <a href="GamepadAxis.html">GamepadAxis</a> axis)</code></pre></div>

<p>The axis value of gamepad <code>index</code> (sticks in [-1, 1], triggers in [0, 1]); 0 for an index outside 0..3 or a value that names no axis.</p>

#### `GamepadName` {#function-gamepadname}

<div class="function-declaration" id="function-gamepadname-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">string</span> GamepadName(
    <span class="k">int</span> index)</code></pre></div>

<p>The name of the gamepad at <code>index</code> (0..3); "" when none is connected.</p>

#### `IsGamepadButtonDown` {#function-isgamepadbuttondown}

<div class="function-declaration" id="function-isgamepadbuttondown-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonDown(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True while the button of gamepad <code>index</code> is down, including the frame it was pressed in (<code><a href="Input.html#function-isgamepadbuttonheld">IsGamepadButtonHeld</a></code> leaves that frame out); <code>false</code> for an index outside 0..3 or a value that names no button.</p>

#### `IsGamepadButtonHeld` {#function-isgamepadbuttonheld}

<div class="function-declaration" id="function-isgamepadbuttonheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonHeld(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True while the button of gamepad <code>index</code> is down and this is not the frame it was pressed in; <code>false</code> for an index outside 0..3 or a value that names no button.</p>

#### `IsGamepadButtonPressed` {#function-isgamepadbuttonpressed}

<div class="function-declaration" id="function-isgamepadbuttonpressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonPressed(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True in the frame the button of gamepad <code>index</code> went down; <code>false</code> for an index outside 0..3 or a value that names no button.</p>

#### `IsGamepadButtonReleased` {#function-isgamepadbuttonreleased}

<div class="function-declaration" id="function-isgamepadbuttonreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonReleased(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True in the frame the button of gamepad <code>index</code> came up; <code>false</code> for an index outside 0..3 or a value that names no button.</p>

#### `IsGamepadConnected` {#function-isgamepadconnected}

<div class="function-declaration" id="function-isgamepadconnected-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadConnected(
    <span class="k">int</span> index)</code></pre></div>

<p>True when a gamepad is connected in slot <code>index</code> (0..3); <code>false</code> for any other index.</p>

#### `IsKeyDown` {#function-iskeydown}

<div class="function-declaration" id="function-iskeydown-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyDown(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True while the key is down, including the frame it was pressed in (<code><a href="Input.html#function-iskeyheld">IsKeyHeld</a></code> leaves that frame out).</p>

#### `IsKeyHeld` {#function-iskeyheld}

<div class="function-declaration" id="function-iskeyheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyHeld(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True while the key is down and this is not the frame it was pressed in.</p>

#### `IsKeyPressed` {#function-iskeypressed}

<div class="function-declaration" id="function-iskeypressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyPressed(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True in the frame the key went down.</p>

#### `IsKeyReleased` {#function-iskeyreleased}

<div class="function-declaration" id="function-iskeyreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyReleased(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True in the frame the key came up.</p>

#### `IsMouseButtonDown` {#function-ismousebuttondown}

<div class="function-declaration" id="function-ismousebuttondown-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonDown(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True while the mouse button is down, including the frame it was pressed in (<code><a href="Input.html#function-ismousebuttonheld">IsMouseButtonHeld</a></code> leaves that frame out); <code>false</code> for a value that names no button.</p>

#### `IsMouseButtonHeld` {#function-ismousebuttonheld}

<div class="function-declaration" id="function-ismousebuttonheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonHeld(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True while the mouse button is down and this is not the frame it was pressed in; <code>false</code> for a value that names no button.</p>

#### `IsMouseButtonPressed` {#function-ismousebuttonpressed}

<div class="function-declaration" id="function-ismousebuttonpressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonPressed(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True in the frame the mouse button went down; <code>false</code> for a value that names no button.</p>

#### `IsMouseButtonReleased` {#function-ismousebuttonreleased}

<div class="function-declaration" id="function-ismousebuttonreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonReleased(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True in the frame the mouse button came up; <code>false</code> for a value that names no button.</p>
