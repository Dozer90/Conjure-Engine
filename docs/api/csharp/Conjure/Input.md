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

<p>Key codes follow GLFW numbering. Input reads the shared frame block without a native call per query. For keys, mouse buttons, and gamepads, Pressed and Released report this frame's changes in OnUpdate. In OnFixedUpdate they report changes since the last fixed step, once for all scripts. A quick tap can make both <code>true</code> while Down is <code>false</code>. Pause, zero time scale, focus loss, and leaving Play clear waiting changes. Mouse movement and scrolling always describe the current frame.</p>

## Syntax

```csharp
public static class Input
```

<!-- doc-content:notes:start -->
## Steer Without Stick Drift

Attach this to a movable object without a physics body. Push the first gamepad's left stick
to move in its parent's XZ plane, or the world's XZ plane for a root. The inner fifth of the stick's
travel produces no movement.

```csharp
using System.Numerics;
using Conjure;

namespace Game;

public sealed class StickMover : ScriptBehaviour
{
    protected override void OnUpdate(float deltaTime)
    {
        Vector2 stick = Input.LeftStick(0, 0.2f);
        Vector3 direction = new Vector3(stick.X, 0.0f, stick.Y);
        Transform.Translate(direction * (5.0f * deltaTime));
    }
}
```

`LeftStick` and `RightStick` take a gamepad slot from 0 to 3. A disconnected pad returns zero.
The default dead zone is 0.15. Conjure tests the length of the whole stick vector, so steering
diagonally keeps its direction. Outside the circle the remaining travel scales smoothly from zero
to one. Use a finite dead zone from 0 up to, but excluding, 1. `GamepadAxis` gives the raw axes.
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

<p>True while the gamepad button is down, even on the first press. False for an index outside 0..3 or an invalid button.</p>

#### `IsGamepadButtonHeld` {#function-isgamepadbuttonheld}

<div class="function-declaration" id="function-isgamepadbuttonheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonHeld(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True while the gamepad button is down and <code><a href="Input.html#function-isgamepadbuttonpressed">IsGamepadButtonPressed</a></code> is <code>false</code>. False for an index outside 0..3 or an invalid button.</p>

#### `IsGamepadButtonPressed` {#function-isgamepadbuttonpressed}

<div class="function-declaration" id="function-isgamepadbuttonpressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonPressed(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True if the gamepad button went down this frame, or since the previous fixed step in OnFixedUpdate. False for an index outside 0..3 or an invalid button.</p>

#### `IsGamepadButtonReleased` {#function-isgamepadbuttonreleased}

<div class="function-declaration" id="function-isgamepadbuttonreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadButtonReleased(
    <span class="k">int</span> index,
    <a href="GamepadButton.html">GamepadButton</a> button)</code></pre></div>

<p>True if the gamepad button came up this frame, or since the previous fixed step in OnFixedUpdate. False for an index outside 0..3 or an invalid button.</p>

#### `IsGamepadConnected` {#function-isgamepadconnected}

<div class="function-declaration" id="function-isgamepadconnected-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsGamepadConnected(
    <span class="k">int</span> index)</code></pre></div>

<p>True when a gamepad is connected in slot <code>index</code> (0..3); <code>false</code> for any other index.</p>

#### `IsKeyDown` {#function-iskeydown}

<div class="function-declaration" id="function-iskeydown-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyDown(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True while the key is down, even on the first press.</p>

#### `IsKeyHeld` {#function-iskeyheld}

<div class="function-declaration" id="function-iskeyheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyHeld(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True while the key is down and <code><a href="Input.html#function-iskeypressed">IsKeyPressed</a></code> is <code>false</code>.</p>

#### `IsKeyPressed` {#function-iskeypressed}

<div class="function-declaration" id="function-iskeypressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyPressed(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True if the key went down this frame, or since the previous fixed step in OnFixedUpdate.</p>

#### `IsKeyReleased` {#function-iskeyreleased}

<div class="function-declaration" id="function-iskeyreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsKeyReleased(
    <a href="Key.html">Key</a> key)</code></pre></div>

<p>True if the key came up this frame, or since the previous fixed step in OnFixedUpdate.</p>

#### `IsMouseButtonDown` {#function-ismousebuttondown}

<div class="function-declaration" id="function-ismousebuttondown-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonDown(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True while the mouse button is down, even on the first press. False for an invalid button.</p>

#### `IsMouseButtonHeld` {#function-ismousebuttonheld}

<div class="function-declaration" id="function-ismousebuttonheld-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonHeld(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True while the mouse button is down and <code><a href="Input.html#function-ismousebuttonpressed">IsMouseButtonPressed</a></code> is <code>false</code>. False for an invalid button.</p>

#### `IsMouseButtonPressed` {#function-ismousebuttonpressed}

<div class="function-declaration" id="function-ismousebuttonpressed-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonPressed(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True if the mouse button went down this frame, or since the previous fixed step in OnFixedUpdate. False for an invalid button.</p>

#### `IsMouseButtonReleased` {#function-ismousebuttonreleased}

<div class="function-declaration" id="function-ismousebuttonreleased-1"><pre><code><span class="k">public</span> <span class="k">static</span> <span class="k">bool</span> IsMouseButtonReleased(
    <a href="MouseButton.html">MouseButton</a> button)</code></pre></div>

<p>True if the mouse button came up this frame, or since the previous fixed step in OnFixedUpdate. False for an invalid button.</p>

#### `LeftStick` {#function-leftstick}

<div class="function-declaration" id="function-leftstick-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> LeftStick(
    <span class="k">int</span> index,
    <span class="k">float</span> deadZone = <span class="mi">0.15f</span>)</code></pre></div>

<p>Reads the left stick on pad 0–3. Returns zero when disconnected or within the circular dead zone. Outside it, the length scales from zero to one without changing direction. A nonfinite dead zone or one outside [0, 1) throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code>. <code><a href="GamepadAxis.html">GamepadAxis</a></code> still returns raw values.</p>

#### `RightStick` {#function-rightstick}

<div class="function-declaration" id="function-rightstick-1"><pre><code><span class="k">public</span> <span class="k">static</span> <a href="https://learn.microsoft.com/dotnet/api/system.numerics.vector2">Vector2</a> RightStick(
    <span class="k">int</span> index,
    <span class="k">float</span> deadZone = <span class="mi">0.15f</span>)</code></pre></div>

<p>Reads the right stick on pad 0–3. Returns zero when disconnected or within the circular dead zone. Outside it, the length scales from zero to one without changing direction. A nonfinite dead zone or one outside [0, 1) throws <code><a href="https://learn.microsoft.com/dotnet/api/system.argumentoutofrangeexception">ArgumentOutOfRangeException</a></code>. <code><a href="GamepadAxis.html">GamepadAxis</a></code> still returns raw values.</p>
